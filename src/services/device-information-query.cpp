#include "../app/app-logging.h"
#include "device-console-monitor.h"
#include "device-probe.h"
#include "device-information-query.h"
#include "device-monitor-support.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "fastbootdiagnostics.h"
#include "fastboot-process-trace.h"
#include "resourceextractor.h"
#include "version.h"
#include <QRegularExpression>
#include <QHash>
#include <QtConcurrentRun>

using namespace DeviceMonitorSupport;

namespace {
constexpr int kInfoWatchdogFastbootMs = 25000;
constexpr int kInfoWatchdogAdbMs = 45000;
constexpr int kInfoEmptyRetryMs = 2000;
const QStringList kFastbootVariables = {"product", "current-slot", "unlocked"};

QString adbInfoScript()
{
    // 每段携带退出码；单项不支持或超时不能把错误文本当作属性值。
    return QStringLiteral(
        "echo __ORANGE_INFO_PROPS__; getprop; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_KERNEL__; uname -r; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_SELINUX__; getenforce; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_VERSION__; cat /proc/version; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
        "echo __ORANGE_INFO_CPU__; cat /proc/cpuinfo; printf '\\n__ORANGE_INFO_STATUS__%s\\n' \"$?\"\n"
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
                                      QStringLiteral("SELINUX"), QStringLiteral("VERSION"),
                                      QStringLiteral("CPU")}) {
                if (line == QStringLiteral("__ORANGE_INFO_") + key + QStringLiteral("__"))
                    section = key;
            }
        } else if (!section.isEmpty()) {
            lines.append(line);
        }
    }
    return sections;
}

using UnlockState = DeviceManager::UnlockState;

UnlockState adbUnlockState(const QHash<QString, QString> &props)
{
    const QString unlocked = props.value(QStringLiteral("ro.boot.unlocked"));
    if (unlocked == "1") return UnlockState::Unlocked;
    if (unlocked == "0") return UnlockState::Locked;
    const QString flashLocked = props.value(QStringLiteral("ro.boot.flash.locked"));
    if (flashLocked == "0") return UnlockState::Unlocked;
    if (flashLocked == "1") return UnlockState::Locked;
    return UnlockState::Unknown;
}

QString adbBuildDate(const QString &version)
{
    static const QRegularExpression datedBuild(QStringLiteral(R"(#[0-9]+[^\n]*[0-9]{2}:[0-9]{2}:[0-9]{2}[^\n]*[0-9]{4})"));
    const auto match = datedBuild.match(version);
    if (match.hasMatch()) return match.captured().trimmed();
    const auto marker = version.indexOf(QLatin1Char('#'));
    return marker < 0 ? version : version.mid(marker).section(QLatin1Char('\n'), 0, 0).trimmed();
}

QString adbCpuCode(const QString &cpuInfo, const QHash<QString, QString> &props)
{
    static const auto insensitive = QRegularExpression::CaseInsensitiveOption;
    static const QRegularExpression hardware(QStringLiteral(R"(^Hardware[^\n]*)"),
        insensitive | QRegularExpression::MultilineOption);
    static const QRegularExpression code(QStringLiteral(R"((?:SM|MT)[0-9]+)"), insensitive);
    const auto chip = code.match(hardware.match(cpuInfo).captured());
    if (chip.hasMatch()) return chip.captured().toUpper();
    for (const auto &key : {QStringLiteral("ro.product.board"), QStringLiteral("ro.board.platform"),
                            QStringLiteral("ro.hardware")}) {
        const QString value = props.value(key);
        if (!value.isEmpty()) return value;
    }
    return {};
}

UnlockState fastbootOemUnlockState(const QString &output)
{
    static const QRegularExpression field(QStringLiteral(R"(^(?:\(bootloader\)\s*)?Device unlocked:\s*(true|false)$)"));
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const auto match = field.match(line.trimmed());
        if (match.hasMatch()) return match.captured(1) == "true" ? UnlockState::Unlocked : UnlockState::Locked;
    }
    return UnlockState::Unknown;
}

}

DeviceInformationQuery::DeviceInformationQuery(DeviceManager *manager)
    : QObject(manager), manager(manager)
{
    process = ProcessManager::createProcess(this);
    ProcessManager::setRole(process, ProcessManager::Role::Monitor);
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    stepTimer = new QTimer(this); stepTimer->setSingleShot(true); stepTimer->setInterval(5000);
    watchdog = new QTimer(this); watchdog->setSingleShot(true);
    connect(watchdog, &QTimer::timeout, this, &DeviceInformationQuery::onInfoWatchdog);
}

DeviceInformationQuery::~DeviceInformationQuery()
{
    stepTimer->stop(); watchdog->stop();
    AsyncProcess::dispose(process);
}

QVector<QPointer<QProcess>> DeviceInformationQuery::processes() const
{
    return {process};
}

bool DeviceInformationQuery::released() const
{
    return process->state() == QProcess::NotRunning;
}

void DeviceInformationQuery::suspend()
{
    ++generation;
    if (state == State::CheckingExternalFastboot || state == State::ParsingAdb) state = State::Idle;
    stepTimer->stop(); watchdog->stop();
    disconnect(stepTimer, nullptr, this, nullptr);
    ProcessManager::disconnectBusiness(process);
}

void DeviceInformationQuery::complete()
{
    watchdog->stop();
    state = State::Idle;
    refreshClock.start();
}

bool DeviceInformationQuery::cancelInfoQuery()
{
    suspend();
    state = State::Idle;
    waitingForFastbootResponse = false;
    const bool stillConnected = mode == Fastboot && manager->m_currentMode == Fastboot
        && manager->m_deviceSerials.contains(serial);
    if (FastbootProcessTrace::isOpen(process)) {
        const QString output = QString::fromLocal8Bit(process->readAllStandardError() + process->readAllStandardOutput());
        FastbootProcessTrace::finish(process, output, QStringLiteral("query-cancelled"));
    }
    // Retire results from a hidden window or old selection without interrupting its USB transaction.
    if (!stillConnected && !released()) process->kill();
    return released();
}

void DeviceInformationQuery::publishDetailsFallback()
{
    watchdog->stop();
    state = State::Idle;
    refreshClock.start();
    if (manager->m_snapshot.ready) return;
    manager->publishSnapshot(pendingSnapshot);
}

void DeviceInformationQuery::publishUnknownDetailsFallback()
{
    if (manager->m_currentMode == None || active() || manager->m_snapshot.ready) return;
    pendingSnapshot = {};
    publishDetailsFallback();
}

void DeviceInformationQuery::onInfoWatchdog()
{
    if (!active()) return;
    if (mode == ADB) {
        if (state == State::Querying) finishAdbStep();
        return;
    }
    // A slow bootloader can still own the USB transaction. Let this batch finish.
    // Resume connection enumeration so a physically removed device can be retired.
    waitingForFastbootResponse = true;
    manager->setDetectionWarning(QStringLiteral("正在等待 Fastboot 设备信息响应"));
}

bool DeviceInformationQuery::isCurrentInfoQuery(quint64 generation, QProcess *process, int step) const
{
    return active() && !manager->paused()
           && generation == this->generation && process == this->process && step == this->step
           && manager->m_currentMode == mode && manager->m_deviceSerial == serial;
}

void DeviceInformationQuery::updatePolledDeviceInfo()
{
    const auto &snapshot = manager->m_snapshot;
    if (refreshClock.isValid()) {
        // An explicit refresh or a new connection invalidates the clock. Keep normal
        // connectivity polls cheap once the target has supplied its ADB identity.
        const bool cachedAdbIdentity = snapshot.ready && snapshot.mode == ADB
            && (!snapshot.model.isEmpty() || !snapshot.codename.isEmpty() || !snapshot.androidVersion.isEmpty());
        if (cachedAdbIdentity && manager->m_periodicAdbDetailsRefCount == 0) return;
        const int interval = snapshot.ready ? DEVICE_INFO_REFRESH_INTERVAL : kInfoEmptyRetryMs;
        if (refreshClock.elapsed() < interval) return;
    }
    updateDeviceInfo();
}

bool DeviceInformationQuery::canUpdateDeviceInfo() const
{
    if (manager->paused() || manager->draining() || manager->m_currentMode == None) return false;
    if (manager->m_currentMode == Fastboot
        && ((manager->consoleSessionActive() && manager->m_snapshot.ready)
            || manager->m_faultedFastbootSerials.contains(manager->m_deviceSerial)
            || (manager->m_fullModeRefCount == 0 && manager->hasMonitoringRequests()))) return false;
    // Fastboot 探测仍在进行时推迟查询，避免与 devices 并发；下一轮探测结束会补查。
    if (manager->m_currentMode == Fastboot
        && (manager->m_probe->adbProcess->state() != QProcess::NotRunning
            || manager->m_probe->fastbootProcess->state() != QProcess::NotRunning)) {
        return false;
    }
    // Polling checks connectivity, but must not interrupt a slow property query.
    if (state == State::CheckingExternalFastboot || state == State::WaitingForPrevious) return false;
    return !active() || mode != manager->m_currentMode || serial != manager->m_deviceSerial;
}

void DeviceInformationQuery::updateDeviceInfo()
{
    if (!canUpdateDeviceInfo()) return;
    state = State::CheckingExternalFastboot;
    // A superseded scan may still be running. Its completion will start the
    // latest request, so repeated target changes never queue multiple scans.
    if (externalFastbootCheck) return;

    auto *watcher = new QFutureWatcher<bool>(this);
    externalFastbootCheck = watcher;
    const auto scanGeneration = generation;
    const auto requestedMode = manager->m_currentMode;
    const auto requestedSerial = manager->m_deviceSerial;
    connect(watcher, &QFutureWatcher<bool>::finished, this,
            [this, watcher, scanGeneration, requestedMode, requestedSerial] {
        const bool externalRunning = watcher->result();
        externalFastbootCheck = nullptr;
        watcher->deleteLater();
        if (state != State::CheckingExternalFastboot) return;
        state = State::Idle;
        if (scanGeneration != generation) {
            updateDeviceInfo();
            return;
        }
        if (!externalRunning && manager->m_currentMode == requestedMode
            && manager->m_deviceSerial == requestedSerial && canUpdateDeviceInfo()) {
            startInfoQuery();
        }
    });
    watcher->setFuture(manager->m_console->scanExternalFastboot());
}

void DeviceInformationQuery::startInfoQuery()
{
    pendingSnapshot = {};
    // 新查询开始前确保旧 getvar 已退出；否则宁可推迟，也不叠加 USB 命令。
    if (!cancelInfoQuery()) {
        const quint64 generation = this->generation;
        state = State::WaitingForPrevious;
        AsyncProcess::waitForStopped(processes(), this, -1, [this, generation](bool ready) {
            if (generation != this->generation) return;
            state = State::Idle;
            if (ready) updateDeviceInfo();
            else publishDetailsFallback();
        });
        return;
    }
    state = State::Querying;
    mode = manager->m_currentMode;
    serial = manager->m_deviceSerial;
    watchdog->start(environmentTimeout("ORANGE_DEVICE_INFO_TIMEOUT_MS",
        manager->m_currentMode == Fastboot ? kInfoWatchdogFastbootMs : kInfoWatchdogAdbMs));
    if (mode == Fastboot) startFastbootBatch();
    else startInfoStep(0);
}

void DeviceInformationQuery::startInfoStep(int step)
{
    if (!active()) return;
    if (manager->paused() || manager->m_currentMode != mode || manager->m_deviceSerial != serial) {
        // 模式/目标已变化：不能让 active 标志永久挡住后续查询。
        state = State::Idle;
        stepTimer->stop();
        watchdog->stop();
        return;
    }
    this->step = step;
    ProcessManager::disconnectBusiness(this->process);
    if (this->process->state() != QProcess::NotRunning) {
        state = State::WaitingForPrevious;
        const quint64 generation = this->generation;
        this->process->kill();
        AsyncProcess::waitForStopped({this->process}, this, 1000, [this, generation, step](bool ready) {
            if (generation != this->generation || manager->paused()) return;
            if (ready) startInfoStep(step);
            else publishDetailsFallback();
        });
        return;
    }
    state = State::Querying;
    this->process->deleteLater();
    QProcess *process = ProcessManager::createProcess(this);
    this->process = process;
    ProcessManager::setRole(process, ProcessManager::Role::Monitor);
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    const quint64 generation = this->generation;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation, step] {
        if (!isCurrentInfoQuery(generation, process, step)) return;
        finishAdbStep();
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process, generation, step](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && isCurrentInfoQuery(generation, process, step)) {
            finishAdbStep();
        }
    });
    disconnect(stepTimer, nullptr, this, nullptr);
    connect(stepTimer, &QTimer::timeout, this, [this, process, generation, step]() {
        if (!isCurrentInfoQuery(generation, process, step)) return;
        finishAdbStep();
    });
    QStringList arguments;
    if (!serial.isEmpty()) arguments << "-s" << serial;
    arguments << "shell" << adbInfoScript();
    stepTimer->start();
    process->start(ResourceExtractor::getAdbPath(), arguments);
}

void DeviceInformationQuery::finishAdbStep()
{
    watchdog->stop();
    stepTimer->stop();
    disconnect(stepTimer, nullptr, this, nullptr);
    ProcessManager::disconnectBusiness(process);
    if (process->state() != QProcess::NotRunning) {
        state = State::WaitingForPrevious;
        const quint64 generation = this->generation;
        process->kill();
        AsyncProcess::waitForStopped({process}, this, 1000,
            [this, generation](bool ready) {
                if (generation != this->generation || manager->paused()) return;
                if (ready) finishAdbStep();
                else publishDetailsFallback();
            });
        return;
    }
    state = State::ParsingAdb;
    const quint64 queryGeneration = generation;
    auto *watcher = new QFutureWatcher<DeviceSnapshot>(this);
    connect(watcher, &QFutureWatcher<DeviceSnapshot>::finished, this, [this, watcher, queryGeneration] {
        watcher->deleteLater();
        if (queryGeneration != generation || state != State::ParsingAdb || manager->paused()
            || manager->m_currentMode != ADB || manager->m_deviceSerial != serial) return;
        manager->publishSnapshot(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(&DeviceInformationQuery::parseAdbSnapshot,
                                         process->readAllStandardOutput(), serial));
}

void DeviceInformationQuery::startFastbootBatch()
{
    QStringList args{"-s", serial};
    for (const auto &variable : kFastbootVariables) args << "getvar" << variable;
    // Fastboot's OEM command consumes all remaining arguments.
    args << "oem" << "device-info";
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    FastbootProcessTrace::begin(process, QStringLiteral("device-information"), serial, args);
    const quint64 batchGeneration = generation;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
        [this, batchGeneration](int code, QProcess::ExitStatus status) {
            finishFastbootBatch(batchGeneration, status, code);
        });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
        [this, batchGeneration](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) finishFastbootBatch(batchGeneration, QProcess::CrashExit, -1);
        });
    process->start(ResourceExtractor::getFastbootPath(), args);
}

void DeviceInformationQuery::finishFastbootBatch(quint64 batchGeneration, QProcess::ExitStatus status, int exitCode)
{
    if (batchGeneration != generation || !active() || manager->paused()) return;
    ProcessManager::disconnectBusiness(process);
    const QString output = QString::fromLocal8Bit(process->readAllStandardError() + '\n' + process->readAllStandardOutput());
    FastbootProcessTrace::finish(process, output);
    const bool transportFailure = FastbootDiagnostics::isTransportFailure(output);
    if (transportFailure)
        manager->markFastbootInfoFault(serial, FastbootDiagnostics::failureName(FastbootDiagnostics::classify(output)));
    if (waitingForFastbootResponse) {
        waitingForFastbootResponse = false;
        manager->setDetectionWarning({});
        if (batchGeneration != generation) return;
    }
    // The final OEM command can fail after successful getvars.
    if (status == QProcess::NormalExit) applyFastbootValues(output, exitCode == 0 && !transportFailure);
    if (manager->m_faultedFastbootSerials.contains(serial)) publishDetailsFallback();
    else manager->publishSnapshot(pendingSnapshot);
}

void DeviceInformationQuery::applyFastbootValues(const QString &output, bool oemSucceeded)
{
    static const QRegularExpression field(QStringLiteral(R"(^(?:\(bootloader\)\s*)?(product|current-slot|unlocked):\s*(.*)$)"));
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const auto match = field.match(line.trimmed());
        if (!match.hasMatch()) continue;
        const auto key = match.capturedView(1);
        const auto value = match.capturedView(2).trimmed();
        if (key == "product") pendingSnapshot.codename = value.toString();
        else if (key == "current-slot") {
            if (value == "a") pendingSnapshot.slot = Slot::A;
            else if (value == "b") pendingSnapshot.slot = Slot::B;
        } else {
            if (value == "yes") pendingSnapshot.unlockState = UnlockState::Unlocked;
            else if (value == "no") pendingSnapshot.unlockState = UnlockState::Locked;
        }
    }
    if (oemSucceeded) {
        const auto unlock = fastbootOemUnlockState(output);
        if (unlock != UnlockState::Unknown) pendingSnapshot.unlockState = unlock;
    }
}

DeviceInformationQuery::DeviceSnapshot DeviceInformationQuery::parseAdbSnapshot(const QByteArray &output,
                                                                                const QString &serial)
{
    const auto sections = adbInfoSections(QString::fromLocal8Bit(output));
    QHash<QString, QString> props;
    static const QRegularExpression propertyLine(QStringLiteral("^\\[([^\\]]+)\\]: \\[(.*)\\]$"));
    for (const QString &line : sections.value(QStringLiteral("PROPS")).split(QLatin1Char('\n'))) {
        const auto match = propertyLine.match(line);
        if (match.hasMatch()) props.insert(match.captured(1), match.captured(2).trimmed());
    }
    const auto singleValue = [&sections](const QString &key) {
        const QString value = sections.value(key);
        return value.contains(QLatin1Char('\n')) ? QString() : value;
    };
    DeviceSnapshot snapshot;
    snapshot.serial = serial;
    snapshot.model = props.value(QStringLiteral("ro.product.model"));
    snapshot.codename = props.value(QStringLiteral("ro.product.device"));
    snapshot.androidVersion = props.value(QStringLiteral("ro.build.version.release"));
    if (!snapshot.codename.isEmpty()) {
        const auto key = snapshot.codename.front().isUpper() ? "ro.build.display.id" : "ro.build.version.incremental";
        snapshot.versionInfo = props.value(QLatin1String(key));
    }
    snapshot.unlockState = adbUnlockState(props);
    const QString slot = props.value(QStringLiteral("ro.boot.slot_suffix"));
    if (slot == "_a") snapshot.slot = Slot::A;
    else if (slot == "_b") snapshot.slot = Slot::B;
    snapshot.kernelVersion = singleValue(QStringLiteral("KERNEL"));
    const QString selinux = singleValue(QStringLiteral("SELINUX"));
    for (const QString &status : {QStringLiteral("Enforcing"), QStringLiteral("Permissive"), QStringLiteral("Disabled")}) {
        if (selinux.compare(status, Qt::CaseInsensitive) == 0) snapshot.selinux = status;
    }
    snapshot.buildDate = adbBuildDate(sections.value(QStringLiteral("VERSION")));
    snapshot.cpu = adbCpuCode(sections.value(QStringLiteral("CPU")), props);
    return snapshot;
}
