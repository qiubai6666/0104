#ifndef DEVICE_INFORMATION_QUERY_H
#define DEVICE_INFORMATION_QUERY_H

#include "devicemanager.h"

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
    enum class State { Idle, WaitingForPrevious, Querying };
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
    void finishInfoStep(bool success, const QString &output);
    void finishAdbInfoQuery(const QString &output);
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
    void startFastbootBatch();
    void collectFastbootResult(int index, QProcess *child, quint64 batchGeneration, bool success);
    void applyFastbootValue(int index, const QString &output);
    QVector<QProcess *> extraProcesses;
    QStringList batchResults;
    int outstanding = 0;
    DeviceManager *manager;
};
#endif
