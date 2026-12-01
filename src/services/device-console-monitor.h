#ifndef DEVICE_CONSOLE_MONITOR_H
#define DEVICE_CONSOLE_MONITOR_H

#include <QFuture>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>
class DeviceManager;

// The session and external command have independent lifetimes, represented together.
class DeviceConsoleMonitor final : public QObject {
public:
    enum class State { Idle, Session, ExternalCommand, SessionWithExternalCommand };
    explicit DeviceConsoleMonitor(DeviceManager *manager);
    ~DeviceConsoleMonitor() override;
    bool sessionActive() const { return state == State::Session || state == State::SessionWithExternalCommand; }
    bool externalPaused() const { return state == State::ExternalCommand || state == State::SessionWithExternalCommand; }
    bool beginConsoleSession(QObject *owner);
    void endConsoleSession(QObject *owner = nullptr);
    void onConsoleToolWatch();
    bool externalFastbootRunning() const;
    QFuture<bool> scanExternalFastboot() const;
    void stopWatching();
    State state = State::Idle;
    QTimer *watchTimer;
    QPointer<QObject> owner;
    QMetaObject::Connection destroyedConnection;
#ifdef ORANGE_DEVICE_POLL_MEASUREMENT
    mutable int processSnapshots = 0;
#endif
private:
    std::function<bool()> makeExternalFastbootScan() const;
    void setSession(bool active);
    void setExternal(bool active);
    DeviceManager *manager;
};
#endif
