#ifndef DEVICE_INFORMATION_QUERY_H
#define DEVICE_INFORMATION_QUERY_H

#include "devicemanager.h"
#include <QFutureWatcher>

// A target-bound information chain with one owner for its timers and child processes.
class DeviceInformationQuery final : public QObject {
public:
    using DeviceMode = DeviceManager::DeviceMode;
    using DeviceSnapshot = DeviceManager::DeviceSnapshot;
    using Slot = DeviceManager::Slot;
    using UnlockState = DeviceManager::UnlockState;
    static constexpr auto None = DeviceManager::None;
    static constexpr auto ADB = DeviceManager::ADB;
    static constexpr auto Fastboot = DeviceManager::Fastboot;
    enum class State { Idle, CheckingExternalFastboot, WaitingForPrevious, Querying, ParsingAdb };
    explicit DeviceInformationQuery(DeviceManager *manager);
    ~DeviceInformationQuery() override;
    bool active() const { return state != State::Idle; }
    bool released() const;
    QVector<QPointer<QProcess>> processes() const;
    bool waitingForFastbootResponse = false;
    void suspend();
    void complete();
    bool cancelInfoQuery();
    void publishDetailsFallback();
    void publishUnknownDetailsFallback();
    void onInfoWatchdog();
    bool isCurrentInfoQuery(quint64 generation, QProcess *process, int step) const;
    void updatePolledDeviceInfo();
    void updateDeviceInfo();
    void startInfoStep(int step);
    QProcess *process;
    QTimer *stepTimer, *watchdog;
    QElapsedTimer refreshClock;
    State state = State::Idle;
    quint64 generation = 0;
    DeviceMode mode = None;
    QString serial;
    int step = 0;
    DeviceSnapshot pendingSnapshot;
private:
    bool canUpdateDeviceInfo() const;
    void startInfoQuery();
    void finishAdbStep();
    static DeviceSnapshot parseAdbSnapshot(const QByteArray &output, const QString &serial);
    void startFastbootBatch();
    void finishFastbootBatch(quint64 batchGeneration, QProcess::ExitStatus status, int exitCode);
    void applyFastbootValues(const QString &output, bool oemSucceeded);
    DeviceManager *manager;
    QFutureWatcher<bool> *externalFastbootCheck = nullptr;
};
#endif
