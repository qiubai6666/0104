#include "../app/app-logging.h"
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
    for (const auto &child : processes()) AsyncProcess::dispose(child);
}

QVector<QPointer<QProcess>> DeviceInformationQuery::processes() const
{
    QVector<QPointer<QProcess>> children{process};
    for (auto *child : extraProcesses) children.append(child);
    return children;
}

bool DeviceInformationQuery::released() const
{
    for (const auto &child : processes())
        if (child->state() != QProcess::NotRunning) return false;
    return true;
}

void DeviceInformationQuery::suspend()
{
    ++generation;
    stepTimer->stop(); watchdog->stop();
    disconnect(stepTimer, nullptr, this, nullptr);
    for (const auto &child : processes()) ProcessManager::disconnectBusiness(child);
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
    for (const auto &child : processes()) {
        if (FastbootProcessTrace::isOpen(child)) {
            const QString output = QString::fromLocal8Bit(child->readAllStandardError() + child->readAllStandardOutput());
            FastbootProcessTrace::finish(child, output, QStringLiteral("query-cancelled"));
        }
        // Retire results from a hidden window or old selection without interrupting its USB transaction.
        if (!stillConnected && child->state() != QProcess::NotRunning) child->kill();
    }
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
        finishInfoStep(false, QString());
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
    // Connectivity still polls every second. Reuse a completed information
    // snapshot so an idle connected device does not repeat property queries
    // on each tick. Empty details retry sooner so a transient failure does not
    // leave the card on “获取中…” for a full refresh interval.
    const int interval = !manager->m_snapshot.ready ? kInfoEmptyRetryMs : DEVICE_INFO_REFRESH_INTERVAL;
    if (refreshClock.isValid() && refreshClock.elapsed() < interval) return;
    updateDeviceInfo();
}

void DeviceInformationQuery::updateDeviceInfo()
{
    if (manager->paused() || manager->draining() || manager->m_currentMode == None) return;
    if (manager->m_currentMode == Fastboot
        && ((manager->consoleSessionActive() && manager->m_snapshot.ready)
            || manager->m_faultedFastbootSerials.contains(manager->m_deviceSerial)
            || (manager->m_fullModeRefCount == 0 && manager->hasMonitoringRequests()))) return;
    // 所有外部 fastboot 都应让路，不依赖是否从本应用打开 CMD。
    if (manager->externalFastbootRunning()) return;
    // Fastboot 探测仍在进行时推迟查询，避免与 devices 并发；下一轮探测结束会补查。
    if (manager->m_currentMode == Fastboot
        && (manager->m_probe->adbProcess->state() != QProcess::NotRunning
            || manager->m_probe->fastbootProcess->state() != QProcess::NotRunning)) {
        return;
    }
    // Polling checks connectivity, but must not interrupt a slow property query.
    if (active() && mode == manager->m_currentMode && serial == manager->m_deviceSerial) return;
    if (state == State::WaitingForPrevious) return;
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
            [this, process, generation, step](int code, QProcess::ExitStatus status) {
        if (!isCurrentInfoQuery(generation, process, step)) return;
        const bool success = status == QProcess::NormalExit && code == 0;
        const QString output = QString::fromLocal8Bit(process->readAllStandardOutput());
        finishInfoStep(success, output);
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process, generation, step](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && isCurrentInfoQuery(generation, process, step)) {
            finishInfoStep(false, QString());
        }
    });
    disconnect(stepTimer, nullptr, this, nullptr);
    connect(stepTimer, &QTimer::timeout, this, [this, process, generation, step]() {
        if (!isCurrentInfoQuery(generation, process, step)) return;
        finishInfoStep(false, QString());
    });
    QStringList arguments;
    if (!serial.isEmpty()) arguments << "-s" << serial;
    arguments << "shell" << adbInfoScript();
    stepTimer->start();
    process->start(ResourceExtractor::getAdbPath(), arguments);
}

void DeviceInformationQuery::finishInfoStep(bool success, const QString &output)
{
    stepTimer->stop();
    disconnect(stepTimer, nullptr, this, nullptr);
    ProcessManager::disconnectBusiness(process);
    if (process->state() != QProcess::NotRunning) {
        state = State::WaitingForPrevious;
        const quint64 generation = this->generation;
        process->kill();
        AsyncProcess::waitForStopped({process}, this, 1000,
            [this, generation, success, output](bool ready) {
                if (generation != this->generation || manager->paused()) return;
                if (ready) finishInfoStep(success, output);
                else publishDetailsFallback();
            });
        return;
    }
    finishAdbInfoQuery(output + QString::fromLocal8Bit(process->readAllStandardOutput()));
}

void DeviceInformationQuery::startFastbootBatch()
{
    const int count = kFastbootVariables.size() + 1;
    while (extraProcesses.size() + 1 < count) {
        auto *child = ProcessManager::createProcess(this);
        ProcessManager::setRole(child, ProcessManager::Role::Monitor);
        extraProcesses.append(child);
    }
    batchResults = QStringList(count, QString());
    outstanding = count;
    const auto children = processes();
    const quint64 batchGeneration = generation;
    for (int index = 0; index < count; ++index) {
        QProcess *child = children.at(index);
        child->setWorkingDirectory(ResourceExtractor::getResourcePath());
        QStringList args{"-s", serial};
        if (index < kFastbootVariables.size()) args << "getvar" << kFastbootVariables.at(index);
        else args << "oem" << "device-info";
        FastbootProcessTrace::begin(child, QStringLiteral("device-information"), serial, args);
        const auto collect = [this, index, child, batchGeneration](bool ok) {
            collectFastbootResult(index, child, batchGeneration, ok);
        };
        ProcessManager::connectBusiness(child, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [collect](int code, QProcess::ExitStatus status) { collect(code == 0 && status == QProcess::NormalExit); });
        ProcessManager::connectBusiness(child, &QProcess::errorOccurred, this, [collect](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) collect(false);
        });
        child->start(ResourceExtractor::getFastbootPath(), args);
    }
}

void DeviceInformationQuery::collectFastbootResult(int index, QProcess *child, quint64 batchGeneration, bool success)
{
    if (batchGeneration != generation || !active() || manager->paused()) return;
    ProcessManager::disconnectBusiness(child);
    const QString output = QString::fromLocal8Bit(child->readAllStandardError() + '\n' + child->readAllStandardOutput());
    FastbootProcessTrace::finish(child, output);
    if (FastbootDiagnostics::isTransportFailure(output)) {
        manager->markFastbootInfoFault(serial, FastbootDiagnostics::failureName(FastbootDiagnostics::classify(output)));
    } else if (success) {
        batchResults[index] = output;
    }
    if (--outstanding != 0) return;
    if (waitingForFastbootResponse) {
        waitingForFastbootResponse = false;
        manager->setDetectionWarning({});
        if (batchGeneration != generation) return;
    }
    // Apply in a fixed order so a valid OEM response always takes precedence.
    for (int i = 0; i < batchResults.size(); ++i) applyFastbootValue(i, batchResults.at(i));
    if (manager->m_faultedFastbootSerials.contains(serial)) publishDetailsFallback();
    else manager->publishSnapshot(pendingSnapshot);
}

void DeviceInformationQuery::applyFastbootValue(int step, const QString &output)
{
    if (step == kFastbootVariables.size()) {
        // Prefer a successful OEM response over getvar unlocked.
        const auto unlock = fastbootOemUnlockState(output);
        if (unlock != UnlockState::Unknown) pendingSnapshot.unlockState = unlock;
        return;
    }
    const QRegularExpression field("^(?:\\(bootloader\\)\\s*)?" + kFastbootVariables.at(step) + ":\\s*(.*)$");
    for (const QString &line : output.split('\n')) {
        const auto match = field.match(line.trimmed());
        if (!match.hasMatch()) continue;
        const QString value = match.captured(1).trimmed();
        if (step == 0) pendingSnapshot.codename = value;
        else if (step == 1) {
            if (value == "a") pendingSnapshot.slot = Slot::A;
            else if (value == "b") pendingSnapshot.slot = Slot::B;
        } else if (step == 2) {
            if (value == "yes") pendingSnapshot.unlockState = UnlockState::Unlocked;
            else if (value == "no") pendingSnapshot.unlockState = UnlockState::Locked;
        }
        break;
    }
}

void DeviceInformationQuery::finishAdbInfoQuery(const QString &output)
{
    const auto sections = adbInfoSections(output);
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
    pendingSnapshot.serial = serial;
    pendingSnapshot.model = props.value(QStringLiteral("ro.product.model"));
    pendingSnapshot.codename = props.value(QStringLiteral("ro.product.device"));
    pendingSnapshot.androidVersion = props.value(QStringLiteral("ro.build.version.release"));
    if (!pendingSnapshot.codename.isEmpty()) {
        const auto key = pendingSnapshot.codename.front().isUpper() ? "ro.build.display.id" : "ro.build.version.incremental";
        pendingSnapshot.versionInfo = props.value(QLatin1String(key));
    }
    pendingSnapshot.unlockState = adbUnlockState(props);
    const QString slot = props.value(QStringLiteral("ro.boot.slot_suffix"));
    if (slot == "_a") pendingSnapshot.slot = Slot::A;
    else if (slot == "_b") pendingSnapshot.slot = Slot::B;
    pendingSnapshot.kernelVersion = singleValue(QStringLiteral("KERNEL"));
    const QString selinux = singleValue(QStringLiteral("SELINUX"));
    for (const QString &status : {QStringLiteral("Enforcing"), QStringLiteral("Permissive"), QStringLiteral("Disabled")}) {
        if (selinux.compare(status, Qt::CaseInsensitive) == 0) pendingSnapshot.selinux = status;
    }
    pendingSnapshot.buildDate = adbBuildDate(sections.value(QStringLiteral("VERSION")));
    pendingSnapshot.cpu = adbCpuCode(sections.value(QStringLiteral("CPU")), props);
    manager->publishSnapshot(pendingSnapshot);
}
