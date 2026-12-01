#include "device-adb-tracker.h"

#include <QByteArrayView>
#include <QHostAddress>
#include <QNetworkProxy>

#include <algorithm>

namespace {
constexpr int kFirstListingTimeoutMs = 750;
constexpr int kPartialListingTimeoutMs = 2000;
constexpr int kFirstRetryMs = 1000;
constexpr int kMaxRetryMs = 15000;
constexpr int kLengthDigits = 4;
constexpr int kMaxPayloadSize = 0xffff;
constexpr int kDefaultServerPort = 5037;
constexpr int kDefaultHostOnlyPort = 5555;
// The bundled adb CLI expects ADB server protocol version 41.
constexpr QByteArrayView kVersionResponse("OKAY00040029");

struct AdbEndpoint {
    QString host;
    int port = 0;
};

int decimalOrHexPort(const QString &text, bool *ok)
{
    const QString port = text.trimmed();
    const int base = port.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 16 : 10;
    return port.toInt(ok, base);
}

AdbEndpoint adbServerEndpoint()
{
    const auto loopback = QStringLiteral("127.0.0.1");
    QString spec = qEnvironmentVariable("ADB_SERVER_SOCKET");
    if (spec.isNull()) {
        // Match the CLI: a socket specification takes precedence over the legacy host and port.
        const QString configuredPort = qEnvironmentVariable("ANDROID_ADB_SERVER_PORT");
        int port = kDefaultServerPort;
        if (!configuredPort.isEmpty()) {
            bool ok = false;
            port = decimalOrHexPort(configuredPort, &ok);
            if (!ok || port <= 0 || port > 65535) return {};
        }
        const QString host = qEnvironmentVariable("ANDROID_ADB_SERVER_ADDRESS");
        if (host.isNull()) return {loopback, port};
        spec = QStringLiteral("tcp:%1:%2").arg(host).arg(port);
    }

    if (!spec.startsWith(QStringLiteral("tcp:"))) return {};
    const QString address = spec.mid(4);
    if (address.isEmpty()) return {};
    bool portOnly = false;
    const int localPort = decimalOrHexPort(address, &portOnly);
    if (portOnly) {
        if (localPort <= 0 || localPort > 65535) return {};
        return {loopback, localPort};
    }

    QString host = address;
    int port = kDefaultHostOnlyPort;
    const qsizetype colon = address.indexOf(QLatin1Char(':'));
    if (address.startsWith(QLatin1Char('['))) {
        const qsizetype close = address.indexOf(QStringLiteral("]:"));
        if (close < 2) return {};
        host = address.mid(1, close - 1);
        port = address.mid(close + 2).toInt();
    } else if (colon >= 0 && colon == address.lastIndexOf(QLatin1Char(':'))) {
        host = address.left(colon);
        port = address.mid(colon + 1).toInt();
    } else if (colon >= 0 && QHostAddress(host).protocol() != QAbstractSocket::IPv6Protocol) {
        return {};
    }
    if (host.isEmpty() || port <= 0 || port > 65535) return {};
    return {host == QStringLiteral("localhost") ? loopback : host, port};
}

int frameSize(const QByteArray &input)
{
    int size = 0;
    for (int index = 0; index < kLengthDigits; ++index) {
        const char digit = input.at(index);
        size *= 16;
        if (digit >= '0' && digit <= '9') size += digit - '0';
        else if (digit >= 'a' && digit <= 'f') size += digit - 'a' + 10;
        else if (digit >= 'A' && digit <= 'F') size += digit - 'A' + 10;
        else return -1;
    }
    return size;
}
}

DeviceAdbTracker::DeviceAdbTracker(QObject *parent)
    : QObject(parent), m_versionSocket(this), m_socket(this), m_timeout(this), m_retryTimer(this), m_nextRetryMs(kFirstRetryMs)
{
    m_versionSocket.setProxy(QNetworkProxy::NoProxy);
    m_versionSocket.setReadBufferSize(kVersionResponse.size());
    m_socket.setProxy(QNetworkProxy::NoProxy);
    m_socket.setReadBufferSize(kLengthDigits + kMaxPayloadSize);
    m_timeout.setSingleShot(true);
    m_retryTimer.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, &DeviceAdbTracker::reconnect);
    connect(&m_retryTimer, &QTimer::timeout, this, &DeviceAdbTracker::connectToServer);
    connect(&m_versionSocket, &QTcpSocket::connected, this, [this] {
        m_versionSocket.write("000chost:version");
    });
    connect(&m_versionSocket, &QTcpSocket::readyRead, this, &DeviceAdbTracker::onVersionReadyRead);
    connect(&m_versionSocket, &QTcpSocket::disconnected, this, [this] {
        if (m_state == State::CheckingVersion) reconnect();
    });
    connect(&m_versionSocket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        if (m_state == State::CheckingVersion && error != QAbstractSocket::RemoteHostClosedError) reconnect();
    });
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_socket.setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        m_socket.write("0014host:track-devices-l");
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, &DeviceAdbTracker::onReadyRead);
    connect(&m_socket, &QTcpSocket::disconnected, this, &DeviceAdbTracker::reconnect);
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        // Process any buffered data before the ensuing disconnected signal invalidates the listing.
        if (error != QAbstractSocket::RemoteHostClosedError) reconnect();
    });
}

void DeviceAdbTracker::start()
{
    if (m_state != State::Stopped) return;
    m_initialAttempt = true;
    connectToServer();
}

void DeviceAdbTracker::stop()
{
    m_state = State::Stopped;
    m_initialAttempt = false;
    m_retryTimer.stop();
    m_nextRetryMs = kFirstRetryMs;
    clearConnection();
}

bool DeviceAdbTracker::awaitingInitialListing() const
{
    return m_initialAttempt && (m_state == State::CheckingVersion || m_state == State::WaitingForStatus
        || m_state == State::ReceivingListings);
}

void DeviceAdbTracker::connectToServer()
{
    const AdbEndpoint endpoint = adbServerEndpoint();
    if (endpoint.port == 0) {
        m_state = State::Stopped;
        m_initialAttempt = false;
        return;
    }
    m_state = State::CheckingVersion;
    m_timeout.start(kFirstListingTimeoutMs);
    m_versionSocket.connectToHost(endpoint.host, static_cast<quint16>(endpoint.port));
}

void DeviceAdbTracker::onVersionReadyRead()
{
    if (m_state != State::CheckingVersion) return;
    const QByteArray response = m_versionSocket.peek(kVersionResponse.size());
    if (!kVersionResponse.startsWith(response)) {
        reconnect();
        return;
    }
    if (response.size() < kVersionResponse.size()) return;

    const QHostAddress address = m_versionSocket.peerAddress();
    const quint16 port = m_versionSocket.peerPort();
    m_state = State::WaitingForStatus;
    m_versionSocket.abort();
    m_socket.connectToHost(address, port);
}

void DeviceAdbTracker::onReadyRead()
{
    m_input.append(m_socket.readAll());
    if (m_state == State::WaitingForStatus) {
        if (m_input.size() < kLengthDigits) return;
        // A FAIL response (or an invalid status) leaves detection on the CLI fallback.
        if (!m_input.startsWith("OKAY")) {
            reconnect();
            return;
        }
        m_input.remove(0, kLengthDigits);
        m_state = State::ReceivingListings;
    }

    while (m_state == State::ReceivingListings && m_input.size() >= kLengthDigits) {
        const int size = frameSize(m_input);
        if (size < 0) {
            reconnect();
            return;
        }
        if (m_input.size() < kLengthDigits + size) break;
        const QByteArray listing = m_input.mid(kLengthDigits, size);
        m_input.remove(0, kLengthDigits + size);
        m_timeout.stop();
        m_initialAttempt = false;
        m_nextRetryMs = kFirstRetryMs;
        if (!m_available || m_listing != listing) {
            m_available = true;
            m_listing = listing;
            emit listingChanged();
        }
    }

    if (m_available && !m_input.isEmpty() && !m_timeout.isActive())
        m_timeout.start(kPartialListingTimeoutMs);
}

void DeviceAdbTracker::reconnect()
{
    if (m_state == State::Stopped || m_state == State::Retry) return;
    const bool notify = m_available || awaitingInitialListing();
    m_state = State::Retry;
    m_initialAttempt = false;
    clearConnection();
    m_retryTimer.start(m_nextRetryMs);
    m_nextRetryMs = std::min(m_nextRetryMs * 2, kMaxRetryMs);
    if (notify) emit listingChanged();
}

void DeviceAdbTracker::clearConnection()
{
    m_timeout.stop();
    m_available = false;
    m_input.clear();
    m_listing.clear();
    m_versionSocket.abort();
    m_socket.abort();
}
