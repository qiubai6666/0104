#ifndef ROOTCATALOGCLIENT_H
#define ROOTCATALOGCLIENT_H

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>
#include <functional>

// Fetches only the small signed catalogue. Binary downloads use fresh OpenList
// links in the worker; no credentials or remote trust keys enter this client.
class RootCatalogClient : public QObject {
    Q_OBJECT
public:
    explicit RootCatalogClient(QObject *parent = nullptr);
    bool configured() const;
    bool busy() const { return !m_reply.isNull(); }
    void refresh();
    QJsonObject catalog() const { return m_catalog; }
    QString hint() const { return m_hint; }
signals:
    void ready(const QJsonObject &catalog, const QString &error);
private:
    friend class RootTests;
    using Reply = std::function<void(const QByteArray &, const QString &)>;
    void request(const QUrl &url, const QByteArray &post, Reply done, int redirects = 0);
    void complete(const QString &error = {});
    void loadCache();
    QString cacheFile() const;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QUrl m_api = QUrl("http://62.234.117.45:5244");
    QString m_remotePath = QStringLiteral("/root-resources/catalog-v1.json");
    QString m_cacheDirectory;
    QJsonObject m_keys, m_catalog;
    QByteArray m_cachedEnvelope;
    QString m_hint;
    qint64 m_highestSequence = 0;
    bool m_cacheLoaded = false;
};
#endif
