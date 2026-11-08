#include "rootcatalogclient.h"
#include "rootcatalog.h"
#include "openlistservice.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QSaveFile>
#include <QTimer>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
constexpr qint64 MaximumCatalog = 2 * 1024 * 1024;
bool localCatalogFile(const QString &path) {
    const QFileInfo file(path);
    if (!file.isFile() || file.isSymLink() || file.isJunction() || file.size() <= 0 || file.size() > MaximumCatalog) return false;
#ifdef Q_OS_WIN
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
    return true;
}
bool origin(const QUrl &left, const QUrl &right)
{
    return left.scheme() == right.scheme() && left.host() == right.host() && left.port() == right.port();
}
bool configurationUrl(const QUrl &url)
{
    return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasFragment() &&
        (url.scheme() == "https" || url.scheme() == "http") && url.toString().size() <= 2048;
}
}

RootCatalogClient::RootCatalogClient(QObject *parent, const QString &applicationDirectory) : QObject(parent)
{
    QFile keys(QStringLiteral(":/root-resources/trust.json"));
    if (keys.open(QIODevice::ReadOnly)) m_keys = QJsonDocument::fromJson(keys.readAll()).object();
    if (!Root::Catalog::validateTrustedKeys(m_keys)) m_keys = QJsonObject{{"keys", QJsonArray{}}};
    loadConfiguration(applicationDirectory.isEmpty() ? QCoreApplication::applicationDirPath() : applicationDirectory);
    m_cacheDirectory = QDir(OpenList::defaultDownloadRoot()).filePath("Root/tools-cache/catalog");
}
void RootCatalogClient::loadConfiguration(const QString &applicationDirectory)
{
    const QString path = QDir(applicationDirectory).filePath(QStringLiteral("root-resource-config.json"));
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink() && !info.isJunction()) return;
    const auto invalid = [this] {
        m_keys = QJsonObject{{"keys", QJsonArray{}}};
        m_configurationError = QStringLiteral("本地 root-resource-config.json 无效或包含链接，自动追更未启用");
    };
    if (!OpenList::safeDirectory(applicationDirectory, false) || !localCatalogFile(path) || info.size() > 64 * 1024) { invalid(); return; }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { invalid(); return; }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.read(64 * 1024 + 1), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) { invalid(); return; }
    const auto config = document.object();
    const QUrl catalogUrl(config.value("catalogUrl").toString(), QUrl::StrictMode);
    const QUrl api = config.contains("openlistUrl") ? QUrl(config.value("openlistUrl").toString(), QUrl::StrictMode) : m_api;
    const auto trustedKeys = config.contains("trustedKeys") ? config.value("trustedKeys").toObject() : m_keys;
    if (!configurationUrl(catalogUrl) || !configurationUrl(api) || api.hasQuery() ||
        (!api.path().isEmpty() && api.path() != "/") || !Root::Catalog::validateTrustedKeys(trustedKeys)) { invalid(); return; }
    m_keys = trustedKeys; m_api = api; m_catalogUrl = catalogUrl;
}
bool RootCatalogClient::configured() const { return m_configurationError.isEmpty() && !m_keys.value("keys").toArray().isEmpty(); }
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
    const bool trustedOrigin = origin(url, m_api) || (!m_catalogUrl.isEmpty() && origin(url, m_catalogUrl));
    if (!url.isValid() || !url.userInfo().isEmpty() || url.host().isEmpty() || redirects > 5 ||
        (url.scheme() != "https" && !(trustedOrigin && url.scheme() == "http"))) {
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
    if (!configured()) {
        m_catalog = {}; m_hint = m_configurationError;
        emit ready({}, m_configurationError); return;
    }
    loadCache();
    if (!m_catalogUrl.isEmpty()) {
        request(m_catalogUrl, {}, [this](const QByteArray &bytes, const QString &error) {
            if (!error.isEmpty()) complete(error); else acceptEnvelope(bytes);
        });
        return;
    }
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
            acceptEnvelope(envelope);
        });
    });
}
void RootCatalogClient::acceptEnvelope(const QByteArray &envelope)
{
    QJsonObject catalog; QString reason;
    if (!Root::Catalog::verifyEnvelope(envelope, m_keys, m_highestSequence, &catalog, &reason)) { complete(reason); return; }
    if (catalog.value("sequence").toInteger() == m_highestSequence && !m_cachedEnvelope.isEmpty() && envelope != m_cachedEnvelope) {
        complete(QStringLiteral("自动资源清单同一序号内容发生变化")); return;
    }
    const QFileInfo existing(cacheFile());
    if (m_cacheDirectory.isEmpty() || !OpenList::safeDirectory(m_cacheDirectory, true) ||
        ((existing.exists() || existing.isSymLink() || existing.isJunction()) && !localCatalogFile(cacheFile()))) {
        complete(QStringLiteral("自动资源清单缓存目录不可用")); return;
    }
    QSaveFile output(cacheFile());
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly) || output.write(envelope) != envelope.size() || !output.commit()) {
        complete(QStringLiteral("无法保存自动资源清单")); return;
    }
    m_catalog = catalog; m_cachedEnvelope = envelope;
    m_highestSequence = catalog.value("sequence").toInteger();
    complete();
}
void RootCatalogClient::complete(const QString &error)
{
    QString expiration;
    if (!m_catalog.isEmpty() && !Root::Catalog::validatePayload(m_catalog, m_highestSequence, &expiration)) m_catalog = {};
    if (error.isEmpty()) {
        const auto published = QDateTime::fromString(m_catalog.value("publishedAt").toString(), Qt::ISODate).toLocalTime();
        m_hint = QStringLiteral("自动追更清单已校验（发布于 %1）；大文件从网盘直链下载")
            .arg(published.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    }
    else m_hint = error + (m_catalog.isEmpty() ? QString() : QStringLiteral("；保留上次已校验版本，未确认最新"));
    emit ready(m_catalog, error.isEmpty() ? expiration : error);
}
