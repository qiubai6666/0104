#include "screencastcontroller.h"
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "resourceextractor.h"
#include "screencast-window-state.h"
#include <QDir>

namespace {
constexpr int kOperationSuspendTimeoutMs = 1500;
constexpr int kResumeDelayMs = 500;

// scrcpy 的音频播放失败（例如 Windows 没有可用的 WASAPI 端点）会让整个
// 进程退出；识别这类输出后改用 --no-audio 重试，视频投屏可以继续。
bool isAudioPlaybackFailure(const QByteArray &error)
{
    const QString text = QString::fromLocal8Bit(error);
    if (!text.contains(QStringLiteral("audio"), Qt::CaseInsensitive)) return false;
    return text.contains(QStringLiteral("wasapi"), Qt::CaseInsensitive)
        || text.contains(QStringLiteral("endpoint"), Qt::CaseInsensitive)
        || text.contains(QStringLiteral("could not open"), Qt::CaseInsensitive)
        || text.contains(QStringLiteral("failed to open"), Qt::CaseInsensitive)
        || text.contains(QStringLiteral("audio playback"), Qt::CaseInsensitive);
}
}

ScreenCastController::ScreenCastController(QObject *parent) : QObject(parent)
{
    // Failed/disconnected sessions still back off while ADB may report a
    // rebooting device online. Normal window closes do not need this delay.
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setInterval(2000);
    connect(&m_retryTimer, &QTimer::timeout, this, &ScreenCastController::tryStart);
    m_startTimer.setSingleShot(true);
    m_startTimer.setInterval(10000);
    connect(&m_startTimer, &QTimer::timeout, this, [this] {
        if (m_state == Starting) {
            if (m_wireless) emit wirelessStartFailed(QStringLiteral("投屏启动超时"));
            m_stopStatus = m_wireless ? QString() :
                QStringLiteral("投屏启动超时，将自动重试；再次点击取消自动投屏");
            stopCurrentProcess();
        }
    });
    auto *manager = DeviceManager::instance();
    connect(manager, &DeviceManager::deviceModeChanged, this, [this] { checkDevice(); });
    // Includes serial replacement without a mode change.
    connect(manager, &DeviceManager::deviceSnapshotUpdated, this, [this] { checkDevice(); });
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed,
            this, [this](bool held) {
                if (held) {
                    // 只有 Fastboot 刷写/重启需要让出 USB 端点；ADB 安装、
                    // 文件传输等 Generic 操作继续保留投屏。
                    if (DeviceOperationLease::activeKind()
                        == DeviceOperationLease::OperationKind::Fastboot) {
                        suspendForDeviceOperation(kOperationSuspendTimeoutMs);
                    }
                    return;
                }
                m_suspendedForOperation = false;
                m_retryTimer.stop();
                // 让 DeviceManager 先刷新模式/串号，避免对正在重启或已进
                // Fastboot 的设备立刻拉起 scrcpy。
                QTimer::singleShot(kResumeDelayMs, this, &ScreenCastController::tryStart);
            });
}

ScreenCastController::~ScreenCastController()
{
    m_autoCastEnabled = false;
    m_retryTimer.stop();
    m_startTimer.stop();
    if (!m_process) return;
    ProcessManager::disconnectBusiness(m_process);
    if (m_process->state() != QProcess::NotRunning) {
        AsyncProcess::dispose(m_process);
    }
}

void ScreenCastController::setState(State state, const QString &status)
{
    m_state = state;
    m_statusText = status;
    emit stateChanged();
}

void ScreenCastController::toggle()
{
    if (DeviceOperationLease::applicationShuttingDown()) return;
    if (m_autoCastEnabled || m_state != Idle) { stop(); return; }
    m_topMostPreference.reset();
    m_autoCastEnabled = true;
    m_audioDisabled = false;
    m_scrcpyError.clear();
    m_stopStatus.clear();
    setState(WaitingForDevice, QStringLiteral("自动投屏已开启，等待 ADB 设备；请允许 USB 调试，再次点击取消自动投屏"));
    // Queue startup so the button paints its spinner before launching scrcpy.
    QTimer::singleShot(0, this, &ScreenCastController::tryStart);
}

void ScreenCastController::tryStart()
{
    if (DeviceOperationLease::applicationShuttingDown()) return;
    auto *manager = DeviceManager::instance();
    if (!m_autoCastEnabled || m_state != WaitingForDevice || m_retryTimer.isActive()) return;
    if (m_suspendedForOperation) {
        if (DeviceOperationLease::busyFor()) {
            m_retryTimer.start();
            return;
        }
        // 释放信号丢失时的兜底：下一次重试发现 lease 已释放后继续。
        m_suspendedForOperation = false;
    }
    // 设备操作锁可能覆盖整个 OpenList 安装批次；不要只等 changed(false)，
    // 否则关闭投屏窗口后一旦错过释放信号就会永久停在“等待设备”。
    if (DeviceOperationLease::busyFor()) {
        m_retryTimer.start();
        return;
    }
    if (manager->currentMode() != DeviceManager::ADB || manager->deviceSerial().isEmpty()) return;

    m_wireless = false;
    m_serial = manager->deviceSerial();
    startScrcpyProcess();
}

bool ScreenCastController::startWireless(const QString &serial, QString *error, bool resuming)
{
    if (DeviceOperationLease::applicationShuttingDown()) {
        if (error) *error = QStringLiteral("程序正在退出，未启动投屏");
        return false;
    }
    if (m_state != Idle) {
        if (error) *error = QStringLiteral("请先停止当前投屏");
        return false;
    }
    const QString target = serial.trimmed();
    if (target.isEmpty()) {
        if (error) *error = QStringLiteral("无线调试地址为空");
        return false;
    }
    if (!resuming) m_topMostPreference.reset();
    m_autoCastEnabled = false;
    m_retryTimer.stop();
    m_startTimer.stop();
    m_audioDisabled = false;
    m_scrcpyError.clear();
    m_stopStatus.clear();
    m_wireless = true;
    m_serial = target;
    if (!startScrcpyProcess()) {
        m_wireless = false;
        m_serial.clear();
        if (error) *error = QStringLiteral("无法启动投屏进程");
        return false;
    }
    return true;
}

bool ScreenCastController::startScrcpyProcess()
{
    if (DeviceOperationLease::applicationShuttingDown() || m_process) return false;
    QProcess *process = ProcessManager::createProcess(this);
    m_process = process;
    ProcessManager::setRole(process, ProcessManager::Role::ExternalTool);
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    // Drain stdout; keep a bounded tail of stderr so an audio-endpoint failure
    // can be detected when scrcpy exits.
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, this, [process] { process->readAllStandardOutput(); });
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process != m_process) return;
        m_scrcpyError += process->readAllStandardError();
        if (m_scrcpyError.size() > 8192) m_scrcpyError = m_scrcpyError.right(8192);
    });
    ProcessManager::connectBusiness(process, &QProcess::started, this, [this, process] {
        if (process != m_process) return;
        if (m_state == Stopping) { process->kill(); return; }
        m_startTimer.stop();
        const QString audioSuffix = m_audioDisabled ? QStringLiteral("（无声音）") : QString();
        setState(Streaming, m_wireless
                 ? QStringLiteral("无线投屏中%1；重新打开无线投屏页可管理会话").arg(audioSuffix)
                 : QStringLiteral("正在投屏%1；断开后自动重连，再次点击取消自动投屏").arg(audioSuffix));
        emit sessionWindowAppeared(process->processId());
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        if (m_wireless) {
            emit wirelessStartFailed(QStringLiteral("无法启动投屏，请检查 scrcpy 文件"));
            finish(process, QStringLiteral("无线投屏启动失败"));
            return;
        }
        finish(process, m_state == Stopping ? QStringLiteral("点击开始投屏") :
               QStringLiteral("无法启动投屏，将自动重试；请检查 scrcpy 文件，再次点击取消自动投屏"));
    });
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process](int code, QProcess::ExitStatus exit) {
        const bool normalExit = code == 0 && exit == QProcess::NormalExit;
        if (m_wireless) {
            finish(process, normalExit ? QStringLiteral("无线投屏已结束") :
                                        QStringLiteral("无线投屏异常结束"));
            return;
        }
        finish(process, normalExit ?
               QStringLiteral("投屏窗口已关闭，正在自动恢复；再次点击取消自动投屏") :
               QStringLiteral("投屏已结束或启动失败，将自动重试；再次点击取消自动投屏"), normalExit);
    });
    setState(Starting, m_wireless ? QStringLiteral("正在启动无线投屏…") :
                                  QStringLiteral("正在启动投屏；再次点击取消自动投屏"));
    if (m_process != process || m_state != Starting) return false;
    m_startTimer.start();
    m_scrcpyError.clear();
    QStringList arguments{"--max-size", "1024", "--video-bit-rate", "4M", "--serial", m_serial};
    if (m_topMostPreference.value_or(true)) arguments.prepend(QStringLiteral("--always-on-top"));
    if (m_audioDisabled) arguments << "--no-audio";
    const QStringList placement = ScreenCastWindowState::launchArguments(m_serial);
    m_hasLaunchPlacement = !placement.isEmpty();
    arguments += placement;
#ifdef Q_OS_WIN
    if (m_hasLaunchPlacement) {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("SDL_WINDOWS_DPI_AWARENESS"), QStringLiteral("permonitorv2"));
        process->setProcessEnvironment(environment);
    }
#endif
    process->start(QDir(ResourceExtractor::getResourcePath()).filePath("scrcpy.exe"), arguments);
    return true;
}

void ScreenCastController::finish(QProcess *process, const QString &status, bool normalExit)
{
    if (process != m_process) return;
    // scrcpy 的音频端点错误在退出前写入 stderr；先把剩余内容读入缓冲区。
    m_scrcpyError += process->readAllStandardError();
    if (m_scrcpyError.size() > 8192) m_scrcpyError = m_scrcpyError.right(8192);

    const bool wasStreaming = m_state == Streaming;
    const bool wasWireless = m_wireless;
    auto *manager = DeviceManager::instance();
    const bool restartSameDevice = normalExit && wasStreaming &&
        manager->currentMode() == DeviceManager::ADB && manager->deviceSerial() == m_serial;
    // 只有非正常退出、正在投屏且不是我们主动停止时，才尝试一次无声音降级。
    const bool audioFailed = !normalExit && wasStreaming && m_stopStatus.isEmpty()
        && !m_audioDisabled && isAudioPlaybackFailure(m_scrcpyError);
    if (audioFailed) m_audioDisabled = true;

    m_startTimer.stop();
    ProcessManager::disconnectBusiness(process);
    m_process = nullptr;
    if (!audioFailed) {
        m_serial.clear();
        m_wireless = false;
    }
    process->deleteLater();

    if (audioFailed) {
        emit sessionEnded();
        if (m_autoCastEnabled) {
            setState(WaitingForDevice, QStringLiteral("音频设备不可用，已自动切换为无声音投屏…"));
            QTimer::singleShot(0, this, &ScreenCastController::tryStart);
        } else {
            setState(Starting, QStringLiteral("正在尝试无声音无线投屏…"));
            QTimer::singleShot(0, this, [this] {
                if (m_state != Starting || !m_wireless) return;
                startScrcpyProcess();
            });
        }
        return;
    }

    const QString finalStatus = m_stopStatus.isEmpty() ? status : m_stopStatus;
    m_stopStatus.clear();
    if (m_autoCastEnabled) {
        // Schedule before stateChanged so a reentrant manual stop cannot leave
        // a live failure timer. The queued fast path also rechecks user intent,
        // device availability and operation leases without recursive startup.
        if (restartSameDevice) QTimer::singleShot(0, this, &ScreenCastController::tryStart);
        else m_retryTimer.start();
        setState(WaitingForDevice, finalStatus);
    } else {
        // 无线会话只有在已经降级后仍失败时才报告错误；普通异常仍按原逻辑重连。
        if (wasWireless && wasStreaming && !normalExit && m_audioDisabled)
            emit wirelessStartFailed(finalStatus);
        setState(Idle, QStringLiteral("点击开始投屏"));
    }
    emit sessionEnded();
}

void ScreenCastController::sendNavigationKey(int keyCode)
{
    if (DeviceOperationLease::applicationShuttingDown()) return;
    if (m_state != Streaming || m_serial.isEmpty()) return;
    auto *manager = DeviceManager::instance();
    if (!m_wireless && manager->currentMode() != DeviceManager::ADB) return;
    QProcess *process = ProcessManager::createProcess(this);
    // One-shot key injection is auxiliary and must not hold the device channel.
    ProcessManager::setRole(process, ProcessManager::Role::ExternalTool);
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, process, [process] { process->readAllStandardOutput(); });
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, process, [process] { process->readAllStandardError(); });
    // 一次性按键命令：即发即忘，结束后自清理，不阻塞 UI。
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            process, &QObject::deleteLater);
    QObject::connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) process->deleteLater();
    });
    process->start(ResourceExtractor::getAdbPath(),
                   {QStringLiteral("-s"), m_serial, QStringLiteral("shell"),
                    QStringLiteral("input"), QStringLiteral("keyevent"), QString::number(keyCode)});
}

void ScreenCastController::stop()
{
    // Only an explicit stop (button / application exit) clears auto-cast intent.
    m_autoCastEnabled = false;
    m_retryTimer.stop();
    m_stopStatus.clear();
    m_audioDisabled = false;
    m_scrcpyError.clear();
    stopCurrentProcess();
}

void ScreenCastController::stopCurrentProcess()
{
    m_startTimer.stop();
    if (!m_process) {
        m_serial.clear();
        m_wireless = false;
        setState(Idle, QStringLiteral("点击开始投屏"));
        return;
    }
    if (m_state == Stopping) return;
    setState(Stopping, m_autoCastEnabled ? QStringLiteral("连接中断，正在等待自动重连") :
                                          QStringLiteral("正在停止投屏"));
    if (m_process->state() == QProcess::NotRunning)
        finish(m_process, QStringLiteral("点击开始投屏"));
    else m_process->kill();
}

bool ScreenCastController::suspendForDeviceOperation(int timeoutMs)
{
    // 无线会话走 Wi-Fi，不占用 USB fastboot 端点；保持现状。
    if (m_wireless) return true;
    m_suspendedForOperation = true;
    m_startTimer.stop();
    m_retryTimer.stop();

    if (!m_process) {
        if (m_autoCastEnabled && m_state == WaitingForDevice) {
            setState(WaitingForDevice, QStringLiteral("设备操作中，投屏已暂停；完成后自动恢复"));
        }
        // 只做 lease 释放兜底检查，不会在 busy 时启动 scrcpy。
        if (m_autoCastEnabled) m_retryTimer.start();
        return true;
    }

    QProcess *process = m_process;
    ProcessManager::setReleasePending(process);
    m_stopStatus = QStringLiteral("设备操作中，投屏已暂停；完成后自动恢复");
    setState(Stopping, m_stopStatus);
    if (process->state() != QProcess::NotRunning) process->kill();
    // finished() owns cleanup. Keep the session in Stopping until actual exit.
    if (process->state() == QProcess::NotRunning && m_process == process)
        finish(process, m_stopStatus);
    Q_UNUSED(timeoutMs);
    if (m_autoCastEnabled) m_retryTimer.start();
    return process->state() == QProcess::NotRunning;
}

void ScreenCastController::checkDevice()
{
    // 无线会话绑定 IP:端口串号，不随 DeviceManager 的当前 USB 目标切换而停止。
    if (m_wireless) return;
    if (m_state == WaitingForDevice) { tryStart(); return; }
    if (m_state != Starting && m_state != Streaming) return;
    auto *manager = DeviceManager::instance();
    if (manager->currentMode() != DeviceManager::ADB || manager->deviceSerial() != m_serial) {
        m_stopStatus = QStringLiteral("设备已断开或切换，等待 ADB 恢复后自动投屏；再次点击取消自动投屏");
        stopCurrentProcess();
    }
}
