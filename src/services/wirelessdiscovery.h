#ifndef WIRELESSDISCOVERY_H
#define WIRELESSDISCOVERY_H

#include <QObject>
#include <QHash>
#include <QNetworkInterface>
#include <QSet>
#include <QTimer>
#include <QUdpSocket>

// 只在无线页显示时短暂查询 IPv4 mDNS；不改变或重启共享 ADB 服务。
class WirelessDiscovery : public QObject
{
    Q_OBJECT
public:
    explicit WirelessDiscovery(QObject *parent = nullptr);
    void start();
    void stop();
    bool isActive() const { return m_active; }

signals:
    // 与 adb mdns services 相同的文本格式，沿用无线页的地址选择逻辑。
    void finished(const QString &services);

private:
    friend class WirelessDiscoveryTests;
    struct Service { QString host; quint16 port = 0; };
    void refreshInterfaces();
    void query(const QString &name, quint16 type);
    void receive();
    void consume(const QByteArray &packet);
    QString services() const;
    static QByteArray question(const QString &name, quint16 type);

    QUdpSocket m_socket;
    QTimer m_timeout;
    QTimer m_retry;
    bool m_active = false;
    QList<QNetworkInterface> m_interfaces;
    QHash<QString, Service> m_services;
    QHash<QString, QString> m_addresses;
    QSet<QString> m_questions;
};

#endif
