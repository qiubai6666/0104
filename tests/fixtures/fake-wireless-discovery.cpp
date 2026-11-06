#include "wirelessdiscovery.h"
#include "resourceextractor.h"
#include <QFile>

// 读取任务私有夹具；UI 回归不打开网络套接字或调用真实 ADB 发现。
WirelessDiscovery::WirelessDiscovery(QObject *parent) : QObject(parent)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        QFile file(ResourceExtractor::getResourcePath() + QStringLiteral("/mdns.txt"));
        const QString result = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        stop();
        emit finished(result);
    });
}

void WirelessDiscovery::start()
{
    stop();
    m_active = true;
    m_timeout.start(30);
}

void WirelessDiscovery::stop()
{
    m_active = false;
    m_timeout.stop();
}
