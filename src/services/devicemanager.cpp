#include "deviceoperationlease.h"
#include "processmanager.h"
#include "devicemanager.h"
#include "asyncprocess.h"
#include "fastbootdiagnostics.h"
#include "resourceextractor.h"
#include "version.h"
#include <QDebug>
#include <QRegularExpression>
#include <QVariant>
#include <QHash>
#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

DeviceManager* DeviceManager::m_instance = nullptr;

namespace {
// 设备检测每秒轮询一次，探测超时与解析正则必须复用，避免反复构造。
constexpr int kProbeTimeoutMs = 5000;
// CMD 打开期间以 250ms 粒度检查终端是否真正启动了 fastboot。
constexpr int kConsoleToolWatchMs = 250;
// 被强杀的探测进程若仍未退出，隔一段时间再次回收。
constexpr int kProbeStuckRetryMs = 2000;
// 信息查询总看门狗：覆盖 Fastboot 查询链或单次 ADB 批量采集。
constexpr int kInfoWatchdogFastbootMs = 25000;
constexpr int kInfoWatchdogAdbMs = 45000;
// 详情为空时缩短重试间隔，避免一次失败后长时间停在“获取中…”。
constexpr int kInfoEmptyRetryMs = 2000;
constexpr int kProbeStuckMaxAttempts = 3;
// Fastboot 目标需连续缺席三轮才切换状态，吸收 USB 枚举或并发查询造成的单轮空结果。
constexpr int kFastbootDisconnectConfirmations = 3;
constexpr int kAdbDisconnectConfirmations = 3;

QString adbInfoScript()
{
    // 每段携带退出码；单项不支持或超时不能把错误文本当作属性值。
    return QStringLiteral(
        "echo __ORANGE_INFO_PROPS__; getprop; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_KERNEL__; uname -r; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_SELINUX__; getenforce; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_VERSION__; cat /proc/version; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_END__");
}

QHash<QString, QString> adbInfoSections(const QString &output)
{
    QHash<QString, QString> sections;
    QString section;
    QStringList lines;
    for (QString line : output.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (line.startsWith(QStringLiteral("__ORANGE_INFO_"))) {
            if (line == QStringLiteral("__ORANGE_INFO_STATUS__0") && !section.isEmpty())
                sections.insert(section, lines.join(QLatin1Char('\n')).trimmed());
            section.clear();
            lines.clear();
            for (const QString &key : {QStringLiteral("PROPS"), QStringLiteral("KERNEL"),
                                      QStringLiteral("SELINUX"), QStringLiteral("VERSION")}) {
                if (line == QStringLiteral("__ORANGE_INFO_") + key + QStringLiteral("__"))
                    section = key;
            }
        } else if (!section.isEmpty()) {
            lines.append(line);
        }
    }
    return sections;
}

QString adbDetectionWarning(const QString &output, bool success)
{
    if (output.contains(QStringLiteral("server version"), Qt::CaseInsensitive)
        && output.contains(QStringLiteral("doesn't match"), Qt::CaseInsensitive))
        return QStringLiteral("ADB 版本冲突，请关闭其他手机助手后重试");
    if (output.contains(QStringLiteral("cannot connect to daemon"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("could not read ok from ADB Server"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("failed to start daemon"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("cannot bind"), Qt::CaseInsensitive))
        return QStringLiteral("ADB 服务连接失败，请检查其他手机助手或端口占用");
    return success ? QString() : QStringLiteral("ADB 检测失败，保留上次设备状态，正在重试");
}

#ifdef Q_OS_WIN
// 只把“不是本应用直接启动”的 fastboot 视为外部命令：应用内刷写/目标复核进程
// 的父进程就是本进程；CMD 里的命令父进程是 cmd.exe，仍会被识别。
bool externalFastbootProcessRunning(qint64 excludeA, qint64 excludeB)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    const DWORD self = GetCurrentProcessId();
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            const DWORD pid = entry.th32ProcessID;
            if (pid == DWORD(excludeA) || pid == DWORD(excludeB)) continue;
            if (entry.th32ParentProcessID == self) continue;
            if (QString::fromWCharArray(entry.szExeFile).compare(
                    QStringLiteral("fastboot.exe"), Qt::CaseInsensitive) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}
#endif

int environmentTimeout(const char *name, int fallback)
{
    bool ok = false;
    const int value = qEnvironmentVariableIntValue(name, &ok);
    return ok && value > 0 ? value : fallback;
}

qint64 monotonicMilliseconds()
{
    QElapsedTimer clock;
    clock.start();
    return clock.msecsSinceReference();
}

void finishFastbootTrace(QProcess *process, const QString &output, const QString &reason = QString());

void beginFastbootTrace(QProcess *process, const QString &source, const QString &serial,
                        const QStringList &arguments)
{
    process->setProperty("orangeFastbootTraceOpen", true);
    process->setProperty("orangeFastbootTraceSource", source);
    process->setProperty("orangeFastbootTraceSerial", serial);
    process->setProperty("orangeFastbootTraceArguments", arguments);
    process->setProperty("orangeFastbootTraceStart", monotonicMilliseconds());
    process->setProperty("orangeFastbootTracePid", qint64(0));
    process->setProperty("orangeFastbootTracePendingOutput", QString());
    process->setProperty("orangeFastbootTracePendingReason", QString());
    process->setProperty("orangeFastbootTraceFinishWait", false);
    process->setProperty("orangeFastbootTraceGeneration",
        process->property("orangeFastbootTraceGeneration").toULongLong() + 1);
    QObject *observer = process->findChild<QObject *>(QStringLiteral("orange-fastboot-trace"), Qt::FindDirectChildrenOnly);
    if (!observer) {
        observer = new QObject(process);
        observer->setObjectName(QStringLiteral("orange-fastboot-trace"));
    }
    // Global cleanup may have disconnected these signals on a reused process.
    QObject::disconnect(process, nullptr, observer, nullptr);
    // Keep diagnostics attached when pauseMonitoring disconnects business callbacks.
    QObject::connect(process, &QProcess::started, observer, [process] {
        if (!process->property("orangeFastbootTraceOpen").toBool()) return;
        process->setProperty("orangeFastbootTracePid", process->processId());
        FastbootDiagnostics::CommandTrace trace;
        trace.source = process->property("orangeFastbootTraceSource").toString();
        trace.serial = process->property("orangeFastbootTraceSerial").toString();
        trace.arguments = process->property("orangeFastbootTraceArguments").toStringList();
        trace.pid = process->processId();
        trace.reason = QStringLiteral("started");
        FastbootDiagnostics::record(trace);
    });
    QObject::connect(process, &QProcess::errorOccurred, observer, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finishFastbootTrace(process, process->errorString(), QStringLiteral("start-failed"));
    });
}

void finishFastbootTrace(QProcess *process, const QString &output, const QString &reason)
{
    if (!process->property("orangeFastbootTraceOpen").toBool()) return;
    const QString bufferedOutput = process->property("orangeFastbootTracePendingOutput").toString() + output;
    QString pendingReason = process->property("orangeFastbootTracePendingReason").toString();
    if (pendingReason.isEmpty()) pendingReason = reason;
    if (process->state() != QProcess::NotRunning) {
        process->setProperty("orangeFastbootTracePendingOutput", bufferedOutput);
        process->setProperty("orangeFastbootTracePendingReason", pendingReason);
        if (!process->property("orangeFastbootTraceFinishWait").toBool()) {
            process->setProperty("orangeFastbootTraceFinishWait", true);
            const quint64 generation = process->property("orangeFastbootTraceGeneration").toULongLong();
            // Shutdown may disconnect every process signal. A process-owned
            // timer still records actual exit and output without blocking.
            AsyncProcess::waitForStopped({process}, process, -1, [process, generation](bool) {
                if (generation != process->property("orangeFastbootTraceGeneration").toULongLong()) return;
                finishFastbootTrace(process, QString::fromLocal8Bit(
                    process->readAllStandardError() + process->readAllStandardOutput()));
            });
        }
        return;
    }
    process->setProperty("orangeFastbootTraceOpen", false);
    FastbootDiagnostics::CommandTrace trace;
    trace.source = process->property("orangeFastbootTraceSource").toString();
    trace.serial = process->property("orangeFastbootTraceSerial").toString();
    trace.arguments = process->property("orangeFastbootTraceArguments").toStringList();
    trace.pid = process->property("orangeFastbootTracePid").toLongLong();
    trace.elapsedMs = monotonicMilliseconds() - process->property("orangeFastbootTraceStart").toLongLong();
    trace.exitCode = process->exitCode();
    trace.reason = pendingReason.isEmpty()
        ? FastbootDiagnostics::failureName(FastbootDiagnostics::classify(bufferedOutput, false, false,
              trace.exitCode, process->exitStatus() == QProcess::NormalExit))
        : pendingReason;
    trace.output = bufferedOutput;
    FastbootDiagnostics::record(trace);
}

const QRegularExpression &lineSplitter()
{
    static const QRegularExpression re(QStringLiteral("[\\r\\n]+"));
    return re;
}
const QRegularExpression &fieldSplitter()
{
    static const QRegularExpression re(QStringLiteral("\\s+"));
    return re;
}
const QStringList &adbStates()
{
    static const QStringList states = {
        QStringLiteral("device"), QStringLiteral("unauthorized"), QStringLiteral("offline"),
        QStringLiteral("authorizing"), QStringLiteral("connecting"), QStringLiteral("recovery"),
        QStringLiteral("sideload"), QStringLiteral("bootloader"), QStringLiteral("rescue")};
    return states;
}
QVector<DeviceManager::DeviceEntry> parseAdbEntries(const QString &output)
{
    QVector<DeviceManager::DeviceEntry> entries;
    for (const QString &rawLine : output.split(lineSplitter(), Qt::SkipEmptyParts)) {
        const QStringList fields = rawLine.trimmed().split(fieldSplitter(), Qt::SkipEmptyParts);
        if (fields.size() < 2 || !adbStates().contains(fields.at(1))) continue;
        DeviceManager::DeviceEntry entry;
        entry.serial = fields.constFirst();
        entry.state = fields.at(1);
        for (int index = 2; index < fields.size(); ++index) {
            if (!fields.at(index).startsWith(QStringLiteral("model:"))) continue;
            entry.model = fields.at(index).mid(6);
            entry.model.replace('_', ' ');
            break;
        }
        if (!entry.serial.isEmpty() && entries.size() < 32) entries.append(entry);
    }
    return entries;
}
QVector<DeviceManager::DeviceEntry> parseFastbootEntries(const QString &output)
{
    QVector<DeviceManager::DeviceEntry> entries;
    for (const QString &rawLine : output.split(lineSplitter(), Qt::SkipEmptyParts)) {
        const QStringList fields = rawLine.trimmed().split(fieldSplitter(), Qt::SkipEmptyParts);
        if (fields.size() >= 2 && fields.at(1) == QStringLiteral("fastboot")
            && !fields.constFirst().isEmpty() && entries.size() < 32) {
            entries.append({fields.constFirst(), QString(), QStringLiteral("fastboot")});
        }
    }
    return entries;
}
QStringList operableSerials(const QVector<DeviceManager::DeviceEntry> &entries)
{
    QStringList serials;
    for (const auto &entry : entries)
        if (entry.isOperable() && !serials.contains(entry.serial)) serials.append(entry.serial);
    return serials;
}
} // namespace

DeviceManager* DeviceManager::instance()
{
    if (!m_instance) {
        m_instance = new DeviceManager();
    }
    return m_instance;
}

DeviceManager::DeviceManager(QObject *parent)
    : QObject(parent)
    , m_currentMode(None)
    , m_isChecking(false)
    , m_adbOnly(false)
    , m_fullModeRefCount(0)
    , m_adbOnlyRefCount(0)
    , m_isPaused(false)
{
    // 创建定时器
    m_checkTimer = new QTimer(this);
    connect(m_checkTimer, &QTimer::timeout, this, &DeviceManager::checkDeviceStatus);

    // 创建进程对象
    m_adbCheckProcess = ProcessManager::createProcess(this);
    m_fastbootCheckProcess = ProcessManager::createProcess(this);
    m_infoProcess = ProcessManager::createProcess(this);
    m_infoProcess->setWorkingDirectory(ResourceExtractor::getResourcePath());

    m_infoTimer = new QTimer(this);
    m_infoTimer->setSingleShot(true);
    m_infoTimer->setInterval(5000);

    // 探测看门狗：adb server 卡死（驱动异常、端口冲突）时 adb devices 永远不返回，
    // 若不复位 m_isChecking，监控将永久停摆；超时后强制结束并恢复轮询。
    m_probeWatchdog = new QTimer(this);
    m_probeWatchdog->setSingleShot(true);
    connect(m_probeWatchdog, &QTimer::timeout, this, &DeviceManager::onProbeWatchdog);

    m_probeStuck = new QTimer(this);
    m_probeStuck->setSingleShot(true);
    connect(m_probeStuck, &QTimer::timeout, this, &DeviceManager::onProbeStuck);

    // 信息查询总看门狗：单步定时器失效（进程卡在 ClosingState 等）时兜底。
    m_infoWatchdog = new QTimer(this);
    m_infoWatchdog->setSingleShot(true);
    connect(m_infoWatchdog, &QTimer::timeout, this, &DeviceManager::onInfoWatchdog);

    // CMD 窗口打开期间检测照常运行；只有终端真正启动 fastboot 时才临时让路。
    m_consoleToolWatch = new QTimer(this);
    m_consoleToolWatch->setInterval(kConsoleToolWatchMs);
    connect(m_consoleToolWatch, &QTimer::timeout, this, &DeviceManager::onConsoleToolWatch);
    qDebug() << "DeviceManager 单例已创建";
}

DeviceManager::~DeviceManager()
{
    // stopMonitoring 负责断开并终止全部探测/信息进程；进程对象由父子关系清理。
    stopMonitoring();
    qDebug() << "DeviceManager 已销毁";
}

void DeviceManager::ensureMonitoring()
{
    // 增加全模式引用计数
    m_fullModeRefCount++;
    if (m_fullModeRefCount == 1) m_infoRefreshTimer.invalidate();
    qDebug() << "DeviceManager 全模式引用计数:" << m_fullModeRefCount;

    // 只要有全模式请求，就必须切换到全模式
    if (m_adbOnly) {
        m_adbOnly = false;
        qDebug() << "DeviceManager 切换到全模式监控（ADB + Fastboot）";
    }

    if (!m_checkTimer->isActive()) {
        qDebug() << "DeviceManager 开始监控设备状态（ADB + Fastboot）";
        m_checkTimer->start(DEVICE_CHECK_INTERVAL);  // 每1秒检测一次
        checkDeviceStatus();  // 立即检测一次
    }
}

void DeviceManager::releaseFullModeMonitoring()
{
    // 减少全模式引用计数
    if (m_fullModeRefCount > 0) {
        m_fullModeRefCount--;
        qDebug() << "DeviceManager 释放全模式，引用计数:" << m_fullModeRefCount;
    }

    // 检查是否所有引用都已释放
    if (m_fullModeRefCount == 0 && m_adbOnlyRefCount == 0) {
        // 所有窗口都关闭了，停止监控
        stopMonitoring();
        qDebug() << "DeviceManager 所有引用已释放，停止监控";
    } else if (m_fullModeRefCount == 0 && !m_adbOnly) {
        // 没有全模式请求了，但还有 ADB-only 请求，切换到 ADB-only
        m_adbOnly = true;
        qDebug() << "DeviceManager 无全模式请求，切换到仅 ADB 监控";
    }
}

void DeviceManager::ensureAdbOnlyMonitoring()
{
    // 增加 ADB-only 引用计数
    m_adbOnlyRefCount++;
    qDebug() << "DeviceManager ADB-only 引用计数:" << m_adbOnlyRefCount;

    if (!m_checkTimer->isActive()) {
        // 定时器未运行，根据是否有全模式请求来决定模式
        if (m_fullModeRefCount == 0) {
            m_adbOnly = true;
            qDebug() << "DeviceManager 开始监控设备状态（仅 ADB）";
        } else {
            m_adbOnly = false;
            qDebug() << "DeviceManager 开始监控设备状态（全模式，因有" << m_fullModeRefCount << "个全模式请求）";
        }
        m_checkTimer->start(DEVICE_CHECK_INTERVAL);  // 每1秒检测一次
        checkDeviceStatus();  // 立即检测一次（m_isChecking 与启动细节由其内部处理）
    }
    // 如果定时器已运行，不改变当前模式（尊重全模式优先级）
}

void DeviceManager::releaseAdbOnlyMonitoring()
{
    // 减少 ADB-only 引用计数
    if (m_adbOnlyRefCount > 0) {
        m_adbOnlyRefCount--;
        qDebug() << "DeviceManager 释放 ADB-only，引用计数:" << m_adbOnlyRefCount;
    }

    // 检查是否所有引用都已释放
    if (m_fullModeRefCount == 0 && m_adbOnlyRefCount == 0) {
        // 所有窗口都关闭了，停止监控
        stopMonitoring();
        qDebug() << "DeviceManager 所有引用已释放，停止监控";
    }
}

void DeviceManager::stopMonitoring()
{
    m_pauseInterruptedFastboot = false;
    m_checkTimer->stop();
    m_consoleToolWatch->stop();
    if (m_externalToolPaused) {
        // watcher 触发的暂停随监控停止一起复位；手动暂停/操作租约仍保留。
        m_externalToolPaused = false;
        if (!m_manualPaused && !DeviceOperationLease::owner()) m_isPaused = false;
    }
    ++m_probeGeneration;
    m_infoRefreshTimer.invalidate();
    m_probeStuck->stop();
    m_infoWatchdog->stop();
    ++m_drainGeneration;
    m_drainPending = false;
    cancelInfoQuery();
    m_pendingAdbEntries.clear();
    m_probeWatchdog->stop();
    QProcess *processes[] = {m_adbCheckProcess, m_fastbootCheckProcess};
    for (QProcess *process : processes) disconnect(process, nullptr, this, nullptr);
    for (QProcess *process : processes) {
        if (process == m_fastbootCheckProcess)
            finishFastbootTrace(process, QString::fromLocal8Bit(
                process->readAllStandardError() + process->readAllStandardOutput()),
                QStringLiteral("monitor-stopped"));
        if (process->state() != QProcess::NotRunning) process->kill();
    }
    m_isChecking = false;
    m_fastbootMissStreak = 0;
    m_adbMissStreak = 0;
    setDetectionWarning(QString());
    m_probeStuckAttempts = 0;
}

void DeviceManager::pauseMonitoring()
{
    if (m_isPaused) return;
    FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_deviceSerial,
                                     QStringLiteral("drain-start"));
    m_isPaused = true;
    ++m_probeGeneration;
    m_infoRefreshTimer.invalidate();
    m_probeStuck->stop();
    m_infoWatchdog->stop();
    // 先阻止回调启动下一条命令，再让正在进行的 USB 事务自然结束。
    // 不能把 kill() 后进程退出当作设备端协议已经恢复。
    m_infoTimer->stop();
    disconnect(m_infoTimer, nullptr, this, nullptr);
    disconnect(m_infoProcess, nullptr, this, nullptr);
    m_pendingAdbEntries.clear();
    m_probeWatchdog->stop();
    for (QProcess *process : {m_adbCheckProcess, m_fastbootCheckProcess}) {
        disconnect(process, nullptr, this, nullptr);
    }
    const quint64 generation = ++m_drainGeneration;
    m_drainPending = true;
    const QVector<QPointer<QProcess>> processes{m_infoProcess, m_fastbootCheckProcess, m_adbCheckProcess};
    const bool fastbootInfo = m_infoMode == Fastboot;
    const int drainMs = environmentTimeout("ORANGE_DEVICE_DRAIN_MS", 1500);
    AsyncProcess::waitForStopped(processes, this, drainMs,
        [this, processes, generation, fastbootInfo](bool drained) {
        if (generation != m_drainGeneration) return;
        if (!drained) {
            for (const auto &process : processes) {
                if (!process || process->state() == QProcess::NotRunning) continue;
                if (process == m_fastbootCheckProcess || (process == m_infoProcess && fastbootInfo)) {
                    m_pauseInterruptedFastboot = true;
                    finishFastbootTrace(process, QString::fromLocal8Bit(
                        process->readAllStandardError() + process->readAllStandardOutput()),
                        QStringLiteral("handoff-timeout"));
                    markFastbootInfoFault(process == m_infoProcess ? m_infoSerial : m_deviceSerial,
                                          QStringLiteral("handoff-timeout"));
                    qWarning() << "Fastboot 检测未能自然结束，停止本次刷写交接:" << process->arguments();
                }
                process->kill();
            }
        }
        // Keep the gate closed until actual process exit, including after kill().
        AsyncProcess::waitForStopped(processes, this, -1, [this, processes, generation, fastbootInfo](bool) {
            if (generation != m_drainGeneration) return;
            for (const auto &process : processes) {
                if (!process || !process->property("orangeFastbootTraceOpen").toBool()) continue;
                const QString output = QString::fromLocal8Bit(
                    process->readAllStandardError() + process->readAllStandardOutput());
                finishFastbootTrace(process, output);
                if (FastbootDiagnostics::isTransportFailure(output)) {
                    m_pauseInterruptedFastboot = true;
                    markFastbootInfoFault(process == m_infoProcess && fastbootInfo ? m_infoSerial : m_deviceSerial,
                                          QStringLiteral("handoff-transport-failure"));
                }
            }
            cancelInfoQuery();
            m_drainPending = false;
            FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_deviceSerial,
                m_pauseInterruptedFastboot ? QStringLiteral("drain-rejected") : QStringLiteral("drain-ready"));
            if (!m_isPaused) {
                m_pauseInterruptedFastboot = false;
                updateDeviceInfo();
            }
        });
    });
    m_isChecking = false;
    m_fastbootMissStreak = 0;
    m_adbMissStreak = 0;
}

void DeviceManager::resumeMonitoring(QObject *waitingOwner)
{
    // 手动暂停只允许 waitForFastbootMode 这类显式 owner 临时恢复只读探测。
    if (m_manualPaused && waitingOwner == nullptr) return;
    if (DeviceOperationLease::owner() && DeviceOperationLease::owner() != waitingOwner) return;
    if (m_isPaused) {
        m_isPaused = false;
        m_pauseInterruptedFastboot = false;
        qDebug() << "DeviceManager 恢复监控";
    }
    if (waitingOwner && (m_fullModeRefCount > 0 || m_adbOnlyRefCount > 0) && !m_checkTimer->isActive()) {
        m_checkTimer->start(DEVICE_CHECK_INTERVAL);
    }
}

void DeviceManager::setManualPause(bool paused)
{
    if (m_manualPaused == paused) return;
    m_manualPaused = paused;
    if (paused) pauseMonitoring();
    emit manualPauseChanged(paused);
    if (!paused) resumeMonitoring();
}

void DeviceManager::whenChannelsReady(QObject *context, std::function<void(bool)> completed)
{
    const auto released = [this] {
        return !m_drainPending && !ProcessManager::hasPendingDeviceReleases()
            && m_adbCheckProcess->state() == QProcess::NotRunning
            && m_fastbootCheckProcess->state() == QProcess::NotRunning
            && m_infoProcess->state() == QProcess::NotRunning;
    };
    if (released()) {
        completed(!m_pauseInterruptedFastboot);
        return;
    }
    AsyncProcess::waitUntil(context, released,
        environmentTimeout("ORANGE_DEVICE_DRAIN_MS", 1500) + 1500,
        [this, completed](bool ready) { completed(ready && !m_pauseInterruptedFastboot); });
}

void DeviceManager::quiesceDeviceChannels(QObject *context, std::function<void(bool)> completed,
                                         int timeoutMs)
{
    pauseMonitoring();
    AsyncProcess::waitUntil(context, [this] {
        return !m_drainPending
            && !ProcessManager::hasPendingDeviceReleases()
            && m_adbCheckProcess->state() == QProcess::NotRunning
            && m_fastbootCheckProcess->state() == QProcess::NotRunning
            && m_infoProcess->state() == QProcess::NotRunning;
    }, environmentTimeout("ORANGE_DEVICE_DRAIN_MS", 1500) + timeoutMs,
        [this, completed](bool ready) { completed(ready && !m_pauseInterruptedFastboot); });
}

bool DeviceManager::beginConsoleSession(QObject *owner)
{
    if (m_consoleSessionActive) return false;
    m_consoleSessionActive = true;
    m_consoleSessionOwner = owner;
    if (owner) {
        m_consoleDestroyedConnection = connect(owner, &QObject::destroyed, this, [this]() {
            endConsoleSession(nullptr);
        });
    }
    if (!m_consoleToolWatch->isActive()) m_consoleToolWatch->start();
    return true;
}

void DeviceManager::endConsoleSession(QObject *owner)
{
    if (!m_consoleSessionActive) return;
    if (owner && m_consoleSessionOwner != owner) return;
    m_consoleSessionActive = false;
    m_consoleSessionOwner = nullptr;
    QObject::disconnect(m_consoleDestroyedConnection);
    m_consoleDestroyedConnection = QMetaObject::Connection();
    // 外部 fastboot 仍在运行时让 watcher 继续到命令结束，避免半途恢复轮询。
    if (!m_externalToolPaused) m_consoleToolWatch->stop();
}

void DeviceManager::onConsoleToolWatch()
{
    if (externalFastbootRunning()) {
        m_externalToolPaused = true;
        if (!m_isPaused) pauseMonitoring();
        return;
    }
    if (!m_externalToolPaused) return;
    m_externalToolPaused = false;
    resumeMonitoring();
    if (!m_consoleSessionActive) m_consoleToolWatch->stop();
}

bool DeviceManager::externalFastbootRunning() const
{
#ifdef Q_OS_WIN
    return externalFastbootProcessRunning(
        m_adbCheckProcess ? m_adbCheckProcess->processId() : 0,
        m_fastbootCheckProcess ? m_fastbootCheckProcess->processId() : 0);
#else
    return false;
#endif
}

bool DeviceManager::isDeviceConnected() const
{
    return m_currentMode != None;
}

QString DeviceManager::getDeviceInfo() const
{
    return m_deviceInfo;
}

void DeviceManager::checkDeviceStatus()
{
    // 如果正在检测或已暂停，跳过本次。
    if (m_isChecking || m_isPaused || m_drainPending || ProcessManager::hasPendingDeviceReleases()) {
        return;
    }
    // 包括应用外启动的终端；外部命令结束后下一 tick 自动恢复。
    if (externalFastbootRunning()) {
        return;
    }
    // Fastboot 信息查询期间不探测，避免 getvar 与 devices 并发访问同一台设备。
    if (m_currentMode == Fastboot && m_infoQueryActive) {
        return;
    }
    // 上一次被看门狗强杀的进程可能仍在退出（ClosingState），
    // 此时再次 start() 会被静默忽略且其信号已被 startProbe 断开，
    // m_isChecking 将永久卡住；延迟回收，而不是无限期停摆。
    if (m_adbCheckProcess->state() != QProcess::NotRunning ||
        m_fastbootCheckProcess->state() != QProcess::NotRunning) {
        if (!m_probeStuck->isActive() && m_probeStuckAttempts < kProbeStuckMaxAttempts) {
            m_probeStuck->start(environmentTimeout("ORANGE_DEVICE_PROBE_STUCK_MS",
                                                   kProbeStuckRetryMs));
        } else if (m_probeStuckAttempts >= kProbeStuckMaxAttempts) {
            // 外部命令（例如用户刚关闭的 CMD）可能仍占着接口；至少别让卡片永久“获取中…”。
            publishUnknownDetailsFallback();
        }
        return;
    }

    m_isChecking = true;
    m_pendingAdbValid = false;
    ++m_probeGeneration;
    startProbe(m_adbCheckProcess, ResourceExtractor::getAdbPath(),
               &DeviceManager::onAdbCheckFinished, &DeviceManager::onAdbCheckError, true);
}

void DeviceManager::startProbe(QProcess *process, const QString &tool,
                               void (DeviceManager::*onFinished)(int, QProcess::ExitStatus),
                               void (DeviceManager::*onError)(QProcess::ProcessError),
                               bool longListing)
{
    // 新探测开始后，旧的卡死回收周期不再适用。
    m_probeStuck->stop();
    m_probeStuckAttempts = 0;
    disconnect(process, nullptr, this, nullptr);
    process->setProperty("orangeProbeGeneration",
                         QVariant::fromValue<qulonglong>(m_probeGeneration));
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, onFinished);
    connect(process, &QProcess::errorOccurred, this, onError);
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    m_probeWatchdog->start(kProbeTimeoutMs);
    QStringList arguments{QStringLiteral("devices")};
    // -l 额外给出 model，用于多设备选择器；Fastboot 保持原有 devices 输出。
    if (longListing) arguments << QStringLiteral("-l");
    if (process == m_fastbootCheckProcess)
        beginFastbootTrace(process, QStringLiteral("device-enumeration"), m_deviceSerial, arguments);
    process->start(tool, arguments);
}

void DeviceManager::onProbeWatchdog()
{
    if (m_adbCheckProcess->state() != QProcess::NotRunning)
        setDetectionWarning(QStringLiteral("ADB 检测超时，保留上次设备状态，正在重试"));
    m_adbMissStreak = 0;
    m_probeStuck->stop();
    ++m_probeGeneration;
    QProcess *processes[] = {m_adbCheckProcess, m_fastbootCheckProcess};
    bool killed = false;
    for (QProcess *process : processes) {
        disconnect(process, nullptr, this, nullptr);
        if (process->state() != QProcess::NotRunning) killed = true;
    }
    // 等待时间有上限；仍未退出的进程交给 onProbeStuck 继续回收。
    bool released = true;
    for (QProcess *process : processes) {
        if (process->state() == QProcess::NotRunning) continue;
        if (process == m_fastbootCheckProcess)
        {
            finishFastbootTrace(process, QString::fromLocal8Bit(
                process->readAllStandardError() + process->readAllStandardOutput()),
                QStringLiteral("application-timeout"));
            markFastbootInfoFault(m_deviceSerial, QStringLiteral("enumeration-timeout"));
        }
        process->kill();
        released = false;
    }
    m_pendingAdbEntries.clear();
    m_isChecking = false;
    m_fastbootMissStreak = 0;
    if (!released) {
        m_probeStuckAttempts = 0;
        m_probeStuck->start(environmentTimeout("ORANGE_DEVICE_PROBE_STUCK_MS",
                                               kProbeStuckRetryMs));
    }
    if (killed) {
        qWarning() << "DeviceManager 设备检测进程超时，已强制结束并恢复监控";
    }
}

void DeviceManager::onProbeStuck()
{
    if (m_isPaused) return;
    ++m_probeGeneration;
    QProcess *processes[] = {m_adbCheckProcess, m_fastbootCheckProcess};
    for (QProcess *process : processes) disconnect(process, nullptr, this, nullptr);
    bool released = true;
    for (QProcess *process : processes) {
        if (process->state() == QProcess::NotRunning) continue;
        if (process == m_fastbootCheckProcess)
            finishFastbootTrace(process, QString::fromLocal8Bit(
                process->readAllStandardError() + process->readAllStandardOutput()),
                QStringLiteral("probe-forced-recovery"));
        process->kill();
        released = false;
    }
    m_pendingAdbEntries.clear();
    m_isChecking = false;
    m_fastbootMissStreak = 0;
    if (released) {
        m_probeStuckAttempts = 0;
        return;
    }
    if (++m_probeStuckAttempts < kProbeStuckMaxAttempts) {
        m_probeStuck->start(environmentTimeout("ORANGE_DEVICE_PROBE_STUCK_MS",
                                               kProbeStuckRetryMs));
    } else {
        qWarning() << "设备检测进程仍未退出，等待设备重新枚举后再恢复";
        publishUnknownDetailsFallback();
    }
}

void DeviceManager::setDetectionWarning(const QString &warning)
{
    if (m_detectionWarning == warning) return;
    m_detectionWarning = warning;
    emit detectionWarningChanged(warning);
}

bool DeviceManager::holdMissingAdbTarget(const QVector<DeviceEntry> &entries)
{
    if (m_currentMode != ADB || m_deviceSerial.isEmpty() || DeviceOperationLease::owner()) {
        m_adbMissStreak = 0;
        return false;
    }
    // 明确报告 offline/unauthorized 时立即展示，只有目标完全缺席才防抖。
    for (const DeviceEntry &entry : entries) {
        if (entry.serial == m_deviceSerial) {
            m_adbMissStreak = 0;
            return false;
        }
    }
    if (++m_adbMissStreak < kAdbDisconnectConfirmations) return true;
    m_adbMissStreak = 0;
    return false;
}

void DeviceManager::onAdbCheckFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    const QString output = QString::fromLocal8Bit(m_adbCheckProcess->readAllStandardOutput());
    const QString diagnostics = QString::fromLocal8Bit(m_adbCheckProcess->readAllStandardError());
    const bool validListing = output.split(lineSplitter(), Qt::SkipEmptyParts)
        .contains(QStringLiteral("List of devices attached"));
    completeAdbProbe(exitStatus == QProcess::NormalExit && exitCode == 0 && validListing,
                     output, diagnostics);
}

void DeviceManager::completeAdbProbe(bool success, const QString &output, const QString &diagnostics)
{
    if (m_isPaused || !isCurrentProbe(m_adbCheckProcess)) {
        m_isChecking = false;
        return;
    }
    const quint64 generation = m_probeGeneration;
    setDetectionWarning(adbDetectionWarning(output + QLatin1Char('\n') + diagnostics, success));
    if (m_isPaused || generation != m_probeGeneration) return;
    if (!success) m_adbMissStreak = 0;
    const QVector<DeviceEntry> entries = success ? parseAdbEntries(output) : QVector<DeviceEntry>();
    const QStringList serials = operableSerials(entries);
    const bool targetMissing = !m_deviceSerial.isEmpty() && !serials.contains(m_deviceSerial);
    if (!m_adbOnly && (!success || serials.isEmpty() || targetMissing)) {
        if (!externalFastbootRunning()) {
            m_pendingAdbEntries = entries;
            m_pendingAdbValid = success;
            startProbe(m_fastbootCheckProcess, ResourceExtractor::getFastbootPath(),
                       &DeviceManager::onFastbootCheckFinished, &DeviceManager::onFastbootCheckError);
            return;
        }
        m_probeWatchdog->stop();
        m_isChecking = false;
        return;
    }
    m_probeWatchdog->stop();
    m_pendingAdbEntries.clear();
    m_pendingAdbValid = false;
    if (success && !(m_adbOnly && serials.isEmpty() && m_currentMode == Fastboot)
        && !holdMissingAdbTarget(entries)) {
        setDetectedEntries(serials.isEmpty() ? None : ADB, entries);
        if (m_currentMode == ADB) updatePolledDeviceInfo();
    }
    m_isChecking = false;
}

void DeviceManager::onAdbCheckError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart)
        completeAdbProbe(false, QString(), m_adbCheckProcess->errorString());
}
void DeviceManager::onFastbootCheckFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    const QString fastbootOutput = QString::fromLocal8Bit(m_fastbootCheckProcess->readAllStandardOutput());
    const QString fastbootError = QString::fromLocal8Bit(m_fastbootCheckProcess->readAllStandardError());
    finishFastbootTrace(m_fastbootCheckProcess, fastbootError + fastbootOutput);
    // 如果已暂停监控，直接返回，避免与 fastboot 操作冲突
    if (m_isPaused) {
        m_isChecking = false;
        return;
    }
    if (!isCurrentProbe(m_fastbootCheckProcess)) {
        m_isChecking = false;
        return;
    }

    const bool transportFailure = FastbootDiagnostics::isTransportFailure(fastbootError + fastbootOutput);
    if (transportFailure || exitStatus != QProcess::NormalExit || exitCode != 0) {
        if (transportFailure)
            markFastbootInfoFault(m_deviceSerial,
                FastbootDiagnostics::failureName(FastbootDiagnostics::classify(fastbootError + fastbootOutput)));
        // A failed enumeration cannot prove a disconnect. In particular it must
        // not clear a previous transport fault and silently permit new getvar.
        m_probeWatchdog->stop();
        m_pendingAdbEntries.clear();
        m_fastbootMissStreak = 0;
        m_adbMissStreak = 0;
        m_isChecking = false;
        return;
    }

    QVector<DeviceEntry> fastbootEntries;
    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
        fastbootEntries = parseFastbootEntries(fastbootOutput);
    }
    const QStringList fastbootSerials = operableSerials(fastbootEntries);
    const bool targetInFastboot = !m_deviceSerial.isEmpty()
        && fastbootSerials.contains(m_deviceSerial);
    const QVector<DeviceEntry> pendingAdb = m_pendingAdbEntries;
    const bool adbValid = m_pendingAdbValid;
    const QStringList pendingSerials = operableSerials(pendingAdb);
    m_pendingAdbEntries.clear();

    // fastboot 探测是本轮检测的最后一步，结束后停掉看门狗。
    m_probeWatchdog->stop();
    // ADB 探测失败时，空的 Fastboot 列表也不能证明缓存设备已断开。
    if (!adbValid && !targetInFastboot
        && (m_currentMode != None || fastbootSerials.isEmpty())) {
        m_fastbootMissStreak = 0;
        m_isChecking = false;
        return;
    }
    if (!targetInFastboot && adbValid && holdMissingAdbTarget(pendingAdb)) {
        m_isChecking = false;
        return;
    }
    // USB 枚举或并发 getvar 可能让单轮 devices 返回空。Fastboot 目标短暂缺席时
    // 保持原状态，连续确认后才切换，避免界面在连接/未连接之间闪烁。
    const bool targetMissingFromFastboot = m_currentMode == Fastboot
        && !m_deviceSerial.isEmpty() && !targetInFastboot
        && !pendingSerials.contains(m_deviceSerial)
        && DeviceOperationLease::owner() == nullptr;
    if (targetMissingFromFastboot) {
        if (++m_fastbootMissStreak < kFastbootDisconnectConfirmations) {
            qWarning() << "Fastboot 暂未发现目标，保留状态:" << m_deviceSerial
                       << "(" << m_fastbootMissStreak << "/"
                       << kFastbootDisconnectConfirmations << ")";
            m_isChecking = false;
            return;
        }
    }
    m_fastbootMissStreak = 0;
    m_adbMissStreak = 0;
    if (targetInFastboot || (!fastbootSerials.isEmpty() && pendingSerials.isEmpty())) {
        setDetectedEntries(Fastboot, fastbootEntries);
    } else if (!pendingAdb.isEmpty()) {
        // 目标已离开 ADB 但尚未出现在 Fastboot：保留其余 ADB 设备等待下一轮，
        // 绝不把刷新结果当作可刷写的目标。
        setDetectedEntries(pendingSerials.isEmpty() ? None : ADB, pendingAdb);
    } else {
        setDetectedEntries(None, {});
    }
    if (m_currentMode != None) updatePolledDeviceInfo();

    m_isChecking = false;
}

void DeviceManager::onFastbootCheckError(QProcess::ProcessError error)
{
    if (error != QProcess::FailedToStart) {
        return;
    }
    finishFastbootTrace(m_fastbootCheckProcess, m_fastbootCheckProcess->errorString(),
                        QStringLiteral("start-failed"));
    if (!isCurrentProbe(m_fastbootCheckProcess)) {
        m_isChecking = false;
        return;
    }

    if (m_isPaused) {
        m_isChecking = false;
        return;
    }

    m_probeWatchdog->stop();
    m_pendingAdbEntries.clear();
    // Failure to start the host tool provides no evidence of a disconnect.
    m_fastbootMissStreak = 0;
    m_adbMissStreak = 0;
    m_isChecking = false;
}

void DeviceManager::setDetectedDevice(DeviceMode mode, const QString &serial)
{
    setDetectedDevices(mode, serial.isEmpty() ? QStringList() : QStringList{serial});
}

void DeviceManager::setDetectedDevices(DeviceMode mode, const QStringList &serials)
{
    QVector<DeviceEntry> entries;
    const QString state = mode == DeviceManager::Fastboot ? QStringLiteral("fastboot")
                                                          : QStringLiteral("device");
    for (const QString &serial : serials) {
        const QString trimmed = serial.trimmed();
        bool duplicate = false;
        for (const auto &entry : entries) duplicate |= entry.serial == trimmed;
        if (!trimmed.isEmpty() && !duplicate)
            entries.append({trimmed, QString(), state});
    }
    if (mode == None) entries.clear();
    setDetectedEntries(mode, entries);
}

void DeviceManager::setDetectedEntries(DeviceMode mode, const QVector<DeviceEntry> &entries)
{
    QVector<DeviceEntry> normalized;
    for (const DeviceEntry &raw : entries) {
        const QString serial = raw.serial.trimmed();
        if (serial.isEmpty()) continue;
        bool duplicate = false;
        for (const auto &entry : normalized) duplicate |= entry.serial == serial;
        if (duplicate) continue;
        DeviceEntry entry = raw;
        entry.serial = serial;
        normalized.append(entry);
    }
    const QStringList serials = operableSerials(normalized);
    for (auto it = m_faultedFastbootSerials.begin(); it != m_faultedFastbootSerials.end();) {
        if (mode != Fastboot || !serials.contains(*it)) it = m_faultedFastbootSerials.erase(it);
        else ++it;
    }
    if (mode != Fastboot || m_deviceSerial.isEmpty() || serials.contains(m_deviceSerial))
        m_fastbootMissStreak = 0;
    // 设备操作期间目标可能在重启中短暂消失；保持该序列号，避免把界面临时
    // 切到另一台手机，也避免后续命令落到非用户选择的设备上。
    const bool holdSelection = DeviceOperationLease::owner() != nullptr && !m_deviceSerial.isEmpty();
    const QString preferredSerial = serials.contains(m_deviceSerial) || holdSelection
        ? m_deviceSerial : serials.value(0);
    const bool modeChanged = mode != m_currentMode;
    const bool targetChanged = preferredSerial != m_deviceSerial;
    const bool listChanged = normalized != m_deviceEntries;
    if (!modeChanged && !targetChanged && !listChanged) return;

    const bool dataChanged = modeChanged || targetChanged;
    m_currentMode = mode;
    m_deviceSerials = serials;
    m_deviceSerial = preferredSerial;
    m_deviceEntries = normalized;
    if (preferredSerial.isEmpty()) {
        m_deviceDisplayName.clear();
    } else if (targetChanged) {
        m_deviceDisplayName.clear();
        for (const DeviceEntry &entry : normalized) {
            if (entry.serial == preferredSerial && !entry.model.isEmpty()) {
                m_deviceDisplayName = entry.model;
                break;
            }
        }
    }
    if (dataChanged) {
        m_adbMissStreak = 0;
        ++m_probeGeneration;
        m_infoRefreshTimer.invalidate();
        cancelInfoQuery();
        m_deviceInfo.clear();
        m_deviceDetails.clear();
        m_extendedDeviceDetails.clear();
        // Invalidate cached UI data even when one device replaces another.
        emit deviceInfoUpdated(QString());
        emit deviceDetailsUpdated(QString());
        emit extendedDeviceDetailsUpdated(QString());
    }
    if (listChanged) emit deviceListChanged();
    if (modeChanged) emit deviceModeChanged(mode);
    if (targetChanged) emit deviceSelectionChanged(preferredSerial);
}

QString DeviceManager::uniqueDeviceSerial(QString *error) const
{
    if (error) error->clear();
    if (m_currentMode == None || m_deviceSerials.isEmpty()) {
        if (error) *error = QStringLiteral("未检测到可操作设备，请检查设备连接与授权。");
        return QString();
    }
    if (m_deviceSerials.size() != 1) {
        if (error) {
            *error = QStringLiteral("检测到 %1 台设备，请断开其他设备后重试。")
                .arg(m_deviceSerials.size());
        }
        return QString();
    }
    return m_deviceSerials.constFirst();
}

QString DeviceManager::operableDeviceSerial(QString *error) const
{
    if (error) error->clear();
    if (m_currentMode == None || m_deviceSerial.isEmpty()) {
        if (m_deviceEntries.isEmpty()) {
            if (error) *error = QStringLiteral("未检测到可操作设备，请检查设备连接与授权。");
        } else if (error) {
            *error = QStringLiteral("设备尚未授权或不在线，请在手机上允许 USB 调试后重试。");
        }
        return QString();
    }
    if (!m_deviceSerials.contains(m_deviceSerial)) {
        if (error) *error = QStringLiteral("目标设备已断开，请刷新设备列表后重试。");
        return QString();
    }
    return m_deviceSerial;
}

bool DeviceManager::selectDevice(const QString &serial, QString *error)
{
    if (error) error->clear();
    const QString target = serial.trimmed();
    const DeviceEntry *selected = nullptr;
    for (const auto &entry : m_deviceEntries)
        if (entry.serial == target) selected = &entry;
    if (!selected) {
        if (error) *error = QStringLiteral("该设备已断开，请刷新设备列表后重试。");
        return false;
    }
    if (!selected->isOperable() || m_currentMode == None
        || !m_deviceSerials.contains(target)) {
        if (error) {
            *error = selected->state == QStringLiteral("unauthorized")
                ? QStringLiteral("该设备尚未授权，请在手机上允许 USB 调试后重试。")
                : QStringLiteral("该设备当前不可操作，请重新连接后重试。");
        }
        return false;
    }
    if (target == m_deviceSerial) return true;
    // 操作进行中切换目标会让已启动的命令与界面目标不一致，直接拒绝。
    if (DeviceOperationLease::owner()) {
        if (error) *error = QStringLiteral("设备操作进行中，暂时无法切换目标设备。");
        return false;
    }
    m_infoRefreshTimer.invalidate();
    cancelInfoQuery();
    m_fastbootMissStreak = 0;
    m_deviceSerial = target;
    // 列表中的型号可立即显示，不必等待完整信息查询。
    m_deviceDisplayName = selected->model;
    m_deviceInfo.clear();
    m_deviceDetails.clear();
    m_extendedDeviceDetails.clear();
    emit deviceInfoUpdated(QString());
    emit deviceDetailsUpdated(QString());
    emit extendedDeviceDetailsUpdated(QString());
    emit deviceSelectionChanged(target);
    if (!m_isPaused) updateDeviceInfo();
    return true;
}

void DeviceManager::refreshDevices()
{
    if (m_isPaused || !m_checkTimer->isActive()) return;
    m_faultedFastbootSerials.clear();
    FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_deviceSerial,
                                     QStringLiteral("explicit-refresh"));
    m_infoRefreshTimer.invalidate();
    if (!m_isChecking) checkDeviceStatus();
}

void DeviceManager::verifyOperationTarget(DeviceMode mode, const QString &serial,
                                         QObject *context,
                                         std::function<void(const QString &)> completed)
{
    probeTargetPresence(mode, serial, context,
                        [completed](TargetPresence presence, const QString &reason) {
        switch (presence) {
        case TargetPresence::Present:
            completed(QString());
            break;
        case TargetPresence::Absent:
            // 多设备本身不是错误：只确认本次操作锁定的序列号仍在目标模式中。
            completed(QStringLiteral("原设备已断开、切换模式或序列号发生变化，未执行后续命令。"));
            break;
        case TargetPresence::Unknown:
            completed(reason);
            break;
        }
    });
}

void DeviceManager::probeTargetPresence(DeviceMode mode, const QString &serial,
                                        QObject *context,
                                        std::function<void(TargetPresence, const QString &)> completed)
{
    if (m_drainPending || ProcessManager::hasPendingDeviceReleases()) {
        whenChannelsReady(context, [this, mode, serial, context, completed](bool ready) {
            if (!ready) {
                completed(TargetPresence::Unknown, QStringLiteral("后台设备查询未能安全结束，未执行后续命令。"));
                return;
            }
            probeTargetPresence(mode, serial, context, completed);
        });
        return;
    }
    if (m_pauseInterruptedFastboot) {
        FastbootDiagnostics::recordEvent(QStringLiteral("target-verification"), serial,
                                         QStringLiteral("interrupted-handoff-rejected"));
        completed(TargetPresence::Unknown, QStringLiteral("后台 Fastboot 查询被中断，未执行后续命令。"));
        return;
    }
    if (mode == Fastboot && externalFastbootRunning()) {
        completed(TargetPresence::Unknown, QStringLiteral("其他终端正在运行 Fastboot，已推迟设备复核。"));
        return;
    }
    auto *process = ProcessManager::createProcess(context);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    auto done = std::make_shared<bool>(false);
    auto finish = [process, timer, done, completed](TargetPresence presence, const QString &reason) {
        if (*done) return;
        *done = true;
        timer->stop();
        finishFastbootTrace(process, process->property("orangeVerificationOutput").toString(), reason);
        AsyncProcess::dispose(process);
        completed(presence, reason);
    };
    connect(timer, &QTimer::timeout, context, [finish] {
        finish(TargetPresence::Unknown, QStringLiteral("复核设备连接超时，未执行后续命令。"));
    });
    connect(process, &QProcess::errorOccurred, context,
            [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(TargetPresence::Unknown, QStringLiteral("无法启动设备连接复核，未执行后续命令。"));
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), context,
            [this, process, mode, serial, finish, done](int code, QProcess::ExitStatus status) {
        if (*done) return;
        const QString output = QString::fromLocal8Bit(process->readAllStandardOutput());
        const QString combinedOutput = QString::fromLocal8Bit(process->readAllStandardError()) + output;
        process->setProperty("orangeVerificationOutput", combinedOutput);
        if (mode == Fastboot && FastbootDiagnostics::isTransportFailure(combinedOutput)) {
            markFastbootInfoFault(serial,
                FastbootDiagnostics::failureName(FastbootDiagnostics::classify(combinedOutput)));
            finish(TargetPresence::Unknown, QStringLiteral("设备连接复核发生 USB 传输错误，未执行后续命令。"));
            return;
        }
        if (code != 0 || status != QProcess::NormalExit) {
            finish(TargetPresence::Unknown, QStringLiteral("设备连接复核失败，未执行后续命令。"));
            return;
        }
        QStringList serials;
        for (const QString &line : output.split(lineSplitter(), Qt::SkipEmptyParts)) {
            const QStringList fields = line.trimmed().split(fieldSplitter(), Qt::SkipEmptyParts);
            if (fields.size() >= 2 && fields[1] == (mode == ADB ? "device" : "fastboot"))
                serials.append(fields[0]);
        }
        serials.removeDuplicates();
        finish(serials.contains(serial) ? TargetPresence::Present : TargetPresence::Absent,
               QString());
    });
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    timer->start(5000);
    if (mode == Fastboot)
        beginFastbootTrace(process, QStringLiteral("target-verification"), serial,
                           {QStringLiteral("devices")});
    process->start(mode == ADB ? ResourceExtractor::getAdbPath() : ResourceExtractor::getFastbootPath(),
                   {QStringLiteral("devices")});
}

bool DeviceManager::cancelInfoQuery()
{
    ++m_infoGeneration;
    m_infoQueryActive = false;
    m_infoTimer->stop();
    m_infoWatchdog->stop();
    disconnect(m_infoTimer, nullptr, this, nullptr);
    disconnect(m_infoProcess, nullptr, this, nullptr);
    if (m_infoMode == Fastboot) {
        const QString output = QString::fromLocal8Bit(
            m_infoProcess->readAllStandardError() + m_infoProcess->readAllStandardOutput());
        if (m_currentMode == Fastboot && m_deviceSerials.contains(m_infoSerial)
            && (m_infoProcess->state() != QProcess::NotRunning || FastbootDiagnostics::isTransportFailure(output)))
            markFastbootInfoFault(m_infoSerial, QStringLiteral("query-cancelled"));
        finishFastbootTrace(m_infoProcess, output, QStringLiteral("query-cancelled"));
    }
    if (m_infoProcess->state() != QProcess::NotRunning) {
        m_infoProcess->kill();
    }
    return m_infoProcess->state() == QProcess::NotRunning;
}

void DeviceManager::publishDetailsFallback()
{
    m_infoWatchdog->stop();
    m_infoQueryActive = false;
    m_infoRefreshTimer.start();
    if (!m_deviceDetails.isEmpty()) return;
    const QString device = m_pendingDevice.isEmpty() ? QStringLiteral("未知") : m_pendingDevice;
    const QString slot = m_pendingSlot.isEmpty() ? QStringLiteral("未知") : m_pendingSlot;
    const QString unlock = m_pendingUnlock.isEmpty() ? QStringLiteral("未知") : m_pendingUnlock;
    const QString info = QStringLiteral("代号:%1\n分区:%2\n解锁:%3").arg(device, slot, unlock);
    const QString details = QStringLiteral("设备代号：%1\n活动分区：%2\n解锁状态：%3")
                                .arg(device, slot, unlock);
    if (info != m_deviceInfo) {
        m_deviceInfo = info;
        emit deviceInfoUpdated(info);
    }
    if (details != m_deviceDetails) {
        m_deviceDetails = details;
        emit deviceDetailsUpdated(details);
    }
}

void DeviceManager::publishUnknownDetailsFallback()
{
    if (m_currentMode == None || m_infoQueryActive || !m_deviceDetails.isEmpty()) return;
    m_pendingDevice = m_pendingSlot = m_pendingUnlock = QStringLiteral("未知");
    publishDetailsFallback();
}

void DeviceManager::onInfoWatchdog()
{
    if (!m_infoQueryActive) return;
    if (m_infoMode == ADB) {
        finishInfoStep(false, QString());
        return;
    }
    if (m_infoMode == Fastboot) {
        markFastbootInfoFault(m_infoSerial, QStringLiteral("information-watchdog-timeout"));
        finishFastbootTrace(m_infoProcess, QString::fromLocal8Bit(
            m_infoProcess->readAllStandardError() + m_infoProcess->readAllStandardOutput()),
            QStringLiteral("information-watchdog-timeout"));
    }
    qWarning() << "设备信息查询超时，发布未知快照并等待下一轮重试";
    cancelInfoQuery();
    publishDetailsFallback();
}

bool DeviceManager::isCurrentInfoQuery(quint64 generation, QProcess *process, int step) const
{
    return m_infoQueryActive && !m_isPaused
           && generation == m_infoGeneration && process == m_infoProcess && step == m_infoStep
           && m_currentMode == m_infoMode && m_deviceSerial == m_infoSerial;
}

bool DeviceManager::isCurrentProbe(QProcess *process) const
{
    return process
        && process->property("orangeProbeGeneration").toULongLong() == m_probeGeneration;
}

void DeviceManager::updatePolledDeviceInfo()
{
    // Connectivity still polls every second. Reuse a completed information
    // snapshot so an idle connected device does not repeat property queries
    // on each tick. Empty details retry sooner so a transient failure does not
    // leave the card on “获取中…” for a full refresh interval.
    const int interval = m_deviceDetails.isEmpty() ? kInfoEmptyRetryMs
                                                   : DEVICE_INFO_REFRESH_INTERVAL;
    if (m_infoRefreshTimer.isValid() && m_infoRefreshTimer.elapsed() < interval) return;
    updateDeviceInfo();
}

void DeviceManager::updateDeviceInfo()
{
    if (m_isPaused || m_drainPending || m_currentMode == None) return;
    if (m_currentMode == Fastboot
        && (m_faultedFastbootSerials.contains(m_deviceSerial)
            || (m_fullModeRefCount == 0 && m_adbOnlyRefCount > 0))) return;
    // 所有外部 fastboot 都应让路，不依赖是否从本应用打开 CMD。
    if (externalFastbootRunning()) return;
    // Fastboot 探测仍在进行时推迟查询，避免与 devices 并发；下一轮探测结束会补查。
    if (m_currentMode == Fastboot
        && (m_adbCheckProcess->state() != QProcess::NotRunning
            || m_fastbootCheckProcess->state() != QProcess::NotRunning)) {
        return;
    }
    // Polling checks connectivity, but must not interrupt a slow property query.
    if (m_infoQueryActive && m_infoMode == m_currentMode && m_infoSerial == m_deviceSerial) return;
    // 新查询开始前确保旧 getvar 已退出；否则宁可推迟，也不叠加 USB 命令。
    if (!cancelInfoQuery()) {
        const quint64 generation = m_infoGeneration;
        m_infoQueryActive = true;
        m_infoMode = m_currentMode;
        m_infoSerial = m_deviceSerial;
        AsyncProcess::waitForStopped({m_infoProcess}, this, 1000, [this, generation](bool ready) {
            if (generation != m_infoGeneration) return;
            m_infoQueryActive = false;
            if (ready) updateDeviceInfo();
            else publishDetailsFallback();
        });
        return;
    }
    m_infoQueryActive = true;
    m_infoMode = m_currentMode;
    m_infoSerial = m_deviceSerial;
    m_pendingDevice = m_pendingSlot = m_pendingUnlock = QStringLiteral("未知");
    m_infoWatchdog->start(environmentTimeout("ORANGE_DEVICE_INFO_TIMEOUT_MS",
        m_currentMode == Fastboot ? kInfoWatchdogFastbootMs : kInfoWatchdogAdbMs));
    startInfoStep(0);
}

void DeviceManager::startInfoStep(int step)
{
    if (!m_infoQueryActive) return;
    if (m_infoMode == Fastboot
        && (m_faultedFastbootSerials.contains(m_infoSerial)
            || (m_fullModeRefCount == 0 && m_adbOnlyRefCount > 0))) {
        publishDetailsFallback();
        return;
    }
    if (m_infoMode == Fastboot && externalFastbootRunning()) {
        publishDetailsFallback();
        return;
    }
    if (m_isPaused || m_currentMode != m_infoMode || m_deviceSerial != m_infoSerial) {
        // 模式/目标已变化：不能让 active 标志永久挡住后续查询。
        m_infoQueryActive = false;
        m_infoTimer->stop();
        m_infoWatchdog->stop();
        return;
    }
    m_infoStep = step;
    disconnect(m_infoProcess, nullptr, this, nullptr);
    if (m_infoProcess->state() != QProcess::NotRunning) {
        const quint64 generation = m_infoGeneration;
        const bool interruptedFastboot = m_infoMode == Fastboot;
        if (interruptedFastboot) {
            markFastbootInfoFault(m_infoSerial, QStringLiteral("information-step-overlap"));
            finishFastbootTrace(m_infoProcess, QString::fromLocal8Bit(
                m_infoProcess->readAllStandardError() + m_infoProcess->readAllStandardOutput()),
                QStringLiteral("information-step-overlap"));
        }
        m_infoProcess->kill();
        AsyncProcess::waitForStopped({m_infoProcess}, this, 1000, [this, generation, step, interruptedFastboot](bool ready) {
            if (generation != m_infoGeneration || m_isPaused) return;
            if (ready && !interruptedFastboot) startInfoStep(step);
            else publishDetailsFallback();
        });
        return;
    }
    m_infoProcess->deleteLater();
    QProcess *process = ProcessManager::createProcess(this);
    m_infoProcess = process;
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    const quint64 generation = m_infoGeneration;
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation, step](int code, QProcess::ExitStatus status) {
        if (!isCurrentInfoQuery(generation, process, step)) return;
        const bool success = status == QProcess::NormalExit && code == 0;
        const QString output = QString::fromLocal8Bit(m_infoMode == ADB ?
            process->readAllStandardOutput() : process->readAllStandardError() + process->readAllStandardOutput());
        finishInfoStep(success, output);
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, generation, step](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && isCurrentInfoQuery(generation, process, step)) {
            if (m_infoMode == Fastboot) {
                finishFastbootTrace(process, process->errorString(), QStringLiteral("start-failed"));
                publishDetailsFallback();
                return;
            }
            finishInfoStep(false, QString());
        }
    });
    disconnect(m_infoTimer, nullptr, this, nullptr);
    connect(m_infoTimer, &QTimer::timeout, this, [this, process, generation, step]() {
        if (!isCurrentInfoQuery(generation, process, step)) return;
        finishInfoStep(false, QString());
    });
    QStringList arguments;
    if (!m_infoSerial.isEmpty()) arguments << "-s" << m_infoSerial;
    const QStringList fastbootVariables = {"product", "current-slot", "unlocked"};
    if (m_infoMode == ADB) {
        arguments << "shell" << adbInfoScript();
    } else {
        arguments << "getvar" << fastbootVariables.at(step);
    }
    if (m_infoMode == Fastboot)
        beginFastbootTrace(process, QStringLiteral("device-information"), m_infoSerial, arguments);
    m_infoTimer->start();
    process->start(m_infoMode == ADB ? ResourceExtractor::getAdbPath() : ResourceExtractor::getFastbootPath(), arguments);
}

void DeviceManager::finishInfoStep(bool success, const QString &output)
{
    const bool interruptedFastboot = m_infoMode == Fastboot
        && m_infoProcess->state() != QProcess::NotRunning;
    const bool transportFailure = m_infoMode == Fastboot
        && FastbootDiagnostics::isTransportFailure(output);
    if (m_infoMode == Fastboot) {
        finishFastbootTrace(m_infoProcess, output,
            interruptedFastboot ? QStringLiteral("information-command-timeout") : QString());
        if (interruptedFastboot || transportFailure)
            markFastbootInfoFault(m_infoSerial, interruptedFastboot
                ? QStringLiteral("information-command-timeout")
                : FastbootDiagnostics::failureName(FastbootDiagnostics::classify(output)));
    }
    m_infoTimer->stop();
    disconnect(m_infoTimer, nullptr, this, nullptr);
    disconnect(m_infoProcess, nullptr, this, nullptr);
    // 超时路径必须等旧进程真正退出，再启动下一条 getvar；
    // 否则两个 fastboot 会话会同时争抢同一个 USB 接口。
    if (m_infoProcess->state() != QProcess::NotRunning) {
        const quint64 generation = m_infoGeneration;
        m_infoProcess->kill();
        AsyncProcess::waitForStopped({m_infoProcess}, this, 1000,
            [this, generation, success, output, interruptedFastboot](bool ready) {
                if (generation != m_infoGeneration || m_isPaused) return;
                if (ready && !interruptedFastboot) finishInfoStep(success, output);
                else publishDetailsFallback();
            });
        return;
    }
    // 查询超时后不继续 current-slot/unlocked，避免向状态不明的端点追加命令。
    if (interruptedFastboot || transportFailure) {
        qWarning() << "Fastboot 信息查询被中断，停止本轮查询:" << m_infoProcess->arguments();
        publishDetailsFallback();
        return;
    }
    if (m_infoMode == ADB) {
        // 超时后也先等进程退出，再收尽管道中的完整段落，避免丢失已完成的数据。
        finishAdbInfoQuery(output + QString::fromLocal8Bit(m_infoProcess->readAllStandardOutput()));
        return;
    }
    QString value;
    bool found = success;
    if (success) {
        const QStringList keys = {"product", "current-slot", "unlocked"};
        const QRegularExpression field("^(?:\\(bootloader\\)\\s*)?" + keys.at(m_infoStep) + ":\\s*(.*)$");
        found = false;
        for (const QString &line : output.split('\n')) {
            const auto match = field.match(line.trimmed());
            if (match.hasMatch()) { value = match.captured(1).trimmed(); found = true; break; }
        }
    }
    if (found) {
        if (m_infoStep == 0 && !value.isEmpty()) m_pendingDevice = value;
        else if (m_infoStep == 1) {
            if (value == "a" || value == "_a") m_pendingSlot = "a";
            else if (value == "b" || value == "_b") m_pendingSlot = "b";
        } else if (m_infoStep == 2) {
            if (value == "yes")
                m_pendingUnlock = "已解锁";
            else if (value == "no")
                m_pendingUnlock = "未解锁";
        }
    }
    if (m_infoStep == 2) {
        // Keep the compact legacy snapshot for existing consumers while the
        // detection panel uses the dedicated three-field details signal.
        const QString info = QString("代号:%1\n分区:%2\n解锁:%3")
                                  .arg(m_pendingDevice, m_pendingSlot, m_pendingUnlock);
        if (info != m_deviceInfo) {
            m_deviceInfo = info;
            const quint64 generation = m_infoGeneration;
            emit deviceInfoUpdated(info);
            if (!m_infoQueryActive || generation != m_infoGeneration) return;
        }
    }
    if (m_infoStep < 2) { startInfoStep(m_infoStep + 1); return; }

    const QString details = QString("设备代号：%1\n活动分区：%2\n解锁状态：%3")
                                .arg(m_pendingDevice, m_pendingSlot, m_pendingUnlock);
    if (details != m_deviceDetails) {
        m_deviceDetails = details;
        const quint64 generation = m_infoGeneration;
        emit deviceDetailsUpdated(details);
        if (!m_infoQueryActive || generation != m_infoGeneration) return;
    }
    m_infoWatchdog->stop();
    m_infoRefreshTimer.start();
    m_infoQueryActive = false;
}

void DeviceManager::markFastbootInfoFault(const QString &serial, const QString &reason)
{
    if (serial.isEmpty() || m_faultedFastbootSerials.contains(serial)) return;
    m_faultedFastbootSerials.insert(serial);
    FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor-first-fault"), serial, reason);
}

void DeviceManager::finishAdbInfoQuery(const QString &output)
{
    const auto sections = adbInfoSections(output);
    QHash<QString, QString> props;
    static const QRegularExpression propertyLine(QStringLiteral("^\\[([^\\]]+)\\]: \\[(.*)\\]$"));
    for (const QString &line : sections.value(QStringLiteral("PROPS")).split(QLatin1Char('\n'))) {
        const auto match = propertyLine.match(line);
        if (match.hasMatch()) props.insert(match.captured(1), match.captured(2).trimmed());
    }
    auto property = [&props](const QStringList &keys, const QString &fallback = QStringLiteral("未知")) {
        for (const QString &key : keys) {
            const QString value = props.value(key);
            if (!value.isEmpty()) return value;
        }
        return fallback;
    };
    m_pendingDevice = property({"ro.product.device"});
    if (sections.contains(QStringLiteral("PROPS")) && !props.isEmpty()
        && (props.contains(QStringLiteral("ro.boot.slot_suffix"))
            || !sections.value(QStringLiteral("PROPS")).contains(QStringLiteral("[ro.boot.slot_suffix]:")))) {
        const QString slot = props.value(QStringLiteral("ro.boot.slot_suffix"));
        if (slot == "a" || slot == "_a") m_pendingSlot = "a";
        else if (slot == "b" || slot == "_b") m_pendingSlot = "b";
        else if (slot.isEmpty()) m_pendingSlot = QStringLiteral("无");
    }
    const QString verified = props.value(QStringLiteral("ro.boot.verifiedbootstate"));
    if (verified == "orange") m_pendingUnlock = QStringLiteral("已解锁");
    else if (verified == "green") m_pendingUnlock = QStringLiteral("未解锁");
    const quint64 generation = m_infoGeneration;
    const QString info = QStringLiteral("代号:%1\n分区:%2\n解锁:%3")
        .arg(m_pendingDevice, m_pendingSlot, m_pendingUnlock);
    const QString basic = QStringLiteral("设备代号：%1\n活动分区：%2\n解锁状态：%3")
        .arg(m_pendingDevice, m_pendingSlot, m_pendingUnlock);
    if (info != m_deviceInfo) {
        m_deviceInfo = info;
        emit deviceInfoUpdated(info);
        if (!isCurrentInfoQuery(generation, m_infoProcess, m_infoStep)) return;
    }
    if (basic != m_deviceDetails) {
        m_deviceDetails = basic;
        emit deviceDetailsUpdated(basic);
        if (!isCurrentInfoQuery(generation, m_infoProcess, m_infoStep)) return;
    }
    auto singleValue = [&sections](const QString &key, const QString &fallback) {
        const QString value = sections.value(key);
        return value.isEmpty() || value.contains(QLatin1Char('\n')) ? fallback : value;
    };
    const QString kernelVersion = singleValue(QStringLiteral("KERNEL"), QStringLiteral("未知"));
    const QString selinuxStatus = singleValue(QStringLiteral("SELINUX"),
        property({"ro.boot.selinux", "ro.build.version.selinux"}));
    QString buildDate = property({"ro.build.date", "ro.product.build.date", "ro.system.build.date"});
    const QString version = sections.value(QStringLiteral("VERSION"));
    if (!version.isEmpty()) {
        static const QRegularExpression full(QStringLiteral("#\\d+[^\\n]*\\d{2}:\\d{2}:\\d{2}[^\\n]*\\d{4}"));
        const auto match = full.match(version);
        buildDate = match.hasMatch() ? match.captured(0).trimmed() : version;
    }
    const QString unlock = m_pendingUnlock == QStringLiteral("未知") ? property({"ro.boot.verifiedbootstate"}) : m_pendingUnlock;
    const QString manufacturer = property({"ro.product.manufacturer", "ro.product.brand", "ro.product.vendor.brand"}, QString());
    const QString model = property({"ro.product.marketname", "ro.config.marketing_name", "ro.product.model"});
    const QString miuiVersion = property({"ro.miui.ui.version.name", "ro.miui.ui.version.code"}, QString());
    const bool isXiaomi = manufacturer.contains(QStringLiteral("xiaomi"), Qt::CaseInsensitive)
        || manufacturer.contains(QStringLiteral("redmi"), Qt::CaseInsensitive)
        || model.contains(QStringLiteral("xiaomi"), Qt::CaseInsensitive)
        || model.contains(QStringLiteral("redmi"), Qt::CaseInsensitive)
        || miuiVersion.startsWith(QStringLiteral("V"), Qt::CaseInsensitive);
    // Xiaomi/MIUI exposes the user-facing ROM version in ro.build.version.incremental
    // (for example V14.0.29.0.TMCCNXM); ro.build.display.id is only the Android
    // branch/build tag (for example TKQ1.220905.001 test-keys).
    const QString versionInfo = isXiaomi
        ? property({"ro.build.version.incremental", "ro.build.version.ota", "ro.miui.build.version", "ro.build.display.id.show", "ro.build.display.id", "ro.build.version.miui"})
        : property({"ro.build.display.id.show", "ro.build.display.id", "ro.build.version.oplusrom", "ro.build.version.oplusrom.display", "ro.build.version.miui", "ro.build.version.incremental", "ro.build.version.ota"});
    const QString details = QStringLiteral(
        "设备序列号：%1\n设备名称：%2\n设备代号：%3\n安卓版本：%4\n解锁状态：%5\n版本信息：%6\n构建日期：%7\n内核版本：%8\nA/B 分区：%9\nCPU 代号：%10\n操作系统：Android %4\nSELinux：%11")
        .arg(property({"ro.serialno", "ro.boot.serialno"}, m_deviceSerial))
        .arg(model)
        .arg(property({"ro.product.device", "ro.product.odm.device"}, m_pendingDevice))
        .arg(property({"ro.build.version.release", "ro.product.build.version.release"}))
        .arg(unlock == QStringLiteral("orange") ? QStringLiteral("已解锁") : unlock == QStringLiteral("green") ? QStringLiteral("未解锁") : unlock)
        .arg(versionInfo)
        .arg(buildDate)
        .arg(kernelVersion)
        .arg(m_pendingSlot)
        .arg(property({"ro.product.board", "ro.board.platform", "ro.hardware", "ro.product.cpu.abi"}))
        .arg(selinuxStatus == QStringLiteral("Enforcing") ? QStringLiteral("严格模式") :
             selinuxStatus == QStringLiteral("Permissive") ? QStringLiteral("宽容模式") :
             selinuxStatus == QStringLiteral("Disabled") ? QStringLiteral("已禁用") : selinuxStatus);
    // Finish the batch before notifying observers; a slot may start a new one.
    m_infoWatchdog->stop();
    m_infoRefreshTimer.start();
    m_infoQueryActive = false;
    if (model != QStringLiteral("未知")) m_deviceDisplayName = model;
    if (details != m_extendedDeviceDetails) {
        m_extendedDeviceDetails = details;
        emit extendedDeviceDetailsUpdated(details);
    }
}
