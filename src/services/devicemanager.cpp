#include "../app/app-logging.h"
#include "devicemanager.h"
#include "device-probe.h"
#include "device-information-query.h"
#include "device-console-monitor.h"
#include "device-monitor-support.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "fastbootdiagnostics.h"
#include "fastboot-process-trace.h"
#include "resourceextractor.h"
#include "version.h"

using namespace DeviceMonitorSupport;

DeviceManager* DeviceManager::m_instance = nullptr;

DeviceManager* DeviceManager::instance()
{
    if (!m_instance) {
        m_instance = new DeviceManager();
    }
    return m_instance;
}

DeviceManager::MonitoringLease::MonitoringLease(MonitoringLease &&other) noexcept
    : m_manager(other.m_manager), m_mode(other.m_mode)
{
    other.m_manager.clear();
}

DeviceManager::MonitoringLease &DeviceManager::MonitoringLease::operator=(MonitoringLease &&other) noexcept
{
    if (this == &other) return *this;
    reset();
    m_manager = other.m_manager;
    m_mode = other.m_mode;
    other.m_manager.clear();
    return *this;
}

void DeviceManager::MonitoringLease::reset()
{
    auto *manager = m_manager.data();
    m_manager.clear();
    if (!manager) return;
    switch (m_mode) {
    case MonitoringMode::Full: manager->releaseFullModeMonitoring(); break;
    case MonitoringMode::AdbOnly: manager->releaseAdbOnlyMonitoring(); break;
    case MonitoringMode::Connection: manager->releaseConnectionMonitoring(); break;
    }
}

DeviceManager::MonitoringLease DeviceManager::acquireMonitoring(MonitoringMode mode)
{
    switch (mode) {
    case MonitoringMode::Full: ensureMonitoring(); break;
    case MonitoringMode::AdbOnly: ensureAdbOnlyMonitoring(); break;
    case MonitoringMode::Connection: ensureConnectionMonitoring(); break;
    }
    return MonitoringLease(this, mode);
}

DeviceManager::DeviceManager(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<DeviceSnapshot>("DeviceManager::DeviceSnapshot");
    m_probe = new DeviceProbe(this);
    m_information = new DeviceInformationQuery(this);
    m_console = new DeviceConsoleMonitor(this);
}

DeviceManager::~DeviceManager()
{
    stopMonitoring();
}

void DeviceManager::prepareAdbTracking()
{
    m_probe->prepareAdbTracking();
}

void DeviceManager::ensureMonitoring()
{
    m_fullModeRefCount++;
    // Connection monitoring already keeps ADB properties current. Only Fastboot
    // details depend on a page requesting full monitoring.
    if (m_fullModeRefCount == 1 && m_currentMode == Fastboot)
        m_information->refreshClock.invalidate();
    qCDebug(AppLogging::monitoring) << "DeviceManager 全模式引用计数:" << m_fullModeRefCount;
    syncMonitoring(true);
}

void DeviceManager::releaseFullModeMonitoring()
{
    // 减少全模式引用计数
    if (m_fullModeRefCount > 0) {
        m_fullModeRefCount--;
        qCDebug(AppLogging::monitoring) << "DeviceManager 释放全模式，引用计数:" << m_fullModeRefCount;
    }

    syncMonitoring();
}

void DeviceManager::ensureAdbOnlyMonitoring()
{
    m_adbOnlyRefCount++;
    qCDebug(AppLogging::monitoring) << "DeviceManager ADB-only 引用计数:" << m_adbOnlyRefCount;
    syncMonitoring(true);
}

void DeviceManager::releaseAdbOnlyMonitoring()
{
    // 减少 ADB-only 引用计数
    if (m_adbOnlyRefCount > 0) {
        m_adbOnlyRefCount--;
        qCDebug(AppLogging::monitoring) << "DeviceManager 释放 ADB-only，引用计数:" << m_adbOnlyRefCount;
    }

    syncMonitoring();
}

void DeviceManager::ensureConnectionMonitoring()
{
    ++m_connectionRefCount;
    qCDebug(AppLogging::monitoring) << "DeviceManager 连接状态监控引用计数:" << m_connectionRefCount;
    syncMonitoring(true);
}

void DeviceManager::releaseConnectionMonitoring()
{
    if (m_connectionRefCount > 0) --m_connectionRefCount;
    qCDebug(AppLogging::monitoring) << "DeviceManager 释放连接状态监控，引用计数:" << m_connectionRefCount;
    syncMonitoring();
}

bool DeviceManager::hasMonitoringRequests() const
{
    return m_fullModeRefCount > 0 || m_adbOnlyRefCount > 0 || m_connectionRefCount > 0;
}

void DeviceManager::syncMonitoring(bool startIfNeeded)
{
    if (!hasMonitoringRequests()) {
        stopMonitoring();
        qCDebug(AppLogging::monitoring) << "DeviceManager 所有引用已释放，停止监控";
        return;
    }
    m_probe->scope = m_fullModeRefCount == 0 && m_connectionRefCount == 0 ? DeviceProbe::Scope::AdbOnly : DeviceProbe::Scope::AdbAndFastboot;
    if (startIfNeeded && !m_probe->pollTimer->isActive()) {
        m_probe->pollTimer->start(DEVICE_CHECK_INTERVAL);
        checkDeviceStatus();
    }
}

void DeviceManager::stopMonitoring()
{
    const bool externalPause = m_console->externalPaused();
    m_console->stopWatching();
    if (externalPause) {
        // watcher 触发的暂停随监控停止一起复位；手动暂停/操作租约仍保留。
        if (!m_manualPaused && !DeviceOperationLease::owner()) m_runState = RunState::Running;
    }
    m_information->refreshClock.invalidate();
    ++m_drainGeneration;
    m_channelState = ChannelState::Ready;
    cancelInfoQuery();
    m_probe->stop();
    setDetectionWarning(QString());
    emit channelStateChanged();
}

void DeviceManager::pauseMonitoring()
{
    if (paused()) return;
    FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_deviceSerial,
                                     QStringLiteral("drain-start"));
    m_runState = RunState::Paused;
    m_information->refreshClock.invalidate();
    // 停止发布本轮结果，等待已启动的 USB 查询自然结束。
    // 不能把 kill() 后进程退出当作设备端协议已经恢复。
    m_probe->suspend();
    m_information->suspend();
    const quint64 generation = ++m_drainGeneration;
    beginDrain();
    const auto infoProcesses = m_information->processes();
    auto processes = infoProcesses;
    processes << m_probe->fastbootProcess << m_probe->adbProcess;
    const bool fastbootInfo = m_information->mode == Fastboot;
    const int drainMs = environmentTimeout("ORANGE_DEVICE_DRAIN_MS", 1500);
    AsyncProcess::waitForStopped(processes, this, drainMs,
        [this, processes, generation, fastbootInfo, infoProcesses](bool drained) {
        if (generation != m_drainGeneration) return;
        if (!drained) {
            for (const auto &process : processes) {
                if (!process || process->state() == QProcess::NotRunning) continue;
                if (process == m_probe->fastbootProcess || (infoProcesses.contains(process) && fastbootInfo)) {
                    rejectHandoff();
                    if (fastbootInfo && infoProcesses.contains(process)) {
                        // Decline this handoff, keep the query and its final USB response alive.
                        FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_information->serial,
                                                         QStringLiteral("handoff-waiting-for-information"));
                        continue;
                    }
                    FastbootProcessTrace::finish(process, QString::fromLocal8Bit(
                        process->readAllStandardError() + process->readAllStandardOutput()),
                        QStringLiteral("handoff-timeout"));
                    markFastbootInfoFault(infoProcesses.contains(process) ? m_information->serial : m_deviceSerial,
                                          QStringLiteral("handoff-timeout"));
                    qCWarning(AppLogging::monitoring) << "Fastboot 检测未能自然结束，停止本次刷写交接:" << process->arguments();
                }
                process->kill();
            }
        }
        // Keep the gate closed until actual process exit, including after kill().
        AsyncProcess::waitForStopped(processes, this, -1, [this, processes, generation, fastbootInfo, infoProcesses](bool) {
            if (generation != m_drainGeneration) return;
            for (const auto &process : processes) {
                if (!process || !FastbootProcessTrace::isOpen(process)) continue;
                const QString output = QString::fromLocal8Bit(
                    process->readAllStandardError() + process->readAllStandardOutput());
                FastbootProcessTrace::finish(process, output);
                if (FastbootDiagnostics::isTransportFailure(output)) {
                    rejectHandoff();
                    markFastbootInfoFault(infoProcesses.contains(process) && fastbootInfo ? m_information->serial : m_deviceSerial,
                                          QStringLiteral("handoff-transport-failure"));
                }
            }
            cancelInfoQuery();
            finishDrain();
            emit channelStateChanged();
            FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_deviceSerial,
                handoffRejected() ? QStringLiteral("drain-rejected") : QStringLiteral("drain-ready"));
            if (!paused()) {
                clearHandoffRejection();
                updateDeviceInfo();
            }
        });
    });
}

void DeviceManager::resumeMonitoring(QObject *waitingOwner)
{
    // 手动暂停只允许 waitForFastbootMode 这类显式 owner 临时恢复只读探测。
    if (m_manualPaused && waitingOwner == nullptr) return;
    if (DeviceOperationLease::owner() && DeviceOperationLease::owner() != waitingOwner) return;
    if (m_console->externalPaused()) return;
    const bool wasPaused = paused();
    if (wasPaused) {
        m_runState = RunState::Running;
        clearHandoffRejection();
        qCDebug(AppLogging::monitoring) << "DeviceManager 恢复监控";
    }
    if (waitingOwner && hasMonitoringRequests() && !m_probe->pollTimer->isActive()) {
        m_probe->pollTimer->start(DEVICE_CHECK_INTERVAL);
    }
    if (wasPaused && m_probe->pollTimer->isActive()) checkDeviceStatus();
}

void DeviceManager::setManualPause(bool paused)
{
    if (m_manualPaused == paused) return;
    m_manualPaused = paused;
    if (paused) pauseMonitoring();
    emit manualPauseChanged(paused);
    if (!paused) resumeMonitoring();
}

bool DeviceManager::channelsReleased() const
{
    return !draining() && !ProcessManager::hasPendingDeviceReleases()
        && m_probe->released() && m_information->released();
}

void DeviceManager::waitForChannels(QObject *context, int timeoutMs, std::function<void(bool)> completed)
{
    if (channelsReleased()) {
        completed(!handoffRejected());
        return;
    }
    AsyncProcess::waitUntil(context, [this] { return channelsReleased(); }, timeoutMs,
        [this, completed](bool ready) { completed(ready && !handoffRejected()); },
        [this](QObject *waiter, const std::function<void()> &check) {
            connect(this, &DeviceManager::channelStateChanged, waiter, check);
            connect(ProcessManager::events(), &ProcessManager::deviceProcessesChanged, waiter, check);
        });
}

void DeviceManager::whenChannelsReady(QObject *context, std::function<void(bool)> completed)
{
    waitForChannels(context, environmentTimeout("ORANGE_DEVICE_DRAIN_MS", 1500) + 1500,
                    std::move(completed));
}

void DeviceManager::quiesceDeviceChannels(QObject *context, std::function<void(bool)> completed,
                                         int timeoutMs)
{
    pauseMonitoring();
    waitForChannels(context, environmentTimeout("ORANGE_DEVICE_DRAIN_MS", 1500) + timeoutMs,
                    std::move(completed));
}

bool DeviceManager::isDeviceConnected() const
{
    return m_currentMode != None;
}

void DeviceManager::setDetectionWarning(const QString &warning)
{
    if (m_detectionWarning == warning) return;
    m_detectionWarning = warning;
    emit detectionWarningChanged(warning);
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
        m_probe->fastbootMissStreak = 0;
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
        m_probe->adbMissStreak = 0;
        ++m_probe->generation;
        m_information->refreshClock.invalidate();
        cancelInfoQuery();
        invalidateSnapshot();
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
    m_information->refreshClock.invalidate();
    cancelInfoQuery();
    m_probe->fastbootMissStreak = 0;
    m_deviceSerial = target;
    // 列表中的型号可立即显示，不必等待完整信息查询。
    m_deviceDisplayName = selected->model;
    invalidateSnapshot();
    emit deviceSelectionChanged(target);
    if (!paused()) updateDeviceInfo();
    return true;
}

void DeviceManager::refreshDevices()
{
    if (paused() || !m_probe->pollTimer->isActive()) return;
    m_faultedFastbootSerials.clear();
    FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor"), m_deviceSerial,
                                     QStringLiteral("explicit-refresh"));
    m_information->refreshClock.invalidate();
    if (!m_probe->active()) checkDeviceStatus();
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
    if (draining() || ProcessManager::hasPendingDeviceReleases()) {
        whenChannelsReady(context, [this, mode, serial, context, completed](bool ready) {
            if (!ready) {
                completed(TargetPresence::Unknown, QStringLiteral("后台设备查询未能安全结束，未执行后续命令。"));
                return;
            }
            probeTargetPresence(mode, serial, context, completed);
        });
        return;
    }
    if (handoffRejected()) {
        FastbootDiagnostics::recordEvent(QStringLiteral("target-verification"), serial,
                                         QStringLiteral("interrupted-handoff-rejected"));
        completed(TargetPresence::Unknown, QStringLiteral("后台 Fastboot 查询被中断，未执行后续命令。"));
        return;
    }
    if (mode == Fastboot && externalFastbootRunning()) {
        completed(TargetPresence::Unknown, QStringLiteral("其他终端正在运行 Fastboot，已推迟设备复核。"));
        return;
    }
    // A closing window cancels the request without synchronously destroying a
    // running QProcess. Keep OS reaping independent of its business callbacks.
    auto *process = ProcessManager::createProcess(QCoreApplication::instance());
    connect(context, &QObject::destroyed, process, [process] {
        if (FastbootProcessTrace::isOpen(process)) {
            FastbootProcessTrace::finish(process, QString::fromLocal8Bit(
                process->readAllStandardError() + process->readAllStandardOutput()),
                QStringLiteral("request-cancelled"));
        }
        AsyncProcess::dispose(process);
    });
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    auto done = std::make_shared<bool>(false);
    auto finish = [process, timer, done, completed](TargetPresence presence, const QString &reason) {
        if (*done) return;
        *done = true;
        timer->stop();
        FastbootProcessTrace::finish(process, ProcessManager::registration(process).verificationOutput, reason);
        AsyncProcess::dispose(process);
        completed(presence, reason);
    };
    ProcessManager::registration(process).businessConnections.append(connect(timer, &QTimer::timeout, context, [finish] {
        finish(TargetPresence::Unknown, QStringLiteral("复核设备连接超时，未执行后续命令。"));
    }));
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, context,
            [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(TargetPresence::Unknown, QStringLiteral("无法启动设备连接复核，未执行后续命令。"));
    });
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), context,
            [this, process, mode, serial, finish, done](int code, QProcess::ExitStatus status) {
        if (*done) return;
        const QString output = QString::fromLocal8Bit(process->readAllStandardOutput());
        const QString combinedOutput = QString::fromLocal8Bit(process->readAllStandardError()) + output;
        ProcessManager::registration(process).verificationOutput = combinedOutput;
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
        const QStringList serials = operableSerials(mode == ADB
            ? parseAdbEntries(output) : parseFastbootEntries(output));
        finish(serials.contains(serial) ? TargetPresence::Present : TargetPresence::Absent,
               QString());
    });
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    timer->start(5000);
    if (mode == Fastboot)
        FastbootProcessTrace::begin(process, QStringLiteral("target-verification"), serial,
                           {QStringLiteral("devices")});
    process->start(mode == ADB ? ResourceExtractor::getAdbPath() : ResourceExtractor::getFastbootPath(),
                   {QStringLiteral("devices")});
}

void DeviceManager::invalidateSnapshot()
{
    m_information->pendingSnapshot = {};
    DeviceSnapshot snapshot;
    snapshot.mode = m_currentMode;
    snapshot.targetSerial = m_deviceSerial;
    if (snapshot == m_snapshot) return;
    m_snapshot = snapshot;
    emit deviceSnapshotUpdated(snapshot);
}

void DeviceManager::publishSnapshot(DeviceSnapshot snapshot)
{
    m_information->complete();
    snapshot.mode = m_currentMode;
    snapshot.targetSerial = m_deviceSerial;
    snapshot.ready = true;
    if (!snapshot.model.isEmpty()) m_deviceDisplayName = snapshot.model;
    if (snapshot == m_snapshot) return;
    m_snapshot = snapshot;
    // Publish a value copy: an observer may select another device or start a query.
    emit deviceSnapshotUpdated(snapshot);
}

void DeviceManager::markFastbootInfoFault(const QString &serial, const QString &reason)
{
    if (serial.isEmpty() || m_faultedFastbootSerials.contains(serial)) return;
    m_faultedFastbootSerials.insert(serial);
    FastbootDiagnostics::recordEvent(QStringLiteral("device-monitor-first-fault"), serial, reason);
}

void DeviceManager::checkDeviceStatus()
{
    m_probe->checkDeviceStatus();
}

void DeviceManager::onAdbCheckFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    m_probe->onAdbCheckFinished(exitCode, exitStatus);
}

void DeviceManager::onAdbCheckError(QProcess::ProcessError error)
{
    m_probe->onAdbCheckError(error);
}

void DeviceManager::onFastbootCheckFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    m_probe->onFastbootCheckFinished(exitCode, exitStatus);
}

void DeviceManager::onFastbootCheckError(QProcess::ProcessError error)
{
    m_probe->onFastbootCheckError(error);
}

void DeviceManager::onProbeWatchdog()
{
    m_probe->onProbeWatchdog();
}

void DeviceManager::onProbeStuck()
{
    m_probe->onProbeStuck();
}

void DeviceManager::onConsoleToolWatch()
{
    m_console->onConsoleToolWatch();
}

void DeviceManager::onInfoWatchdog()
{
    m_information->onInfoWatchdog();
}

void DeviceManager::updateDeviceInfo()
{
    m_information->updateDeviceInfo();
}

bool DeviceManager::stopProbeProcesses(const QString &reason, bool markTransportFault)
{
    return m_probe->stopProbeProcesses(reason, markTransportFault);
}

bool DeviceManager::cancelInfoQuery()
{
    return m_information->cancelInfoQuery();
}

void DeviceManager::publishDetailsFallback()
{
    m_information->publishDetailsFallback();
}

void DeviceManager::publishUnknownDetailsFallback()
{
    m_information->publishUnknownDetailsFallback();
}

void DeviceManager::updatePolledDeviceInfo()
{
    m_information->updatePolledDeviceInfo();
}

void DeviceManager::startInfoStep(int step)
{
    m_information->startInfoStep(step);
}

void DeviceManager::finishInfoStep(bool success, const QString &output)
{
    m_information->finishInfoStep(success, output);
}

void DeviceManager::finishAdbInfoQuery(const QString &output)
{
    m_information->finishAdbInfoQuery(output);
}

void DeviceManager::completeAdbProbe(bool success, const QString &output, const QString &diagnostics)
{
    m_probe->completeAdbProbe(success, output, diagnostics);
}

bool DeviceManager::holdMissingAdbTarget(const QVector<DeviceEntry> &entries)
{
    return m_probe->holdMissingAdbTarget(entries);
}

bool DeviceManager::isCurrentInfoQuery(quint64 generation, QProcess *process, int step) const
{
    return m_information->isCurrentInfoQuery(generation, process, step);
}

bool DeviceManager::isCurrentProbe(QProcess *process) const
{
    return m_probe->isCurrentProbe(process);
}

bool DeviceManager::beginConsoleSession(QObject *owner)
{
    return m_console->beginConsoleSession(owner);
}

void DeviceManager::whenConsoleInformationReady(QObject *context, std::function<void(bool)> completed)
{
    if (m_information->mode != Fastboot || m_information->released()) {
        completed(true);
        return;
    }
    AsyncProcess::waitForStopped(m_information->processes(), context, 3000, std::move(completed));
}

void DeviceManager::endConsoleSession(QObject *owner)
{
    m_console->endConsoleSession(owner);
}

bool DeviceManager::externalFastbootRunning() const
{
    return m_console->externalFastbootRunning();
}

bool DeviceManager::monitoringEnabled() const
{
    return m_probe->pollTimer->isActive();
}

bool DeviceManager::consoleSessionActive() const
{
    return m_console->sessionActive();
}
