#ifndef DEVICE_PROBE_H
#define DEVICE_PROBE_H

#include "devicemanager.h"
#include <functional>

QT_BEGIN_NAMESPACE
template <typename T> class QFutureWatcher;
QT_END_NAMESPACE
class DeviceAdbTracker;

// Owns enumeration and recovery; the coordinator applies target-selection policy.
class DeviceProbe final : public QObject {
public:
    using DeviceEntry = DeviceManager::DeviceEntry;
    static constexpr auto None = DeviceManager::None;
    static constexpr auto ADB = DeviceManager::ADB;
    static constexpr auto Fastboot = DeviceManager::Fastboot;
    enum class Phase { Idle, CheckingBeforeAdb, Adb, CheckingBeforeFastboot, Fastboot, Recovering };
    enum class Scope { AdbOnly, AdbAndFastboot };
    explicit DeviceProbe(DeviceManager *manager);
    ~DeviceProbe() override;
    bool active() const { return phase != Phase::Idle && phase != Phase::Recovering; }
    bool adbOnly() const { return scope == Scope::AdbOnly; }
    bool released() const;
    QVector<QPointer<QProcess>> processes() const;
    void prepareAdbTracking();
    void suspend();
    void stop();
    void checkDeviceStatus();
    void startProbe(QProcess *process, const QString &tool,
                    void (DeviceProbe::*onFinished)(int, QProcess::ExitStatus),
                    void (DeviceProbe::*onError)(QProcess::ProcessError), bool longListing = false);
    void onProbeWatchdog();
    void onProbeStuck();
    bool holdMissingAdbTarget(const QVector<DeviceEntry> &entries);
    void onAdbCheckFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void completeAdbProbe(bool success, const QString &output, const QString &diagnostics);
    void onAdbCheckError(QProcess::ProcessError error);
    void onFastbootCheckFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onFastbootCheckError(QProcess::ProcessError error);
    bool isCurrentProbe(QProcess *process) const;
    bool stopProbeProcesses(const QString &reason, bool markTransportFault = false);
    QTimer *pollTimer, *watchdog, *recoveryTimer;
    QProcess *adbProcess, *fastbootProcess;
    Phase phase = Phase::Idle;
    Scope scope = Scope::AdbAndFastboot;
    int recoveryAttempts = 0, fastbootMissStreak = 0, adbMissStreak = 0;
    quint64 generation = 0;
    QVector<DeviceEntry> pendingAdbEntries;
    bool pendingAdbValid = false;
private:
    friend class DeviceInformationTests;
    bool probeBlocked() const;
    void checkExternalFastboot(Phase checking, std::function<void()> proceed);
    void startAdbProbe();
    void completeAdbListing(bool success, const QString &output, const QString &diagnostics);
    DeviceAdbTracker *adbTracker;
    QTimer *trackingProbeTimer;
    quint64 adbListingRevision = 0;
    quint64 pendingFastbootAdbRevision = 0;
    QFutureWatcher<bool> *externalFastbootCheck = nullptr;
    DeviceManager *manager;
};
#endif
