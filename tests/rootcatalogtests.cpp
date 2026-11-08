#include "rootcatalog.h"
#include "rootcatalogclient.h"
#include "rootcatalogtestsupport.h"
#include <QtTest>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>
#include <QDir>
#include <QNetworkProxy>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <cstring>
#include <memory>
#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#endif

namespace {
QString base64(const QByteArray &bytes)
{
    return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}
QJsonObject asset(const QString &name)
{
    const QString role = name == "magiskboot.zip" ? "magiskboot" : name == "ksud.exe" ? "ksud" : name == "kptools.7z" ? "kptools" : QString();
    const QString hash = role.isEmpty() ? QString(64, 'a') : rootCatalogToolHash(role);
    return {{"name", name}, {"sha256", hash}, {"size", 1234},
        {"cloudPath", "/A秋白工作室/Root管理器/auto-resources/test/release/" + hash + '/' + name}};
}
QJsonObject resourceSet(const QString &family, const QString &id = "release-one", const QString &published = "2026-11-07T10:00:00Z")
{
    const QMap<QString, QString> repositories{{"magisk", "topjohnwu/Magisk"}, {"kernelsu", "tiann/KernelSU"},
        {"sukisu", "SukiSU-Ultra/SukiSU-Ultra"}, {"apatch", "bmax121/APatch"}};
    QJsonObject files{{"manager", asset("manager.apk")}, {"magiskboot", asset("magiskboot.zip")}};
    QJsonObject result{{"id", id}, {"family", family}, {"version", "3.3.1"}, {"versionCode", "32704"},
        {"channel", "dev"}, {"publishedAt", published}, {"source", QJsonObject{{"repo", repositories.value(family)}, {"tag", "same-tag"}}}};
    if (family == "kernelsu" || family == "sukisu") {
        files.insert("ksud", asset("ksud.exe")); files.insert("init", asset("ksuinit"));
        result.insert("modules", QJsonObject{{"android13-5.15", asset("kernelsu.ko")}});
    } else if (family == "apatch") { files.insert("kptools", asset("kptools.7z")); result.insert("kpVersion", "d09"); }
    result.insert("files", files);
    return result;
}
QJsonObject catalog(const QJsonArray &sets = {resourceSet("kernelsu")})
{
    return {{"schema", 1}, {"sequence", 10}, {"publishedAt", "2026-11-08T00:00:00Z"},
        {"expiresAt", "2026-11-10T00:00:00Z"}, {"sets", sets}};
}
const QDateTime Now = QDateTime::fromString("2026-11-08T01:00:00Z", Qt::ISODate);
bool write(const QString &path, const QByteArray &bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QJsonObject liveCatalog(qint64 sequence)
{
    auto result = catalog();
    result.insert("sequence", sequence);
    result.insert("publishedAt", QDateTime::currentDateTimeUtc().addSecs(-60).toString(Qt::ISODate));
    result.insert("expiresAt", QDateTime::currentDateTimeUtc().addDays(1).toString(Qt::ISODate));
    return result;
}
}

class RootCatalogTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();
    void validSignature();
    void payloadTampering();
    void invalidEnvelope_data();
    void invalidEnvelope();
    void invalidPayload_data();
    void invalidPayload();
    void exactBytesAreSigned();
    void emptySets();
    void latestCompatibleSet();
    void missingKmi();
    void automaticIdentity();
    void sameTagReplacement();
    void toolRefreshDoesNotDowngradeManager();
    void validAllFamilies();
    void immutableSnapshot();
    void fixedWindowsEngines();
    void trustedKeyConfiguration();
    void unconfiguredClientQuiet();
    void localConfiguration();
    void invalidLocalConfiguration_data();
    void invalidLocalConfiguration();
    void localConfigurationLink();
    void directCatalogAndReplayProtection();
    void pythonEnvelopeInterop();
private:
    QByteArray sign(const QByteArray &payload) const;
    QByteArray envelope(const QJsonObject &payload) const;
    QJsonObject m_keys;
    std::unique_ptr<RootCatalogTestSigner> m_signer;
    std::unique_ptr<QTemporaryDir> m_temp;
};

void RootCatalogTests::initTestCase()
{
#ifdef Q_OS_WIN
    m_signer = std::make_unique<RootCatalogTestSigner>();
    QVERIFY(m_signer->valid()); m_keys = m_signer->keys();
    m_temp = std::make_unique<QTemporaryDir>();
    QVERIFY(m_temp->isValid());
#else
    QSKIP("Windows BCrypt implementation is required");
#endif
}
void RootCatalogTests::cleanupTestCase()
{
    m_signer.reset();
    m_temp.reset();
}
QByteArray RootCatalogTests::sign(const QByteArray &payload) const
{
    return m_signer ? m_signer->sign(payload) : QByteArray();
}
QByteArray RootCatalogTests::envelope(const QJsonObject &payload) const
{
    return m_signer ? m_signer->envelope(payload) : QByteArray();
}
void RootCatalogTests::validSignature()
{
    QJsonObject result; QString error;
    QVERIFY2(Root::Catalog::verifyEnvelope(envelope(catalog()), m_keys, 10, &result, &error, Now), qPrintable(error));
    QCOMPARE(result, catalog()); QVERIFY(error.isEmpty());
}
void RootCatalogTests::payloadTampering()
{
    auto wrapped = QJsonDocument::fromJson(envelope(catalog())).object();
    auto changed = catalog(); changed.insert("sequence", 11);
    wrapped.insert("payload", base64(QJsonDocument(changed).toJson(QJsonDocument::Compact)));
    QString error; QJsonObject result{{"old", true}};
    QVERIFY(!Root::Catalog::verifyEnvelope(QJsonDocument(wrapped).toJson(), m_keys, 0, &result, &error, Now));
    QVERIFY(result.isEmpty()); QVERIFY(error.contains(QStringLiteral("签名")));
}
void RootCatalogTests::invalidEnvelope_data()
{
    QTest::addColumn<QString>("kind");
    for (const char *kind : {"algorithm", "unknown-key", "no-keys", "duplicate-key", "signature", "noncanonical-base64", "oversize", "malformed"}) QTest::newRow(kind) << QString(kind);
}
void RootCatalogTests::invalidEnvelope()
{
    QFETCH(QString, kind);
    QJsonObject wrapped = QJsonDocument::fromJson(envelope(catalog())).object(), keys = m_keys, result;
    if (kind == "algorithm") wrapped.insert("algorithm", "none");
    if (kind == "unknown-key") wrapped.insert("keyId", "another");
    if (kind == "no-keys") keys = {};
    if (kind == "duplicate-key") keys.insert("keys", QJsonArray{m_keys.value("keys").toArray().first(), m_keys.value("keys").toArray().first()});
    if (kind == "signature") wrapped.insert("signature", base64(QByteArray(256, 'x')));
    if (kind == "noncanonical-base64") wrapped.insert("payload", wrapped.value("payload").toString() + '=');
    const QByteArray bytes = kind == "oversize" ? QByteArray(2 * 1024 * 1024 + 1, 'x') : kind == "malformed" ? "{" : QJsonDocument(wrapped).toJson();
    QString error;
    QVERIFY(!Root::Catalog::verifyEnvelope(bytes, keys, 0, &result, &error, Now)); QVERIFY(!error.isEmpty());
}
void RootCatalogTests::invalidPayload_data()
{
    QTest::addColumn<QString>("kind");
    for (const char *kind : {"schema", "rollback", "expired", "future", "fractional-sequence", "duplicate-id", "missing-role", "size-fraction", "size-zero", "oversize-file", "invalid-hash", "path-traversal", "path-outside", "path-name", "path-hash", "unknown-source", "bad-url", "bad-kmi", "no-modules", "missing-kp-version", "unknown-channel"}) QTest::newRow(kind) << QString(kind);
}
void RootCatalogTests::invalidPayload()
{
    QFETCH(QString, kind);
    QJsonObject payload = catalog(), set = resourceSet("kernelsu"), files = set.value("files").toObject(), file = files.value("manager").toObject();
    if (kind == "schema") payload.insert("schema", 2);
    if (kind == "rollback") payload.insert("sequence", 9);
    if (kind == "expired") payload.insert("expiresAt", "2026-11-08T01:00:00Z");
    if (kind == "future") payload.insert("publishedAt", "2026-11-09T00:00:00Z");
    if (kind == "fractional-sequence") payload.insert("sequence", 10.5);
    if (kind == "missing-role") files.remove("ksud");
    if (kind == "size-fraction") file.insert("size", 1.5);
    if (kind == "size-zero") file.insert("size", 0);
    if (kind == "oversize-file") file.insert("size", 128 * 1024 * 1024 + 1);
    if (kind == "invalid-hash") file.insert("sha256", QString(64, 'A'));
    if (kind == "path-traversal") file.insert("cloudPath", "/A秋白工作室/Root管理器/auto-resources/../manager.apk");
    if (kind == "path-outside") file.insert("cloudPath", "/other/manager.apk");
    if (kind == "path-name") file.insert("cloudPath", "/A秋白工作室/Root管理器/auto-resources/test/other.apk");
    if (kind == "path-hash") file.insert("cloudPath", "/A秋白工作室/Root管理器/auto-resources/test/" + QString(64, 'b') + "/manager.apk");
    if (kind == "bad-url") file.insert("officialUrl", "https://evil.example/manager.apk");
    files.insert("manager", file); set.insert("files", files);
    if (kind == "unknown-source") set.insert("source", QJsonObject{{"repo", "evil/KernelSU"}});
    if (kind == "bad-kmi") set.insert("modules", QJsonObject{{"../android13-5.15", asset("module.ko")}});
    if (kind == "no-modules") set.insert("modules", QJsonObject{});
    if (kind == "unknown-channel") set.insert("channel", "debug");
    if (kind == "missing-kp-version") { set = resourceSet("apatch"); set.remove("kpVersion"); }
    payload.insert("sets", kind == "duplicate-id" ? QJsonArray{set, set} : QJsonArray{set});
    QString error; QJsonObject result;
    QVERIFY2(!Root::Catalog::verifyEnvelope(envelope(payload), m_keys, 10, &result, &error, Now), qPrintable(kind));
    QVERIFY(!error.isEmpty());
}
void RootCatalogTests::exactBytesAreSigned()
{
    const QByteArray compact = QJsonDocument(catalog()).toJson(QJsonDocument::Compact);
    const QByteArray pretty = QJsonDocument(catalog()).toJson(QJsonDocument::Indented);
    QVERIFY(compact != pretty);
    QJsonObject wrapped{{"algorithm", "RS256"}, {"keyId", "test-key"}, {"payload", base64(pretty)}, {"signature", base64(sign(pretty))}};
    QJsonObject result; QString error;
    QVERIFY2(Root::Catalog::verifyEnvelope(QJsonDocument(wrapped).toJson(), m_keys, 0, &result, &error, Now), qPrintable(error));
    wrapped.insert("signature", base64(sign(compact)));
    QVERIFY(!Root::Catalog::verifyEnvelope(QJsonDocument(wrapped).toJson(), m_keys, 0, &result, &error, Now));
}
void RootCatalogTests::emptySets()
{
    QJsonObject result; QString error;
    QVERIFY(Root::Catalog::verifyEnvelope(envelope(catalog(QJsonArray{})), m_keys, 0, &result, &error, Now));
    QVERIFY(Root::Catalog::managers(result, "android13-5.15").isEmpty());
}
void RootCatalogTests::latestCompatibleSet()
{
    auto newer = resourceSet("kernelsu", "newer", "2026-11-07T20:00:00Z");
    newer.insert("modules", QJsonObject{{"android14-6.1", asset("module.ko")}});
    const auto payload = catalog({resourceSet("kernelsu"), newer});
    QCOMPARE(Root::Catalog::selectSet(payload, Root::Family::KernelSU, "android13-5.15").value("id").toString(), "release-one");
    QCOMPARE(Root::Catalog::selectSet(payload, "kernelsu", "android14-6.1").value("id").toString(), "newer");
    QCOMPARE(Root::Catalog::selectSet(payload, "kernelsu", {}).value("id").toString(), "newer");
}
void RootCatalogTests::missingKmi()
{
    QString error;
    QVERIFY(Root::Catalog::selectSet(catalog(), "kernelsu", "android15-6.6", {}, &error).isEmpty());
    QVERIFY(error.contains("android15-6.6"));
    const auto items = Root::Catalog::managers(catalog(), "android15-6.6");
    QCOMPARE(items.size(), 2); QVERIFY(!items[0].supported()); QVERIFY(!items[1].supported());
}
void RootCatalogTests::automaticIdentity()
{
    const auto payload = catalog({resourceSet("kernelsu")});
    const auto items = Root::Catalog::managers(payload, "android13-5.15");
    QCOMPARE(items.size(), 2); QVERIFY(items[0].automatic); QCOMPARE(items[0].automaticType, "kernelsu");
    QCOMPARE(items[0].path, "auto:kernelsu"); QVERIFY(items[0].supported());
    QVERIFY(!items[1].automatic); QCOMPARE(items[1].resourceSet.value("id").toString(), "release-one");
    QCOMPARE(Root::Catalog::managers(payload, "android13-5.15", false).size(), 1);
}
void RootCatalogTests::sameTagReplacement()
{
    auto replaced = resourceSet("kernelsu", "replacement", "2026-11-07T22:00:00Z");
    auto files = replaced.value("files").toObject(), manager = files.value("manager").toObject();
    manager.insert("sha256", QString(64, 'b'));
    manager.insert("cloudPath", "/A秋白工作室/Root管理器/auto-resources/test/replacement/" + QString(64, 'b') + "/manager.apk");
    files.insert("manager", manager); replaced.insert("files", files);
    const auto payload = catalog({resourceSet("kernelsu"), replaced});
    const auto selected = Root::Catalog::selectSet(payload, "kernelsu", "android13-5.15");
    QCOMPARE(selected.value("id").toString(), "replacement");
    QCOMPARE(selected.value("files").toObject().value("manager").toObject().value("sha256").toString(), QString(64, 'b'));
}
void RootCatalogTests::toolRefreshDoesNotDowngradeManager()
{
    auto current = resourceSet("kernelsu", "new-manager", "2026-11-07T10:00:00Z");
    current.insert("versionCode", "32704");
    auto refreshed = resourceSet("kernelsu", "old-manager-new-tool", "2026-11-07T23:00:00Z");
    refreshed.insert("versionCode", "32680"); refreshed.insert("channel", "stable");
    const auto chosen = Root::Catalog::selectSet(catalog({current, refreshed}), "kernelsu", "android13-5.15");
    QCOMPARE(chosen.value("id").toString(), "new-manager");
}
void RootCatalogTests::validAllFamilies()
{
    const auto payload = catalog({resourceSet("magisk", "magisk"), resourceSet("kernelsu", "kernelsu"), resourceSet("sukisu", "sukisu"), resourceSet("apatch", "apatch")});
    QJsonObject result; QString error;
    QVERIFY2(Root::Catalog::verifyEnvelope(envelope(payload), m_keys, 0, &result, &error, Now), qPrintable(error));
    const auto items = Root::Catalog::managers(result, "android13-5.15");
    QCOMPARE(items.size(), 8); QCOMPARE(items[0].family, Root::Family::Magisk); QCOMPARE(items[2].family, Root::Family::KernelSU);
    QCOMPARE(items[4].family, Root::Family::SukiSU); QCOMPARE(items[6].family, Root::Family::APatch);
}
void RootCatalogTests::immutableSnapshot()
{
    const auto old = resourceSet("kernelsu");
    QJsonObject published = catalog({old});
    const auto snapshot = Root::Catalog::managers(published, "android13-5.15").first();
    published.insert("sets", QJsonArray{resourceSet("kernelsu", "new", "2026-11-07T23:00:00Z")});
    QCOMPARE(snapshot.resourceSet, old);
    QCOMPARE(Root::Catalog::managers(published, "android13-5.15").first().resourceSet.value("id").toString(), "new");
}
void RootCatalogTests::fixedWindowsEngines()
{
    for (const QString type : {"magisk", "kernelsu", "sukisu", "apatch"}) {
        const auto original = resourceSet(type);
        QString error;
        QVERIFY2(Root::Catalog::compatibleTools(original, &error), qPrintable(error));
        const auto files = original.value("files").toObject();
        for (const QString role : {"magiskboot", "ksud", "kptools"}) {
            if (!files.contains(role)) continue;
            auto changed = original; auto changedFiles = files;
            auto file = files.value(role).toObject();
            file.insert("sha256", QString(64, 'b'));
            file.insert("cloudPath", "/A秋白工作室/Root管理器/auto-resources/test/replacement/" + QString(64, 'b') + '/' + file.value("name").toString());
            changedFiles.insert(role, file); changed.insert("files", changedFiles);
            QVERIFY(!Root::Catalog::compatibleTools(changed, &error));
            QVERIFY(error.contains(role));
            QJsonObject result;
            QVERIFY(!Root::Catalog::verifyEnvelope(envelope(catalog({changed})), m_keys, 0, &result, &error, Now));
            changedFiles.remove(role); changed.insert("files", changedFiles);
            QVERIFY(!Root::Catalog::compatibleTools(changed, &error));
        }
    }
}
void RootCatalogTests::trustedKeyConfiguration()
{
    QString error;
    QVERIFY(Root::Catalog::validateTrustedKeys(m_keys, &error));
    QVERIFY(Root::Catalog::validateTrustedKeys(QJsonObject{{"keys", QJsonArray{}}}, &error));
    QVERIFY(!Root::Catalog::validateTrustedKeys({}, &error));
    auto key = m_keys.value("keys").toArray().first().toObject();
    QVERIFY(!Root::Catalog::validateTrustedKeys(QJsonObject{{"keys", QJsonArray{key, key}}}, &error));
    key.insert("modulus", "bad");
    QVERIFY(!Root::Catalog::validateTrustedKeys(QJsonObject{{"keys", QJsonArray{key}}}, &error));
}
void RootCatalogTests::unconfiguredClientQuiet()
{
    const QString application = m_temp->path() + "/unconfigured";
    QVERIFY(QDir().mkpath(application));
    RootCatalogClient client(nullptr, application);
    client.m_keys = QJsonObject{{"keys", QJsonArray{}}};
    client.m_cacheDirectory = application + "/cache";
    QSignalSpy ready(&client, &RootCatalogClient::ready);
    client.refresh();
    QCOMPARE(ready.size(), 1);
    QVERIFY(ready.first().at(0).toJsonObject().isEmpty());
    QVERIFY(ready.first().at(1).toString().isEmpty());
    QVERIFY(!client.configured()); QVERIFY(!client.busy()); QVERIFY(client.hint().isEmpty());
    QVERIFY(!QFileInfo::exists(client.m_cacheDirectory));
}
void RootCatalogTests::localConfiguration()
{
    const QString application = m_temp->path() + "/local-config";
    const QJsonObject config{{"catalogUrl", "https://catalog.example/root/catalog-v1.json"},
        {"openlistUrl", "http://cloud.example:5244"}, {"trustedKeys", m_keys}};
    QVERIFY(write(application + "/root-resource-config.json", QJsonDocument(config).toJson()));
    RootCatalogClient client(nullptr, application);
    QVERIFY(client.configured()); QVERIFY(client.configurationError().isEmpty());
    QCOMPARE(client.resourceApi(), QUrl("http://cloud.example:5244"));
    QCOMPARE(client.m_catalogUrl, QUrl("https://catalog.example/root/catalog-v1.json"));
    QCOMPARE(client.m_keys, m_keys);
}
void RootCatalogTests::invalidLocalConfiguration_data()
{
    QTest::addColumn<QString>("kind");
    for (const char *kind : {"malformed", "oversize", "directory", "file-url", "credentials", "api-path", "invalid-key", "duplicate-key"})
        QTest::newRow(kind) << QString(kind);
}
void RootCatalogTests::invalidLocalConfiguration()
{
    QFETCH(QString, kind);
    const QString application = m_temp->path() + "/invalid-config-" + kind;
    const QString path = application + "/root-resource-config.json";
    QJsonObject config{{"catalogUrl", "https://catalog.example/catalog-v1.json"}, {"trustedKeys", m_keys}};
    if (kind == "file-url") config.insert("catalogUrl", "file:///catalog-v1.json");
    if (kind == "credentials") config.insert("catalogUrl", "https://user:password@catalog.example/catalog-v1.json");
    if (kind == "api-path") config.insert("openlistUrl", "https://cloud.example/subdirectory");
    if (kind == "invalid-key") config.insert("trustedKeys", QJsonObject{{"keys", QJsonArray{QJsonObject{{"id", "evil"}}}}});
    if (kind == "duplicate-key") {
        const auto key = m_keys.value("keys").toArray().first();
        config.insert("trustedKeys", QJsonObject{{"keys", QJsonArray{key, key}}});
    }
    if (kind == "directory") QVERIFY(QDir().mkpath(path));
    else QVERIFY(write(path, kind == "malformed" ? QByteArray("{") : kind == "oversize" ? QByteArray(64 * 1024 + 1, ' ') : QJsonDocument(config).toJson()));
    RootCatalogClient client(nullptr, application);
    QVERIFY(!client.configured()); QVERIFY(!client.configurationError().isEmpty());
    QSignalSpy ready(&client, &RootCatalogClient::ready); client.refresh();
    QCOMPARE(ready.size(), 1); QVERIFY(!ready.first().at(1).toString().isEmpty());
    QVERIFY(!client.busy()); QVERIFY(client.catalog().isEmpty());
}
void RootCatalogTests::localConfigurationLink()
{
    const QString application = m_temp->path() + "/linked-config";
    const QString target = m_temp->path() + "/linked-config-target.json";
    const QString path = application + "/root-resource-config.json";
    QVERIFY(QDir().mkpath(application));
    QVERIFY(write(target, QJsonDocument(QJsonObject{{"catalogUrl", "https://catalog.example/catalog-v1.json"}, {"trustedKeys", m_keys}}).toJson()));
#ifdef Q_OS_WIN
    if (!CreateSymbolicLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()),
                            reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(target).utf16()), 0x2))
        QSKIP("Windows file symlink creation is unavailable for this account");
#else
    QVERIFY(QFile::link(target, path));
#endif
    RootCatalogClient client(nullptr, application);
    QVERIFY(!client.configured()); QVERIFY(!client.configurationError().isEmpty());
}
void RootCatalogTests::directCatalogAndReplayProtection()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QByteArray body = envelope(liveCatalog(10)); int requests = 0;
    connect(&server, &QTcpServer::newConnection, this, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            auto input = socket->property("request").toByteArray() + socket->readAll();
            socket->setProperty("request", input);
            if (!input.contains("\r\n\r\n") || socket->property("sent").toBool()) return;
            socket->setProperty("sent", true); ++requests;
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });
    const QString application = m_temp->path() + "/direct-catalog";
    const QString address = QString("http://127.0.0.1:%1/catalog-v1.json").arg(server.serverPort());
    const QJsonObject config{{"catalogUrl", address}, {"trustedKeys", m_keys}};
    QVERIFY(write(application + "/root-resource-config.json", QJsonDocument(config).toJson()));
    RootCatalogClient client(nullptr, application);
    client.m_cacheDirectory = application + "/cache";
    client.m_network.setProxy(QNetworkProxy::NoProxy);
    QSignalSpy ready(&client, &RootCatalogClient::ready);
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
    QVERIFY2(ready.last().at(1).toString().isEmpty(), qPrintable(ready.last().at(1).toString()));
    QCOMPARE(client.catalog().value("sequence").toInteger(), 10); QCOMPARE(requests, 1);
    QVERIFY(client.hint().contains(QDateTime::fromString(client.catalog().value("publishedAt").toString(), Qt::ISODate).toLocalTime().toString("yyyy-MM-dd HH:mm:ss")));
    const auto snapshot = client.catalog();
    body = envelope(liveCatalog(9));
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 5000);
    QVERIFY(!ready.last().at(1).toString().isEmpty()); QCOMPARE(client.catalog(), snapshot);
    auto changed = liveCatalog(10); changed.insert("sets", QJsonArray{}); body = envelope(changed);
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 3, 5000);
    QVERIFY(ready.last().at(1).toString().contains(QStringLiteral("同一序号"))); QCOMPARE(client.catalog(), snapshot);
    body = "untrusted response";
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 4, 5000);
    QVERIFY(!ready.last().at(1).toString().isEmpty()); QCOMPARE(client.catalog(), snapshot);
    RootCatalogClient restarted(nullptr, application);
    restarted.m_cacheDirectory = client.m_cacheDirectory; restarted.loadCache();
    QCOMPARE(restarted.catalog(), snapshot); QCOMPARE(restarted.m_highestSequence, 10);
}
void RootCatalogTests::pythonEnvelopeInterop()
{
    const QString fixture = qEnvironmentVariable("ORANGE_ROOT_CATALOG_INTEROP");
    if (fixture.isEmpty()) QSKIP("Set ORANGE_ROOT_CATALOG_INTEROP to the Python/OpenSSL-generated fixture directory");
    QFile keyFile(QDir(fixture).filePath("trust.json")), envelopeFile(QDir(fixture).filePath("envelope.json"));
    QVERIFY(keyFile.open(QIODevice::ReadOnly)); QVERIFY(envelopeFile.open(QIODevice::ReadOnly));
    const QJsonObject keys = QJsonDocument::fromJson(keyFile.readAll()).object();
    QJsonObject verified; QString error;
    QVERIFY2(Root::Catalog::verifyEnvelope(envelopeFile.readAll(), keys, 10, &verified, &error, Now), qPrintable(error));
    QCOMPARE(verified.value("sequence").toInteger(), 10);
    const auto managers = Root::Catalog::managers(verified, "android13-5.15");
    QCOMPARE(managers.size(), 2); QCOMPARE(managers.first().family, Root::Family::KernelSU);
}

QTEST_GUILESS_MAIN(RootCatalogTests)
#include "rootcatalogtests.moc"
