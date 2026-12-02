#include "wirelessdiscovery.h"

#include <QNetworkDatagram>
#include <QVariant>
#include <QtEndian>

#include <algorithm>
#include <utility>

namespace {
const QString kService = QStringLiteral("_adb-tls-connect._tcp.local.");

quint16 word(const QByteArray &packet, int offset)
{
    return qFromBigEndian<quint16>(packet.constData() + offset);
}

void appendWord(QByteArray &packet, quint16 value)
{
    packet.append(char(value >> 8));
    packet.append(char(value & 0xff));
}

// DNS 压缩名可跨记录引用；同时限制跳转次数、标签长度和展开长度。
bool readName(const QByteArray &packet, int &offset, QString &name)
{
    int cursor = offset;
    int resume = -1;
    QByteArray expanded;
    for (int hops = 0; hops < 128; ++hops) {
        if (cursor < 0 || cursor >= packet.size()) return false;
        const quint8 size = quint8(packet.at(cursor++));
        if ((size & 0xc0) == 0xc0) {
            if (cursor >= packet.size()) return false;
            const int target = ((size & 0x3f) << 8) | quint8(packet.at(cursor++));
            if (target >= cursor - 2) return false;
            if (resume < 0) resume = cursor;
            cursor = target;
        } else if (!size) {
            offset = resume < 0 ? cursor : resume;
            name = QString::fromUtf8(expanded).toLower();
            return true;
        } else {
            if (size > 63 || cursor + size > packet.size() || expanded.size() + size + 1 > 254)
                return false;
            expanded.append(packet.constData() + cursor, size);
            expanded.append('.');
            cursor += size;
        }
    }
    return false;
}
}

WirelessDiscovery::WirelessDiscovery(QObject *parent) : QObject(parent)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        const QString result = services();
        stop();
        emit finished(result);
    });
    m_retry.setInterval(800);
    connect(&m_retry, &QTimer::timeout, this, [this] {
        refreshInterfaces();
        m_questions.clear();
        query(kService, 12);
        for (const Service &service : m_services)
            if (!m_addresses.contains(service.host)) query(service.host, 1);
    });
    connect(&m_socket, &QUdpSocket::readyRead, this, &WirelessDiscovery::receive);
}

void WirelessDiscovery::start()
{
    stop();
    m_services.clear();
    m_addresses.clear();
    m_questions.clear();
    m_active = true;
    // RFC 6762 的一次性查询：使用临时端口，由设备单播回复，无常驻 5353 监听。
    if (!m_socket.bind(QHostAddress::AnyIPv4, 0)) {
        m_timeout.start(0);
        return;
    }
    m_socket.setSocketOption(QAbstractSocket::MulticastTtlOption, 255);
    refreshInterfaces();
    query(kService, 12);
    m_retry.start();
    m_timeout.start(2600);
}

void WirelessDiscovery::stop()
{
    m_active = false;
    m_timeout.stop();
    m_retry.stop();
    m_socket.close();
    m_interfaces.clear();
}

QByteArray WirelessDiscovery::question(const QString &name, quint16 type)
{
    QByteArray packet(12, '\0');
    packet[5] = 1;
    for (const QString &label : name.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
        const QByteArray encoded = label.toUtf8();
        if (encoded.size() > 63) return {};
        packet.append(char(encoded.size()));
        packet.append(encoded);
    }
    packet.append('\0');
    appendWord(packet, type);
    appendWord(packet, 1);
    return packet;
}

void WirelessDiscovery::refreshInterfaces()
{
    // Share the eligible interfaces with follow-up queries until the next retry.
    m_interfaces = QNetworkInterface::allInterfaces();
    m_interfaces.removeIf([](const QNetworkInterface &network) {
        const auto flags = network.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || !(flags & QNetworkInterface::CanMulticast) || (flags & QNetworkInterface::IsLoopBack))
            return true;
        const auto entries = network.addressEntries();
        return std::none_of(entries.cbegin(), entries.cend(), [](const QNetworkAddressEntry &entry) {
            return entry.ip().protocol() == QAbstractSocket::IPv4Protocol;
        });
    });
}

void WirelessDiscovery::query(const QString &name, quint16 type)
{
    if (!m_active || m_socket.state() != QAbstractSocket::BoundState) return;
    const QString key = name + QString::number(type);
    if (type != 12 && m_questions.contains(key)) return;
    m_questions.insert(key);
    const QByteArray packet = question(name, type);
    if (packet.isEmpty()) return;
    for (const QNetworkInterface &network : std::as_const(m_interfaces)) {
        m_socket.setMulticastInterface(network);
        m_socket.writeDatagram(packet, QHostAddress(QStringLiteral("224.0.0.251")), 5353);
    }
}

void WirelessDiscovery::receive()
{
    while (m_active && m_socket.hasPendingDatagrams()) {
        const QNetworkDatagram datagram = m_socket.receiveDatagram(65535);
        if (datagram.senderPort() == 5353) consume(datagram.data());
    }
}

void WirelessDiscovery::consume(const QByteArray &packet)
{
    if (packet.size() < 12 || (word(packet, 2) & 0xf80f) != 0x8000) return;
    const int questions = word(packet, 4);
    const int records = word(packet, 6) + word(packet, 8) + word(packet, 10);
    if (questions > 128 || records > 512) return;
    int offset = 12;
    QString name;
    for (int i = 0; i < questions; ++i) {
        if (!readName(packet, offset, name) || offset + 4 > packet.size()) return;
        offset += 4;
    }
    // 先完整验证数据包，再更新缓存，避免使用截断包中的部分记录。
    struct Record { QString name; quint16 type; int start; int end; quint32 ttl; };
    QList<Record> parsed;
    for (int i = 0; i < records; ++i) {
        if (!readName(packet, offset, name) || offset + 10 > packet.size()) return;
        Record record{name, word(packet, offset), offset + 10,
                      offset + 10 + word(packet, offset + 8),
                      qFromBigEndian<quint32>(packet.constData() + offset + 4)};
        if (record.end > packet.size()) return;
        if ((word(packet, offset + 2) & 0x7fff) == 1) parsed.append(record);
        offset = record.end;
    }
    for (const Record &record : parsed) {
        if (!record.ttl) {
            if (record.type == 1) m_addresses.remove(record.name);
            if (record.type == 33) m_services.remove(record.name);
            continue;
        }
        int cursor = record.start;
        QString target;
        if (record.type == 12 && record.name == kService) {
            if (readName(packet, cursor, target) && cursor == record.end
                && target.endsWith(QLatin1Char('.') + kService)) query(target, 33);
        } else if (record.type == 33 && record.end - record.start >= 7
                   && record.name.endsWith(QLatin1Char('.') + kService)) {
            const quint16 port = word(packet, cursor + 4);
            cursor += 6;
            if (!port || !readName(packet, cursor, target) || cursor != record.end
                || !target.endsWith(QStringLiteral(".local."))) continue;
            Service service;
            service.host = target;
            service.port = port;
            m_services.insert(record.name, service);
            query(target, 1);
        } else if (record.type == 1 && record.end - record.start == 4) {
            const QHostAddress address(qFromBigEndian<quint32>(packet.constData() + cursor));
            if (!address.isNull() && !address.isLoopback() && !address.isMulticast())
                m_addresses.insert(record.name, address.toString());
        }
    }
}

QString WirelessDiscovery::services() const
{
    QStringList result;
    for (auto it = m_services.cbegin(); it != m_services.cend(); ++it) {
        const QString ip = m_addresses.value(it->host);
        if (!ip.isEmpty())
            result.append(it.key() + QStringLiteral(" _adb-tls-connect._tcp. ")
                          + ip + QLatin1Char(':') + QString::number(it->port));
    }
    result.sort();
    return result.join(QLatin1Char('\n'));
}
