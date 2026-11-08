#include <QtTest>
#include <QApplication>
#include <QAbstractItemView>
#include <QComboBox>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QNetworkProxy>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtEndian>
#include <QtConcurrent/QtConcurrentRun>
#include <zlib.h>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <utility>
#include "rootplan.h"
#include "rootresourcecache.h"
#include "rootcatalogclient.h"
#include "rootcatalog.h"
#include "rootcatalogtestsupport.h"
#include "rootservice.h"
#include "rootwindow.h"
#include "resourceextractor.h"
#include "processmanager.h"
#include "deviceoperationlease.h"

namespace {
QString fixture;
bool put(const QString &file, const QByteArray &bytes) {
    QFile f(file); return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}
QByteArray read(const QString &file) { QFile f(file); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }
Root::Device mockDevice() {
    Root::Device d; d.serial = "mock-serial"; d.codename = "mock"; d.abi = "arm64-v8a";
    d.kernel = "6.1.75-android14-11-gabcdef"; d.kmi = "android14-6.1"; d.slot = "a";
    d.fingerprint = "mock/device/mock:14/TEST/1:user/release-keys"; d.partitions = {"boot_a", "init_boot_a"}; return d;
}
QString ResourceDirectory() { return qEnvironmentVariable("ORANGE_ROOT_FIXTURE"); }
const QString catalogRoot = QStringLiteral("/A秋白工作室/Root管理器/root管理器");
QJsonObject catalogResponse(const QJsonArray &items, int total = -1) {
    return {{"code", 200}, {"data", QJsonObject{{"total", total < 0 ? items.size() : total}, {"content", items}}}};
}
QJsonObject catalogItem(const QString &name, bool directory = false) { return {{"name", name}, {"is_dir", directory}}; }
QByteArray storedZip(const QVector<QPair<QByteArray, QByteArray>> &entries, const QByteArray &badCrc = {}) {
    QByteArray bytes, directory;
    const auto le16 = [](QByteArray &b, int at, quint16 v) { qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at)); };
    const auto le32 = [](QByteArray &b, int at, quint32 v) { qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at)); };
    for (const auto &entry : entries) {
        quint32 crc = quint32(crc32(0, reinterpret_cast<const Bytef *>(entry.second.constData()), uInt(entry.second.size())));
        if (entry.first == badCrc) crc ^= 1;
        QByteArray local(30, 0), central(46, 0);
        le32(local, 0, 0x04034b50); le16(local, 4, 20); le16(local, 6, 0x800);
        le32(local, 14, crc); le32(local, 18, quint32(entry.second.size())); le32(local, 22, quint32(entry.second.size()));
        le16(local, 26, quint16(entry.first.size()));
        le32(central, 0, 0x02014b50); le16(central, 4, 20); le16(central, 6, 20); le16(central, 8, 0x800);
        le32(central, 16, crc); le32(central, 20, quint32(entry.second.size())); le32(central, 24, quint32(entry.second.size()));
        le16(central, 28, quint16(entry.first.size())); le32(central, 42, quint32(bytes.size()));
        directory += central + entry.first; bytes += local + entry.first + entry.second;
    }
    QByteArray end(22, 0); le32(end, 0, 0x06054b50);
    le16(end, 8, quint16(entries.size())); le16(end, 10, quint16(entries.size()));
    le32(end, 12, quint32(directory.size())); le32(end, 16, quint32(bytes.size()));
    return bytes + directory + end;
}
QByteArray varint(quint64 value) {
    QByteArray bytes;
    while (value >= 0x80) { bytes += char((value & 0x7f) | 0x80); value >>= 7; }
    return bytes + char(value);
}
QByteArray numberField(int field, quint64 value) { return varint(quint64(field) << 3) + varint(value); }
QByteArray bytesField(int field, const QByteArray &value) { return varint((quint64(field) << 3) | 2) + varint(quint64(value.size())) + value; }
QByteArray payloadImages(const QByteArray &selected, const QByteArray &boot, const QByteArray &init) {
    QByteArray manifest = numberField(3, 4096), data;
    for (const auto &entry : {qMakePair(QByteArray("boot"), boot), qMakePair(QByteArray("init_boot"), init)}) {
        const QByteArray hash = QCryptographicHash::hash(entry.second, QCryptographicHash::Sha256);
        const QByteArray info = numberField(1, quint64(entry.second.size())) + bytesField(2, hash);
        const QByteArray extent = numberField(1, 0) + numberField(2, quint64(entry.second.size() / 4096));
        // An unselected SOURCE_COPY partition must not prevent a full target extraction.
        const QByteArray operation = numberField(1, entry.first == selected ? 0 : 4) + numberField(2, quint64(data.size())) +
            numberField(3, quint64(entry.second.size())) + bytesField(6, extent) + bytesField(8, hash);
        manifest += bytesField(13, bytesField(1, entry.first) + bytesField(7, info) + bytesField(8, operation));
        data += entry.second;
    }
    QByteArray header(24, 0); header.replace(0, 4, "CrAU");
    qToBigEndian<quint64>(2, reinterpret_cast<uchar *>(header.data() + 4));
    qToBigEndian<quint64>(quint64(manifest.size()), reinterpret_cast<uchar *>(header.data() + 12));
    return header + manifest + data;
}
struct ProxyScope {
    QNetworkProxy previous = QNetworkProxy::applicationProxy();
    ProxyScope() { QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy); }
    ~ProxyScope() { QNetworkProxy::setApplicationProxy(previous); }
};
struct ImageRangeServer {
    QTcpServer server;
    QByteArray source;
    explicit ImageRangeServer(QByteArray bytes) : source(std::move(bytes)) {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto *socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, input] {
                    input->append(socket->readAll());
                    if (socket->property("replied").toBool() || !input->contains("\r\n\r\n")) return;
                    socket->setProperty("replied", true);
                    const auto range = QRegularExpression("Range: bytes=([0-9]+)-([0-9]+)", QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(*input));
                    const quint64 begin = range.captured(1).toULongLong(), end = range.captured(2).toULongLong();
                    if (!range.hasMatch() || begin > end || end >= quint64(source.size())) {
                        socket->write("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    } else {
                        const QByteArray body = source.mid(qsizetype(begin), qsizetype(end - begin + 1));
                        socket->write("HTTP/1.1 206 Partial Content\r\nETag: \"fixture\"\r\nContent-Range: bytes " + QByteArray::number(begin) + '-' +
                            QByteArray::number(end) + '/' + QByteArray::number(source.size()) + "\r\nContent-Length: " + QByteArray::number(body.size()) +
                            "\r\nConnection: close\r\n\r\n" + body);
                    }
                    socket->disconnectFromHost();
                });
            }
        });
    }
    bool listen() { return server.listen(QHostAddress::LocalHost); }
    QUrl url() const { return QUrl("http://127.0.0.1:" + QString::number(server.serverPort()) + "/rom.zip"); }
};
struct CatalogServer {
    QTcpServer server;
    QList<QJsonObject> replies, requests;
    bool holdReply = false;
    QByteArray fileResponse;
    int fileRequests = 0;
    std::function<void()> pendingReply;
    std::function<QJsonObject(const QJsonObject &)> responseFor;
    CatalogServer() {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto *socket = server.nextPendingConnection()) {
                auto bytes = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, bytes] {
                    if (socket->property("replied").toBool()) return;
                    bytes->append(socket->readAll());
                    const int boundary = bytes->indexOf("\r\n\r\n");
                    if (boundary < 0) return;
                    if (bytes->startsWith("GET ")) {
                        socket->setProperty("replied", true); ++fileRequests;
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(fileResponse.size()) +
                            "\r\nConnection: close\r\n\r\n" + fileResponse);
                        socket->disconnectFromHost(); return;
                    }
                    const auto length = QRegularExpression("Content-Length: *([0-9]+)", QRegularExpression::CaseInsensitiveOption)
                        .match(QString::fromLatin1(bytes->left(boundary)));
                    if (!length.hasMatch() || bytes->size() < boundary + 4 + length.captured(1).toInt()) return;
                    socket->setProperty("replied", true);
                    requests << QJsonDocument::fromJson(bytes->mid(boundary + 4, length.captured(1).toInt())).object();
                    const auto response = responseFor ? responseFor(requests.last()) :
                        replies.value(requests.size() - 1, QJsonObject{{"code", 500}, {"message", "unexpected request"}});
                    const QByteArray body = QJsonDocument(response).toJson(QJsonDocument::Compact);
                    const auto send = [socket = QPointer<QTcpSocket>(socket), body] {
                        if (!socket) return;
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) +
                            "\r\nConnection: close\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    };
                    if (holdReply) pendingReply = send; else send();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    bool listen() { return server.listen(QHostAddress::LocalHost); }
    QUrl url() const { return QUrl("http://127.0.0.1:" + QString::number(server.serverPort()) + "/api/fs/list"); }
};
QJsonObject resourceCatalog(qint64 sequence, const QString &id = "release-one", const QString &family = "magisk")
{
    const auto file = [&](const QString &name, const QString &role = QString()) {
        const QString hash = role.isEmpty() ? QString(64, 'a') : rootCatalogToolHash(role);
        return QJsonObject{{"name", name}, {"sha256", hash}, {"size", 3},
            {"cloudPath", QStringLiteral("/A秋白工作室/Root管理器/auto-resources/") + family + '/' + id + '/' + hash + '/' + name}};
    };
    QJsonObject files{{"manager", file("manager.apk")}, {"magiskboot", file("magiskboot.zip", "magiskboot")}};
    QJsonObject modules;
    if (family == "kernelsu") {
        files.insert("ksud", file("ksud.exe", "ksud")); files.insert("init", file("ksuinit"));
        modules.insert(mockDevice().kmi, file("kernelsu.ko"));
    }
    const QString now = QDateTime::currentDateTimeUtc().addSecs(-60).toString(Qt::ISODate);
    const QJsonObject set{{"id", id}, {"family", family}, {"version", "test-version"}, {"versionCode", "32704"},
        {"channel", "dev"}, {"publishedAt", now}, {"source", QJsonObject{{"repo", family == "kernelsu" ? "tiann/KernelSU" : "topjohnwu/Magisk"}}},
        {"files", files}, {"modules", modules}};
    return {{"schema", 1}, {"sequence", sequence}, {"publishedAt", now},
        {"expiresAt", QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODate)}, {"sets", QJsonArray{set}}};
}
}
QString ResourceExtractor::getResourcePath() { return ResourceDirectory(); }
QString ResourceExtractor::getAdbPath() { return ResourceDirectory() + "/adb.exe"; }
QString ResourceExtractor::getFastbootPath() { return ResourceDirectory() + "/fastboot.exe"; }
QString ResourceExtractor::getNeilImagePath() { return {}; }

class RootTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void cleanup();
    void managerSupport();
    void managerFolders();
    void lkmReleasePlans();
    void catalogFolders();
    void catalogRefreshFallback();
    void catalogChildRefreshFallback();
    void catalogPagination();
    void catalogChildFailures_data();
    void catalogChildFailures();
    void catalogResponses_data();
    void catalogResponses();
    void catalogUiRefresh();
    void catalogUnconfigured();
    void signedCatalogDownloadAndFallback();
    void signedCatalogRejectsReplay();
    void expiredCatalogNotUsed();
    void automaticTaskSnapshot();
    void selectedResourceMustMatchCatalog();
    void automaticSelectionIdentity();
    void resourceCacheReuseAndRepair();
    void resourceCacheRejectsIncomplete();
    void resourceCacheCancellation();
    void resourceCacheLockCancellation();
    void resourceCacheRejectsLinks();
    void kernelKmi();
    void kernelVersionParsing_data();
    void kernelVersionParsing();
    void kernelMismatchDetails();
    void imageGeometry();
    void partitionSelection();
    void singleImageExtraction_data();
    void singleImageExtraction();
    void imageExtractionFailures_data();
    void imageExtractionFailures();
    void metadataValidation();
    void apatchWithoutSuperKey();
    void flashGuards();
    void lkmRejectsInvalidPayloads();
    void identifyAndFastbootCache_data();
    void identifyAndFastbootCache();
    void fastbootNeedsSameDeviceCache();
    void completedWorkflow_data();
    void completedWorkflow();
    void directFlash_data();
    void directFlash();
    void refusesUnsafeFlash_data();
    void refusesUnsafeFlash();
    void cancellationAndLease();
    void compactUi();
    void nativeMagiskPatch();
    void nativeLkmPatch_data();
    void nativeLkmPatch();
    void nativePairedPreparation_data();
    void nativePairedPreparation();
    void nativeAPatchToolCompatibility();
    void nativeAPatchKeylessPatch();
private:
    void stage(RootService &service, DeviceManager::DeviceMode mode);
    std::unique_ptr<QTemporaryDir> directory;
};
void RootTests::initTestCase()
{
    QCoreApplication::setOrganizationName("OrangeToolsTests");
    QCoreApplication::setApplicationName("RootTests");
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 1));
    DeviceOperationLease::setIdleCheck([] { return !ProcessManager::hasActiveDeviceProcesses(); });
    DeviceOperationLease::setReadyCheck([](QObject *context, DeviceOperationLease::ReadyCallback next) {
        DeviceManager::instance()->whenChannelsReady(context, std::move(next));
    });
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, [](bool held) {
        if (held) DeviceManager::instance()->pauseMonitoring(); else DeviceManager::instance()->resumeMonitoring();
    });
}
void RootTests::init()
{
    directory.reset(new QTemporaryDir(QDir::tempPath() + "/root-tests-XXXXXX")); QVERIFY(directory->isValid());
    fixture = directory->path(); qputenv("ORANGE_ROOT_FIXTURE", fixture.toUtf8());
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixture + "/adb.exe"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixture + "/fastboot.exe"));
    QVERIFY(put(fixture + "/mode", "none"));
    qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", (fixture + "/device-channel.log").toUtf8());
}
void RootTests::cleanup()
{
    QVERIFY(!DeviceOperationLease::busyFor());
    DeviceManager::instance()->stopMonitoring();
    bool drained = false;
    DeviceManager::instance()->whenChannelsReady(this, [&drained](bool) { drained = true; });
    QTRY_VERIFY_WITH_TIMEOUT(drained, 5000);
    ProcessManager::stopAllProcessesAsync(this, [] {});
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasActiveDeviceProcesses(), 5000);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    directory.reset();
}
void RootTests::managerSupport()
{
    QVERIFY(Root::manager("alpha.apk").supported());
    QCOMPARE(Root::manager("APatch_11282_e8e4651_HEAD-release-signed.apk").family, Root::Family::APatch);
    QCOMPARE(Root::manager("KernelSU_v3.3.1_32680-release.apk").tag, QString("v3.3.1"));
    QVERIFY(Root::manager("SukiSU_v4.3.0-r2_41150-release.apk").supported());
    const auto updatedKsu = Root::manager("KernelSU_v3.3.1-24-g528bafc5_32704-release.apk");
    QVERIFY(updatedKsu.supported());
    QCOMPARE(updatedKsu.tag, QString("v3.3.1-24-g528bafc5"));
    QVERIFY(updatedKsu.releaseAsset.isEmpty());
    for (const auto &name : {"KernelSU_Next_v3.4.2.apk", "vivoiqooksu.apk", "../alpha.apk", "unknown.apk"})
        QVERIFY2(!Root::manager(name).supported(), name);
    for (const auto &name : {"Magisk", "alpha", "KernelSU", "SukiSU", "APatch"}) {
        const auto manager = Root::manager(QString::fromLatin1(name) + "_v9.1.2-rc1_90012-release.apk");
        QCOMPARE(manager.version, QString("9.1.2-rc1"));
        QCOMPARE(manager.versionCode, QString("90012"));
        QCOMPARE(manager.channel, QString("release"));
        QVERIFY(manager.title.contains("9.1.2-rc1"));
        QVERIFY(manager.title.contains("90012"));
        QVERIFY(manager.family != Root::Family::Unsupported);
        QCOMPARE(manager.supported(), manager.family != Root::Family::SukiSU);
    }
    QCOMPARE(Root::manager("SukiSU_v4.3.0-r2_41150-release.apk").version, QString("4.3.0-r2"));
    QCOMPARE(Root::manager("APatch_11282_e8e4651_HEAD-release-signed.apk").versionCode, QString("11282"));
    QVERIFY(Root::manager("Magisk-v28.1.apk").supported());
    QCOMPARE(Root::manager("KernelSU_v9.1.2_90012-release.apk").family, Root::Family::KernelSU);
    QVERIFY(Root::manager("KernelSU_v9.1.2_90012-release.apk").supported());
    for (const auto &name : {"KernelSU-Next_v3.4.2_34200-release.apk", "KernelSU_Next_v3.4.2_34200-release.apk", "C:alpha.apk", "x\\alpha.apk", "alpha.apk\n"})
        QVERIFY2(!Root::manager(name).supported(), name);
}
void RootTests::managerFolders()
{
    for (const auto &folder : {"Alpha", "mAgIsK", "Apatch", "KernelSu", "Sukisu"}) {
        const auto manager = Root::manager("manager.apk", folder);
        QVERIFY2(manager.supported(), qPrintable(manager.reason));
        QCOMPARE(manager.name, QString("manager.apk")); QVERIFY(manager.version.isEmpty());
        const auto expected = QString(folder).compare("Apatch", Qt::CaseInsensitive) == 0 ? Root::Family::APatch :
            QString(folder).compare("KernelSu", Qt::CaseInsensitive) == 0 ? Root::Family::KernelSU :
            QString(folder).compare("Sukisu", Qt::CaseInsensitive) == 0 ? Root::Family::SukiSU : Root::Family::Magisk;
        QCOMPARE(manager.family, expected);
    }
    QVERIFY(Root::manager("alpha_30700.apk", "Alpha").supported());
    const auto ksu = Root::manager("manager.apk", "KernelSu");
    QVERIFY(ksu.tag.isEmpty()); QVERIFY(ksu.releaseAsset.isEmpty());
    const auto suki = Root::manager("renamed.apk", "Sukisu");
    QCOMPARE(suki.tag, QString("v4.3.0-r2")); QCOMPARE(suki.releaseAsset, QString("SukiSU_v4.3.0-r2_41150-release.apk"));
    const auto updatedKsu = Root::manager("KernelSU_v3.3.1-24-g528bafc5_32704-release.apk", "KernelSu");
    QVERIFY(updatedKsu.supported()); QCOMPARE(updatedKsu.versionCode, QString("32704"));
    QCOMPARE(updatedKsu.tag, QString("v3.3.1-24-g528bafc5"));
    QVERIFY(updatedKsu.releaseAsset.isEmpty());
    for (const auto &folder : {"Next", "../Alpha", "Alpha/child", "Alpha\\child", "Alpha%2fchild"})
        QVERIFY2(!Root::manager("manager.apk", folder).supported(), folder);
    for (const auto &filename : {"../manager.apk", "C:manager.apk", "manager.apk\n", "not-an-apk.txt"})
        QVERIFY2(!Root::manager(filename, "Alpha").supported(), filename);
    QVERIFY(!Root::manager("APatch_v0.11.2_11282-release.apk", "Alpha").supported());
    QVERIFY(!Root::manager("KernelSU_Next_v3.4.2_33447-release.apk", "KernelSu").supported());
    QVERIFY(!Root::manager("vivoiqooksu.apk", "KernelSu").supported());

    auto manager = Root::manager("manager.apk", "Alpha");
    manager.path = catalogRoot + "/Alpha/manager.apk";
    QCOMPARE(Root::managerPath(manager), manager.path);
    for (const auto &path : {catalogRoot + "/Alpha/../manager.apk", catalogRoot + "/Alpha/other.apk",
             catalogRoot + "/Apatch/manager.apk", catalogRoot + "/Alpha%2fextra/manager.apk",
             QStringLiteral("/A秋白工作室/Root管理器/Alpha/manager.apk"), catalogRoot + "/Alpha/manager.apk/"}) {
        manager.path = path; QVERIFY2(Root::managerPath(manager).isEmpty(), qPrintable(path));
    }
    manager = Root::manager("alpha.apk");
    QCOMPARE(Root::managerPath(manager), QStringLiteral("/A秋白工作室/Root管理器/alpha.apk"));
    manager.name = "../alpha.apk"; QVERIFY(Root::managerPath(manager).isEmpty());
}
void RootTests::lkmReleasePlans()
{
    for (const auto &manager : {Root::manager("KernelSU_v3.3.1_32680-release.apk"),
             Root::manager("KernelSU_v3.3.1-24-g528bafc5_32704-release.apk"),
             Root::manager("KernelSU_v3.3.1-24-g528bafc5_32704-release.apk", "KernelSu"),
             Root::manager("KernelSU_v9.1.2_90012-debug.apk", "KernelSu"),
             Root::manager("manager.apk", "KernelSu")}) {
        Root::LkmRelease release; QString error;
        QVERIFY2(Root::lkmRelease(manager, &release, &error), qPrintable(error));
        QCOMPARE(release.tag, QString("v3.3.1"));
        QCOMPARE(release.baseUrl, QString("https://github.com/tiann/KernelSU/releases/download/v3.3.1/"));
        QVERIFY(release.managerAsset.isEmpty());
    }
    for (const auto &manager : {Root::manager("SukiSU_v4.3.0-r2_41150-release.apk"),
             Root::manager("manager.apk", "Sukisu")}) {
        Root::LkmRelease release; QString error;
        QVERIFY2(Root::lkmRelease(manager, &release, &error), qPrintable(error));
        QCOMPARE(release.tag, QString("v4.3.0-r2"));
        QCOMPARE(release.baseUrl, QString("https://github.com/SukiSU-Ultra/SukiSU-Ultra/releases/download/v4.3.0-r2/"));
        QCOMPARE(release.managerAsset, QString("SukiSU_v4.3.0-r2_41150-release.apk"));
    }
    auto wrongTag = Root::manager("SukiSU_v4.3.0-r2_41150-release.apk"); wrongTag.tag = "v9.1.2";
    auto wrongAsset = Root::manager("SukiSU_v4.3.0-r2_41150-release.apk"); wrongAsset.releaseAsset = "other.apk";
    for (const auto &manager : {wrongTag, wrongAsset, Root::manager("SukiSU_v9.1.2_90012-release.apk", "Sukisu"),
             Root::manager("KernelSU_Next_v3.4.2_33447-release.apk", "KernelSu"),
             Root::manager("APatch_v0.11.2_11282-release.apk", "KernelSu"), Root::manager("alpha.apk")}) {
        Root::LkmRelease release; QString error;
        QVERIFY(!Root::lkmRelease(manager, &release, &error)); QVERIFY(!error.isEmpty());
    }
}
void RootTests::catalogFolders()
{
    CatalogServer server; QVERIFY(server.listen());
    server.replies = {
        catalogResponse({catalogItem("Alpha", true), catalogItem("Apatch", true), catalogItem("KernelSu", true),
            catalogItem("Sukisu", true), catalogItem("Magisk", true), catalogItem("unknown", true),
            catalogItem("../Alpha", true), catalogItem("Alpha/child", true), catalogItem("Alpha", true), catalogItem("alpha.apk")}),
        catalogResponse({catalogItem("manager.apk"), catalogItem("nested", true), catalogItem("readme.txt"),
            catalogItem("../evil.apk"), catalogItem("bad\\evil.apk")}),
        catalogResponse({catalogItem("manager.apk")}),
        catalogResponse({catalogItem("KernelSU_v3.3.1-24-g528bafc5_32704-release.apk")}),
        catalogResponse({catalogItem("SukiSU_v4.3.0-r2_41150-release.apk")}), catalogResponse({})};
    RootService service; service.m_network.setProxy(QNetworkProxy::NoProxy); service.m_catalogUrl = server.url();
    int finished = 0; QList<Root::Manager> items; QString error;
    connect(&service, &RootService::catalogReady, this, [&](const QList<Root::Manager> &result, const QString &failure) {
        ++finished; items = result; error = failure;
    });
    service.refreshCatalog();
    QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(items.size(), 4); QCOMPARE(server.requests.size(), 6);
    QStringList paths; for (const auto &item : items) paths << item.path;
    QVERIFY(paths.contains(catalogRoot + "/Alpha/manager.apk"));
    QVERIFY(paths.contains(catalogRoot + "/Apatch/manager.apk"));
    QCOMPARE(items.first().family, Root::Family::Magisk);
    const auto ksu = std::find_if(items.cbegin(), items.cend(), [](const Root::Manager &item) {
        return item.path == catalogRoot + "/KernelSu/KernelSU_v3.3.1-24-g528bafc5_32704-release.apk";
    });
    QVERIFY(ksu != items.cend()); QCOMPARE(ksu->family, Root::Family::KernelSU); QVERIFY(ksu->supported());
    QStringList folders{"Alpha", "Apatch", "KernelSu", "Sukisu", "Magisk"};
    for (int i = 0; i < folders.size(); ++i)
        QCOMPARE(server.requests[i + 1].value("path").toString(), catalogRoot + '/' + folders[i]);
}
void RootTests::catalogRefreshFallback()
{
    CatalogServer server; QVERIFY(server.listen());
    server.replies = {QJsonObject{{"code", 403}, {"message", "Refresh without permission"}},
        catalogResponse({catalogItem("Alpha", true)}), catalogResponse({catalogItem("alpha_30700.apk")})};
    RootService service; service.m_network.setProxy(QNetworkProxy::NoProxy); service.m_catalogUrl = server.url();
    int finished = 0; QList<Root::Manager> items; QString error;
    connect(&service, &RootService::catalogReady, this, [&](const QList<Root::Manager> &result, const QString &failure) {
        ++finished; items = result; error = failure;
    });
    service.refreshCatalog(); service.refreshCatalog();
    QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
    QCOMPARE(server.requests.size(), 3);
    QVERIFY(error.isEmpty()); QCOMPARE(items.size(), 1); QCOMPARE(items.first().name, QString("alpha_30700.apk"));
    QCOMPARE(items.first().path, catalogRoot + "/Alpha/alpha_30700.apk"); QVERIFY(items.first().supported());
    QVERIFY(!service.catalogHint().isEmpty());
    QVERIFY(server.requests[0].value("refresh").toBool());
    QVERIFY(!server.requests[1].value("refresh").toBool());
    QVERIFY(!server.requests[2].value("refresh").toBool());
    QCOMPARE(server.requests[0].value("path").toString(), catalogRoot);
    QCOMPARE(server.requests[2].value("path").toString(), catalogRoot + "/Alpha");
    QCOMPARE(server.requests[0].value("page").toInt(), 1);
    QCOMPARE(server.requests[0].value("per_page").toInt(), 100);
}
void RootTests::catalogChildRefreshFallback()
{
    CatalogServer server; QVERIFY(server.listen());
    server.replies = {catalogResponse({catalogItem("Alpha", true), catalogItem("Apatch", true)}),
        QJsonObject{{"code", 403}, {"message", "Refresh without permission"}},
        catalogResponse({catalogItem("manager.apk")}), catalogResponse({catalogItem("manager.apk")})};
    RootService service; service.m_network.setProxy(QNetworkProxy::NoProxy); service.m_catalogUrl = server.url();
    int finished = 0; QList<Root::Manager> items; QString error;
    connect(&service, &RootService::catalogReady, this, [&](const QList<Root::Manager> &result, const QString &failure) {
        ++finished; items = result; error = failure;
    });
    service.refreshCatalog(); QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(items.size(), 2); QCOMPARE(server.requests.size(), 4);
    QVERIFY(!service.catalogHint().isEmpty());
    QVERIFY(server.requests[1].value("refresh").toBool());
    QVERIFY(!server.requests[2].value("refresh").toBool()); QVERIFY(!server.requests[3].value("refresh").toBool());
    QCOMPARE(server.requests[1].value("path").toString(), catalogRoot + "/Alpha");
    QCOMPARE(server.requests[2].value("path").toString(), catalogRoot + "/Alpha");
    QCOMPARE(server.requests[3].value("path").toString(), catalogRoot + "/Apatch");
}
void RootTests::catalogPagination()
{
    CatalogServer server; QVERIFY(server.listen());
    QJsonArray rootPage{catalogItem("Magisk", true)};
    for (int i = 1; i < 100; ++i) rootPage.append(catalogItem(QString("ignore-%1.txt").arg(i)));
    QJsonArray first;
    for (int i = 0; i < 100; ++i) first.append(catalogItem(QString("Magisk_v28.1_%1-release.apk").arg(28000 + i)));
    server.replies = {catalogResponse(rootPage, 101), catalogResponse({catalogItem("ignore-last.txt")}, 101),
        catalogResponse(first, 101), catalogResponse({first.first(), catalogItem("manager.apk")}, 101)};
    RootService service; service.m_network.setProxy(QNetworkProxy::NoProxy); service.m_catalogUrl = server.url();
    int finished = 0; QList<Root::Manager> items; QString error;
    connect(&service, &RootService::catalogReady, this, [&](const QList<Root::Manager> &result, const QString &failure) {
        ++finished; items = result; error = failure;
    });
    service.refreshCatalog();
    QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(items.size(), 101); QCOMPARE(server.requests.size(), 4);
    QCOMPARE(server.requests[1].value("page").toInt(), 2);
    QCOMPARE(server.requests[1].value("path").toString(), catalogRoot);
    QVERIFY(!server.requests[1].value("refresh").toBool());
    QCOMPARE(server.requests[2].value("path").toString(), catalogRoot + "/Magisk");
    QCOMPARE(server.requests[2].value("page").toInt(), 1); QVERIFY(server.requests[2].value("refresh").toBool());
    QCOMPARE(server.requests[3].value("page").toInt(), 2); QVERIFY(!server.requests[3].value("refresh").toBool());
    QStringList paths; for (const auto &item : items) paths << item.path;
    QCOMPARE(paths.removeDuplicates(), 0);
}
void RootTests::catalogResponses_data()
{
    QTest::addColumn<QJsonObject>("response"); QTest::addColumn<bool>("success");
    QTest::newRow("empty") << catalogResponse({}) << true;
    QTest::newRow("empty-null") << QJsonObject{{"code", 200}, {"data", QJsonObject{{"total", 0}, {"content", QJsonValue(QJsonValue::Null)}}}} << true;
    QTest::newRow("ignored-only") << catalogResponse({catalogItem("unknown", true), catalogItem("alpha.apk")}) << true;
    QTest::newRow("server-error") << QJsonObject{{"code", 500}, {"message", "unavailable"}} << false;
    QTest::newRow("invalid-data") << QJsonObject{{"code", 200}, {"data", "invalid"}} << false;
    QTest::newRow("too-many") << catalogResponse({}, 1001) << false;
    QTest::newRow("incomplete-page") << catalogResponse({}, 101) << false;
    QTest::newRow("zero-with-content") << catalogResponse({catalogItem("Alpha", true)}, 0) << false;
}
void RootTests::catalogResponses()
{
    QFETCH(QJsonObject, response); QFETCH(bool, success);
    CatalogServer server; QVERIFY(server.listen()); server.replies = {response};
    RootService service; service.m_network.setProxy(QNetworkProxy::NoProxy); service.m_catalogUrl = server.url();
    int finished = 0; QString error;
    connect(&service, &RootService::catalogReady, this, [&](const QList<Root::Manager> &items, const QString &failure) {
        ++finished; QVERIFY(items.isEmpty()); error = failure;
    });
    service.refreshCatalog();
    QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
    QCOMPARE(error.isEmpty(), success); QCOMPARE(server.requests.size(), 1);
}
void RootTests::catalogChildFailures_data()
{
    QTest::addColumn<QJsonObject>("response"); QTest::addColumn<QJsonObject>("next");
    QTest::newRow("server-error") << QJsonObject{{"code", 500}} << QJsonObject{};
    QTest::newRow("incomplete-page") << catalogResponse({}, 1) << QJsonObject{};
    QTest::newRow("aggregate-limit") << catalogResponse({}, 999) << QJsonObject{};
    QJsonArray tooMany, full;
    for (int i = 0; i < 101; ++i) tooMany.append(catalogItem(QString("manager-%1.apk").arg(i)));
    for (int i = 0; i < 100; ++i) full.append(catalogItem(QString("manager-%1.apk").arg(i)));
    QTest::newRow("oversized-page") << catalogResponse(tooMany, 101) << QJsonObject{};
    QTest::newRow("changed-total") << catalogResponse(full, 101) << catalogResponse({catalogItem("last.apk")}, 102);
}
void RootTests::catalogChildFailures()
{
    QFETCH(QJsonObject, response); QFETCH(QJsonObject, next);
    CatalogServer server; QVERIFY(server.listen());
    server.replies = {catalogResponse({catalogItem("Alpha", true), catalogItem("Apatch", true)}),
        catalogResponse({catalogItem("alpha_30700.apk")}), response};
    if (!next.isEmpty()) server.replies << next;
    RootService service; service.m_network.setProxy(QNetworkProxy::NoProxy); service.m_catalogUrl = server.url();
    int finished = 0; QString error;
    connect(&service, &RootService::catalogReady, this, [&](const QList<Root::Manager> &items, const QString &failure) {
        ++finished; QVERIFY(items.isEmpty()); error = failure;
    });
    service.refreshCatalog(); QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
    QVERIFY(!error.isEmpty()); QVERIFY(error.contains("Apatch"));
    QCOMPARE(server.requests.size(), next.isEmpty() ? 3 : 4);
}
void RootTests::catalogUiRefresh()
{
    CatalogServer server; QVERIFY(server.listen());
    const QString selectedPath = catalogRoot + "/Apatch/manager.apk";
    int round = 0;
    server.responseFor = [&](const QJsonObject &request) -> QJsonObject {
        const QString path = request.value("path").toString();
        if (path == catalogRoot) {
            ++round;
            if (round == 2) return {{"code", 500}};
            if (round == 3) return catalogResponse({catalogItem("Magisk", true), catalogItem("Apatch", true), catalogItem("Alpha", true)});
            if (round == 4) return catalogResponse({catalogItem("Alpha", true)});
            if (round == 1 || round == 5) return catalogResponse({catalogItem("Alpha", true), catalogItem("Apatch", true)});
            if (round == 6 || round == 7) return catalogResponse({});
        } else if (path == catalogRoot + "/Alpha") return catalogResponse({catalogItem("manager.apk")});
        else if (path == catalogRoot + "/Apatch") return catalogResponse({catalogItem("manager.apk")});
        else if (path == catalogRoot + "/Magisk") return catalogResponse({catalogItem("Magisk_v28.1_28100-release.apk")});
        return {{"code", 500}, {"message", "unexpected request"}};
    };
    RootWindow window; window.m_service->m_network.setProxy(QNetworkProxy::NoProxy); window.m_service->m_catalogUrl = server.url();
    window.resize(296, 406); window.show();
    QTRY_COMPARE_WITH_TIMEOUT(window.m_managers->count(), 2, 5000);
    QCOMPARE(window.m_catalogTimer.interval(), 15000); QVERIFY(window.m_catalogTimer.isActive());
    window.m_managers->setCurrentIndex(window.m_managers->findData(selectedPath));
    QCOMPARE(window.m_managers->currentData().toString(), selectedPath);
    window.m_status->setText("root status unchanged"); window.m_logs->setPlainText("root log unchanged");
    const QString status = window.m_status->text(), logs = window.m_logs->toPlainText();
    QVERIFY(QMetaObject::invokeMethod(&window.m_catalogTimer, "timeout", Qt::DirectConnection));
    QVERIFY(window.m_catalogSilent); QVERIFY(window.m_managers->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(!window.m_catalogLoading, 5000);
    QCOMPARE(window.m_managers->count(), 2); QCOMPARE(window.m_managers->currentData().toString(), selectedPath);
    QCOMPARE(window.m_status->text(), status); QCOMPARE(window.m_logs->toPlainText(), logs);
    QVERIFY(!window.m_refresh->toolTip().isEmpty());
    window.refreshCatalog(true);
    QTRY_COMPARE_WITH_TIMEOUT(window.m_managers->count(), 3, 5000);
    QCOMPARE(window.m_managers->currentData().toString(), selectedPath);
    window.refreshCatalog(true); window.m_service->m_busy = true; window.m_service->stateChanged();
    QVERIFY(!window.m_catalogTimer.isActive());
    QTRY_VERIFY_WITH_TIMEOUT(!window.m_catalogLoading, 5000);
    QVERIFY(window.m_catalogPending); QCOMPARE(window.m_managers->count(), 3);
    const int requestCount = server.requests.size(); window.refreshCatalog(true); QCOMPARE(server.requests.size(), requestCount);
    window.m_service->m_busy = false; window.m_service->stateChanged();
    QVERIFY(window.m_catalogTimer.isActive()); QCOMPARE(window.m_managers->count(), 1);
    server.holdReply = true;
    window.refreshCatalog(true);
    QTRY_VERIFY_WITH_TIMEOUT(bool(server.pendingReply), 5000);
    window.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&window));
    window.m_managers->showPopup();
    // The native popup may finish its show animation after showPopup returns.
    QTRY_VERIFY(window.catalogPopupOpen());
    QTest::qWait(100);
    QVERIFY(window.catalogPopupOpen());
    server.holdReply = false; std::exchange(server.pendingReply, {})();
    QTRY_VERIFY_WITH_TIMEOUT(!window.m_catalogLoading, 5000);
    QVERIFY(window.catalogPopupOpen());
    QVERIFY(window.m_catalogPending); QCOMPARE(window.m_managers->count(), 1);
    window.m_managers->hidePopup();
    QTRY_VERIFY(!window.m_catalogPending); QCOMPARE(window.m_managers->count(), 2);
    window.refreshCatalog(true);
    QTRY_VERIFY_WITH_TIMEOUT(!window.m_catalogLoading, 5000);
    QCOMPARE(window.m_managers->count(), 0); QCOMPARE(window.m_catalog.size(), 0);
    QCOMPARE(window.m_status->text(), status); QCOMPARE(window.m_logs->toPlainText(), logs);
    window.hide(); QVERIFY(!window.m_catalogTimer.isActive());
    window.show(); QVERIFY(window.m_catalogTimer.isActive());
    QTRY_VERIFY_WITH_TIMEOUT(!window.m_catalogLoading, 5000);
}
void RootTests::catalogUnconfigured()
{
    RootCatalogClient client;
    client.m_keys = QJsonObject{{"keys", QJsonArray{}}};
    client.m_cacheDirectory = fixture + "/disabled-catalog";
    QSignalSpy ready(&client, &RootCatalogClient::ready);
    client.refresh();
    QCOMPARE(ready.size(), 1);
    QVERIFY(!client.configured());
    QVERIFY(ready.first().at(1).toString().isEmpty());
    QVERIFY(client.hint().isEmpty());
    QVERIFY(!QFileInfo::exists(client.m_cacheDirectory));
    QVERIFY(!client.busy());
}
void RootTests::signedCatalogDownloadAndFallback()
{
    RootCatalogTestSigner signer; QVERIFY(signer.valid());
    CatalogServer server; QVERIFY(server.listen());
    server.fileResponse = signer.envelope(resourceCatalog(2));
    server.responseFor = [&](const QJsonObject &) -> QJsonObject {
        return {{"code", 200}, {"data", QJsonObject{{"name", "catalog-v1.json"}, {"is_dir", false},
            {"raw_url", server.url().resolved(QUrl("/catalog-v1.json")).toString()}}}};
    };
    RootCatalogClient client; client.m_keys = signer.keys(); client.m_api = server.url().resolved(QUrl("/"));
    client.m_network.setProxy(QNetworkProxy::NoProxy); client.m_cacheDirectory = fixture + "/catalog";
    QSignalSpy ready(&client, &RootCatalogClient::ready);
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
    QVERIFY2(ready.last().at(1).toString().isEmpty(), qPrintable(ready.last().at(1).toString()));
    QCOMPARE(client.catalog().value("sequence").toInteger(), 2);
    QCOMPARE(read(client.cacheFile()), server.fileResponse);
    // A bad fresh response preserves the last verified snapshot and its file.
    const QByteArray saved = server.fileResponse;
    server.fileResponse = "{invalid unsigned catalogue}";
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 5000);
    QVERIFY(!ready.last().at(1).toString().isEmpty());
    QCOMPARE(client.catalog().value("sequence").toInteger(), 2); QCOMPARE(read(client.cacheFile()), saved);
    QVERIFY(client.hint().contains(QStringLiteral("未确认最新")));
    RootCatalogClient restarted; restarted.m_keys = signer.keys(); restarted.m_cacheDirectory = client.m_cacheDirectory;
    restarted.loadCache(); QCOMPARE(restarted.catalog(), client.catalog()); QCOMPARE(restarted.m_highestSequence, 2);
}
void RootTests::signedCatalogRejectsReplay()
{
    RootCatalogTestSigner signer; QVERIFY(signer.valid());
    CatalogServer server; QVERIFY(server.listen());
    server.responseFor = [&](const QJsonObject &) -> QJsonObject {
        return {{"code", 200}, {"data", QJsonObject{{"name", "catalog-v1.json"}, {"is_dir", false},
            {"raw_url", server.url().resolved(QUrl("/catalog-v1.json")).toString()}}}};
    };
    RootCatalogClient client; client.m_keys = signer.keys(); client.m_api = server.url().resolved(QUrl("/"));
    client.m_network.setProxy(QNetworkProxy::NoProxy); client.m_cacheDirectory = fixture + "/catalog";
    QSignalSpy ready(&client, &RootCatalogClient::ready);
    server.fileResponse = signer.envelope(resourceCatalog(10));
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
    QVERIFY(ready.last().at(1).toString().isEmpty());
    const auto original = client.catalog();
    server.fileResponse = signer.envelope(resourceCatalog(9));
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 5000);
    QVERIFY(!ready.last().at(1).toString().isEmpty()); QCOMPARE(client.catalog(), original);
    server.fileResponse = signer.envelope(resourceCatalog(10, "replacement"));
    client.refresh(); QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 3, 5000);
    QVERIFY(ready.last().at(1).toString().contains(QStringLiteral("同一序号"))); QCOMPARE(client.catalog(), original);
}
void RootTests::expiredCatalogNotUsed()
{
    RootCatalogTestSigner signer; QVERIFY(signer.valid());
    auto catalog = resourceCatalog(20);
    catalog.insert("publishedAt", QDateTime::currentDateTimeUtc().addSecs(-7200).toString(Qt::ISODate));
    catalog.insert("expiresAt", QDateTime::currentDateTimeUtc().addSecs(-3600).toString(Qt::ISODate));
    auto sets = catalog.value("sets").toArray(); auto set = sets.first().toObject();
    set.insert("publishedAt", catalog.value("publishedAt")); sets[0] = set; catalog.insert("sets", sets);
    RootCatalogClient client; client.m_keys = signer.keys(); client.m_cacheDirectory = fixture + "/catalog";
    QVERIFY(QDir().mkpath(client.m_cacheDirectory)); QVERIFY(put(client.cacheFile(), signer.envelope(catalog)));
    client.loadCache(); QVERIFY(client.catalog().isEmpty()); QCOMPARE(client.m_highestSequence, 20);
    client.m_catalog = catalog; client.complete("offline"); QVERIFY(client.catalog().isEmpty());
    RootService service; service.m_verifiedCatalog = catalog;
    const auto managers = Root::Catalog::managers(catalog, mockDevice().kmi);
    QVERIFY(!managers.isEmpty()); QSignalSpy done(&service, &RootService::finished);
    service.start(QUrl("http://127.0.0.1/rom.zip"), managers.first());
    QCOMPARE(done.size(), 1); QVERIFY(!done.first().first().toBool()); QVERIFY(!service.busy());
}
void RootTests::automaticTaskSnapshot()
{
    QVERIFY(put(fixture + "/mode", "adb"));
    RootService service; service.m_verifiedCatalog = resourceCatalog(1, "initial", "kernelsu");
    service.m_rootDirectory = fixture + "/backups";
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 10000);
    // The ROM intentionally lacks a target; preparation must stop before any
    // executable download or flashing, while exposing the pinned resource ID.
    ProxyScope proxy;
    ImageRangeServer rom(storedZip({{"readme.txt", "not a ROM"}})); QVERIFY(rom.listen());
    const auto managers = Root::Catalog::managers(service.m_verifiedCatalog, mockDevice().kmi);
    QVERIFY(!managers.isEmpty()); QSignalSpy done(&service, &RootService::finished);
    service.start(rom.url(), managers.first());
    QVERIFY(service.busy());
    QCOMPARE(service.m_options.cloudApi, service.m_autoCatalog.resourceApi());
    service.m_verifiedCatalog = resourceCatalog(2, "updated-during-identification", "kernelsu");
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
    QVERIFY(!done.first().first().toBool());
    QCOMPARE(service.m_taskCatalog.value("sequence").toInteger(), 1);
    QCOMPARE(service.m_options.manager.resourceSet.value("id").toString(), QString("initial"));
    QVERIFY(!read(fixture + "/commands").contains("flash "));
}
void RootTests::selectedResourceMustMatchCatalog()
{
    RootService service; service.m_verifiedCatalog = resourceCatalog(1);
    const auto managers = Root::Catalog::managers(service.m_verifiedCatalog, {}, false);
    QVERIFY(!managers.isEmpty());
    auto chosen = managers.first();
    chosen.resourceSet.insert("versionCode", "999999");
    QSignalSpy done(&service, &RootService::finished);
    service.start(QUrl("https://example.com/rom.zip"), chosen);
    QCOMPARE(done.size(), 1);
    QVERIFY(!done.first().first().toBool());
    QVERIFY(done.first().at(1).toString().contains(QStringLiteral("重新选择")));
    QVERIFY(!service.busy()); QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::automaticSelectionIdentity()
{
    RootWindow window;
    auto current = Root::manager("KernelSU_v3.3.1_32680-release.apk");
    current.automatic = true; current.automaticType = "kernelsu";
    current.title = "KernelSU auto 32680";
    current.resourceSet = QJsonObject{{"id", "old"}};
    auto manual = Root::manager("alpha.apk");
    window.applyCatalog({current, manual});
    QCOMPARE(window.m_managers->currentData().toString(), QString("auto:kernelsu"));
    current.name = "KernelSU_v3.3.1_32704-release.apk";
    current.path = "/different/new/path.apk"; current.title = "KernelSU auto 32704";
    current.resourceSet = QJsonObject{{"id", "new"}};
    window.applyCatalog({current, manual});
    QCOMPARE(window.m_managers->currentData().toString(), QString("auto:kernelsu"));
    QCOMPARE(window.m_catalog[window.m_managers->currentIndex()].resourceSet.value("id").toString(), QString("new"));
    window.m_managers->setCurrentIndex(1);
    current.title = "KernelSU auto next";
    window.applyCatalog({current, manual});
    QCOMPARE(window.m_managers->currentData().toString(), QString("alpha.apk"));
}
void RootTests::resourceCacheReuseAndRepair()
{
    const QByteArray bytes("verified-resource-original");
    const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const Root::CacheSpec spec{"ksud.exe", hash, bytes.size()};
    const QString cache = fixture + "/cache";
    const auto state = std::make_shared<Root::TaskState>();
    int downloads = 0;
    const auto fetch = [&](const QString &path) { ++downloads; if (!put(path, bytes)) throw QString("fixture write failed"); };
    const QString first = fixture + "/first/ksud.exe", second = fixture + "/second/ksud.exe";
    try {
        QCOMPARE(Root::cacheResource(spec, cache, first, state, fetch), first);
        QCOMPARE(read(first), bytes); QCOMPARE(downloads, 1);
        // A patcher may change its private copy; the next task gets originals.
        QVERIFY(put(first, "modified-by-patcher"));
        Root::cacheResource(spec, cache, second, state, fetch);
        QCOMPARE(read(second), bytes); QCOMPARE(downloads, 1);
        QVERIFY(put(cache + '/' + QString::fromLatin1(hash), "corrupt"));
        Root::cacheResource(spec, cache, second, state, fetch);
        QCOMPARE(downloads, 2); QCOMPARE(read(second), bytes);
        QCOMPARE(read(cache + '/' + QString::fromLatin1(hash)), bytes);
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
}
void RootTests::resourceCacheRejectsIncomplete()
{
    const QByteArray bytes("complete-resource");
    const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const Root::CacheSpec spec{"module.ko", hash, bytes.size()};
    const auto state = std::make_shared<Root::TaskState>();
    const QString cache = fixture + "/cache", output = fixture + "/module.ko";
    bool refused = false;
    try { Root::cacheResource(spec, cache, output, state, [](const QString &path) { put(path, "short"); }); }
    catch (const QString &) { refused = true; }
    QVERIFY(refused); QVERIFY(!QFileInfo::exists(output));
    QVERIFY(!QFileInfo::exists(cache + '/' + QString::fromLatin1(hash)));
    QCOMPARE(QDir(cache).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).size(), 0);
    try { Root::cacheResource(spec, cache, output, state, [&](const QString &path) { put(path, bytes); }); }
    catch (const QString &error) { QFAIL(qPrintable(error)); }
    QCOMPARE(read(output), bytes);
}
void RootTests::resourceCacheCancellation()
{
    const QByteArray bytes("cancelled-resource");
    const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const Root::CacheSpec spec{"ksuinit", hash, bytes.size()};
    const auto state = std::make_shared<Root::TaskState>();
    const QString cache = fixture + "/cache", output = fixture + "/ksuinit";
    bool refused = false;
    try {
        Root::cacheResource(spec, cache, output, state, [&](const QString &path) { put(path, bytes); state->cancel.store(true); });
    } catch (const QString &error) { refused = error.contains(QStringLiteral("取消")); }
    QVERIFY(refused); QVERIFY(!QFileInfo::exists(output));
    QVERIFY(!QFileInfo::exists(cache + '/' + QString::fromLatin1(hash)));
}
void RootTests::resourceCacheLockCancellation()
{
    const QByteArray bytes("locked-resource");
    const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const Root::CacheSpec spec{"ksud.exe", hash, bytes.size()};
    const auto state = std::make_shared<Root::TaskState>();
    const QString cache = fixture + "/cache"; QVERIFY(QDir().mkpath(cache));
    QLockFile held(cache + '/' + QString::fromLatin1(hash) + ".lock"); QVERIFY(held.tryLock());
    auto cancellation = QtConcurrent::run([state] { QThread::msleep(100); state->cancel.store(true); });
    bool fetched = false, refused = false;
    try { Root::cacheResource(spec, cache, fixture + "/ksud.exe", state, [&](const QString &) { fetched = true; }); }
    catch (const QString &error) { refused = error.contains(QStringLiteral("取消")); }
    cancellation.waitForFinished();
    QVERIFY(refused); QVERIFY(!fetched); QVERIFY(held.isLocked());
    QVERIFY(!QFileInfo::exists(fixture + "/ksud.exe"));
}
void RootTests::resourceCacheRejectsLinks()
{
#ifdef Q_OS_WIN
    const QByteArray bytes("linked-resource");
    const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    const Root::CacheSpec spec{"ksud.exe", hash, bytes.size()};
    const auto state = std::make_shared<Root::TaskState>();
    const QString cache = fixture + "/cache"; QVERIFY(QDir().mkpath(cache));
    const QString target = fixture + "/preserved-user-file";
    const QString link = cache + '/' + QString::fromLatin1(hash);
    QVERIFY(put(target, bytes));
    if (!CreateSymbolicLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(link).utf16()),
            reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(target).utf16()), 2))
        QSKIP("Windows file symlink creation is unavailable for this account");
    bool fetched = false, refused = false;
    try { Root::cacheResource(spec, cache, fixture + "/ksud.exe", state, [&](const QString &) { fetched = true; }); }
    catch (const QString &) { refused = true; }
    QVERIFY(refused); QVERIFY(!fetched); QCOMPARE(read(target), bytes);
    QVERIFY(QFileInfo(link).isSymLink());
#else
    QSKIP("Windows reparse-point check");
#endif
}
void RootTests::kernelKmi()
{
    QCOMPARE(Root::kmi("6.1.75-android14-11-gabcdef"), QString("android14-6.1"));
    QCOMPARE(Root::kmi("5.10.198-android12-9-gabc"), QString("android12-5.10"));
    QVERIFY(Root::kmi("5.15.148-vendor").isEmpty());
    QVERIFY(Root::kmi("Linux version 6.1.75").isEmpty());
}
void RootTests::kernelVersionParsing_data()
{
    QTest::addColumn<QByteArray>("image");
    QTest::addColumn<bool>("matches");
    const QByteArray banner("Linux version 5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987 (build-user@build-host) (Android clang) #1 SMP PREEMPT\n");
    const QByteArray format("Linux version %s (%s)");
    QTest::newRow("stock-banner") << banner << true;
    QTest::newRow("fuxi-format-before-banner") << (QByteArray(32, '\0') + format + '\0' + QByteArray(64, '\0') + banner + '\0') << true;
    QTest::newRow("format-after-banner") << (banner + '\0' + format + '\0') << true;
    QTest::newRow("duplicate-same-banner") << (banner + '\0' + banner) << true;
    QTest::newRow("format-only") << format << false;
    QTest::newRow("missing-banner") << QByteArray(128, '\0') << false;
    QTest::newRow("incomplete-version") << QByteArray("Linux version 5.15 (build-user)") << false;
    QTest::newRow("no-build-banner") << QByteArray("Linux version 5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987") << false;
    QTest::newRow("different-version") << QByteArray("Linux version 5.15.180-android13-8-00021-g6f2f96be86b9-ab13729987 (build-user)") << false;
    QTest::newRow("same-kmi-different-suffix") << QByteArray("Linux version 5.15.178-android13-8-00021-g111111111111-ab13729987 (build-user)") << false;
    QTest::newRow("ambiguous-banners") << (banner + '\0' + QByteArray("Linux version 6.1.75-android14-11-gabcdef (build-user)")) << false;
}
void RootTests::kernelVersionParsing()
{
    QFETCH(QByteArray, image); QFETCH(bool, matches);
    QString error;
    QCOMPARE(Root::kernelMatches(image, "5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987", &error), matches);
    QCOMPARE(error.isEmpty(), matches);
}
void RootTests::kernelMismatchDetails()
{
    const QString device = "5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987";
    const QString rom = "5.15.180-android13-8-00021-g6f2f96be86b9-ab13729987";
    QString error;
    QVERIFY(!Root::kernelMatches("Linux version " + rom.toLatin1() + " (build-user)", device, &error));
    QVERIFY(error.contains(device));
    QVERIFY(error.contains(rom));
}
void RootTests::imageGeometry()
{
    QByteArray bytes(4096, 0); bytes.replace(0, 8, "ANDROID!");
    const auto word = [&bytes](int offset, quint32 value) { qToLittleEndian(value, reinterpret_cast<uchar *>(bytes.data() + offset)); };
    word(40, 4); word(12, 4096);
    Root::BootHeader h; QString error;
    QVERIFY(Root::bootHeader(bytes, 8192, &h, &error));
    QCOMPARE(h.kernelSize, quint32(0)); QCOMPARE(h.ramdiskSize, quint32(4096));
    QVERIFY(!Root::bootHeader(bytes, 8191, &h, &error));
    word(40, 8); QVERIFY(!Root::bootHeader(bytes, 8192, &h, &error));
    word(40, 0); word(36, 1234); QVERIFY(!Root::bootHeader(bytes, 8192, &h, &error));
    QVERIFY(!Root::bootHeader("ANDROID!", 8192, &h, &error));
}
void RootTests::partitionSelection()
{
    auto device = mockDevice(); QString error;
    for (const auto &family : {Root::Family::Magisk, Root::Family::KernelSU, Root::Family::SukiSU}) {
        for (const auto &kernel : {"5.15.178-android13-8-build", "6.1.75-android14-11-build", "6.6.1"}) {
            device.kernel = kernel;
            QCOMPARE(Root::selectPartition(family, device, &error), QString("init_boot"));
            QCOMPARE(Root::selectPartition(Root::Family::APatch, device, &error), QString("boot"));
        }
        for (const auto &kernel : {"5.10.209-android12-9-build", "5.4.1", "4.19.0"}) {
            device.kernel = kernel;
            QCOMPARE(Root::selectPartition(family, device, &error), QString("boot"));
        }
        for (const auto &kernel : {"5.11.0", "5.14.9", "unknown", ""}) {
            device.kernel = kernel; error.clear();
            QVERIFY(Root::selectPartition(family, device, &error).isEmpty()); QVERIFY(!error.isEmpty());
            QCOMPARE(Root::selectPartition(Root::Family::APatch, device, &error), QString("boot"));
        }
    }
    device = mockDevice(); device.partitions = {"boot_a"};
    QVERIFY(Root::selectPartition(Root::Family::Magisk, device, &error).isEmpty());
    device.partitions = {"init_boot_a"};
    QVERIFY(Root::selectPartition(Root::Family::APatch, device, &error).isEmpty());
}
void RootTests::singleImageExtraction_data()
{
    QTest::addColumn<QString>("format"); QTest::addColumn<QString>("kernel");
    QTest::addColumn<int>("family"); QTest::addColumn<QString>("target");
    for (const auto &format : {QString("zip"), QString("payload"), QString("payload-zip")}) {
        QTest::newRow(qPrintable(format + "-new-kernel")) << format << QString("5.15.178-android13-8-build") << int(Root::Family::KernelSU) << QString("init_boot");
        QTest::newRow(qPrintable(format + "-old-kernel")) << format << QString("5.10.209-android12-9-build") << int(Root::Family::Magisk) << QString("boot");
        QTest::newRow(qPrintable(format + "-apatch")) << format << QString("6.1.75-android14-11-build") << int(Root::Family::APatch) << QString("boot");
    }
}
void RootTests::singleImageExtraction()
{
    QFETCH(QString, format); QFETCH(QString, kernel); QFETCH(int, family); QFETCH(QString, target);
    const QByteArray boot(8192, 'b'), init(8192, 'i');
    const QString other = target == "boot" ? "init_boot" : "boot";
    const QByteArray payload = payloadImages(target.toLatin1(), boot, init);
    const QByteArray source = format == "zip" ? storedZip({{"images/boot.img", boot}, {"images/init_boot.img", init}}, ("images/" + other + ".img").toLatin1()) :
        format == "payload" ? payload : storedZip({{"payload.bin", payload}});
    ProxyScope proxy; ImageRangeServer server(source); QVERIFY(server.listen());
    Root::PrepareOptions options; options.source = server.url(); options.device = mockDevice(); options.device.kernel = kernel;
    QString error; QCOMPARE(Root::selectPartition(Root::Family(family), options.device, &error), target);
    const auto state = std::make_shared<Root::TaskState>(); const QString output = fixture + "/original";
    auto result = QtConcurrent::run([options, target, output, state] {
        try { Root::extractImage(options, target, output, state); return QString(); }
        catch (const QString &error) { return error; }
    });
    QTRY_VERIFY_WITH_TIMEOUT(result.isFinished(), 15000);
    QVERIFY2(result.result().isEmpty(), qPrintable(result.result()));
    QCOMPARE(read(output + '/' + target + ".img"), target == "boot" ? boot : init);
    QVERIFY(!QFileInfo::exists(output + '/' + other + ".img"));
    QCOMPARE(QDir(output).entryList({"*.img"}, QDir::Files), QStringList{target + ".img"});
    if (target == "init_boot") QVERIFY(state->messages.contains(QStringLiteral("init_boot 不包含内核，ROM 未提供版本元数据")));
}
void RootTests::imageExtractionFailures_data()
{
    QTest::addColumn<QString>("scenario");
    for (const auto &scenario : {"missing-target", "duplicate-target", "target-bad-crc", "wrong-build", "wrong-device", "matching-metadata"})
        QTest::newRow(scenario) << QString(scenario);
}
void RootTests::imageExtractionFailures()
{
    QFETCH(QString, scenario);
    const QByteArray init(8192, 'i'); QVector<QPair<QByteArray, QByteArray>> entries;
    if (scenario != "missing-target") entries << qMakePair(QByteArray("init_boot.img"), init);
    entries << qMakePair(QByteArray("boot.img"), QByteArray(8192, 'b'));
    if (scenario == "duplicate-target") entries << qMakePair(QByteArray("images/init_boot.img"), init);
    const auto device = mockDevice();
    if (scenario.endsWith("metadata") || scenario == "wrong-build" || scenario == "wrong-device") {
        const QString metadata = "pre-device=" + (scenario == "wrong-device" ? QString("other") : device.codename) +
            "\npost-build=" + (scenario == "wrong-build" ? QString("other-build") : device.fingerprint) + '\n';
        entries << qMakePair(QByteArray("META-INF/com/android/metadata"), metadata.toUtf8());
    }
    ProxyScope proxy; ImageRangeServer server(storedZip(entries, scenario == "target-bad-crc" ? QByteArray("init_boot.img") : QByteArray())); QVERIFY(server.listen());
    Root::PrepareOptions options; options.source = server.url(); options.device = device;
    const QString output = fixture + "/original"; const auto state = std::make_shared<Root::TaskState>();
    auto result = QtConcurrent::run([options, output, state] {
        try { Root::extractImage(options, "init_boot", output, state); return QString(); }
        catch (const QString &error) { return error; }
    });
    QTRY_VERIFY_WITH_TIMEOUT(result.isFinished(), 15000);
    if (scenario == "matching-metadata") {
        QVERIFY2(result.result().isEmpty(), qPrintable(result.result()));
        QCOMPARE(read(output + "/init_boot.img"), init);
        QVERIFY(state->messages.contains(QStringLiteral("init_boot 不包含内核，仅核对可用 ROM 元数据")));
    } else { QVERIFY(!result.result().isEmpty()); QVERIFY(!QFileInfo::exists(output + "/init_boot.img")); }
    QVERIFY(!QFileInfo::exists(output + "/boot.img"));
}
void RootTests::metadataValidation()
{
    const auto d = mockDevice(); QString error;
    QVERIFY(Root::metadataMatches({{"pre-device", "other|mock"}, {"post-build", d.fingerprint}}, d, &error));
    QVERIFY(!Root::metadataMatches({{"post-build", "other-build"}}, d, &error));
    QVERIFY(!Root::metadataMatches({{"pre-device", "different"}}, d, &error));
}
void RootTests::apatchWithoutSuperKey()
{
    const QString tool = fixture + "/kptools.exe"; QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), tool));
    QByteArray image(8192, 0); image.replace(0, 8, "ANDROID!");
    qToLittleEndian<quint32>(4, reinterpret_cast<uchar *>(image.data() + 40));
    qToLittleEndian<quint32>(4096, reinterpret_cast<uchar *>(image.data() + 8));
    QVERIFY(put(fixture + "/boot.img", image));
    Root::PrepareOptions options; options.manager = Root::manager("APatch_11282.apk");
    Root::PatchTools tools; tools.kptools = tool;
    try {
        const QString output = Root::patchImage(options, tools, fixture + "/boot.img", fixture, fixture + "/patch", std::make_shared<Root::TaskState>());
        QVERIFY(read(output) != image); Root::BootHeader header; QString error;
        QVERIFY2(Root::bootHeader(read(output).left(4096), quint64(QFileInfo(output).size()), &header, &error), qPrintable(error));
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
    const auto commands = read(fixture + "/commands");
    QVERIFY(commands.contains("kptools -p -i kernel.original -k "));
    QVERIFY(!commands.contains(" -S ")); QVERIFY(!commands.contains(" -s ")); QVERIFY(!commands.contains("--superkey"));
    QVERIFY(commands.contains("kptools repack "));
}
void RootTests::flashGuards()
{
    const auto d = mockDevice(); QString target, error;
    QVERIFY(Root::flashTarget(d.serial, d.codename, d, "init_boot", "no", "0x800000", 4096, &target, &error));
    QCOMPARE(target, QString("init_boot"));
    QVERIFY(Root::flashTarget(d.serial, d.codename, d, "boot", "no", {}, 4096, &target, &error));
    QCOMPARE(target, QString("boot"));
    QVERIFY(!Root::flashTarget("other", d.codename, d, "init_boot", "no", "0x800000", 4096, &target, &error));
    QVERIFY(!Root::flashTarget(d.serial, "other", d, "init_boot", "no", "0x800000", 4096, &target, &error));
    QVERIFY(!Root::flashTarget(d.serial, d.codename, d, "init_boot", "yes", "0x800000", 4096, &target, &error));
    for (const auto &size : {"4095", "0", "invalid"})
        QVERIFY(!Root::flashTarget(d.serial, d.codename, d, "init_boot", "no", size, 4096, &target, &error));
    QCOMPARE(Root::fastbootValue("(bootloader) partition-size:init_boot_a: 0x800000\r\nFinished. Total time: 0.1s", "partition-size:init_boot_a"), QString("0x800000"));
    QVERIFY(Root::fastbootValue("(bootloader) partition-size:init_boot: \r\nFinished. Total time: 0.1s", "partition-size:init_boot").isEmpty());
}
void RootTests::identifyAndFastbootCache_data()
{
    QTest::addColumn<QByteArray>("reportedLocked");
    QTest::newRow("unlocked") << QByteArray("0");
    QTest::newRow("hidden-bl") << QByteArray("1");
    QTest::newRow("unknown-bl") << QByteArray();
}
void RootTests::identifyAndFastbootCache()
{
    QFETCH(QByteArray, reportedLocked);
    QVERIFY(put(fixture + "/adb-locked", reportedLocked));
    QVERIFY(put(fixture + "/mode", "adb"));
    RootService service; QSignalSpy done(&service, &RootService::finished);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 10000);
    service.inspect(); QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
    QVERIFY(done.first().first().toBool()); QCOMPARE(service.device().kernel, mockDevice().kernel);
    QVERIFY(service.device().partitions.contains("init_boot_a"));
    QCOMPARE(service.m_cache.value("mock-serial").fingerprint, mockDevice().fingerprint);
    const auto data = read(fixture + "/commands"); QVERIFY(data.contains("-s mock-serial shell"));
    QVERIFY(!data.contains("ro.boot.flash.locked"));
    QVERIFY(!data.contains("flash "));
}
void RootTests::lkmRejectsInvalidPayloads()
{
    Root::PrepareOptions o; o.manager = Root::manager("KernelSU_v3.3.1_32680-release.apk"); o.device = mockDevice();
    QVERIFY(put(fixture + "/kernelsu.ko", "<html>download error</html>"));
    bool refused = false;
    try { Root::patchImage(o, {}, fixture + "/unused.img", fixture, fixture + "/patch", std::make_shared<Root::TaskState>()); }
    catch (const QString &error) { refused = error.contains("ARM64 ELF"); }
    QVERIFY(refused); QVERIFY(!QFileInfo::exists(fixture + "/patch/patched.img"));
}
void RootTests::stage(RootService &service, DeviceManager::DeviceMode mode)
{
    QVERIFY(put(fixture + "/mode", mode == DeviceManager::ADB ? "adb" : "fastboot"));
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), mode, 10000);
    service.m_cache.insert("mock-serial", mockDevice());
    QVERIFY(service.begin(false));
    QVERIFY(put(fixture + "/patched.img", QByteArray(8192, 'p')));
    service.m_result.directory = fixture;
    service.m_result.partition = "init_boot";
    service.m_result.patched = fixture + "/patched.img";
    service.m_result.apk = fixture + "/alpha.apk";
    QVERIFY(put(service.m_result.apk, "mock-apk"));
    service.m_result.apkHash = QCryptographicHash::hash(read(service.m_result.apk), QCryptographicHash::Sha256).toHex();
    service.m_result.patchedHash = QCryptographicHash::hash(read(fixture + "/patched.img"), QCryptographicHash::Sha256).toHex();
}
void RootTests::fastbootNeedsSameDeviceCache()
{
    QVERIFY(put(fixture + "/mode", "fastboot"));
    RootService service; QSignalSpy done(&service, &RootService::finished);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::Fastboot, 10000);
    QVERIFY(!service.begin(false)); QCOMPARE(done.size(), 1);
    service.m_cache.insert("different-device", mockDevice());
    QVERIFY(!service.begin(false)); QCOMPARE(done.size(), 2);
    QVERIFY(!DeviceOperationLease::busyFor());
    QVERIFY(!read(fixture + "/commands").contains("flash "));
}
void RootTests::completedWorkflow_data()
{
    QTest::addColumn<int>("mode"); QTest::addColumn<bool>("userspace");
    QTest::addColumn<QByteArray>("reportedUnlocked");
    QTest::newRow("adb-reboot") << int(DeviceManager::ADB) << false << QByteArray("yes");
    QTest::newRow("fastboot-direct") << int(DeviceManager::Fastboot) << false << QByteArray("yes");
    QTest::newRow("fastbootd-transition") << int(DeviceManager::Fastboot) << true << QByteArray("yes");
    QTest::newRow("adb-hidden-bl") << int(DeviceManager::ADB) << false << QByteArray("no");
    QTest::newRow("fastboot-hidden-bl") << int(DeviceManager::Fastboot) << false << QByteArray("no");
    QTest::newRow("fastboot-unknown-bl") << int(DeviceManager::Fastboot) << false << QByteArray();
    QTest::newRow("fastboot-unsupported-bl-query") << int(DeviceManager::Fastboot) << false << QByteArray("unsupported");
}
void RootTests::completedWorkflow()
{
    QFETCH(int, mode); QFETCH(bool, userspace); QFETCH(QByteArray, reportedUnlocked);
    QVERIFY(put(fixture + "/adb-locked", "1"));
    QVERIFY(put(fixture + "/fastboot-unlocked", reportedUnlocked));
    if (userspace) QVERIFY(put(fixture + "/userspace", "yes"));
    RootService service; stage(service, DeviceManager::DeviceMode(mode));
    bool ready = false;
    DeviceOperationLease::whenReady(&service, [&ready](bool ok) { ready = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(ready, 5000);
    // Ignore general device-information polling before the exclusive Root job.
    QVERIFY(put(fixture + "/commands", {}));
    QByteArray commands;
    connect(&service, &RootService::finished, this, [&commands] { commands = read(fixture + "/commands"); });
    QSignalSpy done(&service, &RootService::finished);
    service.enterFastboot();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
    QVERIFY2(done.first().first().toBool(), qPrintable(done.first().at(1).toString()));
    QVERIFY(commands.contains("fastboot -s mock-serial flash init_boot "));
    QVERIFY(commands.contains("adb -s mock-serial install -r"));
    QCOMPARE(commands.count("flash init_boot "), 1);
    QVERIFY(!commands.contains("ro.boot.flash.locked"));
    QVERIFY(!commands.contains("getvar unlocked"));
    QVERIFY(!commands.contains("getvar has-slot:"));
    QVERIFY(!commands.contains("getvar current-slot"));
    if (mode == int(DeviceManager::ADB)) QVERIFY(commands.contains("adb -s mock-serial reboot bootloader"));
    if (userspace) QVERIFY(commands.contains("fastboot -s mock-serial reboot bootloader"));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::directFlash_data()
{
    QTest::addColumn<QByteArray>("scenario"); QTest::addColumn<QString>("partition"); QTest::addColumn<bool>("success");
    for (const auto &s : {"size-unsupported", "size-empty", "slot-changed"})
        QTest::newRow(s) << QByteArray("direct-") + s << QString("init_boot") << true;
    QTest::newRow("boot-target") << QByteArray("direct-boot") << QString("boot") << true;
    for (const auto &s : {"size-usb", "size-denied", "size-zero", "size-invalid"})
        QTest::newRow(s) << QByteArray("direct-") + s << QString("init_boot") << false;
}
void RootTests::directFlash()
{
    QFETCH(QByteArray, scenario); QFETCH(QString, partition); QFETCH(bool, success);
    const auto mode = scenario == "direct-slot-changed" ? DeviceManager::ADB : DeviceManager::Fastboot;
    RootService service; stage(service, mode);
    bool ready = false;
    DeviceOperationLease::whenReady(&service, [&ready](bool ok) { ready = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(ready, 5000);
    QVERIFY(put(fixture + "/scenario", scenario));
    service.m_result.partition = partition;
    QVERIFY(put(fixture + "/commands", {}));
    QByteArray commands;
    connect(&service, &RootService::finished, this, [&commands] { commands = read(fixture + "/commands"); });
    QSignalSpy done(&service, &RootService::finished); service.enterFastboot();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 25000);
    QVERIFY2(done.first().first().toBool() == success, qPrintable(done.first().at(1).toString()));
    if (success) {
        QVERIFY2(commands.contains(("getvar partition-size:" + partition + '\n').toUtf8()), commands.constData());
        QVERIFY(commands.contains(("fastboot -s mock-serial flash " + partition + ' ').toUtf8()));
        QCOMPARE(commands.count("fastboot -s mock-serial flash "), 1);
        QVERIFY(commands.contains("adb -s mock-serial install -r"));
        QVERIFY(!commands.contains("flash init_boot_a"));
        QVERIFY(!commands.contains("flash init_boot_b"));
        QVERIFY(!commands.contains("flash boot_a"));
        QVERIFY(!commands.contains("flash boot_b"));
    } else {
        QVERIFY2(!commands.contains("fastboot -s mock-serial flash "), commands.constData());
        QVERIFY(!commands.contains("install -r"));
        QVERIFY(!commands.contains("fastboot -s mock-serial reboot"));
    }
    QVERIFY(!commands.contains("ro.boot.flash.locked"));
    QVERIFY(!commands.contains("getvar unlocked"));
    QVERIFY(!commands.contains("getvar has-slot:"));
    QVERIFY(!commands.contains("getvar current-slot"));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::refusesUnsafeFlash_data()
{
    QTest::addColumn<QByteArray>("scenario");
    for (const auto &s : {"wrong-serial", "wrong-product", "small-partition", "tampered", "failed-flash", "failed-locked-flash", "failed-locked-flash-zero-exit", "failed-install"}) QTest::newRow(s) << QByteArray(s);
}
void RootTests::refusesUnsafeFlash()
{
    QFETCH(QByteArray, scenario);
    QVERIFY(put(fixture + "/scenario", scenario));
    RootService service; stage(service, DeviceManager::Fastboot);
    if (scenario == "tampered") QVERIFY(put(fixture + "/patched.img", "replaced"));
    QSignalSpy done(&service, &RootService::finished); service.enterFastboot();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 25000);
    QVERIFY(!done.first().first().toBool());
    const auto commands = read(fixture + "/commands");
    QCOMPARE(commands.count("flash init_boot "), scenario.startsWith("failed-") ? 1 : 0);
    if (scenario.startsWith("failed-") && scenario != "failed-install") {
        QVERIFY(!commands.contains("install -r"));
        QVERIFY(!commands.contains("fastboot -s mock-serial reboot"));
    }
    if (scenario.startsWith("failed-locked-flash")) {
        QVERIFY(done.first().at(1).toString().contains("FAILED (remote: 'Flashing is not allowed in Lock State')"));
        QCOMPARE(read(fixture + "/mode"), QByteArray("fastboot"));
        QVERIFY(!service.m_flashed);
    }
    QVERIFY(!commands.contains("getvar has-slot:"));
    QVERIFY(!commands.contains("getvar current-slot"));
    QVERIFY(!commands.contains("getvar unlocked"));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::cancellationAndLease()
{
    RootService service; stage(service, DeviceManager::Fastboot);
    QSignalSpy done(&service, &RootService::finished);
    service.m_critical = true; service.cancel(); QVERIFY(service.busy()); QVERIFY(!service.m_task->cancel.load());
    service.m_critical = false; service.cancel();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
    QVERIFY(!read(fixture + "/commands").contains("flash "));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::compactUi()
{
    QWidget host; host.resize(296, 452);
    auto *layout = new QVBoxLayout(&host); layout->setContentsMargins(0, 0, 0, 0); layout->setSpacing(0);
    auto *header = new QLabel(QStringLiteral("‹    Root 工具"), &host); header->setFixedHeight(46); header->setContentsMargins(16, 0, 0, 0); layout->addWidget(header);
    auto *window = new RootWindow(&host); layout->addWidget(window, 1);
    host.show(); QTest::qWait(100);
    window->m_service->catalogReady({Root::manager("alpha.apk"), Root::manager("KernelSU_v3.3.1-24-g528bafc5_32704-release.apk", "KernelSu"), Root::manager("APatch_11282_e8e4651_HEAD-release-signed.apk"), Root::manager("vivoiqooksu.apk")}, {});
    window->m_url->setText("https://example.com/ota.zip");
    QCOMPARE(host.size(), QSize(296, 452));
    QVERIFY(window->height() <= 406);
    QVERIFY(window->m_start->geometry().bottom() < window->height());
    QVERIFY(window->m_output->geometry().right() < window->width());
    QVERIFY(!window->m_start->isEnabled());
    window->m_managers->setCurrentIndex(1);
    QVERIFY(window->m_managers->currentText().contains("32704"));
    QVERIFY(!window->m_managers->currentText().contains(QStringLiteral("未适配")));
    QVERIFY(window->m_managers->model()->flags(window->m_managers->model()->index(1, 0)).testFlag(Qt::ItemIsEnabled));
    window->m_managers->setCurrentIndex(2);
    QCOMPARE(window->m_pages->count(), 2); QCOMPARE(window->m_pages->currentWidget(), window->m_main);
    for (const auto *button : window->findChildren<QPushButton *>()) QVERIFY(button->text() != QStringLiteral("密钥"));
    for (const auto *input : window->findChildren<QLineEdit *>()) QVERIFY(input->echoMode() != QLineEdit::Password);
    window->m_managers->setCurrentIndex(0);
    const QString screenshot = qEnvironmentVariable("ORANGE_ROOT_SCREENSHOT");
    if (!screenshot.isEmpty()) QVERIFY(host.grab().save(screenshot));
    window->m_pages->setCurrentWidget(window->m_logsPage); QVERIFY(window->dismissOverlay()); QVERIFY(!window->dismissOverlay());
}
void RootTests::nativeMagiskPatch()
{
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for the native tool integration fixture");
    const QString work = fixture + "/stock"; QVERIFY(QDir().mkpath(work)); QVERIFY(put(work + "/init", "stock-init"));
    QProcess cpio; cpio.setWorkingDirectory(work); cpio.start(tools + "/magiskboot/magiskboot.exe", {"cpio", "ramdisk.cpio", "add 0750 init init"});
    QVERIFY(cpio.waitForFinished(10000)); QCOMPARE(cpio.exitCode(), 0);
    const QByteArray ramdisk = read(work + "/ramdisk.cpio"); QVERIFY(!ramdisk.isEmpty());
    QByteArray header(4096, 0); header.replace(0, 8, "ANDROID!");
    qToLittleEndian(quint32(ramdisk.size()), reinterpret_cast<uchar *>(header.data() + 12));
    qToLittleEndian(quint32(1584), reinterpret_cast<uchar *>(header.data() + 20));
    qToLittleEndian(quint32(4), reinterpret_cast<uchar *>(header.data() + 40));
    QByteArray image = header + ramdisk; while (image.size() % 4096) image += '\0';
    QVERIFY(put(fixture + "/init_boot.img", image));
    // APK resources are downloaded separately by the task, then extracted only
    // into its private TEMP folder. No real device or ROM is involved.
    Root::PrepareOptions o; o.manager = Root::manager("alpha.apk"); o.device = mockDevice();
    Root::PatchTools t; t.magiskboot = tools + "/magiskboot/magiskboot.exe";
    auto state = std::make_shared<Root::TaskState>();
    try {
        const QString output = Root::patchImage(o, t, fixture + "/init_boot.img", tools + "/alpha-resources", fixture + "/patch", state);
        QVERIFY(QFileInfo(output).size() > 4096); QVERIFY(read(output) != image);
        QVERIFY(put(tools + "/synthetic-init-boot.img", image));
        // Repatching must reject a Magisk ramdisk.
        bool refused = false;
        try { Root::patchImage(o, t, output, tools + "/alpha-resources", fixture + "/again", state); } catch (const QString &) { refused = true; }
        QVERIFY(refused);
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
}
void RootTests::nativeLkmPatch_data()
{
    QTest::addColumn<QString>("family"); QTest::newRow("kernelsu") << QString("ksu"); QTest::newRow("sukisu") << QString("suki");
}
void RootTests::nativeLkmPatch()
{
    QFETCH(QString, family);
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for native LKM integration");
    Root::PrepareOptions o; o.manager = Root::manager(family == "ksu" ? "KernelSU_v3.3.1_32680-release.apk" : "SukiSU_v4.3.0-r2_41150-release.apk"); o.device = mockDevice();
    Root::PatchTools t; t.ksud = tools + "/ksud.exe";
    try {
        const QString output = Root::patchImage(o, t, tools + "/synthetic-init-boot.img", tools + '/' + family + "-resources", fixture + "/patch", std::make_shared<Root::TaskState>());
        QVERIFY(QFileInfo(output).size() > 4096);
        const QString verify = fixture + "/verify"; QVERIFY(QDir().mkpath(verify));
        QProcess unpack; unpack.setWorkingDirectory(verify); unpack.start(tools + "/magiskboot/magiskboot.exe", {"unpack", output});
        QVERIFY(unpack.waitForFinished(10000)); QCOMPARE(unpack.exitCode(), 0);
        unpack.start(tools + "/magiskboot/magiskboot.exe", {"cpio", "ramdisk.cpio", "extract kernelsu.ko extracted.ko", "extract init extracted.init"});
        QVERIFY(unpack.waitForFinished(10000)); QCOMPARE(unpack.exitCode(), 0);
        QCOMPARE(read(verify + "/extracted.ko"), read(tools + '/' + family + "-resources/kernelsu.ko"));
        QCOMPARE(read(verify + "/extracted.init"), read(tools + '/' + family + "-resources/ksuinit"));
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
}
void RootTests::nativePairedPreparation_data()
{
    QTest::addColumn<QString>("family");
    QTest::newRow("kernelsu") << QString("kernelsu");
    QTest::newRow("sukisu") << QString("sukisu");
}
void RootTests::nativePairedPreparation()
{
    QFETCH(QString, family);
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for paired-resource preparation");
    const QString shortName = family == "kernelsu" ? "ksu" : "suki";
    const QString setId = "offline-" + family;
    const QString cache = fixture + "/resource-cache";
    QVERIFY(QDir().mkpath(cache));
    const auto stageAsset = [&](const QString &source, const QString &name) {
        const QByteArray bytes = read(source);
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        if (bytes.isEmpty() || !put(cache + '/' + hash, bytes)) return QJsonObject{};
        return QJsonObject{{"name", name}, {"size", double(bytes.size())}, {"sha256", hash},
            {"cloudPath", QStringLiteral("/A秋白工作室/Root管理器/auto-resources/") + family + '/' + setId + '/' + hash + '/' + name}};
    };
    const QJsonObject files{{"manager", stageAsset(tools + '/' + shortName + ".apk", "manager.apk")},
        {"magiskboot", stageAsset(tools + "/magiskboot.zip", "magiskboot.zip")},
        {"ksud", stageAsset(tools + "/ksud.exe", "ksud.exe")},
        {"init", stageAsset(tools + '/' + shortName + "-resources/ksuinit", "ksuinit")}};
    const auto module = stageAsset(tools + '/' + shortName + "-resources/kernelsu.ko", "kernelsu.ko");
    const QString published = QDateTime::currentDateTimeUtc().addSecs(-60).toString(Qt::ISODate);
    const QJsonObject set{{"id", setId}, {"family", family}, {"version", "offline-integration"},
        {"versionCode", family == "kernelsu" ? "32680" : "41150"}, {"channel", "stable"}, {"publishedAt", published},
        {"source", QJsonObject{{"repo", family == "kernelsu" ? "tiann/KernelSU" : "SukiSU-Ultra/SukiSU-Ultra"}}},
        {"files", files}, {"modules", QJsonObject{{mockDevice().kmi, module}}}};
    const QJsonObject catalog{{"schema", 1}, {"sequence", 1}, {"publishedAt", published},
        {"expiresAt", QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODate)}, {"sets", QJsonArray{set}}};
    QString error;
    QVERIFY2(Root::Catalog::validatePayload(catalog, 0, &error), qPrintable(error));
    Root::PrepareOptions options;
    options.manager = Root::Catalog::managers(catalog, mockDevice().kmi, false).first();
    options.device = mockDevice(); options.directory = fixture + "/prepared"; options.cacheDirectory = cache;
    options.cloudApi = QUrl("http://127.0.0.1:1");
    ProxyScope proxy;
    const QByteArray original = read(tools + "/synthetic-init-boot.img");
    QVERIFY(!original.isEmpty());
    ImageRangeServer rom(storedZip({{"init_boot.img", original}})); QVERIFY(rom.listen());
    options.source = rom.url();
    const auto state = std::make_shared<Root::TaskState>();
    const auto prepared = Root::prepare(options, state);
    QVERIFY2(prepared.error.isEmpty(), qPrintable(prepared.error));
    QCOMPARE(prepared.partition, QString("init_boot"));
    QCOMPARE(read(prepared.original), original);
    QVERIFY(read(prepared.patched) != original);
    QCOMPARE(QDir(options.directory + "/original").entryList({"*.img"}, QDir::Files), QStringList{"init_boot.img"});
    const auto manifest = QJsonDocument::fromJson(read(options.directory + "/manifest.json")).object();
    QCOMPARE(manifest.value("resourceSet").toObject(), set);
    QCOMPARE(manifest.value("lkm").toObject().value("moduleSha256"), module.value("sha256"));
    QCOMPARE(manifest.value("tools").toObject().value("ksud").toObject().value("sha256").toString(), rootCatalogToolHash("ksud"));
    QVERIFY(state->messages.join('\n').contains(QStringLiteral("使用已校验缓存")));
    QVERIFY(!read(fixture + "/commands").contains("flash "));
}
void RootTests::nativeAPatchToolCompatibility()
{
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for KernelPatch compatibility checks");
    QProcess version; version.start(tools + "/kptools-d09/win/kptools.exe", {"-v"});
    QVERIFY(version.waitForFinished(10000)); QCOMPARE(version.exitCode(), 0);
    const auto hostVersion = version.readAllStandardOutput().trimmed();
    version.start(tools + "/kptools-d09/win/kptools.exe", {"-v", "-k", tools + "/kpimg"});
    QVERIFY(version.waitForFinished(10000)); QCOMPARE(version.exitCode(), 0);
    QCOMPARE(version.readAllStandardOutput().trimmed(), hostVersion);
    Root::PrepareOptions o; o.manager = Root::manager("APatch_11282.apk");
    Root::PatchTools t; t.kptools = tools + "/kptools-d09/win/kptools.exe";
    bool refused = false;
    try { Root::patchImage(o, t, tools + "/synthetic-init-boot.img", tools, fixture + "/invalid-kernel", std::make_shared<Root::TaskState>()); }
    catch (const QString &) { refused = true; }
    QVERIFY(refused); QVERIFY(!QFileInfo::exists(fixture + "/invalid-kernel/patched.img"));
}
void RootTests::nativeAPatchKeylessPatch()
{
    const QString inputs = qEnvironmentVariable("ORANGE_ROOT_APATCH_FIXTURE");
    if (inputs.isEmpty()) QSKIP("Set ORANGE_ROOT_APATCH_FIXTURE for native keyless APatch integration");
    Root::PrepareOptions options; options.manager = Root::manager("APatch_11282.apk");
    Root::PatchTools tools; tools.kptools = inputs + "/kp/win/kptools.exe";
    const QString original = inputs + "/boot.img";
    try {
        const QString output = Root::patchImage(options, tools, original, inputs, fixture + "/patch", std::make_shared<Root::TaskState>());
        QVERIFY(QFileInfo(output).size() > 4096);
        QVERIFY(QCryptographicHash::hash(read(output), QCryptographicHash::Sha256) != QCryptographicHash::hash(read(original), QCryptographicHash::Sha256));
        Root::BootHeader before, after; QString error;
        QVERIFY2(Root::bootHeader(read(original).left(4096), quint64(QFileInfo(original).size()), &before, &error), qPrintable(error));
        QVERIFY2(Root::bootHeader(read(output).left(4096), quint64(QFileInfo(output).size()), &after, &error), qPrintable(error));
        QCOMPARE(after.version, before.version); QCOMPARE(after.osVersion, before.osVersion);
        const QString verify = fixture + "/verify"; QVERIFY(QDir().mkpath(verify));
        QProcess inspect; inspect.setWorkingDirectory(verify); inspect.setProcessChannelMode(QProcess::MergedChannels);
        inspect.start(tools.kptools, {"unpack", output}); QVERIFY(inspect.waitForFinished(30000)); QCOMPARE(inspect.exitCode(), 0);
        inspect.start(tools.kptools, {"-i", "kernel", "-l"}); QVERIFY(inspect.waitForFinished(30000)); QCOMPARE(inspect.exitCode(), 0);
        const QByteArray info = inspect.readAll();
        QVERIFY2(info.contains("patched=true"), info.constData());
        QVERIFY(put(fixture + "/keyless-kernel-info.txt", info));
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
}

int helper(QCoreApplication &application)
{
    const QString root = QCoreApplication::applicationDirPath();
    const QString base = QFileInfo(QCoreApplication::applicationFilePath()).baseName();
    QStringList args = application.arguments().mid(1);
    { QFile log(root + "/commands"); if (log.open(QIODevice::Append)) log.write((base + ' ' + args.join(' ') + '\n').toUtf8()); }
    if (base == "kptools") {
        const QString work = QDir::currentPath();
        if (args.value(0) == "unpack") return put(work + "/kernel", "stock-kernel") ? 0 : 1;
        if (args.contains("-f")) { std::puts("CONFIG_KALLSYMS=y\nCONFIG_KALLSYMS_ALL=y"); return 0; }
        if (args.contains("-l")) { std::puts(read(work + "/kernel") == "patched-kernel" ? "patched=true" : "patched=false"); return 0; }
        if (args.value(0) == "-v") { std::puts("d09"); return 0; }
        if (args.value(0) == "-p") {
            if (args.contains("-S") || args.contains("-s") || args.contains("--superkey")) return 3;
            return put(work + "/kernel", "patched-kernel") ? 0 : 1;
        }
        if (args.value(0) == "repack") {
            QByteArray image = read(args.value(1)); if (image.isEmpty()) return 1;
            image[image.size() - 1] = 1;
            return put(work + "/new-boot.img", image) ? 0 : 1;
        }
        return 2;
    }
    if (args.value(0) == "-s") { args.removeFirst(); args.removeFirst(); }
    const auto scenario = read(root + "/scenario");
    if (args.value(0) == "devices") {
        const auto mode = read(root + "/mode");
        if (base == "adb") { std::puts("List of devices attached"); if (mode == "adb") std::puts("mock-serial\tdevice"); }
        else if (mode == "fastboot") std::puts("mock-serial\tfastboot");
        return 0;
    }
    if (base == "fastboot" && args.value(0) == "getvar") {
        const QString key = args.value(1);
        const QByteArray unlocked = QFileInfo::exists(root + "/fastboot-unlocked") ? read(root + "/fastboot-unlocked") : QByteArray("yes");
        if (key == "unlocked" && unlocked == "unsupported") {
            std::fputs("FAILED (remote: unknown variable)\n", stderr); return 1;
        }
        if (scenario.startsWith("direct-size-") && key.startsWith("partition-size:")) {
            if (scenario == "direct-size-empty") {
                std::fprintf(stderr, "(bootloader) %s: \nFinished. Total time: 0.001s\n", qPrintable(key)); return 0;
            }
            if (scenario == "direct-size-unsupported") {
                std::fputs("FAILED (remote: 'GetVar Variable Not found')\nFinished. Total time: 0.006s\n", stderr); return 1;
            }
            if (scenario == "direct-size-usb") {
                std::fputs("FAILED (Status read failed (Too many links))\n", stderr); return 1;
            }
            if (scenario == "direct-size-denied") {
                std::fputs("FAILED (remote: 'permission denied')\n", stderr); return 1;
            }
        }
        QMap<QString, QString> variables{{"is-userspace", read(root + "/userspace") == "yes" ? "yes" : "no"}, {"serialno", scenario == "wrong-serial" ? "replacement" : "mock-serial"},
            {"product", scenario == "wrong-product" ? "other" : "mock"}, {"unlocked", QString::fromUtf8(unlocked)},
            {"current-slot", scenario == "direct-slot-changed" ? "b" : "a"}, {"has-slot:init_boot", "yes"},
            {"partition-size:init_boot", scenario == "small-partition" ? "0x1000" : "0x800000"}, {"partition-size:boot", "0x800000"}};
        if (scenario == "direct-size-zero") variables["partition-size:init_boot"] = "0";
        if (scenario == "direct-size-invalid") variables["partition-size:init_boot"] = "invalid";
        std::fprintf(stderr, "(bootloader) %s: %s\nFinished. Total time: 0.001s\n", qPrintable(key), qPrintable(variables.value(key)));
        return 0;
    }
    if (base == "fastboot" && args.value(0) == "flash") {
        if (scenario == "failed-flash") { std::fputs("FAILED (remote: write failure)\n", stderr); return 1; }
        if (scenario.startsWith("failed-locked-flash")) {
            std::fputs("FAILED (remote: 'Flashing is not allowed in Lock State')\n", stderr);
            return scenario.endsWith("zero-exit") ? 0 : 1;
        }
        std::fprintf(stderr, "Sending '%s' OKAY\nWriting '%s' OKAY\nFinished. Total time: 0.1s\n", qPrintable(args.value(1)), qPrintable(args.value(1))); return 0;
    }
    if (args.value(0) == "reboot") {
        put(root + "/mode", args.value(1) == "bootloader" ? "fastboot" : "adb");
        put(root + "/userspace", "no"); return 0;
    }
    if (base == "adb" && args.value(0) == "shell") {
        if (args.join(' ').contains("__ROOT_KERNEL__")) {
            const auto d = mockDevice();
            QString text = "__ROOT_KERNEL__\n" + d.kernel + "\n__ROOT_ABI__\narm64-v8a\n__ROOT_PRODUCT__\nmock\n__ROOT_BUILD__\n" + d.fingerprint + "\n__ROOT_SLOT__\n" + (scenario == "direct-slot-changed" ? "_b\n" : "_a\n");
            if (args.join(' ').contains("ro.boot.flash.locked")) {
                const QByteArray locked = QFileInfo::exists(root + "/adb-locked") ? read(root + "/adb-locked") : QByteArray("0");
                text += "__ROOT_LOCKED__\n" + QString::fromUtf8(locked) + '\n';
            }
            text += "__ROOT_PARTITIONS__\nboot_a\ninit_boot_a\n__ROOT_END__\n";
            std::fputs(text.toUtf8().constData(), stdout);
        } else if (args.contains("sys.boot_completed")) std::puts("1");
        return 0;
    }
    if (args.value(0) == "install") {
        std::puts(scenario == "failed-install" ? "Failure [INSTALL_FAILED]" : "Success"); return 0;
    }
    return 0;
}
int main(int argc, char **argv)
{
    const QString base = QFileInfo(QString::fromLocal8Bit(argv[0])).baseName();
    if (base == "adb" || base == "fastboot" || base == "kptools") { QCoreApplication app(argc, argv); return helper(app); }
    QApplication app(argc, argv); app.setQuitOnLastWindowClosed(false);
    RootTests tests; return QTest::qExec(&tests, argc, argv);
}
#include "roottests.moc"
