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
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <memory>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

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
    void lookupPreservesShortestPathAndCaseInsensitiveName();
    void cachedLookupRecoversAfterTargetMoves();
    void cachedLookupRejectsReplacedDirectoryLink();
    void directoryPreparationInvalidatesCachedLookup();
    void cancelledLookupDoesNotReturnCachedProgram();
    void resolveToolReportsOfflinePhases();
    void failedExtractionKeepsUsableVersion();
    void interruptedPublicationRecoversOffline();
    void unmarkedLegacyRequiresConfirmation();
    void statusCallbacksShareWorkAndRespectOwnerLifetime();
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

void ConfigDownloadTests::lookupPreservesShortestPathAndCaseInsensitiveName()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-shortest-XXXXXX");
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    QVERIFY(QDir().mkpath(app + "/a-longer-directory"));
    QVERIFY(QDir().mkpath(app + "/z"));
    oldFile(app + "/a-longer-directory/tool.exe");
    oldFile(app + "/z/tool.exe");
    oldFile(dir.filePath("tool.exe"));
    ConfigIoService::Cancel cancel{false};
    const auto nested = ConfigIoService::findExecutable(app, "TOOL.EXE", cancel);
    QCOMPARE(nested.path, app + "/z/tool.exe");

    // A root program takes precedence even after a nested path was cached.
    oldFile(app + "/tool.exe");
    const auto direct = ConfigIoService::findExecutable(app, "ToOl.ExE", cancel);
    QCOMPARE(direct.path, app + "/tool.exe");
    const auto missing = ConfigIoService::findExecutable(app, "missing.exe", cancel);
    QVERIFY(missing.path.isEmpty());
    QVERIFY(missing.programs.contains("tool.exe"));
}

void ConfigDownloadTests::cachedLookupRecoversAfterTargetMoves()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-relocated-XXXXXX");
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    QVERIFY(QDir().mkpath(app + "/old"));
    oldFile(app + "/old/tool.exe");
    ConfigIoService::Cancel cancel{false};
    QCOMPARE(ConfigIoService::findExecutable(app, "tool.exe", cancel).path,
             app + "/old/tool.exe");
    QVERIFY(QDir().mkpath(app + "/new/location"));
    QVERIFY(QFile::rename(app + "/old/tool.exe", app + "/new/location/tool.exe"));
    QCOMPARE(ConfigIoService::findExecutable(app, "TOOL.EXE", cancel).path,
             app + "/new/location/tool.exe");
    QVERIFY(QFile::remove(app + "/new/location/tool.exe"));
    QVERIFY(ConfigIoService::findExecutable(app, "tool.exe", cancel).path.isEmpty());
}

void ConfigDownloadTests::cachedLookupRejectsReplacedDirectoryLink()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-cache-link-XXXXXX");
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    const QString link = app + "/nested";
    const QString outside = dir.filePath("outside");
    QVERIFY(QDir().mkpath(link));
    QVERIFY(QDir().mkpath(outside));
    oldFile(link + "/tool.exe");
    oldFile(outside + "/tool.exe");
    ConfigIoService::Cancel cancel{false};
    QCOMPARE(ConfigIoService::findExecutable(app, "tool.exe", cancel).path, link + "/tool.exe");
    QVERIFY(QFile::remove(link + "/tool.exe"));
    QVERIFY(QDir().rmdir(link));

    const auto removeLink = [&] {
        const QFileInfo info(link);
        if (!info.exists() && !info.isSymLink() && !info.isJunction()) return true;
        bool removed = false;
#ifdef Q_OS_WIN
        if (info.isJunction())
            removed = RemoveDirectoryW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(link).utf16()));
#else
        if (info.isSymLink()) removed = QFile::remove(link);
#endif
        // Never let recursive fixture cleanup traverse a link whose removal failed.
        if (!removed) dir.setAutoRemove(false);
        return removed;
    };
    const auto cleanup = qScopeGuard([&] { removeLink(); });
#ifdef Q_OS_WIN
    QProcess create;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("ORANGE_TEST_LINK", QDir::toNativeSeparators(link));
    environment.insert("ORANGE_TEST_TARGET", QDir::toNativeSeparators(outside));
    create.setProcessEnvironment(environment);
    create.setProcessChannelMode(QProcess::MergedChannels);
    create.start("pwsh.exe", {"-NoProfile", "-NonInteractive", "-Command",
        "$ErrorActionPreference = 'Stop'; New-Item -ItemType Junction -Path $env:ORANGE_TEST_LINK "
        "-Target $env:ORANGE_TEST_TARGET | Out-Null"});
    QVERIFY(create.waitForFinished(10000));
    QVERIFY2(create.exitStatus() == QProcess::NormalExit && create.exitCode() == 0,
             create.readAll().constData());
    QVERIFY(QFileInfo(link).isJunction());
#else
    QVERIFY(QFile::link(outside, link));
#endif
    const auto rejected = ConfigIoService::findExecutable(app, "tool.exe", cancel);
    QVERIFY(removeLink());
    QVERIFY(rejected.path.isEmpty());
    QCOMPARE(contents(outside + "/tool.exe"), QByteArray("keep old file"));
    QVERIFY(QDir().mkpath(app + "/safe"));
    oldFile(app + "/safe/tool.exe");
    QCOMPARE(ConfigIoService::findExecutable(app, "tool.exe", cancel).path, app + "/safe/tool.exe");
}

void ConfigDownloadTests::directoryPreparationInvalidatesCachedLookup()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-cache-reset-XXXXXX");
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    QVERIFY(QDir().mkpath(app + "/old-location"));
    oldFile(app + "/old-location/tool.exe");
    ConfigIoService::Cancel cancel{false};
    QCOMPARE(ConfigIoService::findExecutable(app, "tool.exe", cancel).path,
             app + "/old-location/tool.exe");
    QVERIFY(ConfigIoService::prepareDirectory(app, cancel).error.isEmpty());
    QVERIFY(QDir(app).isEmpty());
    // Recreating the cached path must not hide a better match in the new package.
    QVERIFY(QDir().mkpath(app + "/old-location"));
    QVERIFY(QDir().mkpath(app + "/new"));
    oldFile(app + "/old-location/tool.exe");
    oldFile(app + "/new/tool.exe");
    QCOMPARE(ConfigIoService::findExecutable(app, "tool.exe", cancel).path,
             app + "/new/tool.exe");
}

void ConfigDownloadTests::cancelledLookupDoesNotReturnCachedProgram()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-cache-cancel-XXXXXX");
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.filePath("app/nested")));
    oldFile(dir.filePath("app/nested/tool.exe"));
    ConfigIoService::Cancel cancel{false};
    QVERIFY(!ConfigIoService::findExecutable(dir.filePath("app"), "tool.exe", cancel).path.isEmpty());
    cancel = true;
    const auto result = ConfigIoService::findExecutable(dir.filePath("app"), "tool.exe", cancel);
    QVERIFY(result.cancelled);
    QVERIFY(result.path.isEmpty());
}

void ConfigDownloadTests::resolveToolReportsOfflinePhases()
{
    QTemporaryDir dir(QDir::tempPath() + "/config-phases-XXXXXX");
    QVERIFY(dir.isValid());
    const QString archive = dir.filePath("tool.zip");
    QFile file(archive);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("PK archive"), qint64(10));
    file.close();
    const QString app = dir.filePath("app");
    ConfigIoService::Cancel cancel{false};
    using Phase = ConfigIoService::Phase;
    QList<Phase> phases;
    const auto status = [&](Phase phase) { phases.append(phase); };
    const QUrl url("https://example.test/tool");
    auto result = ConfigIoService::resolveTool(url, archive, "zip", app, "tool.exe", cancel, {}, status);
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.needsExtraction);
    QCOMPARE(result.path, archive);
    QCOMPARE(phases, QList<Phase>({Phase::FindingExecutable, Phase::CheckingFile}));

    QVERIFY(QDir().mkpath(app + "/nested"));
    oldFile(app + "/nested/tool.exe");
    phases.clear();
    result = ConfigIoService::resolveTool(url, archive, "zip", app, "tool.exe", cancel, {}, status);
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.needsExtraction);
    QCOMPARE(result.path, archive);
    QCOMPARE(phases, QList<Phase>({Phase::FindingExecutable, Phase::CheckingFile}));

    const QString stage = dir.filePath("stage");
    QVERIFY(QDir().mkpath(stage + "/nested"));
    oldFile(stage + "/nested/tool.exe");
    oldFile(stage + "/nested/library.dll");
    QCOMPARE(ConfigIoService::publishExtraction(stage, app, "tool.exe", cancel).path, app + "/nested/tool.exe");
    QVERIFY(QFile::remove(archive));
    phases.clear();
    result = ConfigIoService::resolveTool(url, archive, "zip", app, "tool.exe", cancel, {}, status);
    QCOMPARE(result.path, app + "/nested/tool.exe");
    QVERIFY(!result.needsExtraction);
    QCOMPARE(phases, QList<Phase>({Phase::FindingExecutable}));

    phases.clear();
    cancel = true;
    result = ConfigIoService::resolveTool(url, archive, "zip", app, "tool.exe", cancel, {}, status);
    QVERIFY(result.cancelled);
    QVERIFY(phases.isEmpty());
}

void ConfigDownloadTests::failedExtractionKeepsUsableVersion()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    const QString first = dir.filePath("first");
    const QString second = dir.filePath("second");
    ConfigIoService::Cancel cancel{false};
    QVERIFY(QDir().mkpath(first));
    oldFile(first + "/tool.exe");
    oldFile(first + "/library.dll");
    QVERIFY(ConfigIoService::publishExtraction(first, app, "tool.exe", cancel).error.isEmpty());

    QVERIFY(QDir().mkpath(second));
    oldFile(second + "/tool.exe");
    cancel = true;
    QVERIFY(ConfigIoService::publishExtraction(second, app, "tool.exe", cancel).cancelled);
    cancel = false;
    auto current = [&] { return ConfigIoService::resolveTool({}, {}, "zip", app, "tool.exe", cancel, {}); };
    QCOMPARE(current().path, app + "/tool.exe");
    QCOMPARE(contents(app + "/library.dll"), QByteArray("keep old file"));
    QVERIFY(!ConfigIoService::publishExtraction(second, app, "missing.exe", cancel).error.isEmpty());
    QCOMPARE(current().path, app + "/tool.exe");
    oldFile(second + "/new.dll");
    QVERIFY(ConfigIoService::publishExtraction(second, app, "tool.exe", cancel).error.isEmpty());
    QCOMPARE(current().path, app + "/tool.exe");
    QVERIFY(QFileInfo::exists(app + "/new.dll"));
}

void ConfigDownloadTests::interruptedPublicationRecoversOffline()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    const QString stage = dir.filePath("stage");
    ConfigIoService::Cancel cancel{false};
    QVERIFY(QDir().mkdir(stage));
    oldFile(stage + "/tool.exe");
    QVERIFY(ConfigIoService::publishExtraction(stage, app, "tool.exe", cancel).error.isEmpty());
    QFile journal(app + ".switch");
    auto writeJournal = [&] {
        QVERIFY(journal.open(QIODevice::WriteOnly));
        QVERIFY(journal.write("orange-tool-switch-v1\ntool.exe") > 0);
        journal.close();
    };
    writeJournal();
    QVERIFY(QDir().rename(app, app + ".previous"));
    auto result = ConfigIoService::resolveTool({}, {}, "zip", app, "tool.exe", cancel, {});
    QCOMPARE(result.path, app + "/tool.exe");
    QVERIFY(!result.legacyConfirmation);
    QVERIFY(!QFileInfo::exists(journal.fileName()));
    QVERIFY(!QFileInfo::exists(app + ".previous"));
    writeJournal();
    QVERIFY(QDir().mkdir(app + ".previous"));
    oldFile(app + ".previous/old.dll");
    result = ConfigIoService::resolveTool({}, {}, "zip", app, "tool.exe", cancel, {});
    QCOMPARE(result.path, app + "/tool.exe");
    QVERIFY(!QFileInfo::exists(app + ".previous"));
    QVERIFY(!QFileInfo::exists(journal.fileName()));
}

void ConfigDownloadTests::unmarkedLegacyRequiresConfirmation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString app = dir.filePath("app");
    const QString archive = dir.filePath("missing.zip");
    QVERIFY(QDir().mkdir(app));
    QFile file(app + "/tool.exe");
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("MZlegacy"), qint64(8));
    file.close();
    ConfigIoService::Cancel cancel{false};
    for (int click = 0; click < 2; ++click) {
        const auto result = ConfigIoService::resolveTool({}, archive, "zip", app, "tool.exe", cancel, {});
        QCOMPARE(result.path, file.fileName());
        QVERIFY(result.legacyConfirmation);
        QVERIFY(result.error.isEmpty());
    }
    QVERIFY(!QFileInfo::exists(app + "/.orange-tool-complete"));
}

void ConfigDownloadTests::statusCallbacksShareWorkAndRespectOwnerLifetime()
{
    auto release = std::make_shared<QSemaphore>();
    auto runs = std::make_shared<std::atomic_int>(0);
    auto *first = new QObject;
    QObject second;
    bool firstCalled = false, done = false, onUiThread = true;
    QThread *ui = QThread::currentThread();
    QList<ConfigIoService::Phase> phases;
    const ConfigIoService::StatusWork work = [=](const ConfigIoService::Cancel &cancel,
        const ConfigIoService::Progress &, const ConfigIoService::Status &status) {
        ++*runs;
        while (!cancel && !release->tryAcquire(1, 10)) {}
        status(ConfigIoService::Phase::FindingExecutable);
        status(ConfigIoService::Phase::CheckingFile);
        return ConfigIoService::Result();
    };
    QVERIFY(ConfigIoService::start("shared-status", first, work,
        [&](const ConfigIoService::Result &) { firstCalled = true; }, {}, "same-config",
        [&](ConfigIoService::Phase) { firstCalled = true; }));
    QVERIFY(ConfigIoService::start("shared-status", &second, work,
        [&](const ConfigIoService::Result &) { done = true; }, {}, "same-config",
        [&](ConfigIoService::Phase phase) {
            onUiThread &= QThread::currentThread() == ui;
            phases.append(phase);
        }));
    delete first;
    release->release();
    QTRY_VERIFY_WITH_TIMEOUT(done, 2000);
    QCOMPARE(runs->load(), 1);
    QVERIFY(!firstCalled);
    QVERIFY(onUiThread);
    QCOMPARE(phases, QList<ConfigIoService::Phase>({ConfigIoService::Phase::FindingExecutable,
                                                 ConfigIoService::Phase::CheckingFile}));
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
    bool connecting = false;
    QVERIFY(ConfigIoService::start("real-network", owner,
        [path](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &progress,
               const ConfigIoService::Status &status) {
            return ConfigIoService::download(QUrl("https://example.test/tool"), path, "exe", cancel, progress, status);
        }, [&](const ConfigIoService::Result &) { callback = true; }, {}, {},
        [&](ConfigIoService::Phase phase) { connecting |= phase == ConfigIoService::Phase::Connecting; }));
    QTRY_VERIFY_WITH_TIMEOUT(proxy.hasPendingConnections(), 3000);
    QVERIFY(connecting);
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
    QVERIFY(!ConfigIoService::start("rejected", this, ConfigIoService::Work{}, {}));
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
