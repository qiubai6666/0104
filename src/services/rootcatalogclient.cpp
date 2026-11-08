#include "rootcatalogclient.h"
#include "rootcatalog.h"
#include "openlistservice.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSaveFile>
#include <QTimer>

namespace {
constexpr qint64 MaximumCatalog = 2 * 1024 * 1024;
bool localCatalogFile(const QString &path) {
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink() && !file.isJunction() && file.size() <= MaximumCatalog;
}
}

RootCatalogClient::RootCatalogClient(QObject *parent) : QObject(parent)
{
    QFile keys(QStringLiteral(":/root-resources/trust.json"));
    if (keys.open(QIODevice::ReadOnly)) m_keys = QJsonDocument::fromJson(keys.readAll()).object();
    m_cacheDirectory = QDir(OpenList::defaultDownloadRoot()).filePath("Root/tools-cache/catalog");
}
bool RootCatalogClient::configured() const { return !m_keys.value("keys").toArray().isEmpty(); }
QString RootCatalogClient::cacheFile() const { return QDir(m_cacheDirectory).filePath("catalog-v1.json"); }
void RootCatalogClient::loadCache()
{
    if (m_cacheLoaded) return;
    m_cacheLoaded = true;
    if (m_cacheDirectory.isEmpty() || !OpenList::safeDirectory(m_cacheDirectory, false) || !localCatalogFile(cacheFile())) return;
    QFile file(cacheFile());
    if (!file.open(QIODevice::ReadOnly)) return;
    const auto bytes = file.read(MaximumCatalog + 1);
    // A previously signed, now expired catalogue still establishes the highest
    // accepted generation. It must not become usable simply by changing time.
    const auto envelope = QJsonDocument::fromJson(bytes).object();
    const auto payload = QJsonDocument::fromJson(QByteArray::fromBase64(envelope.value("payload").toString().toLatin1(), QByteArray::Base64UrlEncoding)).object();
    const auto published = QDateTime::fromString(payload.value("publishedAt").toString(), Qt::ISODate);
    QJsonObject previous; QString error;
    if (!published.isValid() || !Root::Catalog::verifyEnvelope(bytes, m_keys, 0, &previous, &error, published.addSecs(1))) return;
    m_highestSequence = previous.value("sequence").toInteger();
    m_cachedEnvelope = bytes;
    if (Root::Catalog::verifyEnvelope(bytes, m_keys, m_highestSequence, &previous, &error)) {
        m_catalog = previous;
    }
}
void RootCatalogClient::request(const QUrl &url, const QByteArray &post, Reply done, int redirects)
{
    const bool apiHost = url.scheme() == m_api.scheme() && url.host() == m_api.host() && url.port() == m_api.port();
    if (!url.isValid() || !url.userInfo().isEmpty() || url.host().isEmpty() || redirects > 5 ||
        (url.scheme() != "https" && !(apiHost && url.scheme() == "http"))) {
        done({}, QStringLiteral("自动资源清单地址无效")); return;
    }
    QNetworkRequest networkRequest(url);
    networkRequest.setTransferTimeout(12000);
    networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    networkRequest.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto *reply = post.isEmpty() ? m_network.get(networkRequest) : m_network.post(networkRequest, post);
    QTimer::singleShot(25000, reply, [reply] { if (!reply->isFinished()) reply->abort(); });
    m_reply = reply;
    reply->setReadBufferSize(MaximumCatalog + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > MaximumCatalog) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, post, done, redirects] {
        m_reply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        const auto redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        const auto networkError = reply->error();
        reply->deleteLater();
        if (post.isEmpty() && status >= 300 && status < 400) {
            const auto next = url.resolved(redirect);
            if (next.scheme() != "https") { done({}, QStringLiteral("清单下载重定向降级")); return; }
            request(next, {}, done, redirects + 1); return;
        }
        if (networkError != QNetworkReply::NoError || status != 200 || bytes.isEmpty() || bytes.size() > MaximumCatalog) {
            done({}, QStringLiteral("自动资源清单加载失败（HTTP %1）").arg(status)); return;
        }
        done(bytes, {});
    });
}
void RootCatalogClient::refresh()
{
    if (busy()) return;
    if (!configured()) { complete(QStringLiteral("自动追更尚未配置，继续使用现有云端列表")); return; }
    loadCache();
    const auto body = QJsonDocument(QJsonObject{{"path", m_remotePath}, {"password", ""}}).toJson(QJsonDocument::Compact);
    request(m_api.resolved(QUrl("/api/fs/get")), body, [this](const QByteArray &bytes, const QString &error) {
        if (!error.isEmpty()) { complete(error); return; }
        const auto object = QJsonDocument::fromJson(bytes).object();
        const auto data = object.value("data").toObject();
        if (object.value("code").toInt() != 200 || data.value("is_dir").toBool() ||
            data.value("name").toString() != "catalog-v1.json") {
            complete(QStringLiteral("云端尚未发布自动资源清单")); return;
        }
        request(QUrl(data.value("raw_url").toString()), {}, [this](const QByteArray &envelope, const QString &error) {
            if (!error.isEmpty()) { complete(error); return; }
            QJsonObject catalog; QString reason;
            if (!Root::Catalog::verifyEnvelope(envelope, m_keys, m_highestSequence, &catalog, &reason)) {
                complete(reason); return;
            }
            if (catalog.value("sequence").toInteger() == m_highestSequence && !m_cachedEnvelope.isEmpty() && envelope != m_cachedEnvelope) {
                complete(QStringLiteral("自动资源清单同一序号内容发生变化")); return;
            }
            if (m_cacheDirectory.isEmpty() || !OpenList::safeDirectory(m_cacheDirectory, true) ||
                (QFileInfo::exists(cacheFile()) && !localCatalogFile(cacheFile()))) {
                complete(QStringLiteral("自动资源清单缓存目录不可用")); return;
            }
            QSaveFile output(cacheFile());
            if (!output.open(QIODevice::WriteOnly) || output.write(envelope) != envelope.size() || !output.commit()) {
                complete(QStringLiteral("无法保存自动资源清单")); return;
            }
            m_catalog = catalog; m_cachedEnvelope = envelope;
            m_highestSequence = catalog.value("sequence").toInteger();
            complete();
        });
    });
}
void RootCatalogClient::complete(const QString &error)
{
    QString expiration;
    if (!m_catalog.isEmpty() && !Root::Catalog::validatePayload(m_catalog, m_highestSequence, &expiration)) m_catalog = {};
    if (error.isEmpty()) m_hint = QStringLiteral("自动追更清单已校验；大文件从网盘直链下载");
    else m_hint = error + (m_catalog.isEmpty() ? QString() : QStringLiteral("；保留上次已校验版本，未确认最新"));
    emit ready(m_catalog, error.isEmpty() ? expiration : error);
}
