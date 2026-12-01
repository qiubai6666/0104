#ifndef DEVICE_ADB_TRACKER_H
#define DEVICE_ADB_TRACKER_H

#include <QByteArray>
#include <QTcpSocket>
#include <QTimer>

class DeviceAdbTracker final : public QObject {
    Q_OBJECT
public:
    explicit DeviceAdbTracker(QObject *parent = nullptr);
    void start();
    void stop();
    bool available() const { return m_available; }
    bool awaitingInitialListing() const;
    const QByteArray &listing() const { return m_listing; }

signals:
    void listingChanged();

private:
    enum class State { Stopped, CheckingVersion, WaitingForStatus, ReceivingListings, Retry };

    void connectToServer();
    void onVersionReadyRead();
    void onReadyRead();
    void reconnect();
    void clearConnection();

    State m_state = State::Stopped;
    QTcpSocket m_versionSocket;
    QTcpSocket m_socket;
    QTimer m_timeout;
    QTimer m_retryTimer;
    int m_nextRetryMs;
    bool m_initialAttempt = false;
    bool m_available = false;
    QByteArray m_input;
    QByteArray m_listing;
};

#endif
