#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <cstring>
#include "downloadfilewriter.h"
#include "config-io-service.h"
#include <QSemaphore>
#include <QThread>
#include <QTcpServer>
#include <QTcpSocket>
#include <QNetworkProxy>
#include <memory>

// Produces bytes on demand rather than storing a complete test response.
class GeneratedReply : public QNetworkReply
{
public:
    GeneratedReply()
    {
        setUrl(QUrl("https://example.test/download"));
        open(QIODevice::ReadOnly);
    }
    void feed(qint64 size, bool notify = true)
    {
        available += size;
        if (notify) emit readyRead();
    }
    void complete()
    {
        setFinished(true);
        emit finished();
    }
    void abort() override
    {
        setError(OperationCanceledError, "cancelled test transfer");
        setFinished(true);
        emit finished();
    }
    qint64 bytesAvailable() const override { return available + QNetworkReply::bytesAvailable(); }
    qint64 largestRead = 0;
protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        largestRead = qMax(largestRead, maxSize);
        const qint64 count = qMin(maxSize, available);
        if (count == 0) return isFinished() ? -1 : 0;
        std::memset(data, 'x', static_cast<size_t>(count));
        available -= count;
        return count;
    }
private:
    qint64 available = 0;
};

class ConfigDownloadTests : public QObject
{
    Q_OBJECT
private slots:
    void streamsLargeFileAndCommitsAtomically();
    void networkFailurePreservesExistingFile();
    void destructionRemovesTemporaryFile();
    void timeout_data();
    void timeout();
    void emptyResponseRejected();
    void finalBytesAreDrained();
    void invalidDestinationRejected();
    void cancelledBeforeCommitPreservesExistingFile();
    void invalidSignaturePreservesExistingFile();
    void workRunsOffUiAndFindsOnlyRequestedTool();
    void matchingLookupSharesWorkAndSurvivesOneOwner();
    void destroyedOwnerCancelsWorkWithoutCallback();
    void cancelledDirectoryPreparationPreservesFiles();
    void realNetworkWorkerCancelsWithoutUiBlocking();
    void shutdownWaitsForWorkerAndRejectsNewWork();
private:
    static QByteArray contents(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        return file.readAll();
    }
    static void oldFile(const QString &path)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("keep old file"), qint64(13));
    }
};

void ConfigDownloadTests::streamsLargeFileAndCommitsAtomically()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-large-XXXXXX");
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    QVERIFY(writer.isOpen());
    writer.attach(&reply);
    const qint64 size = 96 * 1024 * 1024;
    for (qint64 offset = 0; offset < size; offset += 64 * 1024) {
        reply.feed(64 * 1024);
        QCOMPARE(writer.bytesWritten(), offset + 64 * 1024);
    }
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QVERIFY(reply.largestRead <= 64 * 1024);
    QCOMPARE(reply.readBufferSize(), qint64(64 * 1024));
    reply.complete();
    QVERIFY2(writer.finish().isEmpty(), qPrintable(writer.errorString()));
    QCOMPARE(QFileInfo(path).size(), size);
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void ConfigDownloadTests::networkFailurePreservesExistingFile()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-failure-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    QVERIFY(writer.isOpen());
    writer.attach(&reply);
    reply.feed(65536);
    reply.abort();
    QVERIFY(!writer.finish().isEmpty());
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void ConfigDownloadTests::destructionRemovesTemporaryFile()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-destroy-XXXXXX");
    const QString path = dir.filePath("tool.zip");
    oldFile(path);
    auto *reply = new GeneratedReply;
    auto *writer = new DownloadFileWriter(path);
    writer->attach(reply);
    reply->feed(65536);
    delete reply; // The reply owns the writer and its still-open QSaveFile.
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void ConfigDownloadTests::timeout_data()
{
    QTest::addColumn<bool>("firstByte");
    QTest::newRow("first-byte") << true;
    QTest::newRow("stalled-transfer") << false;
}

void ConfigDownloadTests::timeout()
{
    QFETCH(bool, firstByte);
    QTemporaryDir dir(QDir::tempPath() + "/download-timeout-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    writer.attach(&reply, 20);
    if (!firstByte) reply.feed(64);
    QTRY_VERIFY_WITH_TIMEOUT(writer.timedOut(), 1000);
    QVERIFY(!writer.finish().isEmpty());
    QVERIFY(writer.errorString().contains(firstByte ? "首字节" : "停滞"));
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void ConfigDownloadTests::emptyResponseRejected()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-empty-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    writer.attach(&reply);
    reply.complete();
    QVERIFY(writer.finish().contains("为空"));
    QVERIFY(!QFile::exists(path));
}

void ConfigDownloadTests::finalBytesAreDrained()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-final-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    writer.attach(&reply);
    reply.feed(42, false);
    reply.complete();
    QVERIFY(writer.finish().isEmpty());
    QCOMPARE(contents(path), QByteArray(42, 'x'));
}

void ConfigDownloadTests::invalidDestinationRejected()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-invalid-XXXXXX");
    DownloadFileWriter writer(dir.filePath("missing/tool.exe"));
    QVERIFY(!writer.isOpen());
    QVERIFY(!writer.errorString().isEmpty());
}

void ConfigDownloadTests::cancelledBeforeCommitPreservesExistingFile()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-cancel-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    std::atomic_bool cancel{false};
    writer.setCancellationCheck([&] { return cancel.load(); });
    writer.attach(&reply);
    reply.feed(65536);
    reply.complete();
    cancel = true;
    QVERIFY(!writer.finish().isEmpty());
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void ConfigDownloadTests::invalidSignaturePreservesExistingFile()
{
    QTemporaryDir dir(QDir::tempPath() + "/download-signature-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    GeneratedReply reply;
    DownloadFileWriter writer(path);
    writer.attach(&reply);
    reply.feed(65536);
    reply.complete();
    QVERIFY(!writer.finish("exe").isEmpty());
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
    QVERIFY(DownloadFileWriter::matchesSignature("MZanything", "exe"));
    QVERIFY(!DownloadFileWriter::matchesSignature("<html>", "exe"));
    QVERIFY(DownloadFileWriter::matchesSignature("PK", "zip"));
    QVERIFY(!DownloadFileWriter::matchesSignature("MZanything", "zip"));
}

void ConfigDownloadTests::workRunsOffUiAndFindsOnlyRequestedTool()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-worker-XXXXXX");
    QVERIFY(QDir().mkpath(dir.filePath("app/deep/nested")));
    oldFile(dir.filePath("app/deep/nested/tool.exe"));
    oldFile(dir.filePath("app/tool.exe"));
    oldFile(dir.filePath("outside.exe"));
    auto release = std::make_shared<QSemaphore>();
    auto entered = std::make_shared<std::atomic_bool>(false);
    auto offThread = std::make_shared<std::atomic_bool>(false);
    QThread *ui = QThread::currentThread();
    bool done = false;
    ConfigIoService::Result result;
    const QString path = dir.filePath("app");
    QVERIFY(ConfigIoService::start("lookup-test", this,
        [=](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
            *offThread = QThread::currentThread() != ui;
            *entered = true;
            while (!cancel && !release->tryAcquire(1, 10)) {}
            return ConfigIoService::findExecutable(path, "TOOL.EXE", cancel);
        }, [&](const ConfigIoService::Result &value) { result = value; done = true; }));
    QTRY_VERIFY_WITH_TIMEOUT(entered->load(), 1000);
    bool heartbeat = false;
    QTimer::singleShot(0, this, [&] { heartbeat = true; release->release(); });
    QTRY_VERIFY_WITH_TIMEOUT(done, 2000);
    QVERIFY(heartbeat);
    QVERIFY(offThread->load());
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.path, dir.filePath("app/tool.exe"));
    QVERIFY(!result.programs.contains("outside.exe"));
    QVERIFY(!ConfigIoService::hasPendingTasks());
}

void ConfigDownloadTests::matchingLookupSharesWorkAndSurvivesOneOwner()
{
    auto release = std::make_shared<QSemaphore>();
    auto runs = std::make_shared<std::atomic_int>(0);
    auto *first = new QObject;
    QObject second;
    bool firstCallback = false, secondCallback = false;
    const auto work = [=](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
        ++*runs;
        while (!cancel && !release->tryAcquire(1, 10)) {}
        ConfigIoService::Result result; result.path = "shared-result"; return result;
    };
    QVERIFY(ConfigIoService::start("shared-lookup", first, work, [&](const ConfigIoService::Result &) { firstCallback = true; }));
    QVERIFY(ConfigIoService::start("shared-lookup", &second, work, [&](const ConfigIoService::Result &result) {
        secondCallback = result.path == "shared-result";
    }));
    delete first;
    release->release();
    QTRY_VERIFY_WITH_TIMEOUT(secondCallback, 2000);
    QCOMPARE(runs->load(), 1);
    QVERIFY(!firstCallback);
    QVERIFY(!ConfigIoService::hasPendingTasks());
}

void ConfigDownloadTests::destroyedOwnerCancelsWorkWithoutCallback()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-owner-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    auto entered = std::make_shared<std::atomic_bool>(false);
    auto stopped = std::make_shared<std::atomic_bool>(false);
    auto *owner = new QObject;
    bool callback = false;
    QVERIFY(ConfigIoService::start("destroy-owner", owner,
        [=](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
            GeneratedReply reply;
            DownloadFileWriter writer(path);
            writer.setCancellationCheck([&cancel] { return cancel.load(); });
            writer.attach(&reply);
            writer.setParent(nullptr);
            reply.feed(65536);
            *entered = true;
            while (!cancel) QThread::msleep(1);
            reply.complete();
            ConfigIoService::Result result; result.error = writer.finish();
            *stopped = true; return result;
        }, [&](const ConfigIoService::Result &) { callback = true; }));
    QTRY_VERIFY_WITH_TIMEOUT(entered->load(), 1000);
    delete owner;
    QTRY_VERIFY_WITH_TIMEOUT(!ConfigIoService::hasPendingTasks(), 2000);
    QVERIFY(stopped->load());
    QVERIFY(!callback);
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void ConfigDownloadTests::cancelledDirectoryPreparationPreservesFiles()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-prepare-XXXXXX");
    QVERIFY(QDir().mkpath(dir.filePath("app/sub")));
    oldFile(dir.filePath("app/sub/keep.exe"));
    ConfigIoService::Cancel cancel{true};
    QVERIFY(ConfigIoService::prepareDirectory(dir.filePath("app"), cancel).cancelled);
    QCOMPARE(contents(dir.filePath("app/sub/keep.exe")), QByteArray("keep old file"));
    cancel = false;
    QVERIFY(ConfigIoService::prepareDirectory(dir.filePath("app"), cancel).error.isEmpty());
    QVERIFY(QDir(dir.filePath("app")).exists());
    QVERIFY(QDir(dir.filePath("app")).isEmpty());
}

void ConfigDownloadTests::realNetworkWorkerCancelsWithoutUiBlocking()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-network-XXXXXX");
    const QString path = dir.filePath("tool.exe");
    oldFile(path);
    // A loopback HTTP proxy accepts CONNECT but never replies. The production
    // HTTPS path must cancel its event loop; no request reaches the Internet.
    QTcpServer proxy;
    QVERIFY(proxy.listen(QHostAddress::LocalHost));
    const QNetworkProxy previous = QNetworkProxy::applicationProxy();
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy,
        QStringLiteral("127.0.0.1"), proxy.serverPort()));
    auto *owner = new QObject;
    bool callback = false;
    QVERIFY(ConfigIoService::start("real-network", owner,
        [path](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &progress) {
            return ConfigIoService::download(QUrl("https://example.test/tool"), path, "exe", cancel, progress);
        }, [&](const ConfigIoService::Result &) { callback = true; }));
    QTRY_VERIFY_WITH_TIMEOUT(proxy.hasPendingConnections(), 3000);
    QScopedPointer<QTcpSocket> peer(proxy.nextPendingConnection());
    QVERIFY(peer);
    bool heartbeat = false;
    QTimer::singleShot(0, this, [&] { heartbeat = true; });
    QTRY_VERIFY_WITH_TIMEOUT(heartbeat, 1000);
    delete owner;
    QTRY_VERIFY_WITH_TIMEOUT(!ConfigIoService::hasPendingTasks(), 2000);
    QNetworkProxy::setApplicationProxy(previous);
    QVERIFY(!callback);
    QCOMPARE(contents(path), QByteArray("keep old file"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

// Last test: shutdown deliberately makes this process stop accepting work.
void ConfigDownloadTests::shutdownWaitsForWorkerAndRejectsNewWork()
{
    auto release = std::make_shared<QSemaphore>();
    auto entered = std::make_shared<std::atomic_bool>(false);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    auto stopped = std::make_shared<std::atomic_bool>(false);
    bool callback = false, drained = false, secondWaiter = false;
    QVERIFY(ConfigIoService::start("shutdown-test", this,
        [=](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
            *entered = true;
            while (!cancel) QThread::msleep(1);
            *cancelled = true;
            release->tryAcquire(1, 3000);
            *stopped = true; return ConfigIoService::Result();
        }, [&](const ConfigIoService::Result &) { callback = true; }));
    QTRY_VERIFY_WITH_TIMEOUT(entered->load(), 1000);
    ConfigIoService::shutdown(this, [&] { drained = true; });
    ConfigIoService::shutdown(this, [&] { secondWaiter = true; });
    QVERIFY(!ConfigIoService::accepting());
    QVERIFY(!ConfigIoService::start("rejected", this, {}, {}));
    QTRY_VERIFY_WITH_TIMEOUT(cancelled->load(), 1000);
    QVERIFY(!drained);
    QVERIFY(ConfigIoService::hasPendingTasks());
    release->release();
    QTRY_VERIFY_WITH_TIMEOUT(drained && secondWaiter, 2000);
    QVERIFY(stopped->load());
    QVERIFY(!callback);
    QVERIFY(!ConfigIoService::hasPendingTasks());
}

QTEST_GUILESS_MAIN(ConfigDownloadTests)
#include "configdownloadtests.moc"
