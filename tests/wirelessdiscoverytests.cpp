#include "wirelessdiscovery.h"
#include <QtTest>

namespace {
void appendWord(QByteArray &data, quint16 value)
{
    data.append(char(value >> 8));
    data.append(char(value));
}
QByteArray name(const QByteArray &value)
{
    QByteArray result;
    for (const QByteArray &label : value.split('.')) {
        if (label.isEmpty()) continue;
        result.append(char(label.size()));
        result.append(label);
    }
    result.append('\0');
    return result;
}
QByteArray record(const QByteArray &owner, quint16 type, const QByteArray &data, quint16 ttl = 120)
{
    QByteArray result = owner;
    appendWord(result, type);
    appendWord(result, 0x8001); // cache flush bit is valid for SRV/A
    appendWord(result, 0);
    appendWord(result, ttl);
    appendWord(result, quint16(data.size()));
    result.append(data);
    return result;
}
QByteArray response(const QList<QByteArray> &records)
{
    QByteArray result = QByteArray::fromHex("000084000000000000000000");
    result[7] = char(records.size());
    for (const QByteArray &entry : records) result.append(entry);
    return result;
}
const QByteArray service = "_adb-tls-connect._tcp.local.";
const QByteArray instance = "adb-test." + service;
const QByteArray host = "phone.local.";
QByteArray srv(const QByteArray &target = name(host))
{
    QByteArray result(4, '\0');
    appendWord(result, 37099);
    result.append(target);
    return result;
}
}

// 仅向解析器注入 DNS 数据；所有测试均不绑定网络端口、不访问真实局域网。
class WirelessDiscoveryTests : public QObject
{
    Q_OBJECT
private slots:
    void constructionAndStopDoNotOpenNetwork()
    {
        WirelessDiscovery discovery;
        QVERIFY(!discovery.isActive());
        QCOMPARE(discovery.m_socket.state(), QAbstractSocket::UnconnectedState);
        discovery.stop();
        QCOMPARE(discovery.m_socket.localPort(), 0);
        QVERIFY(!discovery.m_timeout.isActive());
        QVERIFY(!discovery.m_retry.isActive());
    }
    void queryUsesLegacyUnicastReplyPort()
    {
        QCOMPARE(WirelessDiscovery::question(QString::fromLatin1(service), 12),
                 QByteArray::fromHex("000000000001000000000000") + name(service)
                     + QByteArray::fromHex("000c0001"));
    }
    void resolvesSplitAndReorderedRecords()
    {
        WirelessDiscovery discovery;
        discovery.consume(response({record(name(host), 1, QByteArray::fromHex("c0a80117"))}));
        QVERIFY(discovery.services().isEmpty());
        discovery.consume(response({record(name(instance), 33, srv())}));
        QCOMPARE(discovery.services(),
                 QStringLiteral("adb-test._adb-tls-connect._tcp.local. _adb-tls-connect._tcp. 192.168.1.23:37099"));
    }
    void resolvesCompressedNamesInAdditionalRecords()
    {
        WirelessDiscovery discovery;
        // PTR owner starts at 12. PTR rdata contains adb-test + pointer back to 12.
        const QByteArray ptrTarget = QByteArray::fromHex("086164622d74657374c00c");
        const QByteArray ptr = record(name(service), 12, ptrTarget);
        const int instanceOffset = 12 + name(service).size() + 10;
        QByteArray compressedInstance;
        appendWord(compressedInstance, quint16(0xc000 | instanceOffset));
        QByteArray packet = response({ptr, record(compressedInstance, 33, srv()),
                                     record(name(host), 1, QByteArray::fromHex("c0a80117"))});
        packet[7] = 1; // one answer and two additional records
        packet[11] = 2;
        discovery.consume(packet);
        QVERIFY(discovery.services().contains(QStringLiteral("192.168.1.23:37099")));
    }
    void ignoresOtherServiceTypesAndExpiredRecords()
    {
        WirelessDiscovery discovery;
        discovery.consume(response({record(name("adb-test._adb-tls-pairing._tcp.local."), 33, srv()),
                                    record(name(host), 1, QByteArray::fromHex("c0a80117"))}));
        QVERIFY(discovery.services().isEmpty());
        discovery.consume(response({record(name(instance), 33, srv())}));
        QVERIFY(!discovery.services().isEmpty());
        discovery.consume(response({record(name(instance), 33, srv(), 0)}));
        QVERIFY(discovery.services().isEmpty());
    }
    void rejectsMalformedPackets_data()
    {
        QTest::addColumn<QByteArray>("packet");
        QTest::newRow("short-header") << QByteArray::fromHex("00008400");
        QTest::newRow("pointer-cycle") << response({record(QByteArray::fromHex("c00c"), 33, srv())});
        QTest::newRow("truncated-rdata") << response({record(name(instance), 33, srv())}).chopped(1);
        QTest::newRow("wrong-rdata-length") << response({record(name(instance), 33, srv() + 'x')});
        QTest::newRow("short-srv") << response({record(name(instance), 33, QByteArray(5, '\0'))});
        QTest::newRow("oversized-label") << response({record(QByteArray(1, char(64)) + QByteArray(64, 'a') + '\0', 33, srv())});
    }
    void rejectsMalformedPackets()
    {
        QFETCH(QByteArray, packet);
        WirelessDiscovery discovery;
        discovery.consume(packet);
        QVERIFY(discovery.m_services.isEmpty());
        QVERIFY(discovery.services().isEmpty());
    }
};

QTEST_GUILESS_MAIN(WirelessDiscoveryTests)
#include "wirelessdiscoverytests.moc"
