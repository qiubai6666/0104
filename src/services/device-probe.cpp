#include "../app/app-logging.h"
#include "device-probe.h"
#include "device-adb-tracker.h"
#include "device-console-monitor.h"
#include "device-information-query.h"
#include "device-monitor-support.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "fastbootdiagnostics.h"
#include "fastboot-process-trace.h"
#include "resourceextractor.h"
#include <QFutureWatcher>

using namespace DeviceMonitorSupport;

namespace {
// The ADB CLI may have to connect and start the server, which waits for USB initialization.
constexpr int kAdbProbeTimeoutMs = 10000;
constexpr int kFastbootProbeTimeoutMs = 5000;
constexpr int kProbeStuckRetryMs = 2000;
constexpr int kProbeStuckMaxAttempts = 3;
constexpr int kFastbootDisconnectConfirmations = 3;
constexpr int kAdbDisconnectConfirmations = 3;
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

}

DeviceProbe::DeviceProbe(DeviceManager *manager)
    : QObject(manager), adbTracker(new DeviceAdbTracker(this)),
      trackingProbeTimer(new QTimer(this)), manager(manager)
{
    pollTimer = new QTimer(this);
    connect(pollTimer, &QTimer::timeout, this, &DeviceProbe::checkDeviceStatus);
    trackingProbeTimer->setSingleShot(true);
    connect(trackingProbeTimer, &QTimer::timeout, this, &DeviceProbe::checkDeviceStatus);
    connect(adbTracker, &DeviceAdbTracker::listingChanged, this, [this] {
        ++adbListingRevision;
        if (!adbTracker->available()) adbMissStreak = 0;
        if (pollTimer->isActive() && !this->manager->paused()) trackingProbeTimer->start(0);
    });
    watchdog = new QTimer(this); watchdog->setSingleShot(true);
    connect(watchdog, &QTimer::timeout, this, &DeviceProbe::onProbeWatchdog);
    recoveryTimer = new QTimer(this); recoveryTimer->setSingleShot(true);
    connect(recoveryTimer, &QTimer::timeout, this, &DeviceProbe::onProbeStuck);
    adbProcess = ProcessManager::createProcess(this);
    fastbootProcess = ProcessManager::createProcess(this);
    ProcessManager::setRole(adbProcess, ProcessManager::Role::Monitor);
    ProcessManager::setRole(fastbootProcess, ProcessManager::Role::Monitor);
}

DeviceProbe::~DeviceProbe()
{
    pollTimer->stop(); watchdog->stop(); recoveryTimer->stop();
    for (auto *process : {adbProcess, fastbootProcess}) AsyncProcess::dispose(process);
}

bool DeviceProbe::released() const
{
    return adbProcess->state() == QProcess::NotRunning && fastbootProcess->state() == QProcess::NotRunning;
}

QVector<QPointer<QProcess>> DeviceProbe::processes() const
{
    return {adbProcess, fastbootProcess};
}

void DeviceProbe::prepareAdbTracking()
{
    adbTracker->start();
}

void DeviceProbe::suspend()
{
    ++generation;
    trackingProbeTimer->stop();
    recoveryTimer->stop(); watchdog->stop();
    for (auto *process : {adbProcess, fastbootProcess}) ProcessManager::disconnectBusiness(process);
    pendingAdbEntries.clear(); pendingAdbValid = false;
    phase = Phase::Idle;
    fastbootMissStreak = 0; adbMissStreak = 0;
}

void DeviceProbe::stop()
{
    pollTimer->stop();
    adbTracker->stop();
    suspend();
    stopProbeProcesses(QStringLiteral("monitor-stopped"));
    recoveryAttempts = 0;
}

bool DeviceProbe::probeBlocked() const
{
    // Fastboot 信息查询期间不探测，避免 getvar 与 devices 并发访问同一台设备。
    return manager->paused() || manager->draining() || ProcessManager::hasPendingDeviceReleases()
        || (manager->m_currentMode == Fastboot && manager->m_information->active()
            && !manager->m_information->waitingForFastbootResponse);
}

void DeviceProbe::checkExternalFastboot(Phase checking, std::function<void()> proceed)
{
    phase = checking;
    const quint64 probeGeneration = generation;
    auto *watcher = new QFutureWatcher<bool>(this);
    externalFastbootCheck = watcher;
    connect(watcher, &QFutureWatcher<bool>::finished, this,
            [this, watcher, checking, probeGeneration, proceed = std::move(proceed)] {
        const bool externalRunning = watcher->result();
        externalFastbootCheck = nullptr;
        watcher->deleteLater();
        if (phase != checking) return;
        phase = Phase::Idle;
        if (probeGeneration == generation && !externalRunning && !probeBlocked())
            proceed();
    });
    watcher->setFuture(manager->m_console->scanExternalFastboot());
}

void DeviceProbe::checkDeviceStatus()
{
    // 已失效的快照也要等后台扫描结束，避免频繁暂停和恢复时积压任务。
    if (externalFastbootCheck || active() || probeBlocked()) {
        return;
    }
    if (pollTimer->isActive()) {
        prepareAdbTracking();
        if (adbTracker->awaitingInitialListing()) return;
    }
    ++generation;
    // Reading the pushed list doesn't access USB. Fastboot and property queries
    // still check for external Fastboot before starting their own processes.
    if (adbTracker->available()) {
        startAdbProbe();
        return;
    }
    checkExternalFastboot(Phase::CheckingBeforeAdb, [this] { startAdbProbe(); });
}

void DeviceProbe::startAdbProbe()
{
    // 上一次被看门狗强杀的进程可能仍在退出（ClosingState），
    // 此时再次 start() 会被静默忽略且其信号已被 startProbe 断开，
    // active() 将永久卡住；延迟回收，而不是无限期停摆。
    if (!released()) {
        phase = Phase::Recovering;
        if (!recoveryTimer->isActive() && recoveryAttempts < kProbeStuckMaxAttempts) {
            recoveryTimer->start(environmentTimeout("ORANGE_DEVICE_PROBE_STUCK_MS",
                                                   kProbeStuckRetryMs));
        } else if (recoveryAttempts >= kProbeStuckMaxAttempts) {
            // 外部命令（例如用户刚关闭的 CMD）可能仍占着接口；至少别让卡片永久“获取中…”。
            manager->publishUnknownDetailsFallback();
        }
        return;
    }

    pendingAdbValid = false;
    if (adbTracker->available()) {
        recoveryTimer->stop();
        recoveryAttempts = 0;
        phase = Phase::Adb;
        completeAdbListing(true, QString::fromLocal8Bit(adbTracker->listing()), {});
        return;
    }
    startProbe(adbProcess, ResourceExtractor::getAdbPath(),
               &DeviceProbe::onAdbCheckFinished, &DeviceProbe::onAdbCheckError, true);
}

void DeviceProbe::startProbe(QProcess *process, const QString &tool,
                               void (DeviceProbe::*onFinished)(int, QProcess::ExitStatus),
                               void (DeviceProbe::*onError)(QProcess::ProcessError),
                               bool longListing)
{
    // 新探测开始后，旧的卡死回收周期不再适用。
    recoveryTimer->stop();
    recoveryAttempts = 0;
    const bool isFastboot = process == fastbootProcess;
    phase = isFastboot ? Phase::Fastboot : Phase::Adb;
    ProcessManager::disconnectBusiness(process);
    ProcessManager::registration(process).probeGeneration = generation;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, onFinished);
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this, onError);
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    watchdog->start(isFastboot ? kFastbootProbeTimeoutMs : kAdbProbeTimeoutMs);
    QStringList arguments{QStringLiteral("devices")};
    // -l 额外给出 model，用于多设备选择器；Fastboot 保持原有 devices 输出。
    if (longListing) arguments << QStringLiteral("-l");
    if (isFastboot)
        FastbootProcessTrace::begin(process, QStringLiteral("device-enumeration"), manager->m_deviceSerial, arguments);
    process->start(tool, arguments);
}

void DeviceProbe::onProbeWatchdog()
{
    if (adbProcess->state() != QProcess::NotRunning)
        manager->setDetectionWarning(QStringLiteral("ADB 检测超时，保留上次设备状态，正在重试"));
    adbMissStreak = 0;
    recoveryTimer->stop();
    ++generation;
    // 等待时间有上限；仍未退出的进程交给 onProbeStuck 继续回收。
    const bool released = stopProbeProcesses(QStringLiteral("application-timeout"), true);
    pendingAdbEntries.clear();
    phase = released ? Phase::Idle : Phase::Recovering;
    fastbootMissStreak = 0;
    if (!released) {
        recoveryAttempts = 0;
        recoveryTimer->start(environmentTimeout("ORANGE_DEVICE_PROBE_STUCK_MS",
                                               kProbeStuckRetryMs));
    }
    if (!released) {
        qCWarning(AppLogging::monitoring) << "DeviceManager 设备检测进程超时，已强制结束并恢复监控";
    }
}

void DeviceProbe::onProbeStuck()
{
    if (manager->paused()) return;
    ++generation;
    const bool released = stopProbeProcesses(QStringLiteral("probe-forced-recovery"));
    pendingAdbEntries.clear();
    phase = Phase::Idle;
    fastbootMissStreak = 0;
    if (released) {
        recoveryAttempts = 0;
        return;
    }
    phase = Phase::Recovering;
    if (++recoveryAttempts < kProbeStuckMaxAttempts) {
        recoveryTimer->start(environmentTimeout("ORANGE_DEVICE_PROBE_STUCK_MS",
                                               kProbeStuckRetryMs));
    } else {
        qCWarning(AppLogging::monitoring) << "设备检测进程仍未退出，等待设备重新枚举后再恢复";
        manager->publishUnknownDetailsFallback();
    }
}

bool DeviceProbe::holdMissingAdbTarget(const QVector<DeviceEntry> &entries)
{
    if (manager->m_currentMode != ADB || manager->m_deviceSerial.isEmpty() || DeviceOperationLease::owner()) {
        adbMissStreak = 0;
        return false;
    }
    // 明确报告 offline/unauthorized 时立即展示，只有目标完全缺席才防抖。
    for (const DeviceEntry &entry : entries) {
        if (entry.serial == manager->m_deviceSerial) {
            adbMissStreak = 0;
            return false;
        }
    }
    if (++adbMissStreak < kAdbDisconnectConfirmations) return true;
    adbMissStreak = 0;
    return false;
}

void DeviceProbe::onAdbCheckFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    const QString output = QString::fromLocal8Bit(adbProcess->readAllStandardOutput());
    const QString diagnostics = QString::fromLocal8Bit(adbProcess->readAllStandardError());
    const bool validListing = output.split(lineSplitter(), Qt::SkipEmptyParts)
        .contains(QStringLiteral("List of devices attached"));
    completeAdbProbe(exitStatus == QProcess::NormalExit && exitCode == 0 && validListing,
                     output, diagnostics);
}

void DeviceProbe::completeAdbProbe(bool success, const QString &output, const QString &diagnostics)
{
    if (manager->paused() || !isCurrentProbe(adbProcess)) {
        phase = Phase::Idle;
        return;
    }
    // A subscription can become ready while the fallback process is still exiting.
    if (adbTracker->available()) {
        completeAdbListing(true, QString::fromLocal8Bit(adbTracker->listing()), {});
        return;
    }
    completeAdbListing(success, output, diagnostics);
}

void DeviceProbe::completeAdbListing(bool success, const QString &output, const QString &diagnostics)
{
    const quint64 probeGeneration = generation;
    manager->setDetectionWarning(adbDetectionWarning(output + QLatin1Char('\n') + diagnostics, success));
    if (manager->paused() || probeGeneration != generation) return;
    watchdog->stop();
    if (!success) adbMissStreak = 0;
    const QVector<DeviceEntry> entries = success ? parseAdbEntries(output) : QVector<DeviceEntry>();
    const QStringList serials = operableSerials(entries);
    const bool targetMissing = !manager->m_deviceSerial.isEmpty() && !serials.contains(manager->m_deviceSerial);
    if (!adbOnly() && (!success || serials.isEmpty() || targetMissing)) {
        const QString target = manager->m_deviceSerial;
        const quint64 listingRevision = adbListingRevision;
        // ADB 运行期间，外部 Fastboot 可能已经启动。
        checkExternalFastboot(Phase::CheckingBeforeFastboot, [this, entries, success, target, listingRevision] {
            if (listingRevision != adbListingRevision) {
                trackingProbeTimer->start(0);
                return;
            }
            if (!released() || adbOnly() || target != manager->m_deviceSerial) return;
            pendingAdbEntries = entries;
            pendingAdbValid = success;
            pendingFastbootAdbRevision = listingRevision;
            startProbe(fastbootProcess, ResourceExtractor::getFastbootPath(),
                       &DeviceProbe::onFastbootCheckFinished, &DeviceProbe::onFastbootCheckError);
        });
        return;
    }
    pendingAdbEntries.clear();
    pendingAdbValid = false;
    if (success && !(adbOnly() && serials.isEmpty() && manager->m_currentMode == Fastboot)
        && !holdMissingAdbTarget(entries)) {
        manager->setDetectedEntries(serials.isEmpty() ? None : ADB, entries);
        if (manager->m_currentMode == ADB) manager->updatePolledDeviceInfo();
    }
    phase = Phase::Idle;
}

void DeviceProbe::onAdbCheckError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart)
        completeAdbProbe(false, QString(), adbProcess->errorString());
}

void DeviceProbe::onFastbootCheckFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    const QString fastbootOutput = QString::fromLocal8Bit(fastbootProcess->readAllStandardOutput());
    const QString fastbootError = QString::fromLocal8Bit(fastbootProcess->readAllStandardError());
    FastbootProcessTrace::finish(fastbootProcess, fastbootError + fastbootOutput);
    // 如果已暂停监控，直接返回，避免与 fastboot 操作冲突
    if (manager->paused()) {
        phase = Phase::Idle;
        return;
    }
    if (!isCurrentProbe(fastbootProcess)) {
        phase = Phase::Idle;
        return;
    }

    const bool transportFailure = FastbootDiagnostics::isTransportFailure(fastbootError + fastbootOutput);
    if (transportFailure || exitStatus != QProcess::NormalExit || exitCode != 0) {
        if (transportFailure)
            manager->markFastbootInfoFault(manager->m_deviceSerial,
                FastbootDiagnostics::failureName(FastbootDiagnostics::classify(fastbootError + fastbootOutput)));
        // A failed enumeration cannot prove a disconnect. In particular it must
        // not clear a previous transport fault and silently permit new getvar.
        watchdog->stop();
        pendingAdbEntries.clear();
        fastbootMissStreak = 0;
        adbMissStreak = 0;
        phase = Phase::Idle;
        return;
    }

    if (pendingFastbootAdbRevision != adbListingRevision) {
        watchdog->stop();
        pendingAdbEntries.clear();
        pendingAdbValid = false;
        phase = Phase::Idle;
        trackingProbeTimer->start(0);
        return;
    }

    QVector<DeviceEntry> fastbootEntries;
    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
        fastbootEntries = parseFastbootEntries(fastbootOutput);
    }
    const QStringList fastbootSerials = operableSerials(fastbootEntries);
    const bool targetInFastboot = !manager->m_deviceSerial.isEmpty()
        && fastbootSerials.contains(manager->m_deviceSerial);
    const QVector<DeviceEntry> pendingAdb = pendingAdbEntries;
    const bool adbValid = pendingAdbValid;
    const QStringList pendingSerials = operableSerials(pendingAdb);
    pendingAdbEntries.clear();

    // fastboot 探测是本轮检测的最后一步，结束后停掉看门狗。
    watchdog->stop();
    // ADB 探测失败时，空的 Fastboot 列表也不能证明缓存设备已断开。
    if (!adbValid && !targetInFastboot
        && (manager->m_currentMode != None || fastbootSerials.isEmpty())) {
        fastbootMissStreak = 0;
        phase = Phase::Idle;
        return;
    }
    if (!targetInFastboot && adbValid && holdMissingAdbTarget(pendingAdb)) {
        phase = Phase::Idle;
        return;
    }
    // USB 枚举或并发 getvar 可能让单轮 devices 返回空。Fastboot 目标短暂缺席时
    // 保持原状态，连续确认后才切换，避免界面在连接/未连接之间闪烁。
    const bool targetMissingFromFastboot = manager->m_currentMode == Fastboot
        && !manager->m_deviceSerial.isEmpty() && !targetInFastboot
        && !pendingSerials.contains(manager->m_deviceSerial)
        && DeviceOperationLease::owner() == nullptr;
    if (targetMissingFromFastboot) {
        if (++fastbootMissStreak < kFastbootDisconnectConfirmations) {
            qCWarning(AppLogging::monitoring) << "Fastboot 暂未发现目标，保留状态:" << manager->m_deviceSerial
                       << "(" << fastbootMissStreak << "/"
                       << kFastbootDisconnectConfirmations << ")";
            phase = Phase::Idle;
            return;
        }
    }
    fastbootMissStreak = 0;
    adbMissStreak = 0;
    if (targetInFastboot || (!fastbootSerials.isEmpty() && pendingSerials.isEmpty())) {
        manager->setDetectedEntries(Fastboot, fastbootEntries);
    } else if (!pendingAdb.isEmpty()) {
        // 目标已离开 ADB 但尚未出现在 Fastboot：保留其余 ADB 设备等待下一轮，
        // 绝不把刷新结果当作可刷写的目标。
        manager->setDetectedEntries(pendingSerials.isEmpty() ? None : ADB, pendingAdb);
    } else {
        manager->setDetectedEntries(None, {});
    }
    if (manager->m_currentMode != None) manager->updatePolledDeviceInfo();

    phase = Phase::Idle;
}

void DeviceProbe::onFastbootCheckError(QProcess::ProcessError error)
{
    if (error != QProcess::FailedToStart) {
        return;
    }
    FastbootProcessTrace::finish(fastbootProcess, fastbootProcess->errorString(),
                        QStringLiteral("start-failed"));
    if (!isCurrentProbe(fastbootProcess)) {
        phase = Phase::Idle;
        return;
    }

    if (manager->paused()) {
        phase = Phase::Idle;
        return;
    }

    watchdog->stop();
    pendingAdbEntries.clear();
    // Failure to start the host tool provides no evidence of a disconnect.
    fastbootMissStreak = 0;
    adbMissStreak = 0;
    phase = Phase::Idle;
}

bool DeviceProbe::isCurrentProbe(QProcess *process) const
{
    return process
        && ProcessManager::registration(process).probeGeneration == generation;
}

bool DeviceProbe::stopProbeProcesses(const QString &reason, bool markTransportFault)
{
    bool released = true;
    for (QProcess *process : {adbProcess, fastbootProcess})
        ProcessManager::disconnectBusiness(process);
    for (QProcess *process : {adbProcess, fastbootProcess}) {
        const bool running = process->state() != QProcess::NotRunning;
        if (process == fastbootProcess && FastbootProcessTrace::isOpen(process)) {
            FastbootProcessTrace::finish(process, QString::fromLocal8Bit(
                process->readAllStandardError() + process->readAllStandardOutput()), reason);
            if (running && markTransportFault)
                manager->markFastbootInfoFault(manager->m_deviceSerial, QStringLiteral("enumeration-timeout"));
        }
        if (running) { process->kill(); released = false; }
    }
    return released;
}
