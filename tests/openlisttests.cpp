#include <QtTest>
#include <QApplication>
#include <QGuiApplication>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QNetworkAccessManager>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QElapsedTimer>
#include <QUuid>
#include <QSignalSpy>
#include <QFile>
#include <QTableView>
#include "openlist-files-model.h"
#include <QPushButton>
#include <QLabel>
#include <QGroupBox>
#include <QLineEdit>
#include <QListView>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QItemSelectionModel>
#include <QAbstractItemModelTester>
#include <QProcess>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QThread>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTextDocument>
#include <cstdio>
#include <algorithm>
#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#include <io.h>
#include <fcntl.h>
#endif
#include "openlistservice.h"
#include "openlistinstaller.h"
#include "openlistwindow.h"
#include "resourceextractor.h"
#include "deviceoperationlease.h"
#include "shellcommand.h"

QString ResourceExtractor::getAdbPath() { return QStringLiteral("test-no-real-adb.exe"); }
QString ResourceExtractor::getFastbootPath() { return QStringLiteral("test-no-real-fastboot.exe"); }
QString ResourceExtractor::getResourcePath() { return QStringLiteral("test-no-real-tools"); }
QString ResourceExtractor::getNeilImagePath() { return {}; }

namespace {
QByteArray api(QJsonObject data, int code=200) { return QJsonDocument(QJsonObject{{"code",code},{"data",data}}).toJson(); }
QJsonObject entry(QString name,bool dir=false,qint64 size=3) {
    return {{"name",name},{"is_dir",dir},{"size",double(size)},{"modified","2026-10-07T08:00:00Z"}};
}
bool writeFile(const QString &path,const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size();
}
QString testRemoteRoot() { return QStringLiteral("/A秋白工作室"); }
OpenList::Entry resourceEntry(const QString &relative, bool directory = false) {
    OpenList::Entry result;
    result.name = relative.section('/', -1); result.relativePath = relative;
    result.remotePath = testRemoteRoot() + '/' + relative;
    result.directory = directory; result.size = directory ? -1 : 3;
    return result;
}
QJsonObject cacheEntry(const QString &name,const QString &relative,bool directory=false,qint64 size=3) {
    return {{"name",name},{"relativePath",relative},{"remotePath",testRemoteRoot()+"/"+relative},
            {"modified","2026-10-07T08:00:00Z"},{"size",double(size)},{"directory",directory}};
}
QByteArray cachedListing(const QJsonArray &entries,int version=1,const QString &root=QString()) {
    return QJsonDocument(QJsonObject{
        {"version",version},{"root",root.isEmpty()?testRemoteRoot():root},
        {"savedAt",double(QDateTime::currentMSecsSinceEpoch())},{"entries",entries}
    }).toJson(QJsonDocument::Compact);
}
// A hypothetical SFX directory outside the source tree; never write to this path.
QString sfxDirectory() {
    return QDir(QDir::rootPath()).filePath("OpenList-sfx-fixture-" + QUuid::createUuid().toString(QUuid::Id128));
}
class Reply final : public QNetworkReply {
public:
    QByteArray bytes; qint64 offset=0; bool done=false;
    Reply(const QNetworkRequest &r,QByteArray b,int status,QUrl redirect={},bool defer=false):bytes(b) {
        setRequest(r);setUrl(r.url());setAttribute(QNetworkRequest::HttpStatusCodeAttribute,status);
        if (!redirect.isEmpty()) setAttribute(QNetworkRequest::RedirectionTargetAttribute,redirect);
        open(QIODevice::ReadOnly);
        if (!defer) QTimer::singleShot(0,this,[this] { if(done)return; emit readyRead(); emit downloadProgress(bytes.size(),bytes.size()); done=true;setFinished(true); emit finished(); });
    }
    void setHeader(const QByteArray &name, const QByteArray &value) { setRawHeader(name, value); }
    void closeEarly() { setError(RemoteHostClosedError, "connection interrupted"); finishNow(); }
    void finishNow() { if (done) return; done = true; setFinished(true); emit readyRead(); emit finished(); }
    void abort() override { if(done)return;done=true;setError(OperationCanceledError,"cancelled");setFinished(true);emit finished(); }
    qint64 bytesAvailable() const override { return bytes.size()-offset+QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char *data,qint64 max) override {auto n=qMin(max,qint64(bytes.size())-offset);if(n<=0)return -1;memcpy(data,bytes.constData()+offset,size_t(n));offset+=n;return n;}
};
void finishReply(Reply *reply) {
    if (reply) reply->finishNow();
}
class Network final : public QNetworkAccessManager {
public:
    std::function<Reply*(const QNetworkRequest&,const QJsonObject&)> handler;
    QList<QNetworkRequest> requests;
    QList<QJsonObject> bodies;
protected:
    QNetworkReply *createRequest(Operation,const QNetworkRequest &r,QIODevice *body) override {
        requests.append(r); auto o=body?QJsonDocument::fromJson(body->readAll()).object():QJsonObject(); bodies.append(o);
        return handler(r,o);
    }
};
void serveRangedFile(Network &network, const QByteArray &payload, const QByteArray &hash) {
    network.handler = [payload, hash](const QNetworkRequest &request, const QJsonObject &) {
        if (request.url().path() == "/api/fs/get")
            return new Reply(request, api({{"raw_url", "https://files.example.com/large"},
                {"size", double(payload.size())}, {"hash_info", QJsonObject{{"sha256", QString::fromLatin1(hash)}}}}), 200);
        const auto match = QRegularExpression("^bytes=(\\d+)-(\\d+)$")
            .match(QString::fromLatin1(request.rawHeader("Range")));
        if (!match.hasMatch()) return new Reply(request, {}, 400);
        const qint64 first = match.captured(1).toLongLong(), last = match.captured(2).toLongLong();
        auto *reply = new Reply(request, payload.mid(first, last - first + 1), 206);
        reply->setHeader("Content-Range", QByteArray("bytes ") + QByteArray::number(first) + '-'
            + QByteArray::number(last) + '/' + QByteArray::number(payload.size()));
        return reply;
    };
}
class Runner final : public OugaCommandRunner {
public:
    struct Call { QString program; QStringList args; int timeout; };
    QList<Call> calls;
    bool active=false;
    void run(const QString &p,const QStringList&a,int t) override {calls.append({p,a,t});active=true;}
    bool running() const override {return active;}
    void respond(QString out,int code=0,bool normal=true){active=false;emit completed(code,normal,out);}
    void denyApkRoot() { respond("2000\n"); respond("permission denied",1); respond("permission denied",1); }
};
}
class OpenListTests final : public QObject {
    Q_OBJECT
private slots:
    void cleanup(){ QVERIFY(!DeviceOperationLease::owner()); }
    void filesModelBatchesCheckStateNotifications() {
        OpenListFilesModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRows({resourceEntry("first.apk"), resourceEntry("second.apk"), resourceEntry("third.apk")},
                      {0, 1, 2}, {}, {}, true, 0);
        QSignalSpy changes(&model, &QAbstractItemModel::dataChanged);
        model.setCheckedRange(0, 2, true);
        QCOMPARE(model.checkedRowCount(), 3);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes[0][0].value<QModelIndex>(), model.index(0, 0));
        QCOMPARE(changes[0][1].value<QModelIndex>(), model.index(2, 0));
        QCOMPARE(changes[0][2].value<QList<int>>(), QList<int>{Qt::CheckStateRole});
        model.setCheckedRange(0, 2, true);
        QCOMPARE(changes.size(), 1);
        model.setCheckedRange(1, 10, false);
        QCOMPARE(model.checkedRowCount(), 1);
        QVERIFY(model.isChecked(0));
        QVERIFY(!model.isChecked(1));
        QVERIFY(!model.isChecked(2));
        QCOMPARE(changes.size(), 2);
        QCOMPARE(changes[1][0].value<QModelIndex>(), model.index(1, 0));
        QCOMPARE(changes[1][1].value<QModelIndex>(), model.index(2, 0));
        model.setCheckedRange(-10, -1, false);
        model.setCheckedRange(10, 20, true);
        model.setCheckedRange(2, 1, true);
        QCOMPARE(changes.size(), 2);
        model.setChecked(0, false);
        QCOMPARE(model.checkedRowCount(), 0);
        QCOMPARE(changes.size(), 3);
    }
    void filesModelKeepsReadOnlySnapshotsShared() {
        OpenListFilesModel model;
        const auto file = resourceEntry("folder/file.apk");
        QList<OpenList::Entry> entries{resourceEntry("folder", true), file};
        QList<int> visible{0, 1};
        QHash<QString, QList<int>> children{{QStringLiteral("folder"), {1}}};
        model.setRows(entries, visible, children, {file.remotePath}, true, 0);
        QVERIFY2(!entries.isDetached(), "Reading selection state must not copy the source listing");
        QVERIFY2(!visible.isDetached(), "Reading selection state must not copy the visible row index");
        QVERIFY(!children.isDetached());
        QCOMPARE(model.index(1, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(model.index(0, 2).data().toString(), QStringLiteral("1 项"));
        visible = {1};
        model.setRows(entries, visible, children, {}, true, 0);
        QVERIFY(!entries.isDetached());
        QVERIFY(!visible.isDetached());
        QCOMPARE(model.index(0, 0).data().toString(), file.name);
        QVERIFY(!model.isChecked(0));
        QVERIFY(!entries.isDetached());
        QVERIFY(!visible.isDetached());
    }
    void filesModelSnapshotAndMetadataInvalidation() {
        OpenListFilesModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto folder = resourceEntry("folder", true);
        auto file = resourceEntry("folder/file.apk");
        file.modified = QStringLiteral("2026-10-07T08:00:00Z");
        QList<OpenList::Entry> entries{folder, file};
        QHash<QString, QList<int>> children;
        model.setRows(entries, {0, 1}, children, {file.remotePath}, false, 0);
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.columnCount(), 4);
        QCOMPARE(model.index(0, 0).data().toString(), folder.name);
        QCOMPARE(model.index(0, 2).data().toString(), QStringLiteral("—"));
        QCOMPARE(model.index(1, 1).data().toString(), QStringLiteral("folder"));
        QCOMPARE(model.index(1, 0).data(OpenListFilesModel::EntryIndexRole).toInt(), 1);
        QCOMPARE(model.index(1, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        const QString originalSize = model.index(1, 2).data().toString();
        const QString originalDate = model.index(1, 3).data(Qt::ToolTipRole).toString();
        QVERIFY(!originalDate.isEmpty());
        // Search/navigation changes row order without changing the source snapshot.
        model.setRows(entries, {1}, children, {}, false, 0);
        QCOMPARE(model.index(0, 0).data().toString(), file.name);
        QCOMPARE(model.index(0, 2).data().toString(), originalSize);
        QVERIFY(!model.isChecked(0));
        int callbacks = 0;
        model.checkStateChanged = [&](int row, bool checked) { QCOMPARE(row, 0); QVERIFY(checked); ++callbacks; };
        QVERIFY(model.setData(model.index(0, 0), Qt::Checked, Qt::CheckStateRole));
        QCOMPARE(callbacks, 1);
        QCOMPARE(model.checkedRowCount(), 1);
        QVERIFY(!model.setData(model.index(0, 0), Qt::Checked, Qt::CheckStateRole));
        QVERIFY(!model.setData(model.index(0, 1), Qt::Checked, Qt::CheckStateRole));
        QCOMPARE(callbacks, 1);
        // New listing data must invalidate both folder counts and formatted metadata.
        entries[1].size = 1024 * 1024;
        entries[1].modified = QStringLiteral("2026-10-08T08:00:00Z");
        children[folder.relativePath] = {1};
        model.setRows(entries, {0, 1}, children, {}, false, 1);
        QCOMPARE(model.index(0, 2).data().toString(), QStringLiteral("1 项"));
        QVERIFY(model.index(1, 2).data().toString() != originalSize);
        QVERIFY(model.index(1, 3).data(Qt::ToolTipRole).toString() != originalDate);
        children.clear();
        model.setRows(entries, {0}, children, {}, true, 1);
        QCOMPARE(model.index(0, 2).data().toString(), QStringLiteral("0 项"));
        model.setRows({}, {}, {}, {}, true, 2);
        QCOMPARE(model.rowCount(), 0);
        QVERIFY(!model.index(0, 0).isValid());
    }
    void largeListingUsesModelAndReplacesRowsImmediately() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        auto *table = window.findChild<QTableView *>("openListFiles"); QVERIFY(table);
        QList<OpenList::Entry> entries;
        for (int i = 0; i < 10000; ++i) entries.append(resourceEntry(QString("file-%1.apk").arg(i)));
        emit service.listingReady(entries, {});
        QVERIFY(dynamic_cast<OpenListFilesModel *>(table->model()));
        QCOMPARE(table->model()->rowCount(), 10000);
        QVERIFY(table->isEnabled());
        QVERIFY(table->updatesEnabled());
        QCOMPARE(table->model()->index(9999, 0).data().toString(), QStringLiteral("file-9999.apk"));
        QVERIFY2(table->viewport()->findChildren<QWidget *>().size() < 10,
                 "The files view must not create a widget per entry");
        bool inputDelivered = false;
        QTimer::singleShot(0, &window, [&] { inputDelivered = true; });
        QTRY_VERIFY(inputDelivered);
        const auto replacement = resourceEntry("replacement.apk");
        emit service.listingReady({replacement}, {});
        QVERIFY(table->isEnabled());
        QVERIFY(table->updatesEnabled());
        QTest::qWait(50);
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 0).data().toString(), replacement.name);
        QVERIFY(table->model()->index(0, 0).data(Qt::UserRole).toInt() == 0);
        emit service.listingReady({}, {});
        QVERIFY(table->updatesEnabled());
        QVERIFY(table->isEnabled());
        QCOMPARE(table->model()->rowCount(), 0);
    }

    void searchDebouncesAndPreservesSelection() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *search = window.findChild<QLineEdit *>("openListSearch"); QVERIFY(table && search);
        QList<OpenList::Entry> entries;
        for (int i = 0; i < 200; ++i) entries.append(resourceEntry(QString("file-%1.apk").arg(i)));
        emit service.listingReady(entries, {});
        QTRY_VERIFY(table->isEnabled());
        table->selectRow(0);
        auto *model = table->model();
        auto *footer = window.findChild<QWidget *>("openListCardFooter"); QVERIFY(footer);
        const auto feedback = [&] { return footer->findChild<QLabel *>()->text(); };
        QTRY_VERIFY(feedback().endsWith(QLocale().formattedDataSize(3)));
        search->setText("file-1"); search->setText("file-19"); search->setText("file-199");
        QVERIFY(!table->isEnabled());
        QTest::qWait(80);
        QCOMPARE(table->model()->rowCount(), 200);
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QTRY_VERIFY(table->isEnabled());
        QCOMPARE(table->model(), model);
        QCOMPARE(table->model()->index(0, 0).data().toString(), QString("file-199.apk"));
        QVERIFY(!table->selectionModel()->isSelected(table->model()->index(0, 0)));
        QVERIFY(feedback().contains(QStringLiteral("已选 1 项")));
        QVERIFY(feedback().endsWith(QLocale().formattedDataSize(3)));
        search->clear();
        QTRY_COMPARE(table->model()->rowCount(), 200);
        QTRY_VERIFY(table->isEnabled());
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(0, 0)));
        QCOMPARE(table->selectionModel()->selectedIndexes().size(), 4);
        QVERIFY(feedback().endsWith(QLocale().formattedDataSize(3)));
    }

    void largeSelectionUsesBoundedRowsAndReusesThem() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        QList<OpenList::Entry> entries;
        for (int i = 0; i < 1000; ++i)
            entries.append(resourceEntry(QStringLiteral("selected-%1.apk").arg(i)));
        emit service.listingReady(entries, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *scroll = window.findChild<QScrollArea *>("openListSelectionScroll");
        auto *clear = window.findChild<QPushButton *>("openListClearSelection");
        QVERIFY(table && scroll && clear);
        window.show();
        QTRY_VERIFY(table->isEnabled());
        table->selectAll();
        QTRY_VERIFY(scroll->isVisible());
        auto rows = [&] { return scroll->widget()->findChildren<QWidget *>("openListSelectionRow"); };
        QTRY_VERIFY(!rows().isEmpty());
        QVERIFY2(rows().size() <= 8, "Selected entries must not allocate one widget per entry");
        QPointer<QWidget> reusedRow(rows().first());
        auto visibleName = [&](const QString &text) {
            for (auto *row : rows()) {
                auto *name = row->findChild<QLabel *>("openListSelectionName");
                if (row->isVisible() && name && name->text() == text) return true;
            }
            return false;
        };
        QTRY_VERIFY(visibleName(entries.first().name));
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        QTRY_VERIFY(visibleName(entries.last().name));
        QVERIFY(rows().size() <= 8);
        clear->click();
        QVERIFY(table->selectionModel()->selectedIndexes().isEmpty());
        QTRY_VERIFY(!scroll->isVisible());
        table->selectRow(999);
        QTRY_VERIFY(scroll->isVisible());
        QTRY_VERIFY(visibleName(entries.last().name));
        QVERIFY(reusedRow);
        QVERIFY(rows().contains(reusedRow.data()));
        QVERIFY(rows().size() <= 8);
        window.close();
    }

    void selectionRowsRefreshMetadataForSamePath() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        auto entry = resourceEntry("original.apk");
        emit service.listingReady({entry}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *scroll = window.findChild<QScrollArea *>("openListSelectionScroll");
        QVERIFY(table && scroll);
        window.show();
        table->selectRow(0);
        QTRY_VERIFY(!scroll->widget()->findChildren<QWidget *>("openListSelectionRow").isEmpty());
        QPointer<QWidget> row(scroll->widget()->findChildren<QWidget *>("openListSelectionRow").first());
        QPointer<QLabel> name(row->findChild<QLabel *>("openListSelectionName"));
        QPointer<QLabel> size(row->findChild<QLabel *>("openListSelectionSize"));
        QVERIFY(name && size);
        QCOMPARE(name->text(), entry.name);
        entry.name = QStringLiteral("updated.zip");
        entry.size = 5 * 1024 * 1024;
        emit service.listingReady({entry}, {});
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(0, 0)));
        QTRY_VERIFY(name && name->text() == entry.name);
        QVERIFY(size);
        QCOMPARE(size->text(), QLocale().formattedDataSize(entry.size));
        QVERIFY(row);
        QCOMPARE(scroll->widget()->findChildren<QWidget *>("openListSelectionRow").first(), row.data());
        window.close();
    }

    void selectionSummaryTracksKnownAndUnknownSizes() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        auto first = resourceEntry("first.txt"), unknown = resourceEntry("unknown.txt"), other = resourceEntry("other.txt");
        first.size = 1024; unknown.size = -1; other.size = -1;
        emit service.listingReady({first, unknown, other}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *footer = window.findChild<QWidget *>("openListCardFooter");
        auto *clear = window.findChild<QPushButton *>("openListClearSelection");
        QVERIFY(table && footer && clear);
        const auto feedback = [&] { return footer->findChild<QLabel *>()->text(); };
        const auto expected = [](int count, const QString &size) {
            return QStringLiteral("共 3 项资源 · 已选 %1 项 · 合计 %2").arg(count).arg(size);
        };
        table->selectAll();
        QTRY_COMPARE(feedback(), expected(3, QStringLiteral("大小未知")));
        table->model()->setData(table->model()->index(1, 0), Qt::Unchecked, Qt::CheckStateRole);
        QTRY_COMPARE(feedback(), expected(2, QStringLiteral("大小未知")));
        table->model()->setData(table->model()->index(2, 0), Qt::Unchecked, Qt::CheckStateRole);
        QTRY_COMPARE(feedback(), expected(1, QLocale().formattedDataSize(1024)));
        clear->click();
        QTRY_COMPARE(feedback(), QStringLiteral("共 3 项资源"));
        table->model()->setData(table->model()->index(0, 0), Qt::Checked, Qt::CheckStateRole);
        QTRY_COMPARE(feedback(), expected(1, QLocale().formattedDataSize(1024)));
        // Replacing a normal single selection must discard all old contributions.
        window.show(); QTRY_VERIFY(table->isVisible());
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier,
                          table->visualRect(table->model()->index(1, 0)).center());
        QTRY_COMPARE(feedback(), expected(1, QStringLiteral("大小未知")));
        unknown.size = 2048; other.size = 4096;
        emit service.listingReady({first, unknown, other}, {});
        table->selectAll();
        QTRY_COMPARE(feedback(), expected(3, QLocale().formattedDataSize(7168)));
        const QItemSelection deselected(table->model()->index(1, 0), table->model()->index(2, 3));
        table->selectionModel()->select(deselected, QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
        QTRY_COMPARE(feedback(), expected(1, QLocale().formattedDataSize(1024)));
        auto *scroll = window.findChild<QScrollArea *>("openListSelectionScroll");
        QVERIFY(scroll);
        QStringList names;
        for (auto *row : scroll->widget()->findChildren<QWidget *>("openListSelectionRow")) {
            auto *name = row->findChild<QLabel *>("openListSelectionName");
            if (row->isVisible() && name) names.append(name->text());
        }
        QCOMPARE(names, QStringList({first.name}));
    }

    void selectionSummaryRefreshesFirstDuplicateAndMissingPaths() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        auto first = resourceEntry("first.txt"), second = resourceEntry("second.txt");
        first.size = 1024; second.size = 2048;
        emit service.listingReady({first, second}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *footer = window.findChild<QWidget *>("openListCardFooter");
        auto *scroll = window.findChild<QScrollArea *>("openListSelectionScroll");
        QVERIFY(table && footer && scroll);
        const auto feedback = [&] { return footer->findChild<QLabel *>()->text(); };
        const auto total = [](int rows, int count, qint64 size) {
            return QStringLiteral("共 %1 项资源 · 已选 %2 项 · 合计 %3")
                .arg(rows).arg(count).arg(QLocale().formattedDataSize(size));
        };
        table->model()->setData(table->model()->index(1, 0), Qt::Checked, Qt::CheckStateRole);
        table->model()->setData(table->model()->index(0, 0), Qt::Checked, Qt::CheckStateRole);
        QTRY_COMPARE(feedback(), total(2, 2, 3072));
        auto duplicate = first; duplicate.size = 7 * 1024;
        first.size = -1;
        emit service.listingReady({first, duplicate, second}, {});
        QTRY_VERIFY(feedback().endsWith(QStringLiteral("大小未知")));
        // The first metadata record for a duplicate path remains authoritative.
        emit service.listingReady({duplicate, first, second}, {});
        QTRY_COMPARE(feedback(), total(3, 2, 9 * 1024));
        first.size = 4096;
        emit service.listingReady({first}, QStringLiteral("partial"));
        // Incomplete snapshots retain the missing path for later restoration.
        emit service.listingUpdated({second});
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QTRY_COMPARE(feedback(), total(2, 2, 6144));
        window.show();
        QTRY_VERIFY(scroll->isVisible());
        QStringList names;
        for (auto *row : scroll->widget()->findChildren<QWidget *>("openListSelectionRow")) {
            auto *name = row->findChild<QLabel *>("openListSelectionName");
            if (row->isVisible() && name) names.append(name->text());
        }
        QCOMPARE(names, QStringList({second.name, first.name}));
        emit service.listingReady({first, second}, {});
        QTRY_COMPARE(feedback(), total(2, 2, 6144));
        emit service.listingReady({first}, {});
        QTRY_COMPARE(feedback(), total(1, 1, 4096));
        table->model()->setData(table->model()->index(0, 0), Qt::Unchecked, Qt::CheckStateRole);
        QTRY_COMPARE(feedback(), QStringLiteral("共 1 项资源"));
    }

    void checkboxSelectionIsReadyBeforeDeferredFeedback() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QStringList requested;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list")
                return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                requested.append(body.value("path").toString());
                return new Reply(r, api({{"raw_url", "https://files.example.com/selected"}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads"));
        OpenListWindow window(nullptr, &service, nullptr, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        const auto first = resourceEntry("first.txt"), second = resourceEntry("second.txt");
        emit service.listingReady({first, second}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *transfer = window.findChild<QPushButton *>("openListTransferDesktop");
        QVERIFY(table && transfer);
        table->model()->setData(table->model()->index(0, 0), Qt::Checked, Qt::CheckStateRole);
        table->model()->setData(table->model()->index(1, 0), Qt::Checked, Qt::CheckStateRole);
        table->model()->setData(table->model()->index(0, 0), Qt::Unchecked, Qt::CheckStateRole);
        transfer->click();
        QVERIFY(window.isBusy());
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(requested, QStringList({second.remotePath}));
        QVERIFY(!QFileInfo::exists(dir.filePath("desktop/Tools Folder/first.txt")));
        QVERIFY(QFileInfo::exists(dir.filePath("desktop/Tools Folder/second.txt")));
    }

    void duplicatePathCheckboxKeepsImmediateSelection() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QStringList requested;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list")
                return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                requested.append(body.value("path").toString());
                return new Reply(r, api({{"raw_url", "https://files.example.com/duplicate"}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads"));
        OpenListWindow window(nullptr, &service, nullptr, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        const auto entry = resourceEntry("duplicate.txt");
        emit service.listingReady({entry, entry}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *transfer = window.findChild<QPushButton *>("openListTransferDesktop");
        QVERIFY(table && transfer);
        QCOMPARE(table->model()->rowCount(), 2);
        table->model()->setData(table->model()->index(0, 0), Qt::Checked, Qt::CheckStateRole);
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(0, 0)));
        QVERIFY(!table->selectionModel()->isSelected(table->model()->index(1, 0)));
        transfer->click();
        QVERIFY(window.isBusy());
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(requested, QStringList({entry.remotePath}));
        QVERIFY(QFileInfo::exists(dir.filePath("desktop/Tools Folder/duplicate.txt")));
    }

    void selectAllButtonUsesImmediateSelectionState() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("first.txt"), resourceEntry("second.txt")}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *selectAll = window.findChild<QPushButton *>("openListSelectAll");
        QVERIFY(table && selectAll);
        table->selectAll();
        QCOMPARE(table->selectionModel()->selectedIndexes().size(), 8);
        selectAll->click();
        QVERIFY(table->selectionModel()->selectedIndexes().isEmpty());
        selectAll->click();
        QCOMPARE(table->selectionModel()->selectedIndexes().size(), 8);
        QTRY_VERIFY(selectAll->isChecked());
    }

    void downloadQueueBenchmark() {
        const int count = qEnvironmentVariableIntValue("ORANGE_QUEUE_BENCHMARK");
        if (count != 1000 && count != 10000) QSKIP("Set ORANGE_QUEUE_BENCHMARK to 1000 or 10000");
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QList<QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &body) {
            if (request.url().path() == "/api/fs/list")
                return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (request.url().path() == "/api/fs/get")
                return new Reply(request, api({{"raw_url", "https://files.example.com/" + body.value("path").toString().section('/', -1)}, {"size", 3}}), 200);
            auto *reply = new Reply(request, QByteArray("abc"), 200, {}, true);
            downloads.append(reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads"));
        OpenListWindow window(nullptr, &service, nullptr, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady);
        window.show();
        QTRY_COMPARE(listed.size(), 1);
        auto *view = window.findChild<QAbstractScrollArea *>("openListQueueScroll");
        auto *files = window.findChild<QTableView *>("openListFiles");
        auto *transfer = window.findChild<QPushButton *>("openListTransferDesktop");
        auto *cancel = window.findChild<QPushButton *>("openListCancel");
        QVERIFY(view && files && transfer && cancel);
        auto privateBytes = []() -> qint64 {
#ifdef Q_OS_WIN
            PROCESS_MEMORY_COUNTERS_EX info{};
            if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&info), sizeof(info)))
                return qint64(info.PrivateUsage);
#endif
            return 0;
        };
        // Select one folder so the selection panel is independent of the number of queue rows.
        const qint64 emptyBytes = privateBytes();
        QList<OpenList::Entry> entries{resourceEntry("batch", true)};
        for (int i = 1; i < count; ++i)
            entries.append(resourceEntry(QStringLiteral("batch/item-%1").arg(i, 5, 10, QLatin1Char('0')), i > 16));
        emit service.listingReady(entries, {});
        files->selectRow(0);
        QCoreApplication::processEvents();
        class PaintProbe final : public QObject {
        public:
            QElapsedTimer timer;
            double millis = -1;
            bool posted = false;
            bool eventFilter(QObject *, QEvent *event) override {
                if (!posted && event->type() == QEvent::Paint) {
                    posted = true;
                    QTimer::singleShot(0, this, [this] {
                        millis = timer.nsecsElapsed() / 1e6;
                        qInfo() << "QUEUE_PAINT" << millis;
                    });
                }
                return false;
            }
        } probe;
        view->viewport()->installEventFilter(&probe);
        QElapsedTimer beatClock, totalClock;
        double maxBeat = 0;
        QTimer beat;
        beat.setInterval(5);
        const auto beatNow = [&] {
            maxBeat = qMax(maxBeat, beatClock.nsecsElapsed() / 1e6);
            beatClock.restart();
        };
        connect(&beat, &QTimer::timeout, &window, beatNow);
        qInfo() << "QUEUE_SUBMIT";
        beatClock.start(); beat.start(); totalClock.start(); probe.timer.start();
        transfer->click();
        QTRY_VERIFY_WITH_TIMEOUT(probe.millis >= 0 && downloads.size() == 8, 120000);
        const qint64 deltaBytes = privateBytes() - emptyBytes;
        const int rowWidgets = qobject_cast<QScrollArea *>(view)
            ? static_cast<QScrollArea *>(view)->widget()->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly).size()
            : view->viewport()->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly).size();
        auto visits = [&] { return view->property("queueRowsInspected").toLongLong(); };
        auto *list = qobject_cast<QListView *>(view);
        qint64 notified = 0;
        if (list) connect(list->model(), &QAbstractItemModel::dataChanged, &window,
            [&](const QModelIndex &first, const QModelIndex &last) { notified += last.row() - first.row() + 1; });
        auto notifications = [&] { return list ? notified : view->property("queueRowsNotified").toLongLong(); };
        const qint64 beforeBytes = visits();
        for (int i = 0; i < 80; ++i) emit downloads[0]->downloadProgress(1, 3);
        QTest::qWait(75);
        const qint64 byteVisits = visits() - beforeBytes;
        const qint64 beforeOne = visits(), notificationsBeforeOne = notifications();
        downloads[0]->finishNow();
        QTRY_COMPARE(downloads.size(), 9);
        const qint64 oneVisits = visits() - beforeOne, oneNotified = notifications() - notificationsBeforeOne;
        const qint64 beforeGroup = visits(), notificationsBeforeGroup = notifications();
        for (int i = 1; i <= 4; ++i) downloads[i]->finishNow();
        QTRY_COMPARE(downloads.size(), 13);
        const qint64 groupVisits = visits() - beforeGroup, groupNotified = notifications() - notificationsBeforeGroup;
        QVERIFY(cancel->isEnabled());
        auto *scroll = view->verticalScrollBar();
        QVERIFY(scroll->maximum() > 0);
        scroll->setValue(scroll->maximum() / 2);
        QCoreApplication::processEvents();
        QVERIFY(scroll->value() > 0);
        const bool shortRun = qEnvironmentVariableIntValue("ORANGE_QUEUE_SHORT_BENCHMARK") == 1;
        if (shortRun) {
            cancel->click();
            QTRY_VERIFY(!window.isBusy());
        } else {
            for (int i = 5; i < 13; ++i) downloads[i]->finishNow();
            QTRY_COMPARE_WITH_TIMEOUT(downloads.size(), 16, 120000);
            for (int i = 13; i < 16; ++i) downloads[i]->finishNow();
            QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 180000);
        }
        beatNow();
        const QJsonObject sample{{"count", count}, {"firstPaintMs", probe.millis},
            {"privateBytesDelta", deltaBytes}, {"rowWidgets", rowWidgets}, {"maxHeartbeatMs", maxBeat},
            {"byteVisits", byteVisits}, {"oneVisits", oneVisits}, {"groupVisits", groupVisits},
            {"oneNotified", oneNotified}, {"groupNotified", groupNotified}, {"totalMs", totalClock.elapsed()},
            {"shortRun", shortRun}, {"dpi", window.screen()->logicalDotsPerInch()}, {"dpr", window.devicePixelRatioF()}};
        qInfo().noquote() << "QUEUE_SAMPLE" << QJsonDocument(sample).toJson(QJsonDocument::Compact);
        QCOMPARE(byteVisits, 0);
        if (list) {
            QCOMPARE(rowWidgets, 0);
            QCOMPARE(oneVisits, 2);
            QCOMPARE(oneNotified, 2);
            QCOMPARE(groupVisits, 8);
            QCOMPARE(groupNotified, 8);
        }
    }

    void progressCoalescesAndQueueChangesAreLocal() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QList<QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list")
                return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get")
                return new Reply(r, api({{"raw_url", "https://files.example.com/" + body.value("path").toString().section('/', -1)}, {"size", 100}}), 200);
            auto *reply = new Reply(r, QByteArray(100, 'a'), 200, {}, true);
            downloads.append(reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads"));
        OpenListWindow window(nullptr, &service, nullptr, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("first.txt"), resourceEntry("second.txt")}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *transfer = window.findChild<QPushButton *>("openListTransferDesktop");
        auto *progress = window.findChild<QProgressBar *>("openListProgress");
        auto *queue = window.findChild<QListView *>("openListQueueScroll");
        QVERIFY(table && transfer && progress && queue);
        table->selectAll(); transfer->click();
        QTRY_COMPARE(downloads.size(), 2);
        auto *model = queue->model();
        QCOMPARE(model->rowCount(), 2);
        QPersistentModelIndex firstRow(model->index(0, 0));
        QCOMPARE(firstRow.data().toString(), "first.txt");
        QSignalSpy rowChanges(model, &QAbstractItemModel::dataChanged);
        QSignalSpy changes(progress, &QProgressBar::valueChanged);
        for (int i = 1; i <= 80; ++i) emit downloads[0]->downloadProgress(i, 100);
        QCOMPARE(progress->value(), 0);
        QTRY_COMPARE(progress->value(), 40);
        QCOMPARE(changes.size(), 1);
        emit downloads[0]->downloadProgress(99, 100);
        downloads[0]->finishNow();
        QTRY_COMPARE(progress->value(), 50); // Finished slot contributes only one file, with no stale progress.
        QVERIFY(firstRow.isValid());
        QCOMPARE(rowChanges.size(), 1);
        QCOMPARE(rowChanges.first().at(0).value<QModelIndex>(), QModelIndex(firstRow));
        QCOMPARE(rowChanges.first().at(1).value<QModelIndex>(), QModelIndex(firstRow));
        QCOMPARE(firstRow.data(OpenListQueueModel::StatusRole).toInt(), int(OpenListQueueModel::Status::Done));
        emit downloads[1]->downloadProgress(50, 100);
        QTRY_COMPARE(progress->value(), 75);
        downloads[1]->finishNow();
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(progress->value(), 100);
        QTest::qWait(80);
        QCOMPARE(progress->value(), 100);
        auto updatedFirst = resourceEntry("first.txt"), updatedSecond = resourceEntry("second.txt");
        updatedFirst.size = 5; updatedSecond.size = 7;
        emit service.listingReady({updatedFirst, updatedSecond}, {});
        table->selectAll(); transfer->click();
        QVERIFY(window.isBusy());
        QVERIFY(!firstRow.isValid());
        QCOMPARE(model->index(0, 0).data(OpenListQueueModel::SizeRole).toString(), QLocale().formattedDataSize(5));
        window.findChild<QPushButton *>("openListCancel")->click();
        QTRY_VERIFY(!window.isBusy());
    }
    void applicationExitPolicy() {
        class ExitReceiver final : public QObject {
        public:
            bool quitReceived = false;
            bool event(QEvent *event) override {
                if (event->type() == QEvent::Quit) { quitReceived = true; return true; }
                return QObject::event(event);
            }
        } receiver;
        QWidget window;
        QObject flashOwner(&window);
        QVERIFY(DeviceOperationLease::acquire(&flashOwner));
        QVERIFY(DeviceOperationLease::blocksApplicationExit());
        window.show();
        QVERIFY(!window.close());
        QEvent blockedQuit(QEvent::Quit);
        QCoreApplication::sendEvent(&receiver, &blockedQuit);
        QVERIFY(!receiver.quitReceived);
        DeviceOperationLease::release(&flashOwner);

        Runner runner;
        OpenListInstaller installer(&window, &runner, "fake-adb", "fake-7z");
        QVERIFY(DeviceOperationLease::acquire(&installer));
        QVERIFY(!DeviceOperationLease::blocksApplicationExit());
        QVERIFY(window.close());
        QEvent allowedQuit(QEvent::Quit);
        QCoreApplication::sendEvent(&receiver, &allowedQuit);
        QVERIFY(receiver.quitReceived);
        // Exit exemption does not release the lock or permit concurrent flashing.
        QVERIFY(!DeviceOperationLease::acquire(&flashOwner));
        QCOMPARE(DeviceOperationLease::owner(), static_cast<QObject *>(&installer));
        DeviceOperationLease::release(&installer);
        QVERIFY(!DeviceOperationLease::blocksApplicationExit());
    }
    void deviceChannelTransientBusy() {
        Runner runner; OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        bool idle = false;
        DeviceOperationLease::setIdleCheck([&] { return idle; });
        const auto resetIdle = qScopeGuard([] { DeviceOperationLease::setIdleCheck({}); });
        QSignalSpy devices(&installer, &OpenListInstaller::devicesReady);
        QVERIFY(installer.inspectDevices()); QVERIFY(installer.busy()); QVERIFY(runner.calls.isEmpty());
        idle = true;
        QTRY_COMPARE(runner.calls.size(), 1);
        runner.respond("phone\tdevice\n");
        QCOMPARE(devices.size(), 1); QVERIFY(!installer.busy());
        DeviceOperationLease::setIdleCheck({});
    }
    void mtRangeDownload() {
        QTemporaryDir dir; Network network;
        const QByteArray apk = QByteArray("PK\x03\x04",4) + QByteArray(9 * 1024 * 1024, 'm');
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") return new Reply(req,
                "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            const auto range = QRegularExpression("^bytes=(\\d+)-(\\d+)$").match(QString::fromLatin1(req.rawHeader("Range")));
            const qint64 first = range.captured(1).toLongLong(), last = range.captured(2).toLongLong();
            auto *reply = new Reply(req, apk.mid(first, last-first+1), 206);
            reply->setHeader("Content-Range", QByteArray("bytes ") + QByteArray::number(first) + '-' + QByteArray::number(last) + '/' + QByteArray::number(apk.size()));
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        service.start(); QTRY_COMPARE(ready.size(), 1); QVERIFY(failed.isEmpty());
        QCOMPARE(network.requests.size(), 9); // Page, MT probe, OpenList size probe, six ranges.
        QFile file(ready[0][1].toString()); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), apk);
        QVERIFY(!service.active());
        QCOMPARE(QDir(dir.filePath(QStringLiteral("软件"))).entryList({"*.part"}, QDir::Files).size(), 0);
    }
    void directRangeFallback() {
        QTemporaryDir dir; Network network;
        const QByteArray payload(3 * 1024 * 1024, 'f');
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            return new Reply(req, payload, 200); // Server ignores Range.
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenList::Entry entry; entry.name = entry.relativePath = "fallback.apk"; entry.size = payload.size();
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QVERIFY(service.downloadDirect(entry, QUrl("https://files.example.com/file")));
        QTRY_COMPARE(ready.size(), 1); QVERIFY(failed.isEmpty());
        QFile file(ready[0][1].toString()); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), payload);
        QVERIFY(network.requests.last().rawHeader("Range").isEmpty());
        QVERIFY(!service.downloadDirect(entry, QUrl("http://files.example.com/file")));
    }
    void lanzouMismatchedSizeAndBrowserAgent() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray payload(3 * 1024 * 1024 + 409, 'L');
        const qint64 reported = payload.size() - 409;
        Network network;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) {
            if (r.url().path() == "/api/fs/get")
                return new Reply(r, api({{"raw_url", "https://cdn.example.com/lanzou.zip"},
                                         {"size", double(reported)}}), 200);
            if (!r.header(QNetworkRequest::UserAgentHeader).toString().startsWith("Mozilla/5.0"))
                return new Reply(r, "<html>405 Method Not Allowed</html>", 405);
            const QByteArray range = r.rawHeader("Range");
            if (range == "bytes=0-0") {
                auto *reply = new Reply(r, payload.left(1), 206);
                reply->setHeader("Content-Range", QByteArray("bytes 0-0/") + QByteArray::number(payload.size()));
                return reply;
            }
            const auto match = QRegularExpression("^bytes=(\\d+)-(\\d+)$").match(QString::fromLatin1(range));
            if (!match.hasMatch()) {
                auto *reply = new Reply(r, payload, 200);
                reply->setHeader("Content-Length", QByteArray::number(payload.size()));
                return reply;
            }
            const qint64 first = match.captured(1).toLongLong();
            const qint64 last = match.captured(2).toLongLong();
            auto *reply = new Reply(r, payload.mid(first, last - first + 1), 206);
            reply->setHeader("Content-Range", QByteArray("bytes ") + QByteArray::number(first) + '-' +
                QByteArray::number(last) + '/' + QByteArray::number(payload.size()));
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenList::Entry entry; entry.name = "lanzou.zip"; entry.relativePath = entry.name;
        entry.remotePath = QStringLiteral("/A秋白工作室/lanzou.zip"); entry.size = reported;
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QSignalSpy logs(&service, &OpenListService::log);
        QVERIFY(service.download(entry));
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
        QVERIFY(failed.isEmpty());
        QFile file(ready.first()[1].toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
        bool adjusted = false;
        for (const auto &line : logs) if (line[0].toString().contains(QStringLiteral("不一致"))) adjusted = true;
        QVERIFY(adjusted);
    }
    void singleStreamAdoptsServerSize() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray payload(1024, 'S');
        const qint64 reported = payload.size() - 100;
        Network network;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) {
            if (r.url().path() == "/api/fs/get")
                return new Reply(r, api({{"raw_url", "https://cdn.example.com/small.apk"},
                                         {"size", double(reported)}}), 200);
            auto *reply = new Reply(r, payload, 200);
            reply->setHeader("Content-Length", QByteArray::number(payload.size()));
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenList::Entry entry; entry.name = "small.apk"; entry.relativePath = entry.name;
        entry.remotePath = QStringLiteral("/A秋白工作室/small.apk"); entry.size = reported;
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QVERIFY(service.download(entry));
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
        QVERIFY(failed.isEmpty());
        QFile file(ready.first()[1].toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
        QCOMPARE(network.requests.size(), 2); // 小文件不探测，直接单线程。
    }
    void mtRangeCancel() {
        QTemporaryDir dir; Network network; int ranges = 0;
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") return new Reply(req,
                "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            if (req.rawHeader("Range") == "bytes=0-0") {
                auto *reply = new Reply(req, "P", 206);
                reply->setHeader("Content-Range", "bytes 0-0/9437184"); return reply;
            }
            ++ranges; return new Reply(req, {}, 206, {}, true);
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        service.start(); QTRY_COMPARE(ranges, 6); service.cancel(); service.cancel();
        QCOMPARE(failed.size(), 1); QVERIFY(ready.isEmpty()); QVERIFY(!service.active());
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QCOMPARE(QDir(dir.filePath(QStringLiteral("软件"))).entryList(QDir::Files).size(), 0);
    }
    void mtDownloadCompletion() {
        QTemporaryDir dir;
        Network network;
        const QByteArray apk = QByteArray("PK\x03\x04", 4) + QByteArray(1024, 'a');
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            auto *reply = new Reply(req, req.url().host() == "mt.cc"
                ? QByteArray("<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>") : apk, 200);
            if (req.url().host() != "mt.cc") reply->setHeader("Content-Length", QByteArray::number(apk.size()));
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        service.start();
        service.start(); // Duplicate trigger must not create another request.
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(failed.isEmpty()); QVERIFY(!service.active());
        QCOMPARE(network.requests.size(), 2);
        QFile file(ready.first()[1].toString()); QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), apk); file.close();
        service.start(); // Repeat download must not overwrite the first file.
        QTRY_COMPARE(ready.size(), 2);
        QVERIFY(ready[0][1].toString() != ready[1][1].toString());
        QVERIFY(QFileInfo::exists(ready[0][1].toString()));
        QCOMPARE(QDir(dir.filePath(QStringLiteral("软件"))).entryList({"*.part"}, QDir::Files).size(), 0);
    }
    void addFilesToMtInstallQueue_data() {
        QTest::addColumn<bool>("mtDownloadOk");
        QTest::addColumn<bool>("deviceAuthorized");
        QTest::newRow("mt-then-files") << true << true;
        QTest::newRow("mt-download-failure") << false << true;
        QTest::newRow("mt-device-unauthorized") << true << false;
    }
    void addFilesToMtInstallQueue() {
        QFETCH(bool, mtDownloadOk);
        QFETCH(bool, deviceAuthorized);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        Network network;
        const QByteArray mtPayload = mtDownloadOk ? QByteArray("PK\x03\x04", 4) + "apk" : QByteArray("invalid APK");
        QPointer<Reply> mtDownload;
        QHash<QString, QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &body) -> Reply * {
            if (request.url().host() == "mt.cc")
                return new Reply(request, "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            if (request.url().host() == "pan.mt2.cn") {
                mtDownload = new Reply(request, mtPayload, 200, {}, true);
                mtDownload->setHeader("Content-Length", QByteArray::number(mtPayload.size()));
                return mtDownload.data();
            }
            if (request.url().path() == "/api/fs/list")
                return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (request.url().path() == "/api/fs/get") {
                const auto name = body.value("path").toString().section('/', -1);
                return new Reply(request, api({{"raw_url", "https://files.example.com/" + name}, {"size", 3}}), 200);
            }
            auto *reply = new Reply(request, "abc", 200, {}, true);
            downloads.insert(request.url().fileName(), reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        MtManagerService mtService(nullptr, &network, dir.path());
        Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, {}, &mtService);
        window.show();
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QSignalSpy mtReady(&mtService, &MtManagerService::ready);
        QSignalSpy mtFailed(&mtService, &MtManagerService::failed);
        QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("first.apk"), resourceEntry("second.apk")}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *mt = window.findChild<QPushButton *>("openListInstallMt");
        auto *append = window.findChild<QPushButton *>("openListAddToInstallQueue");
        auto *queue = window.findChild<QListView *>("openListQueueScroll");
        QVERIFY(table && mt && append && queue);
        const auto findRow = [table](const QString &name) {
            for (int row = 0; row < table->model()->rowCount(); ++row) {
                const auto index = table->model()->index(row, 0);
                if (index.data().toString() == name) return index;
            }
            return QModelIndex();
        };
        const auto firstRow = findRow(QStringLiteral("first.apk"));
        const auto secondRow = findRow(QStringLiteral("second.apk"));
        QVERIFY(firstRow.isValid() && secondRow.isValid());
        mt->click();
        QTRY_VERIFY(mtDownload);
        QVERIFY(window.isBusy() && table->isEnabled() && append->isVisible());
        table->selectRow(firstRow.row());
        QTRY_VERIFY(append->isEnabled());
        append->click();
        QCOMPARE(queue->model()->rowCount(), 1);
        QCOMPARE(queue->model()->index(0, 0).data().toString(), QStringLiteral("first.apk"));
        const auto queuedFile = findRow(QStringLiteral("first.apk"));
        QCOMPARE(queuedFile.siblingAtColumn(3).data().toString(), QStringLiteral("已排队"));
        QVERIFY(!queuedFile.flags().testFlag(Qt::ItemIsSelectable));
        QVERIFY(downloads.isEmpty() && runner.calls.isEmpty());

        mtDownload->finishNow();
        QTRY_VERIFY(runner.active);
        QCOMPARE(runner.calls.last().args, QStringList{"devices"});
        runner.respond(deviceAuthorized ? "phone\tdevice" : "phone\tunauthorized");
        if (!deviceAuthorized) {
            QTRY_VERIFY(!window.isBusy());
            QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
            QCOMPARE(table->selectionModel()->selectedRows().first().data().toString(), QStringLiteral("first.apk"));
            QVERIFY(downloads.isEmpty());
            QCOMPARE(runner.calls.size(), 1);
            return;
        }
        if (mtDownloadOk) {
            QCOMPARE(mtReady.size(), 1);
            QTRY_VERIFY(runner.active);
            runner.respond("phone\tdevice");
            runner.denyApkRoot();
            QCOMPARE(runner.calls.last().args.mid(0, 4), QStringList({"-s", "phone", "install", "-r"}));
            QCOMPARE(runner.calls.last().args.last(), mtReady.first().at(1).toString());
            const auto mtInstallCall = runner.calls.size();

            QVERIFY(table->isEnabled());
            emit table->doubleClicked(secondRow);
            QCOMPARE(queue->model()->rowCount(), 2);
            QTRY_VERIFY(downloads.value("second.apk"));
            downloads.value("second.apk")->finishNow();
            QTRY_VERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("软件/second.apk"))));
            QCOMPARE(runner.calls.size(), mtInstallCall);
            runner.respond("Success");
        } else {
            QCOMPARE(mtFailed.size(), 1);
            QVERIFY(mtReady.isEmpty());
        }

        QTRY_VERIFY(downloads.value("first.apk"));
        downloads.value("first.apk")->finishNow();
        QStringList expected{QStringLiteral("first.apk")};
        if (mtDownloadOk) expected.append(QStringLiteral("second.apk"));
        for (const auto &name : expected) {
            QTRY_VERIFY(runner.active);
            runner.respond("phone\tdevice");
            runner.denyApkRoot();
            QCOMPARE(runner.calls.last().args.mid(0, 4), QStringList({"-s", "phone", "install", "-r"}));
            QCOMPARE(QFileInfo(runner.calls.last().args.last()).fileName(), name);
            runner.respond("Success");
        }
        QTRY_VERIFY(!window.isBusy());
    }
    void mtDownloadCancel() {
        QTemporaryDir dir;
        Network network;
        QPointer<Reply> download;
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") return new Reply(req,
                "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            download = new Reply(req, {}, 200, {}, true);
            return download.data();
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        service.start(); QTRY_VERIFY(download);
        service.cancel(); service.cancel();
        QCOMPARE(failed.size(), 1); QVERIFY(ready.isEmpty()); QVERIFY(!service.active());
        QCOMPARE(QDir(dir.filePath(QStringLiteral("软件"))).entryList(QDir::Files).size(), 0);
    }
    void mtDownloadFailure_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("size");
        QTest::newRow("invalid-apk") << QByteArray("not an apk") << 10;
        QTest::newRow("incomplete") << (QByteArray("PK\x03\x04",4) + "apk") << 100;
    }
    void mtDownloadFailure() {
        QFETCH(QByteArray, body); QFETCH(int, size);
        QTemporaryDir dir;
        Network network;
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") return new Reply(req,
                "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            auto *reply = new Reply(req, body, 200, {}, true);
            reply->setHeader("Content-Length", QByteArray::number(size));
            QTimer::singleShot(0, reply, [reply, size] {
                emit reply->readyRead(); emit reply->downloadProgress(reply->bytes.size(), size);
                reply->done = true; emit reply->finished();
            });
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        service.start(); QTRY_COMPARE(failed.size(), 1);
        QVERIFY(!service.active()); QVERIFY(ready.isEmpty());
        QCOMPARE(QDir(dir.filePath(QStringLiteral("软件"))).entryList(QDir::Files).size(), 0);
    }
    void mtPrefetchThenStartUsesCache() {
        QTemporaryDir dir; Network network;
        const QByteArray apk = QByteArray("PK\x03\x04",4) + QByteArray(9 * 1024 * 1024, 'p');
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") return new Reply(req,
                "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            const auto range = QRegularExpression("^bytes=(\\d+)-(\\d+)$").match(QString::fromLatin1(req.rawHeader("Range")));
            const qint64 first = range.captured(1).toLongLong(), last = range.captured(2).toLongLong();
            auto *reply = new Reply(req, apk.mid(first, last-first+1), 206);
            reply->setHeader("Content-Range", QByteArray("bytes ") + QByteArray::number(first) + '-' + QByteArray::number(last) + '/' + QByteArray::number(apk.size()));
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        QSignalSpy version(&service, &MtManagerService::versionReady), logs(&service, &MtManagerService::log);
        service.prefetch();
        QTRY_VERIFY(!service.prefetching());
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(failed.isEmpty()); QVERIFY(version.isEmpty()); QVERIFY(logs.isEmpty());
        service.prefetch(); // Fresh cache and no in-flight request: duplicate prefetch is a no-op.
        QCOMPARE(network.requests.size(), 1);
        service.start();
        QTRY_COMPARE(ready.size(), 1); QVERIFY(failed.isEmpty());
        QCOMPARE(version.size(), 1);
        int pages = 0;
        for (const auto &request : network.requests) if (request.url().host() == "mt.cc") ++pages;
        QCOMPARE(pages, 1);
        QCOMPARE(network.requests.size(), 9); // Prefetched page, MT probe, size probe, six ranges.
        QFile file(ready[0][1].toString()); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), apk);
    }
    void mtPrefetchInFlightAdoptedByStart() {
        QTemporaryDir dir; Network network;
        const QByteArray apk = QByteArray("PK\x03\x04",4) + QByteArray(1024, 'q');
        QPointer<Reply> page;
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") {
                page = new Reply(req, "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>",
                                 200, {}, true);
                return page.data();
            }
            auto *reply = new Reply(req, apk, 200);
            reply->setHeader("Content-Length", QByteArray::number(apk.size()));
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        QSignalSpy version(&service, &MtManagerService::versionReady);
        service.prefetch();
        QTRY_VERIFY(page);
        service.start();
        QVERIFY(service.active());
        QCOMPARE(network.requests.size(), 1); // In-flight prefetch is adopted, not duplicated.
        page->finishNow();
        QTRY_COMPARE(ready.size(), 1); QVERIFY(failed.isEmpty());
        QCOMPARE(version.size(), 1);
        QCOMPARE(network.requests.size(), 2); // Page plus the small APK, no range probe.
        QFile file(ready[0][1].toString()); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), apk);
    }
    void mtPrefetchFailureSilentThenStartRefetches() {
        QTemporaryDir dir; Network network; int pages = 0;
        const QByteArray apk = QByteArray("PK\x03\x04",4) + QByteArray(1024, 'r');
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") {
                return ++pages == 1 ? new Reply(req, "<html>server error</html>", 500) : new Reply(req,
                    "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            }
            auto *reply = new Reply(req, apk, 200);
            reply->setHeader("Content-Length", QByteArray::number(apk.size()));
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path());
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        QSignalSpy logs(&service, &MtManagerService::log);
        service.prefetch();
        QTRY_VERIFY(!service.prefetching());
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(failed.isEmpty()); QVERIFY(logs.isEmpty());
        service.start();
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(pages, 2);
        QVERIFY(failed.isEmpty());
    }
    void mtPrefetchCacheExpiry() {
        QTemporaryDir dir; Network network; int pages = 0;
        const QByteArray apk = QByteArray("PK\x03\x04",4) + QByteArray(1024, 's');
        network.handler = [&](const QNetworkRequest &req, const QJsonObject &) {
            if (req.url().host() == "mt.cc") {
                ++pages;
                return new Reply(req,
                    "<a href=\"https://pan.mt2.cn/apk/26091198/clone-target28\">download</a>", 200);
            }
            auto *reply = new Reply(req, apk, 200);
            reply->setHeader("Content-Length", QByteArray::number(apk.size()));
            return reply;
        };
        MtManagerService service(nullptr, &network, dir.path(), 0);
        QSignalSpy ready(&service, &MtManagerService::ready), failed(&service, &MtManagerService::failed);
        service.prefetch();
        QTRY_VERIFY(!service.prefetching());
        QCOMPARE(pages, 1);
        service.start();
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(pages, 2); // Expired cache must be re-fetched, never reused.
        QVERIFY(failed.isEmpty());
    }
    void safety(){
        QVERIFY(OpenListService::https(QUrl("https://example.com/file"))); QVERIFY(!OpenListService::https(QUrl("http://example.com")));
        QVERIFY(!OpenListService::https(QUrl("https://user:secret@example.com")));
        for(QString s:QStringList{"..","CON.apk","x/y","a:b","a.","x\\y","NUL","a "}) QVERIFY(!OpenList::safeComponent(s));
        QVERIFY(OpenList::safeComponent(QStringLiteral("软件.apk")));
        auto t=OpenList::redact("https://server/x?sign=secret /www/wwwroot/secret token=abc"); QVERIFY(!t.contains("server"));QVERIFY(!t.contains("wwwroot"));QVERIFY(!t.contains("abc"));
        QCOMPARE(OpenListService::sha256({{"hash_info",QJsonObject{{"SHA-256",QString(64,'a')}}}}),QString(64,'a'));
        QVERIFY(OpenList::defaultListingCacheFile().isEmpty());
    }
    void downloadRootResolution() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString localData = dir.filePath(QStringLiteral("用户数据/QiuBai/Orange Tools"));
        const QString app = dir.filePath("OrangeToolsApp");
        QVERIFY(QDir().mkdir(app));
        QCOMPARE(OpenList::resolveDownloadRoot(app, localData), app + "/download");
        QCOMPARE(OpenList::resolveDownloadRoot(app + "/./", {}), app + "/download");

        const QString project = dir.filePath(QStringLiteral("中文项目"));
        const QString build = project + "/build/release";
        QVERIFY(QDir().mkpath(build));
        QVERIFY(writeFile(project + "/OrangeTools.pro", "# project marker"));
        QCOMPARE(OpenList::resolveDownloadRoot(build, localData), project + "/OrangeToolsApp/download");
        QCOMPARE(OpenList::resolveDownloadRoot(build, {}), project + "/OrangeToolsApp/download");

        const QString sfx = sfxDirectory();
        QVERIFY(!QFileInfo::exists(sfx));
        const QString persistentRoot = localData + "/download";
        QCOMPARE(OpenList::resolveDownloadRoot(sfx + "/instance-one", localData), persistentRoot);
        QCOMPARE(OpenList::resolveDownloadRoot(sfx + "/instance-two", localData), persistentRoot);
        QVERIFY(!QFileInfo::exists(localData)); // Resolving a location must not create it.
        QVERIFY(OpenList::resolveDownloadRoot(sfx, {}).isEmpty());
        QVERIFY(OpenList::resolveDownloadRoot(sfx, "relative-data").isEmpty());
        QVERIFY(OpenList::resolveDownloadRoot({}, localData).isEmpty());
        QVERIFY(OpenList::resolveDownloadRoot("relative-app", localData).isEmpty());
        QCOMPARE(OpenList::defaultDownloadRoot(), OpenList::resolveDownloadRoot(
            QCoreApplication::applicationDirPath(),
            QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)));
    }
    void sfxPersistentDownloads() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString localData = dir.filePath(QStringLiteral("持久数据/QiuBai/Orange Tools"));
        const QString firstRoot = OpenList::resolveDownloadRoot(sfxDirectory(), localData);
        const QString secondRoot = OpenList::resolveDownloadRoot(sfxDirectory(), localData);
        QCOMPARE(firstRoot, localData + "/download"); QCOMPARE(secondRoot, firstRoot);
        const QByteArray bytes = QByteArray("PK\x03\x04", 4) + "fixture";
        Network network;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &) {
            if (request.url().path() == "/api/fs/get") return new Reply(request,
                api({{"raw_url", "https://files.example.com/package"}, {"size", bytes.size()}}), 200);
            return new Reply(request, bytes, 200);
        };
        OpenList::Entry entry;
        entry.name = "alpha.apk";
        entry.relativePath = QStringLiteral("中文 分类/") + entry.name;
        entry.remotePath = QStringLiteral("/A秋白工作室/") + entry.relativePath;
        entry.size = bytes.size();
        OpenListService first(nullptr, &network, firstRoot), second(nullptr, &network, secondRoot);
        QSignalSpy firstReady(&first, &OpenListService::ready), secondReady(&second, &OpenListService::ready);
        QVERIFY(first.download(entry)); QTRY_COMPARE(firstReady.size(), 1);
        const QString firstFile = firstReady[0][1].toString();
        QCOMPARE(firstFile, firstRoot + QStringLiteral("/软件/") + entry.relativePath);
        QVERIFY(second.download(entry)); QTRY_COMPARE(secondReady.size(), 1);
        const QString secondFile = secondReady[0][1].toString(); QVERIFY(secondFile != firstFile);
        QFile original(firstFile), downloaded(secondFile);
        QVERIFY(original.open(QIODevice::ReadOnly)); QVERIFY(downloaded.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), bytes); QCOMPARE(downloaded.readAll(), bytes);
        QVERIFY(QDir(QFileInfo(firstFile).absolutePath()).entryList({"*.part"}, QDir::Files).isEmpty());
    }
    void downloadRootUnavailable_data() {
        QTest::addColumn<bool>("sfx");
        QTest::newRow("portable-no-fallback-on-failure") << false;
        QTest::newRow("sfx-persistent-directory-blocked") << true;
    }
    void downloadRootUnavailable() {
        QFETCH(bool, sfx);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString localData = dir.filePath("local-data");
        const QString root = OpenList::resolveDownloadRoot(sfx ? sfxDirectory() : dir.filePath("OrangeToolsApp"), localData);
        QVERIFY(QDir().mkpath(QFileInfo(root).absolutePath()));
        QVERIFY(writeFile(root, "keep existing file")); // A file blocks the selected download directory.
        Network network;
        OpenListService service(nullptr, &network, root); QSignalSpy failed(&service, &OpenListService::failed);
        OpenList::Entry entry; entry.name = "alpha.apk"; entry.relativePath = entry.name; entry.size = 3;
        QVERIFY(!service.downloadDirect(entry, QUrl("https://files.example.com/package")));
        QCOMPARE(failed.size(), 1); QVERIFY(network.requests.isEmpty()); QVERIFY(!service.downloading());
        QFile blocker(root); QVERIFY(blocker.open(QIODevice::ReadOnly));
        QCOMPARE(blocker.readAll(), QByteArray("keep existing file"));
        if (!sfx) QVERIFY(!QFileInfo::exists(localData));
    }
    void progressiveListing() {
        Network network; QList<Reply*> pending;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &b) -> Reply* {
            if (b.value("path").toString() == testRemoteRoot())
                return new Reply(r, api({{"content", QJsonArray{entry("root.apk"), entry("sub", true)}}, {"total", 2}}), 200);
            auto *reply = new Reply(r, api({{"content", QJsonArray{entry("child.apk")}}, {"total", 1}}), 200, {}, true);
            pending.append(reply); return reply;
        };
        OpenListService service(nullptr, &network, "unused");
        QSignalSpy updated(&service, &OpenListService::listingUpdated), ready(&service, &OpenListService::listingReady);
        service.refresh();
        QTRY_COMPARE(updated.size(), 1);
        QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(updated[0][0]).size(), 2);
        QVERIFY(ready.isEmpty());
        QTRY_COMPARE(network.requests.size(), 2);
        QTRY_COMPARE(pending.size(), 1);
        finishReply(pending.takeFirst());
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(ready[0][0]).size(), 3);
        QVERIFY(ready[0][1].toString().isEmpty());
    }
    void boundedListingConcurrency() {
        Network network; QList<Reply*> pending;
        QJsonArray folders;
        for (int i = 0; i < 6; ++i) folders.append(entry(QStringLiteral("d%1").arg(i), true));
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &b) -> Reply* {
            if (b.value("path").toString() == testRemoteRoot())
                return new Reply(r, api({{"content", folders}, {"total", 6}}), 200);
            auto *reply = new Reply(r, api({{"content", QJsonArray{entry("file.apk")}}, {"total", 1}}), 200, {}, true);
            pending.append(reply); return reply;
        };
        OpenListService service(nullptr, &network, "unused");
        QSignalSpy ready(&service, &OpenListService::listingReady);
        service.refresh();
        QTRY_COMPARE(network.requests.size(), 7); // Root + six in-flight directory requests.
        for (int i = 0; i < 6; ++i) {
            QTRY_VERIFY(!pending.isEmpty());
            finishReply(pending.takeFirst());
            QCoreApplication::processEvents();
        }
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(ready[0][0]).size(), 12);
        QCOMPARE(network.requests.size(), 7);
    }
    void preloadCompletesBeforeWindowReuse() {
        Network network;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &b) -> Reply* {
            if (b.value("path").toString() == testRemoteRoot())
                return new Reply(r, api({{"content", QJsonArray{entry("ready.apk")}}, {"total", 1}}), 200);
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, "unused");
        QSignalSpy ready(&service, &OpenListService::listingReady);
        service.preload();
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(service.listingComplete());
        QVERIFY(service.snapshotFresh());
        const int requests = network.requests.size();
        OpenListWindow window(nullptr, &service, nullptr);
        auto *table = window.findChild<QTableView *>("openListFiles"); QVERIFY(table);
        auto *refresh = window.findChild<QPushButton *>("openListRefresh"); QVERIFY(refresh);
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("ready.apk"));
        QCOMPARE(network.requests.size(), requests);
        QVERIFY(refresh->isEnabled());
        window.close();
    }
    void preloadUsesFreshCache() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network; int requests = 0;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) -> Reply* {
            ++requests; return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        QSignalSpy ready(&service, &OpenListService::listingReady);
        service.preload();
        QVERIFY(service.listingStarted());
        QVERIFY(!service.listingComplete());
        QVERIFY(ready.isEmpty());
        QTRY_VERIFY(service.listingComplete());
        QVERIFY(service.snapshotFresh());
        QCOMPARE(requests, 0);
        QCOMPARE(ready.size(), 1);
        QCOMPARE(service.snapshotEntries().size(), 1);
        QCOMPARE(service.snapshotEntries().first().name, QStringLiteral("cached.apk"));
    }
    void preloadRefreshesStaleCache() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        const QByteArray stale = QJsonDocument(QJsonObject{
            {"version", 1}, {"root", testRemoteRoot()},
            {"savedAt", double(QDateTime::currentDateTimeUtc().addSecs(-600).toMSecsSinceEpoch())},
            {"entries", QJsonArray{cacheEntry("cached.apk", "cached.apk")}}
        }).toJson(QJsonDocument::Compact);
        QVERIFY(writeFile(cache, stale));
        Network network; int requests = 0;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) -> Reply* {
            ++requests;
            return new Reply(r, api({{"content", QJsonArray{entry("fresh.apk")}}, {"total", 1}}), 200);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        QSignalSpy ready(&service, &OpenListService::listingReady);
        service.preload();
        QCOMPARE(requests, 0);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(requests, 1);
        QVERIFY(service.listingComplete());
        const auto entries = qvariant_cast<QList<OpenList::Entry>>(ready[0][0]);
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().name, QStringLiteral("fresh.apk"));
    }
    void freshCacheReadHandsOffToWindow() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, {}, 200, {}, true);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        service.preload();
        QVERIFY(service.listingInProgress());
        OpenListWindow window(nullptr, &service, nullptr);
        auto *table = window.findChild<QTableView *>("openListFiles"); QVERIFY(table);
        auto *refresh = window.findChild<QPushButton *>("openListRefresh"); QVERIFY(refresh);
        // Enter the window's queued loading step before delivering the cache
        // worker's completion to its coordinator.
        QCoreApplication::sendPostedEvents(&window, QEvent::MetaCall);
        QVERIFY(!refresh->isEnabled());
        QTRY_VERIFY(service.listingComplete());
        QTRY_VERIFY(refresh->isEnabled());
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("cached.apk"));
        QVERIFY(network.requests.isEmpty());
    }
    void refreshSupersedesPendingCachePreload() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{entry("fresh.apk")}}, {"total", 1}}), 200);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        QSignalSpy cached(&service, &OpenListService::listingCached), ready(&service, &OpenListService::listingReady);
        service.preload(); service.refresh(); service.refresh();
        QVERIFY(network.requests.isEmpty());
        QVERIFY(cached.isEmpty()); QVERIFY(ready.isEmpty());
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(cached.size(), 1);
        QCOMPARE(network.requests.size(), 1);
        QCOMPARE(service.snapshotEntries().first().name, QStringLiteral("fresh.apk"));
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QCOMPARE(service.snapshotEntries().first().name, QStringLiteral("fresh.apk"));
    }
    void refreshFromCacheSignalSupersedesPreload() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{entry("fresh.apk")}}, {"total", 1}}), 200);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        QSignalSpy ready(&service, &OpenListService::listingReady);
        connect(&service, &OpenListService::listingCached, &service, [&] {
            QCOMPARE(QThread::currentThread(), service.thread());
            service.refresh();
        });
        service.preload();
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(network.requests.size(), 1);
        QCOMPARE(service.snapshotEntries().first().name, QStringLiteral("fresh.apk"));
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
    }
    void destroyingCacheReaderSuppressesContinuation() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, {}, 200, {}, true);
        };
        auto *service = new OpenListService(nullptr, &network, "unused", cache);
        QSignalSpy cached(service, &OpenListService::listingCached), ready(service, &OpenListService::listingReady);
        service->preload();
        QVERIFY(OpenListService::hasPendingTasks());
        delete service;
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QVERIFY(cached.isEmpty()); QVERIFY(ready.isEmpty());
        QVERIFY(network.requests.isEmpty());
    }
    void destroyingServiceFromCacheSignalIsSafe() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, {}, 200, {}, true);
        };
        QPointer<OpenListService> service = new OpenListService(nullptr, &network, "unused", cache);
        connect(service, &OpenListService::listingCached, this, [&] { delete service.data(); });
        service->refresh();
        QTRY_VERIFY(service.isNull());
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QVERIFY(network.requests.isEmpty());
    }
    void cacheWritesKeepLatestListing() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        Network network; int requests = 0;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) {
            const QString name = ++requests == 1 ? QStringLiteral("old.apk") : QStringLiteral("latest.apk");
            return new Reply(r, api({{"content", QJsonArray{entry(name)}}, {"total", 1}}), 200);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        QSignalSpy ready(&service, &OpenListService::listingReady);
        connect(&service, &OpenListService::listingReady, &service, [&] {
            if (ready.size() == 1) service.refresh();
        });
        service.refresh();
        QTRY_COMPARE(ready.size(), 2);
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QCOMPARE(requests, 2);
        QFile file(cache); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto entries = QJsonDocument::fromJson(file.readAll()).object().value("entries").toArray();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().toObject().value("name").toString(), QStringLiteral("latest.apk"));
        QCOMPARE(service.snapshotEntries().first().name, QStringLiteral("latest.apk"));
    }
    void preloadInProgressHandsOffToWindow() {
        Network network; QList<Reply*> pending;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) -> Reply* {
            auto *reply = new Reply(r, api({{"content", QJsonArray{entry("late.apk")}}, {"total", 1}}), 200, {}, true);
            pending.append(reply); return reply;
        };
        OpenListService service(nullptr, &network, "unused");
        service.preload();
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(service.listingInProgress());
        OpenListWindow window(nullptr, &service, nullptr);
        auto *table = window.findChild<QTableView *>("openListFiles"); QVERIFY(table);
        auto *refresh = window.findChild<QPushButton *>("openListRefresh"); QVERIFY(refresh);
        QTRY_VERIFY(!refresh->isEnabled());
        QCOMPARE(table->model()->rowCount(), 0);
        QCOMPARE(network.requests.size(), 1);
        finishReply(pending.takeFirst());
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QVERIFY(refresh->isEnabled());
        QVERIFY(service.listingComplete());
        QCOMPARE(network.requests.size(), 1);
        window.close();
    }
    void listingPaginatesInParallel() {
        Network network; QList<Reply*> pending;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &b) -> Reply* {
            if (b.value("path").toString() != testRemoteRoot())
                return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            const int page = b.value("page").toInt();
            if (page == 1)
                return new Reply(r, api({{"content", QJsonArray{entry("page1.apk")}}, {"total", 250}}), 200);
            auto *reply = new Reply(r, api({{"content", QJsonArray{entry(QStringLiteral("page%1.apk").arg(page))}}, {"total", 250}}),
                                    200, {}, true);
            pending.append(reply); return reply;
        };
        OpenListService service(nullptr, &network, "unused");
        QSignalSpy ready(&service, &OpenListService::listingReady);
        service.refresh();
        QTRY_COMPARE(network.requests.size(), 3);
        QCOMPARE(pending.size(), 2);
        QList<int> pages;
        for (const auto &body : network.bodies) pages.append(body.value("page").toInt());
        QVERIFY(pages.contains(2));
        QVERIFY(pages.contains(3));
        finishReply(pending.takeFirst());
        finishReply(pending.takeFirst());
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(ready[0][0]).size(), 3);
        QCOMPARE(network.requests.size(), 3);
    }
    void listingCacheRoundTrip() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        Network network;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &b) -> Reply* {
            if (b.value("path").toString() == testRemoteRoot())
                return new Reply(r, api({{"content", QJsonArray{entry("A.apk"), entry("sub", true)}}, {"total", 2}}), 200);
            return new Reply(r, api({{"content", QJsonArray{entry("child.apk")}}, {"total", 1}}), 200);
        };
        {
            OpenListService first(nullptr, &network, "unused", cache);
            QSignalSpy ready(&first, &OpenListService::listingReady);
            first.refresh(); QTRY_COMPARE(ready.size(), 1);
            QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(ready[0][0]).size(), 3);
        }
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QFile file(cache); QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray stored = file.readAll();
        QVERIFY(!stored.contains("https://")); QVERIFY(!stored.contains("token")); QVERIFY(!stored.contains("sign="));
        Network secondNetwork; bool requested = false;
        secondNetwork.handler = [&](const QNetworkRequest &r, const QJsonObject &) -> Reply* {
            requested = true; return new Reply(r, {}, 200, {}, true);
        };
        OpenListService second(nullptr, &secondNetwork, "unused", cache);
        QSignalSpy cached(&second, &OpenListService::listingCached);
        second.refresh();
        QVERIFY(cached.isEmpty());
        QTRY_COMPARE(cached.size(), 1);
        QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(cached[0][0]).size(), 3);
        QVERIFY(requested);
    }
    void listingCacheRejectsUnsafeOrCorrupt() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        const QList<QByteArray> payloads{
            QByteArray("{"),
            cachedListing(QJsonArray{cacheEntry("old.apk", "old.apk")}, 2),
            cachedListing(QJsonArray{cacheEntry("../evil.apk", "../evil.apk")}),
            cachedListing(QJsonArray{QJsonObject{{"name", "x.apk"}, {"relativePath", "x.apk"},
                {"remotePath", "/wrong/x.apk"}, {"size", 3.0}, {"directory", false}}})
        };
        Network network; int requests = 0;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) -> Reply* {
            ++requests;
            return new Reply(r, api({{"content", QJsonArray{entry("fresh.apk")}}, {"total", 1}}), 200);
        };
        for (const auto &payload : payloads) {
            QVERIFY(writeFile(cache, payload));
            OpenListService service(nullptr, &network, "unused", cache);
            QSignalSpy cached(&service, &OpenListService::listingCached), ready(&service, &OpenListService::listingReady);
            requests = 0; service.refresh();
            QVERIFY(cached.isEmpty());
            QTRY_COMPARE(ready.size(), 1);
            QVERIFY(cached.isEmpty());
            QCOMPARE(requests, 1);
            QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(ready[0][0]).size(), 1);
            QTRY_VERIFY(!OpenListService::hasPendingTasks());
        }
    }
    void listingFailureMergesCache() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) -> Reply* {
            return new Reply(r, "bad", 200);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        QSignalSpy ready(&service, &OpenListService::listingReady);
        service.refresh(); QTRY_COMPARE(ready.size(), 1);
        QVERIFY(!ready[0][1].toString().isEmpty());
        const auto entries = qvariant_cast<QList<OpenList::Entry>>(ready[0][0]);
        QCOMPARE(entries.size(), 1); QCOMPARE(entries.first().name, QStringLiteral("cached.apk"));
    }
    void recursiveListing(){
        Network network;int pages=0;
        network.handler=[&](const QNetworkRequest&r,const QJsonObject&b){QString p=b.value("path").toString();QJsonArray a;
            if(p==QStringLiteral("/A秋白工作室")){int page=b.value("page").toInt();pages++;if(page==1)a={entry("A.apk"),entry("sub",true),entry("readme.txt"),entry("../bad.apk")};else a={entry("B.APK")};return new Reply(r,api({{"content",a},{"total",101}}),200);}
            if(p.endsWith("/sub"))return new Reply(r,api({{"content",QJsonArray{entry("A.apk")}}, {"total",1}}),200);
            return new Reply(r,api({{"content",QJsonValue(QJsonValue::Null)},{"total",0}}),200);
        };
        OpenListService service(nullptr,&network,"unused");QSignalSpy spy(&service,&OpenListService::listingReady);service.refresh();QTRY_COMPARE(spy.size(),1);QCOMPARE(pages,2);
        const auto xs=qvariant_cast<QList<OpenList::Entry>>(spy[0][0]);
        QCOMPARE(xs.size(),5); QVERIFY(xs[1].directory);
        for (const auto &e : xs) QVERIFY(e.remotePath.startsWith(QStringLiteral("/A秋白工作室/")));
        QVERIFY(!spy[0][1].toString().isEmpty());
    }
    void toolsListingAllFormats() {
        Network network; int pages = 0;
        network.handler = [&](const QNetworkRequest &r,const QJsonObject &b) {
            const QString path=b.value("path").toString();
            if (path==QStringLiteral("/A秋白工作室")) {
                ++pages;
                const QJsonArray content=b.value("page").toInt()==1 ?
                    QJsonArray{entry("tool.SH"),entry("app.APK"),entry("module.zip"),entry("readme.txt"),entry("LICENSE"),entry(QStringLiteral("中文文件夹"),true),entry("../bad.sh")} :
                    QJsonArray{entry("image.png")};
                return new Reply(r,api({{"content",content},{"total",101}}),200);
            }
            return new Reply(r,api({{"content",QJsonArray{entry(QStringLiteral("测试脚本.sh")),entry("data.bin")}}, {"total",2}}),200);
        };
        OpenListService service(nullptr,&network,"unused"); QSignalSpy listed(&service,&OpenListService::listingReady);
        service.refresh(); QTRY_COMPARE(listed.size(),1); QCOMPARE(pages,2);
        const auto entries=qvariant_cast<QList<OpenList::Entry>>(listed[0][0]);
        QCOMPARE(entries.size(),9);
        for (const auto &item:entries) QVERIFY(!item.relativePath.contains(".."));
        QVERIFY(!listed[0][1].toString().isEmpty());
        QVERIFY(std::any_of(entries.cbegin(),entries.cend(),[](const OpenList::Entry &entry) { return entry.remotePath==QStringLiteral("/A秋白工作室/中文文件夹/测试脚本.sh"); }));
    }
    void toolsGenericDownload_data() {
        QTest::addColumn<QString>("name"); QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("script") << QStringLiteral("中文脚本.SH") << QByteArray("#!/system/bin/sh\necho test\n");
        QTest::newRow("text") << QString("readme.txt") << QByteArray("readme");
        QTest::newRow("no-extension") << QString("LICENSE") << QByteArray("license");
        QTest::newRow("empty") << QString("empty.bin") << QByteArray();
    }
    void toolsGenericDownload() {
        QFETCH(QString,name); QFETCH(QByteArray,bytes); QTemporaryDir dir; Network network;
        network.handler=[&](const QNetworkRequest &req,const QJsonObject &) {
            if(req.url().path()=="/api/fs/get") return new Reply(req,api({{"raw_url","https://files.example.com/tool"},{"size",bytes.size()}}),200);
            return new Reply(req,bytes,200);
        };
        OpenList::Entry entry; entry.name=name; entry.relativePath=QStringLiteral("中文/")+name;
        entry.remotePath=QStringLiteral("/A秋白工作室/中文/")+name;
        OpenListService service(nullptr,&network,dir.path()); QSignalSpy ready(&service,&OpenListService::ready);
        const QString original=dir.filePath(QStringLiteral("软件/")+entry.relativePath);
        QVERIFY(QDir().mkpath(QFileInfo(original).absolutePath())); QVERIFY(writeFile(original,"existing"));
        for(int i=0;i<2;++i) {
            QVERIFY(service.download(entry)); QTRY_COMPARE(ready.size(),i+1);
            const QString file=ready[i][1].toString(); QVERIFY(file!=original); QVERIFY(!file.endsWith('.'));
            QFile data(file); QVERIFY(data.open(QIODevice::ReadOnly)); QCOMPARE(data.readAll(),bytes);
            if(i==1) QVERIFY(file!=ready[0][1].toString());
        }
        QFile previous(original); QVERIFY(previous.open(QIODevice::ReadOnly)); QCOMPARE(previous.readAll(),QByteArray("existing"));
        QCOMPARE(QDir(QFileInfo(original).absolutePath()).entryList({"*.part"},QDir::Files).size(),0);
    }
    void scriptExecution_data() {
        QTest::addColumn<int>("mode");
        const char *names[]={"shell-root","su-c","su-s","root-denied","disconnected","push-failed",
            "exit-nonzero","abnormal-exit","missing-marker","error-output-with-marker","remote-cleanup-failed",
            "locked-local-file","root-lost","cleanup-error-output","repeat-execution-prohibited"};
        for (int i=0;i<15;++i) QTest::newRow(names[i]) << i;
    }
    void scriptExecution() {
        QFETCH(int,mode); QTemporaryDir dir;
        const QString file=dir.filePath(QStringLiteral("中文脚本's (1).SH")),old=dir.filePath("existing.sh");
        QVERIFY(writeFile(file,"#!/system/bin/sh\necho test\n")); QVERIFY(writeFile(old,"old"));
        Runner runner; OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        QSignalSpy done(&installer,&OpenListInstaller::completed),logs(&installer,&OpenListInstaller::log);
        QVERIFY(installer.install(file,"original")); QVERIFY(!installer.install(file,"other"));
        QCOMPARE(DeviceOperationLease::owner(),static_cast<QObject*>(&installer));
        runner.respond(mode==4 ? "other\tdevice" : "original\tdevice");
        QString remote,marker;
        if(mode!=4) {
            if(mode==1 || mode==2 || mode==3 || mode==14) runner.respond("2000\n");
            if(mode==2 || mode==3) runner.respond("permission denied",1);
            if(mode==3) runner.respond("permission denied",1);
            else {
                runner.respond("0\n");
                QCOMPARE(runner.calls.last().args.mid(0,4),QStringList({"-s","original","push",file}));
                remote=runner.calls.last().args.last(); QVERIFY(remote.endsWith(".sh"));
                QVERIFY(remote.startsWith("/data/local/tmp/orange-openlist-")); QVERIFY(!remote.contains(QFileInfo(file).fileName()));
                runner.respond(mode==5 ? "error: upload failed" : "1 file pushed",mode==5 ? 1 : 0);
                if(mode!=5) {
                    const QString command=runner.calls.last().args.last();
                    QVERIFY(command.contains("/system/bin/sh")); QVERIFY(command.contains("$(id -u)"));
                    QVERIFY(command.contains(remote)); QCOMPARE(runner.calls.last().timeout,0);
                    if(mode==1 || mode==14) QVERIFY(command.startsWith("su -c "));
                    else if(mode==2) QVERIFY(command.startsWith("su -s "));
                    else QVERIFY(!command.startsWith("su "));
                    const auto match=QRegularExpression("OL_SCRIPT_SUCCESS_[a-f0-9]{32}").match(command);
                    QVERIFY(match.hasMatch()); marker=match.captured();
                    QString output=QStringLiteral("中文执行完成\n")+marker+'\n';
                    if(mode==8) output="done\n";
                    if(mode==9 || mode==14) output="error: denied\n"+marker+'\n';
                    if(mode==12) output="ERROR: Root authorization lost\n";
                    const int count=runner.calls.size();
                    runner.respond(output,(mode==6 || mode==12 || mode==14) ? 1 : 0,mode!=7);
                    QCOMPARE(runner.calls.size(),count+1); // cleanup, never a second execution
                }
                QVERIFY(runner.calls.last().args.last().contains("rm -f "));
                QVERIFY(runner.calls.last().args.last().contains(remote));
                QVERIFY(!runner.calls.last().args.last().contains("/sdcard/"));
#ifdef Q_OS_WIN
                HANDLE locked=INVALID_HANDLE_VALUE;
                if(mode==11) {
                    locked=CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(file).utf16()),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
                    QVERIFY(locked!=INVALID_HANDLE_VALUE);
                }
#endif
                runner.respond(mode==10 ? "device disconnected" : mode==13 ? "permission denied" : "",mode==10 ? 1 : 0);
#ifdef Q_OS_WIN
                if(locked!=INVALID_HANDLE_VALUE) CloseHandle(locked);
#endif
            }
        }
        // mode 9：脚本输出 error 字样但 rc==0 且有成功标记——退出码与标记行
        // 优先于关键词（模块脚本常输出 "xxx not found, skip" 的正常检查信息）。
        const bool success=mode==0 || mode==1 || mode==2 || mode==9 || mode==10 || mode==11 || mode==13;
        QCOMPARE(done.size(),1); QCOMPARE(done[0][0].toBool(),success);
        // 电脑端下载文件永不自动删除；成功执行后仍保留供下次直接复用。
        QVERIFY(QFileInfo::exists(file)); QVERIFY(QFileInfo::exists(old));
        QVERIFY(!installer.busy()); QVERIFY(!DeviceOperationLease::owner());
        int executions=0; for(const auto &call:runner.calls) {
            if(call.args.join(' ').contains("/system/bin/sh")) ++executions;
            if(call.args.value(0)=="-s") QCOMPARE(call.args.value(1),QString("original"));
            QVERIFY(!call.args.contains("install")); QVERIFY(!call.args.join(' ').contains("/sdcard/"));
        }
        QCOMPARE(executions,mode==3 || mode==4 || mode==5 ? 0 : 1);
        for(const auto &row:logs) { QVERIFY(marker.isEmpty() || !row[0].toString().contains(marker)); QVERIFY(remote.isEmpty() || !row[0].toString().contains(remote)); }
    }
    void unsupportedInstallRejected() {
        QTemporaryDir dir; const QString file=dir.filePath("readme.txt"); QVERIFY(writeFile(file,"readme"));
        Runner runner; OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z"); QSignalSpy done(&installer,&OpenListInstaller::completed);
        QVERIFY(!installer.install(file,"phone")); QCOMPARE(done.size(),1); QVERIFY(!done[0][0].toBool());
        QVERIFY(runner.calls.isEmpty()); QVERIFY(QFileInfo::exists(file)); QVERIFY(!DeviceOperationLease::owner());
    }
    void toolsSelection_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("tools-apk") << 0;
        QTest::newRow("tools-sh") << 1;
        QTest::newRow("tools-text-transfer") << 2;
        QTest::newRow("tools-text-install-rejected") << 3;
    }
    void toolsSelection() {
        QFETCH(int,mode); QTemporaryDir dir; Network network; int downloads=0;
        network.handler=[&](const QNetworkRequest &req,const QJsonObject &) {
            if(req.url().path()=="/api/fs/list") return new Reply(req,api({{"content",QJsonArray{}},{"total",0}}),200);
            if(req.url().path()=="/api/fs/get") { ++downloads; return new Reply(req,api({{"raw_url","https://files.example.com/file"},{"size",3}}),200); }
            return new Reply(req,"abc",200);
        };
        OpenListService service(nullptr,&network,dir.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z"); OpenListWindow window(nullptr,&service,&installer);
        QSignalSpy listed(&service,&OpenListService::listingReady); QTRY_COMPARE(listed.size(),1);
        auto *card=window.findChild<QGroupBox*>("openListFilesCard"); QVERIFY(card); QCOMPARE(card->title(),QStringLiteral("秋白工作室 · 资源列表"));
        OpenList::Entry file; file.name=mode==0 ? "app.apk" : mode==1 ? "script.sh" : "readme.txt";
        file.relativePath=file.name; file.remotePath=QStringLiteral("/A秋白工作室/")+file.relativePath;
        emit service.listingReady(QList<OpenList::Entry>{file},{});
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table); table->selectRow(0);
        const bool transfer=mode==2;
        auto *button=window.findChild<QPushButton*>(transfer ? "openListTransferSelected" : "openListInstallSelected"); QVERIFY(button);
        button->click(); if(mode==3) { QVERIFY(!window.isBusy()); QVERIFY(runner.calls.isEmpty()); QCOMPARE(downloads,0); return; }
        QVERIFY(window.isBusy()); button->click(); emit table->doubleClicked(table->model()->index(0, 0)); QCOMPARE(runner.calls.size(),1);
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads,1); QTRY_COMPARE(runner.calls.size(),2);
        runner.respond("phone\tdevice");
        if(transfer) { QVERIFY(runner.calls.last().args.contains("push")); runner.respond("1 file pushed"); }
        else if(mode==0) { runner.denyApkRoot(); QVERIFY(runner.calls.last().args.contains("install")); runner.respond("Success\n"); }
        else {
            runner.respond("0\n"); QVERIFY(runner.calls.last().args.contains("push")); runner.respond("1 file pushed");
            const auto marker=QRegularExpression("OL_SCRIPT_SUCCESS_[a-f0-9]{32}").match(runner.calls.last().args.last()).captured();
            QVERIFY(!marker.isEmpty()); runner.respond(marker+'\n'); runner.respond("");
        }
        QTRY_VERIFY(!window.isBusy()); QVERIFY(table->selectionModel()->selectedIndexes().isEmpty());
        QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("软件/")+file.relativePath)));
    }
    void listingFailureReported(){
        Network network;network.handler=[](const QNetworkRequest&r,const QJsonObject&){return new Reply(r,QByteArray("bad"),200);};
        OpenListService s(nullptr,&network,"unused");QSignalSpy spy(&s,&OpenListService::listingReady);s.refresh();QTRY_COMPARE(spy.size(),1);QVERIFY(!spy[0][1].toString().isEmpty());QCOMPARE(qvariant_cast<QList<OpenList::Entry>>(spy[0][0]).size(),0);
    }
    void cachedListingSurvivesFailure() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        QVERIFY(writeFile(cache, cachedListing(QJsonArray{cacheEntry("cached.apk", "cached.apk")})));
        Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) { return new Reply(r, "bad", 200); };
        OpenListService service(nullptr, &network, dir.path(), cache);
        QSignalSpy ready(&service, &OpenListService::listingReady);
        OpenListWindow window(nullptr, &service, nullptr);
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(!ready[0][1].toString().isEmpty());
        auto *table = window.findChild<QTableView *>("openListFiles"); QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("cached.apk"));
        auto *refresh = window.findChild<QPushButton *>("openListRefresh"); QVERIFY(refresh);
        QVERIFY(refresh->isEnabled()); QVERIFY(!window.isBusy());
        window.close();
    }
    void download_data(){QTest::addColumn<int>("mode");for(int i=0;i<6;++i)QTest::newRow(qPrintable(QString::number(i)))<<i;}
    void download(){
        QFETCH(int,mode);QTemporaryDir dir;QVERIFY(dir.isValid());Network network;
        network.handler=[mode](const QNetworkRequest&r,const QJsonObject&body){
            if(r.url().path()=="/api/fs/get" && body.value("path").toString()!=QStringLiteral("/A秋白工作室/sub/ok.apk")) return new Reply(r,"bad path",400);
            if(r.url().path()=="/api/fs/get")return new Reply(r,api({{"raw_url",mode==1?"http://unsafe/file":"https://files.example.com/file"},{"size",3},{"hash_info",QJsonObject{{"sha256",mode==2?QString(64,'a'):QString(QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex())}}}}),200);
            if(mode==3)return new Reply(r,{},302,QUrl("http://unsafe/file"));
            return new Reply(r,mode==4?"ab":"abc",200,{},mode==5);
        };
        OpenListService s(nullptr,&network,dir.path());OpenList::Entry e;e.name="ok.apk";e.relativePath="sub/ok.apk";e.remotePath=QStringLiteral("/A秋白工作室/sub/ok.apk");e.size=3;
        QSignalSpy ready(&s,&OpenListService::ready),failed(&s,&OpenListService::failed),logs(&s,&OpenListService::log);QVERIFY(s.download(e));QVERIFY(!s.download(e));
        if(mode==5){QTRY_COMPARE(network.requests.size(),2);s.cancel();}
        if(mode==0){QTRY_COMPARE(ready.size(),1);auto file=ready[0][1].toString();QVERIFY(QFileInfo::exists(file));QVERIFY(writeFile(file,"old"));QVERIFY(s.download(e));QTRY_COMPARE(ready.size(),2);QVERIFY(ready[1][1].toString()!=file);QFile original(file);QVERIFY(original.open(QIODevice::ReadOnly));QCOMPARE(original.readAll(),QByteArray("old"));}
        else{QTRY_COMPARE(failed.size(),1);QVERIFY(ready.isEmpty());}
        QDir d(dir.path()+QStringLiteral("/软件/sub"));QVERIFY(d.entryList({"*.part"},QDir::Files).isEmpty());
        for(const auto&r:network.requests){QVERIFY(r.rawHeader("Authorization").isEmpty());QVERIFY(r.rawHeader("Cookie").isEmpty());}
    }
    void downloadToExplicitDirectory() {
        QTemporaryDir root, target; QVERIFY(root.isValid()); QVERIFY(target.isValid());
        Network network;
        network.handler=[](const QNetworkRequest &r,const QJsonObject &){
            if (r.url().path()=="/api/fs/get")
                return new Reply(r,api({{"raw_url","https://files.example.com/x"},{"size",3}}),200);
            return new Reply(r,QByteArray("abc"),200);
        };
        OpenListService service(nullptr,&network,root.path());
        OpenList::Entry entry; entry.name="x.apk"; entry.relativePath="sub/x.apk";
        entry.remotePath=QStringLiteral("/A秋白工作室/sub/x.apk"); entry.size=3;
        QSignalSpy ready(&service,&OpenListService::ready), failed(&service,&OpenListService::failed);
        QVERIFY(service.download(entry,target.path()));
        QTRY_COMPARE(ready.size(),1); QVERIFY(failed.isEmpty());
        QCOMPARE(QFileInfo(ready[0][1].toString()).absolutePath(),QDir(target.path()).absolutePath());
        QVERIFY(!QFileInfo::exists(root.filePath(QStringLiteral("软件/sub/x.apk"))));
        // 显式目录仅影响本次下载；后续任务仍回到默认的“软件”目录。
        QVERIFY(service.download(entry));
        QTRY_COMPARE(ready.size(),2);
        QCOMPARE(QFileInfo(ready[1][1].toString()).absolutePath(),QDir(root.filePath(QStringLiteral("软件/sub"))).absolutePath());
    }
    void localFileReuseResolution() {
        QTemporaryDir root, desktop; QVERIFY(root.isValid()); QVERIFY(desktop.isValid());
        OpenListService service(nullptr,nullptr,root.path());
        OpenList::Entry entry; entry.name="x.apk"; entry.relativePath="sub/x.apk";
        entry.remotePath=QStringLiteral("/A秋白工作室/sub/x.apk"); entry.size=3;
        QVERIFY(service.existingLocalFile(entry).isEmpty());
        const QString local=root.filePath(QStringLiteral("软件/sub/x.apk"));
        QVERIFY(QDir().mkpath(QFileInfo(local).absolutePath())); QVERIFY(writeFile(local,"abc"));
        QCOMPARE(service.existingLocalFile(entry),QFileInfo(local).absoluteFilePath());
        const QString flat=QDir(desktop.path()).filePath("x.apk"); QVERIFY(writeFile(flat,"abc"));
        QCOMPARE(service.existingLocalFile(entry,desktop.path()),QFileInfo(flat).absoluteFilePath());
        auto mismatched=entry; mismatched.remotePath=QStringLiteral("/A秋白工作室/other.apk");
        QVERIFY(service.existingLocalFile(mismatched,desktop.path()).isEmpty());
    }
    void slowWriteDoesNotBlockCancel_data() {
        QTest::addColumn<bool>("ranged");
        QTest::newRow("single-stream") << false;
        QTest::newRow("ranged") << true;
    }
    void slowWriteDoesNotBlockCancel() {
        QFETCH(bool, ranged);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        Network network;
        const QByteArray payload(7 * 1024 * 1024 + 1, 'W');
        QList<QPointer<Reply>> responses;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &) {
            if (request.url().path() == "/api/fs/get")
                return new Reply(request, api({{"raw_url", "https://files.example.com/slow"},
                                                {"size", double(payload.size())}}), 200);
            const auto range = request.rawHeader("Range");
            if (range.isEmpty()) {
                auto *reply = new Reply(request, payload, 200);
                responses.append(reply);
                return reply;
            }
            const auto ends = range.mid(6).split('-');
            const auto start = ends.value(0).toLongLong(), end = ends.value(1).toLongLong();
            auto *reply = new Reply(request, payload.mid(start, end - start + 1), 206);
            reply->setHeader("Content-Range", "bytes " + range.mid(6) + '/' + QByteArray::number(payload.size()));
            if (range != "bytes=0-0") responses.append(reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        struct Gate { std::atomic_int writes{0}; QSemaphore release; };
        const auto gate = std::make_shared<Gate>();
        const auto unlock = qScopeGuard([gate] { gate->release.release(); });
        service.m_beforeWrite = [gate] {
            if (++gate->writes == 1) gate->release.tryAcquire(1, 5000);
        };
        auto entry = resourceEntry("slow.apk"); entry.size = payload.size();
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QVERIFY(service.download(entry, {}, ranged));
        QTRY_COMPARE(gate->writes.load(), 1);
        QCOMPARE(responses.size(), ranged ? 6 : 1);
        qint64 read = 0;
        for (const auto &reply : responses) if (reply) read += reply->offset;
        QVERIFY(read > 0 && read <= 512 * 1024);
        QTimer::singleShot(0, &service, &OpenListService::cancel);
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(OpenListService::hasPendingTasks());
        QCOMPARE(gate->writes.load(), 1);
        QVERIFY(ready.isEmpty());

        // The old writer is still blocked. A fresh destination must be usable
        // immediately and cannot be removed by late cleanup of the old attempt.
        service.m_beforeWrite = {};
        responses.clear();
        QVERIFY(service.download(entry, {}, ranged));
        gate->release.release();
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 10000);
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QCOMPARE(failed.size(), 1);
        const QDir output(dir.filePath(QStringLiteral("软件")));
        QCOMPARE(output.entryList(QDir::Files), QStringList{"slow.apk"});
        QFile file(ready.first()[1].toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
    }
    void parallelDownload() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray payload(17 * 1024 * 1024 + 123, 'P');
        Network network;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            Q_UNUSED(body);
            if (r.url().path() == "/api/fs/get")
                return new Reply(r, api({{"raw_url", "https://files.example.com/large"},
                                         {"size", double(payload.size())}}), 200);
            const QByteArray range = r.rawHeader("Range");
            QRegularExpressionMatch match = QRegularExpression("^bytes=(\\d+)-(\\d+)$").match(QString::fromLatin1(range));
            if (!match.hasMatch()) return new Reply(r, {}, 200);
            const qint64 first = match.captured(1).toLongLong();
            const qint64 last = match.captured(2).toLongLong();
            auto *reply = new Reply(r, payload.mid(first, last - first + 1), 206);
            reply->setHeader("Content-Range", QByteArray("bytes ") + QByteArray::number(first) + '-' + QByteArray::number(last) + '/' + QByteArray::number(payload.size()));
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenList::Entry entry; entry.name = "large.apk"; entry.relativePath = entry.name;
        entry.remotePath = QStringLiteral("/A秋白工作室/large.apk");
        QSignalSpy ready(&service, &OpenListService::ready);
        QSignalSpy failed(&service, &OpenListService::failed), logs(&service, &OpenListService::log);
        QVERIFY(service.download(entry));
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
        QCOMPARE(failed.size(), 0);
        for(const auto &line:logs) QVERIFY(!line[0].toString().contains(QStringLiteral("未提供发布方 SHA-256")));
        int ranged = 0, probes = 0;
        for (const auto &request : network.requests) {
            const QByteArray range = request.rawHeader("Range");
            if (range == "bytes=0-0") ++probes;
            else if (!range.isEmpty()) ++ranged;
            QVERIFY(request.header(QNetworkRequest::UserAgentHeader).toString().startsWith("Mozilla/5.0"));
        }
        QCOMPARE(probes, 1);
        QCOMPARE(ranged, 6);
        QFile file(ready.first()[1].toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
    }
    void interruptedSegment_data() {
        QTest::addColumn<QString>("mode");
        for (const char *mode : {"resume", "changed", "whole", "range", "no-tag", "weak-tag", "exhausted", "gone", "cancel"})
            QTest::newRow(mode) << QString::fromLatin1(mode);
    }
    void interruptedSegment() {
        QFETCH(QString, mode);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const int size = 2 * 1024 * 1024;
        const int split = size / 2;
        const int prefix = 16384;
        QByteArray payload(split, 'a');
        payload += QByteArray(split, 'b');
        const QByteArray replacement(size, 'z');
        const QByteArray originalTag = mode == "weak-tag" ? QByteArrayLiteral("W/\"v1\"") : QByteArrayLiteral("\"v1\"");
        Network network;
        int lastRequests = 0, wholeRequests = 0;
        qint64 bytesServed = 0;
        bool checkedConditional = true;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &) {
            const auto range = request.rawHeader("Range");
            if (range.isEmpty()) {
                ++wholeRequests;
                bytesServed += size;
                return new Reply(request, mode == "changed" ? replacement : payload, 200);
            }
            const auto parts = range.mid(6).split('-');
            const qint64 first = parts.at(0).toLongLong(), last = parts.at(1).toLongLong();
            QByteArray tag = originalTag;
            const bool lastSegment = first >= split;
            if (lastSegment) ++lastRequests;
            if (lastRequests > 1 && lastSegment) {
                checkedConditional &= request.rawHeader("If-Range") == originalTag;
                if (mode == "changed") tag = "\"v2\"";
                if (mode == "whole") return new Reply(request, payload, 200);
                if (mode == "gone") return new Reply(request, {}, 404);
            }
            const bool interrupt = lastSegment && (lastRequests == 1 || mode == "exhausted");
            const auto data = payload.mid(first, interrupt ? prefix : last - first + 1);
            bytesServed += data.size();
            auto *reply = new Reply(request, data, 206, {}, interrupt);
            const auto advertised = mode == "range" && lastSegment && lastRequests > 1 ? first - 1 : first;
            reply->setHeader("Content-Range", "bytes " + QByteArray::number(advertised) + '-' + QByteArray::number(last)
                             + '/' + QByteArray::number(size));
            if (mode != "no-tag") reply->setHeader("ETag", tag);
            if (interrupt) QTimer::singleShot(0, reply, &Reply::closeEarly);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        auto file = resourceEntry("large.apk");
        file.size = size;
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QSignalSpy logs(&service, &OpenListService::log);
        const QUrl url("https://files.example.com/ranges");
        QVERIFY(service.downloadDirect(file, url));
        if (mode == "cancel") {
            QTRY_VERIFY(std::any_of(logs.cbegin(), logs.cend(), [](const auto &row) {
                return row.at(0).toString().contains(QStringLiteral("重试剩余字节"));
            }));
            service.cancel();
            auto next = resourceEntry("next.apk");
            next.size = 3;
            network.handler = [](const QNetworkRequest &r, const QJsonObject &) { return new Reply(r, "new", 200); };
            QVERIFY(service.downloadDirect(next, QUrl("https://files.example.com/next")));
            QTRY_COMPARE(ready.size(), 1);
            QTest::qWait(550);
            QCOMPARE(lastRequests, 1);
            QCOMPARE(network.requests.last().url().path(), QString("/next"));
            QCOMPARE(ready.size(), 1);
            QCOMPARE(failed.size(), 1);
            return;
        }
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty() || !failed.isEmpty(), 8000);
        if (mode == "exhausted" || mode == "gone") {
            QCOMPARE(lastRequests, mode == "exhausted" ? 3 : 2);
            QCOMPARE(wholeRequests, 0);
            QCOMPARE(ready.size(), 0);
            QCOMPARE(failed.size(), 1);
            return;
        }
        QCOMPARE(failed.size(), 0);
        QCOMPARE(ready.size(), 1);
        QFile output(ready.at(0).at(1).toString());
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(QCryptographicHash::hash(output.readAll(), QCryptographicHash::Sha256),
                 QCryptographicHash::hash(mode == "changed" ? replacement : payload, QCryptographicHash::Sha256));
        QVERIFY(checkedConditional);
        QCOMPARE(wholeRequests, int(mode != "resume"));
        if (mode == "resume") {
            QCOMPARE(lastRequests, 2);
            QCOMPARE(network.requests.last().rawHeader("Range"), "bytes=" + QByteArray::number(split + prefix) + '-' + QByteArray::number(size - 1));
            QCOMPARE(bytesServed, qint64(size + 1)); // One probe byte, no successful data downloaded twice.
        }
    }
    void parallelVerification_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("valid-hash") << 0;
        QTest::newRow("invalid-hash") << 1;
        QTest::newRow("destination-created-during-verification") << 2;
    }
    void parallelVerification() {
        QFETCH(int, mode);
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        const QByteArray payload(48 * 1024 * 1024 + 31, 'V');
        const auto expected = mode == 1 ? QByteArray(64, '0')
            : QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
        serveRangedFile(network, payload, expected);
        OpenListService service(nullptr, &network, dir.path());
        const auto entry = resourceEntry("verified.apk");
        const QString target = dir.filePath(QStringLiteral("软件/verified.apk"));
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QTimer heartbeat; heartbeat.setInterval(0);
        int beats = 0, progressCount = 0;
        connect(&heartbeat, &QTimer::timeout, this, [&] { if (service.verifying()) ++beats; });
        connect(&service, &OpenListService::verificationProgress, this, [&](qint64 checked, qint64 total) {
            QVERIFY(service.verifying()); QVERIFY(service.downloading());
            QVERIFY(checked > 0); QCOMPARE(total, qint64(payload.size()));
            if (++progressCount != 1) return;
            QVERIFY(!service.download(entry));
            QVERIFY(!service.downloadDirect(entry, QUrl("https://files.example.com/duplicate")));
            QVERIFY(!QFileInfo::exists(target));
            if (mode == 2) QVERIFY(writeFile(target, "keep-existing-file"));
            heartbeat.start();
        });
        QVERIFY(service.download(entry));
        QTRY_COMPARE_WITH_TIMEOUT(ready.size() + failed.size(), 1, 10000);
        heartbeat.stop();
        QVERIFY(progressCount > 0); QVERIFY(beats > 0);
        QVERIFY(!service.verifying()); QVERIFY(!service.downloading());
        QVERIFY(!OpenListService::hasPendingTasks());
        QCOMPARE(QDir(QFileInfo(target).absolutePath()).entryList({"*.part"}, QDir::Files).size(), 0);
        if (mode == 0) {
            QCOMPARE(ready.size(), 1);
            QFile file(target); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), payload);
        } else {
            QCOMPARE(failed.size(), 1);
            if (mode == 1) {
                QVERIFY(failed.first().first().toString().contains("SHA-256"));
                QVERIFY(!QFileInfo::exists(target));
            } else {
                QFile file(target); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("keep-existing-file"));
            }
        }
    }
    void cancelVerificationAndRestart() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        const QByteArray payload(48 * 1024 * 1024 + 17, 'C');
        serveRangedFile(network, payload, QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
        OpenListService service(nullptr, &network, dir.path());
        const auto entry = resourceEntry("restart.apk");
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        bool cancelled = false;
        connect(&service, &OpenListService::verificationProgress, this, [&](qint64 checked, qint64 total) {
            if (cancelled) return;
            QVERIFY(checked > 0 && checked < total);
            cancelled = true;
            service.cancel(); service.cancel();
            QVERIFY(!service.downloading()); QVERIFY(!service.verifying());
            QCOMPARE(failed.size(), 1); QVERIFY(ready.isEmpty());
            QVERIFY(service.download(entry));
        });
        QVERIFY(service.download(entry));
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 10000);
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QVERIFY(cancelled); QCOMPARE(failed.size(), 1);
        const QDir output(dir.filePath(QStringLiteral("软件")));
        QCOMPARE(output.entryList(QDir::Files), QStringList{"restart.apk"});
        QFile file(ready.first()[1].toString()); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), payload);
    }
    void destroyServiceDuringVerification() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        const QByteArray payload(48 * 1024 * 1024, 'D');
        serveRangedFile(network, payload, {});
        auto service = std::make_unique<OpenListService>(nullptr, &network, dir.path());
        QSignalSpy ready(service.get(), &OpenListService::ready);
        bool destroyed = false;
        connect(service.get(), &OpenListService::verificationProgress, this, [&](qint64 checked, qint64 total) {
            QVERIFY(checked > 0 && checked < total);
            service.reset();
            destroyed = true;
            QVERIFY(OpenListService::hasPendingTasks());
        });
        QVERIFY(service->download(resourceEntry("destroyed.apk")));
        QTRY_VERIFY_WITH_TIMEOUT(destroyed, 10000);
        QTRY_VERIFY(!OpenListService::hasPendingTasks());
        QVERIFY(ready.isEmpty());
        QVERIFY(QDir(dir.filePath(QStringLiteral("软件"))).entryList(QDir::Files).isEmpty());
    }
    void shutdownDrainsCacheWork() {
        if (!qEnvironmentVariableIsSet("OPENLIST_CACHE_SHUTDOWN_FIXTURE")) {
            QProcess child;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("OPENLIST_CACHE_SHUTDOWN_FIXTURE", "1");
            child.setProcessEnvironment(environment);
            child.start(QCoreApplication::applicationFilePath(),
                        {"shutdownDrainsCacheWork", "-platform", QGuiApplication::platformName()});
            QVERIFY(child.waitForFinished(15000));
            const auto output = child.readAllStandardOutput() + child.readAllStandardError();
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QVERIFY2(child.exitCode() == 0, output.constData());
            return;
        }
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString cache = dir.filePath(QStringLiteral("cache/openlist.json"));
        Network network, readerNetwork;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{entry("fresh.apk")}}, {"total", 1}}), 200);
        };
        readerNetwork.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, {}, 200, {}, true);
        };
        OpenListService service(nullptr, &network, "unused", cache);
        bool started = false, drained = false, staleSignal = false;
        connect(&service, &OpenListService::listingReady, this, [&] {
            started = true;
            auto *reader = new OpenListService(nullptr, &readerNetwork, "unused", cache);
            connect(reader, &OpenListService::listingCached, this, [&] { staleSignal = true; });
            reader->preload();
            QVERIFY(OpenListService::hasPendingTasks());
            delete reader;
            OpenListService::shutdown(this, [&] {
                QVERIFY(!OpenListService::hasPendingTasks());
                drained = true;
            });
            QVERIFY(!drained);
            service.refresh(); service.preload();
        });
        service.refresh();
        QTRY_VERIFY(drained);
        QVERIFY(started); QVERIFY(!staleSignal);
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(readerNetwork.requests.isEmpty());
        QFile file(cache);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray afterDrain = file.readAll();
        const auto entries = QJsonDocument::fromJson(afterDrain).object().value("entries").toArray();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().toObject().value("name").toString(), QStringLiteral("fresh.apk"));
        file.close();
        QTest::qWait(30);
        const QByteArray afterWait = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        QCOMPARE(afterWait, afterDrain);
    }
    void shutdownDrainsVerification() {
        // Shutdown permanently closes the global coordinator. Exercise it in a
        // child so running this test cannot change later cases' request policy.
        if (!qEnvironmentVariableIsSet("OPENLIST_SHUTDOWN_FIXTURE")) {
            QProcess child;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("OPENLIST_SHUTDOWN_FIXTURE", "1");
            child.setProcessEnvironment(environment);
            child.start(QCoreApplication::applicationFilePath(),
                        {"shutdownDrainsVerification", "-platform", QGuiApplication::platformName()});
            QVERIFY(child.waitForFinished(15000));
            const auto output = child.readAllStandardOutput() + child.readAllStandardError();
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QVERIFY2(child.exitCode() == 0, output.constData());
            return;
        }
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network, listingNetwork;
        const QByteArray payload(48 * 1024 * 1024, 'S');
        serveRangedFile(network, payload, {});
        QPointer<Reply> listingReply;
        listingNetwork.handler = [&](const QNetworkRequest &request, const QJsonObject &) {
            listingReply = new Reply(request, {}, 200, {}, true);
            return listingReply.data();
        };
        OpenListService service(nullptr, &network, dir.path()), listing(nullptr, &listingNetwork, dir.path());
        QSignalSpy ready(&service, &OpenListService::ready), failed(&service, &OpenListService::failed);
        QSignalSpy listed(&listing, &OpenListService::listingReady);
        int completed = 0; bool started = false, staleCallback = false;
        const auto entry = resourceEntry("shutdown.apk");
        connect(&service, &OpenListService::verificationProgress, this, [&](qint64 checked, qint64 total) {
            if (started) return;
            QVERIFY(checked > 0 && checked < total);
            started = true;
            listing.refresh(); QVERIFY(listingReply); QVERIFY(!listingReply->done);
            const auto drained = [&] {
                QVERIFY(!OpenListService::hasPendingTasks());
                QVERIFY(QDir(dir.filePath(QStringLiteral("软件"))).entryList(QDir::Files).isEmpty());
                ++completed;
            };
            OpenListService::shutdown(this, drained);
            OpenListService::shutdown(this, drained);
            auto *deadContext = new QObject;
            OpenListService::shutdown(deadContext, [&] { staleCallback = true; });
            delete deadContext;
            QCOMPARE(completed, 0);
            QVERIFY(listingReply->done); QVERIFY(!listing.listingInProgress());
            QVERIFY(!service.download(entry));
            QVERIFY(!service.downloadDirect(entry, QUrl("https://files.example.com/rejected")));
            listing.refresh(); listing.preload();
            QCOMPARE(listingNetwork.requests.size(), 1);
        });
        QVERIFY(service.download(entry));
        QTRY_COMPARE_WITH_TIMEOUT(completed, 2, 10000);
        QVERIFY(started); QVERIFY(!staleCallback);
        QCOMPARE(failed.size(), 1); QVERIFY(ready.isEmpty()); QVERIFY(listed.isEmpty());
        QVERIFY(!service.downloading()); QVERIFY(!service.verifying());
    }
    void utf8ProcessOutput() {
        OpenListProcessRunner runner;
        QSignalSpy done(&runner,&OugaCommandRunner::completed), output(&runner,&OugaCommandRunner::output);
        const QString expected=QStringLiteral("中文路径/软件/春秋.apk\n📌 模块安装完成\nOL_INSTALL_SUCCESS\n");
        for(int attempt=0;attempt<2;++attempt) {
            done.clear(); output.clear();
            runner.run(QCoreApplication::applicationFilePath(),{"--utf8-fixture"});
            QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,10000);
            QCOMPARE(done[0][0].toInt(),0); QVERIFY(done[0][1].toBool());
            QCOMPARE(done[0][2].toString(),expected);
            QString combined; for(const auto &chunk:output) combined+=chunk[0].toString();
            QCOMPARE(combined,expected); QVERIFY(output.size()>1);
        }
    }
    void conciseInstallerLog() {
        QTemporaryDir dir; const QString file=dir.filePath(QStringLiteral("中文模块.zip"));
        QVERIFY(writeFile(file,QByteArray("PK\x03\x04",4)));
        Runner r; OpenListInstaller s(nullptr,&r,"adb","7z");
        QSignalSpy logs(&s,&OpenListInstaller::log),done(&s,&OpenListInstaller::completed);
        QVERIFY(s.install(file,true,"phone")); r.respond("phone\tdevice");
        r.respond("Path = module.prop"); r.respond("Everything is Ok");
        r.respond("id=test\nname=Test"); r.respond("0"); r.respond("OL_KERNELSU=/data/adb/ksu/bin/ksud");
        emit r.output(file.left(4)); emit r.output(file.mid(4)+": 1 file pushed\n");
        r.respond("1 file pushed"); logs.clear();
        emit r.output(QStringLiteral("📌 中文模"));
        QCOMPARE(logs.size(),0);
        emit r.output(QStringLiteral("块安装完成\nArchive: /tmp/file\n  inflating: module.prop\nSuccess\nO"));
        emit r.output("L_INSTALL_SUCC"); emit r.output("ESS\n");
        emit r.output("ERROR: https://server.test/file?sign=secret\n");
        emit r.output(QStringLiteral("尾行没有换行"));
        r.respond("ERROR: test",1); r.respond("");
        QCOMPARE(logs[0][0].toString(),QStringLiteral("📌 中文模块安装完成"));
        QCOMPARE(logs[2][0].toString(),QStringLiteral("尾行没有换行"));
        QString all; for(const auto &line:logs) all+=line[0].toString();
        QVERIFY(all.contains("ERROR:")); QVERIFY(!all.contains("server.test")); QVERIFY(!all.contains("sign="));
        QVERIFY(!all.contains("OL_INSTALL")); QVERIFY(!all.contains("inflating:")); QVERIFY(!all.contains("Archive:"));
        QVERIFY(!all.contains("1 file pushed")); QVERIFY(!all.contains(QStringLiteral("已获得 Shell Root")));
        r.respond("phone\tdevice"); r.respond("1 file pushed");
        QCOMPARE(done.size(),1); QVERIFY(!done[0][0].toBool());
    }
    void resultsAndModuleFormat(){
        QVERIFY(OpenListInstaller::success(0,true,"Success\n",true));QVERIFY(!OpenListInstaller::success(0,true,"Success\nFailure [bad]",true));QVERIFY(!OpenListInstaller::success(0,false,"Success",true));QVERIFY(!OpenListInstaller::success(0,true,"",true));
        // 非 APK 阶段以退出码为准：输出中的 not found/error 等关键词来自
        // 模块脚本"可选组件不存在则跳过"的正常分支，不再否决 rc==0 的结果。
        QVERIFY(OpenListInstaller::success(0,true,"Done\nERROR: bad",false));
        QVERIFY(!OpenListInstaller::success(1,true,"Done",false));
        QVERIFY(!OpenListInstaller::success(0,false,"Done",false));
        QVERIFY(OpenListInstaller::validModuleListing("Path = module.prop\nEncrypted = -"));QVERIFY(!OpenListInstaller::validModuleListing("Path = nested/module.prop"));QVERIFY(!OpenListInstaller::validModuleListing("Path = module.prop\nEncrypted = +"));QVERIFY(!OpenListInstaller::validModuleListing("Path = module.prop\nPath = ../bad"));
        QVERIFY(OpenListInstaller::validModuleProperties("id=test.module\nname=Test"));QVERIFY(!OpenListInstaller::validModuleProperties("id=../test\nname=Test"));
        QCOMPARE(OpenListInstaller::authorizedDevices("List of devices attached\na\tdevice\nb\tunauthorized\nc\toffline\nd\tdevice\n"),QStringList({"a","d"}));
    }
    void apkInstall_data(){QTest::addColumn<bool>("ok");QTest::newRow("success")<<true;QTest::newRow("failure")<<false;}
    void apkInstall(){QFETCH(bool,ok);QTemporaryDir dir;QString f=dir.filePath("a.apk"),other=dir.filePath("old.apk");QVERIFY(writeFile(f,"a"));QVERIFY(writeFile(other,"old"));Runner runner;OpenListInstaller s(nullptr,&runner,"fake-adb","fake-7z");QSignalSpy done(&s,&OpenListInstaller::completed);QVERIFY(s.install(f,false,"phone"));QVERIFY(DeviceOperationLease::owner()==&s);runner.respond("phone\tdevice\n");runner.denyApkRoot();QCOMPARE(runner.calls.last().args,QStringList({"-s","phone","install","-r",f}));runner.respond(ok?"Success\n":"Success\nFailure [bad]",0);if(!ok){runner.respond("phone\tdevice");runner.respond("1 file pushed");}QCOMPARE(done.size(),1);QCOMPARE(done[0][0].toBool(),ok);QVERIFY(QFileInfo::exists(f));QVERIFY(QFileInfo::exists(other));}
    void disconnectAndRootRefusal(){QTemporaryDir dir;QString f=dir.filePath("m.zip");QVERIFY(writeFile(f,QByteArray("PK\x03\x04",4)));Runner r;OpenListInstaller s(nullptr,&r,"adb","7z");QSignalSpy done(&s,&OpenListInstaller::completed);s.install(f,true,"original");r.respond("other\tdevice");QCOMPARE(done.size(),1);QVERIFY(QFileInfo::exists(f));s.install(f,true,"original");r.respond("original\tdevice");r.respond("Path = module.prop\nEncrypted = -");r.respond("Everything is Ok");r.respond("id=test\nname=Test");r.respond("permission denied",1);r.respond("original\tdevice");r.respond("1 file pushed");QCOMPARE(done.size(),2);QVERIFY(QFileInfo::exists(f));}
    void moduleChoiceAndCleanup(){QTemporaryDir dir;QString f=dir.filePath("m.zip");QVERIFY(writeFile(f,QByteArray("PK\x03\x04",4)));Runner r;OpenListInstaller s(nullptr,&r,"adb","7z");QSignalSpy choice(&s,&OpenListInstaller::rootChoiceRequired),done(&s,&OpenListInstaller::completed);s.install(f,true,"phone");r.respond("phone\tdevice");r.respond("Path = module.prop\nEncrypted = -");r.respond("Everything is Ok");r.respond("id=test\nname=Test");r.respond("0\n");r.respond("OL_MAGISK=/data/adb/magisk/magisk\nOL_KERNELSU=/data/adb/ksu/bin/ksud\n");QCOMPARE(choice.size(),1);s.chooseRoot("KernelSU");QCOMPARE(r.calls.last().args.value(2),QString("push"));QString remote=r.calls.last().args.last();QVERIFY(remote.startsWith("/data/local/tmp/orange-openlist-"));r.respond("1 file pushed");QVERIFY(r.calls.last().args.last().contains("ksud"));r.respond("Done\nOL_INSTALL_SUCCESS\n");QVERIFY(r.calls.last().args.last().contains("rm -f"));r.respond("device disconnected",1);QCOMPARE(done.size(),1);QVERIFY(done[0][0].toBool());QVERIFY(QFileInfo::exists(f));}
    void rootApkInstall_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("root-shell") << 0;
        QTest::newRow("su-c") << 1;
        QTest::newRow("su-s-only") << 2;
        QTest::newRow("su-s-retry") << 3;
        QTest::newRow("failure-transferred") << 4;
        QTest::newRow("unknown-not-retried") << 5;
        QTest::newRow("push-failed") << 6;
        QTest::newRow("cleanup-failed-install-still-success") << 7;
        QTest::newRow("success-keyword-with-failure") << 8;
        QTest::newRow("su-c-unknown-not-retried") << 9;
        QTest::newRow("su-c-crashed-not-retried") << 10;
    }
    void rootApkInstall() {
        QFETCH(int,mode);
        QTemporaryDir dir; const QString file=dir.filePath(QStringLiteral("中文应用's.apk"));
        QVERIFY(writeFile(file,"apk"));
        Runner r; OpenListInstaller s(nullptr,&r,"adb","7z");
        QSignalSpy done(&s,&OpenListInstaller::completed),logs(&s,&OpenListInstaller::log);
        QVERIFY(s.install(file,false,"original")); r.respond("original\tdevice");
        QCOMPARE(r.calls.last().args,QStringList({"-s","original","shell","id -u"}));
        if (mode==1 || mode==2 || mode==3 || mode==9 || mode==10) {
            r.respond("2000"); QVERIFY(r.calls.last().args.last().startsWith("su -c "));
            if (mode==2) { r.respond("permission denied",1); QVERIFY(r.calls.last().args.last().startsWith("su -s ")); }
        }
        r.respond("0\n");
        QCOMPARE(r.calls.last().args.mid(0,4),QStringList({"-s","original","push",file}));
        const QString remote=r.calls.last().args.last();
        QVERIFY(remote.startsWith("/data/local/tmp/orange-openlist-")); QVERIFY(remote.endsWith(".apk"));
        QVERIFY(DeviceOperationLease::owner()==&s); QVERIFY(s.busy());
        r.respond(mode==6 ? "error: disconnected" : "1 file pushed",mode==6 ? 1 : 0);
        if (mode!=6) {
            QVERIFY(r.calls.last().args.last().contains("pm install -r"));
            QCOMPARE(r.calls.last().timeout,0);
            if (mode==0) QVERIFY(!r.calls.last().args.last().contains("su "));
            if (mode==1 || mode==3 || mode==9 || mode==10) QVERIFY(r.calls.last().args.last().startsWith("su -c "));
            if (mode==2) QVERIFY(r.calls.last().args.last().startsWith("su -s "));
            if (mode==3) {
                r.respond("Failure [INSTALL_FAILED_USER_RESTRICTED]",1);
                QVERIFY(r.calls.last().args.last().startsWith("su -s "));
            }
            r.respond(mode==4 ? "Failure [bad]" : mode==5 || mode==9 ? "" : mode==8 ? "Success\nFailure [bad]" : "Success\n",mode==4 ? 1 : 0,mode!=10);
        }
        QVERIFY(r.calls.last().args.last().contains("rm -f"));
        QVERIFY(r.calls.last().args.last().contains(ShellCommand::quote(remote)));
        QCOMPARE(done.size(),0); QVERIFY(DeviceOperationLease::owner()==&s);
        r.respond(mode==7 ? "device offline" : "",mode==7 ? 1 : 0);
        const bool ok=mode<=3 || mode==7;
        if (!ok) {
            QCOMPARE(r.calls.last().args,QStringList({"devices"}));
            r.respond("original\tdevice");
            QCOMPARE(r.calls.last().args.mid(0,4),QStringList({"-s","original","push",file}));
            QVERIFY(r.calls.last().args.last().startsWith("/sdcard/"));
            r.respond("1 file pushed");
        }
        for(const auto &line:logs) QVERIFY(!line[0].toString().contains(QStringLiteral("已获得 Shell Root 权限")));
        QCOMPARE(done.size(),1); QCOMPARE(done[0][0].toBool(),ok);
        QVERIFY(QFileInfo::exists(file));
        QVERIFY(!s.busy()); QVERIFY(!DeviceOperationLease::owner());
        for (const auto &call:r.calls) {
            if(call.args==QStringList({"devices"})) continue;
            QCOMPARE(call.args.mid(0,2),QStringList({"-s","original"}));
        }
    }
    void failedInstallTransfer_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("transferred") << 0;
        QTest::newRow("disconnected-no-switch") << 1;
        QTest::newRow("unauthorized") << 2;
        QTest::newRow("push-failed") << 4;
        QTest::newRow("push-crashed") << 5;
        QTest::newRow("push-keyword-with-zero-exit") << 6;
        QTest::newRow("partial-cleanup-failed") << 7;
    }
    void failedInstallTransfer() {
        QFETCH(int,mode);
        QTemporaryDir dir;
        const QString file = dir.filePath(QStringLiteral("中文应用's (1).apk"));
        const QString existing = dir.filePath("old.apk");
        QVERIFY(writeFile(file,"apk")); QVERIFY(writeFile(existing,"old"));
        Runner r; OpenListInstaller s(nullptr,&r,"adb","7z");
        QSignalSpy done(&s,&OpenListInstaller::completed);
        QVERIFY(s.install(file,false,"original"));
        r.respond("original\tdevice"); r.denyApkRoot(); r.respond("Failure [INSTALL_FAILED_USER_RESTRICTED]",1);
        QVERIFY(s.busy()); QCOMPARE(done.size(),0);
        QCOMPARE(DeviceOperationLease::owner(),static_cast<QObject*>(&s));
        QVERIFY(!s.install(file,false,"other"));
        QCOMPARE(r.calls.last().args,QStringList({"devices"}));
        r.respond(mode==1 ? "other\tdevice" : mode==2 ? "original\tunauthorized" : "original\tdevice");
        if (mode!=1 && mode!=2) {
            // 传输直接使用下载后的原始文件名，不再先创建占位文件或追加 UUID。
            QCOMPARE(r.calls.last().args.mid(0,3),QStringList({"-s","original","push"}));
            const QString remote=r.calls.last().args.last();
            QCOMPARE(remote,QStringLiteral("/sdcard/")+QFileInfo(file).fileName());
            QVERIFY(DeviceOperationLease::owner()==&s);
            // mode 6：push 输出 error 字样但退出码 0——按退出码判定推送成功，
            // 不再触发关键词误判后的降级清理。
            r.respond(mode==0 || mode==6 ? "1 file pushed" : "error: no space",mode==4 || mode==7 ? 1 : 0,mode!=5);
            if(mode!=0 && mode!=6) {
                QVERIFY(r.calls.last().args.last().contains("rm -f"));
                QVERIFY(!r.calls.last().args.last().contains("rmdir"));
                r.respond(mode==7 ? "device offline" : "",mode==7 ? 1 : 0);
            }
        }
        QCOMPARE(done.size(),1); QVERIFY(!done[0][0].toBool());
        const QString result=done[0][1].toString();
        QVERIFY(result.contains(QStringLiteral("安装包保留在")));
        // Successful fallback push is intentionally silent after log simplification.
        QVERIFY(!result.contains(QStringLiteral("已推送到手机")));
        if(mode==7) QVERIFY(result.contains(QStringLiteral("不完整文件清理失败")));
        QVERIFY(QFileInfo::exists(file)); QVERIFY(QFileInfo::exists(existing));
        QVERIFY(!s.busy()); QVERIFY(!DeviceOperationLease::owner());
    }
    void directTransfer_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("success") << 0;
        QTest::newRow("disconnected") << 1;
        QTest::newRow("unauthorized") << 2;
        QTest::newRow("push-failed") << 4;
        QTest::newRow("abnormal-exit") << 5;
        QTest::newRow("cleanup-failed") << 6;
    }
    void directTransfer() {
        QFETCH(int,mode); QTemporaryDir dir;
        const QString file=dir.filePath(QStringLiteral("中文 ' 模块.zip"));
        const QString old=dir.filePath("old.zip");
        QVERIFY(writeFile(file,"zip")); QVERIFY(writeFile(old,"old"));
        Runner r; OpenListInstaller s(nullptr,&r,"adb","7z");
        QSignalSpy done(&s,&OpenListInstaller::completed);
        QVERIFY(s.transfer(file,"original")); QVERIFY(DeviceOperationLease::owner()==&s);
        QVERIFY(!s.transfer(file,"other")); QCOMPARE(r.calls.size(),1);
        r.respond(mode==1 ? "other\tdevice" : mode==2 ? "original\tunauthorized" : "original\tdevice");
        if (mode!=1 && mode!=2) {
            QCOMPARE(r.calls.last().args.mid(0,3),QStringList({"-s","original","push"}));
            QCOMPARE(r.calls.last().args.mid(0,4),QStringList({"-s","original","push",file}));
            const QString remote=r.calls.last().args.last();
            QCOMPARE(remote,QStringLiteral("/sdcard/")+QFileInfo(file).fileName());
            r.respond(mode==0 ? "1 file pushed" : "error: no space",mode==0 ? 0 : 1,mode!=5);
            if (mode!=0) {
                QVERIFY(r.calls.last().args.last().contains("rm -f"));
                QVERIFY(r.calls.last().args.last().contains(ShellCommand::quote(remote)));
                r.respond(mode==6 ? "device offline" : "",mode==6 ? 1 : 0);
            }
        }
        QCOMPARE(done.size(),1); QCOMPARE(done[0][0].toBool(),mode==0);
        QVERIFY(done[0][1].toString().contains(QStringLiteral("下载文件保留在")));
        QVERIFY(QFileInfo::exists(file)); QVERIFY(QFileInfo::exists(old));
        QVERIFY(!DeviceOperationLease::owner()); QVERIFY(!s.busy());
        for (const auto &call : r.calls) {
            QVERIFY(!call.args.contains("install")); QVERIFY(!call.args.join(' ').contains("pm install"));
        }
        // 成功安装后也保留电脑端文件，供后续直接复用。
        const QString apk=dir.filePath("next.apk"); QVERIFY(writeFile(apk,"apk"));
        QVERIFY(s.install(apk,"original"));
        r.respond("original\tdevice"); r.denyApkRoot(); r.respond("Success");
        QCOMPARE(done.size(),2); QVERIFY(done[1][0].toBool()); QVERIFY(QFileInfo::exists(apk));
        QVERIFY(QFileInfo::exists(file));
    }
    void transferPreflightRejectsInvalidTargetOrFile() {
        QTemporaryDir dir; const QString file=dir.filePath("a.apk"); QVERIFY(writeFile(file,"apk"));
        Runner r; OpenListInstaller s(nullptr,&r,"adb","7z"); QSignalSpy done(&s,&OpenListInstaller::completed);
        QVERIFY(!s.transfer(file,{})); QVERIFY(!s.transfer(file,"bad serial"));
        QObject other; QVERIFY(DeviceOperationLease::acquire(&other));
        QVERIFY(!s.transfer(file,"phone")); QCOMPARE(DeviceOperationLease::owner(),&other);
        DeviceOperationLease::release(&other);
        QVERIFY(!s.transfer(dir.filePath("missing.apk"),"phone"));
        QVERIFY(!DeviceOperationLease::owner()); QCOMPARE(r.calls.size(),0);
        QCOMPARE(done.size(),4); QVERIFY(QFileInfo::exists(file));
    }
    void lockedLocalFileDoesNotAffectInstall() {
        QTemporaryDir dir; QString f=dir.filePath("a.apk"); QVERIFY(writeFile(f,"a"));
        Runner r; OpenListInstaller s(nullptr,&r,"adb","7z"); QSignalSpy done(&s,&OpenListInstaller::completed);
        s.install(f,false,"p"); r.respond("p\tdevice"); r.denyApkRoot();
#ifdef Q_OS_WIN
        // 安装成功不再尝试删除电脑端文件，锁定文件也不影响结果。
        const auto handle=CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(f).utf16()),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        QVERIFY(handle!=INVALID_HANDLE_VALUE);
        r.respond("Success\n"); CloseHandle(handle);
#else
        r.respond("Success\n");
#endif
        QCOMPARE(done.size(),1); QVERIFY(done[0][0].toBool());
        QVERIFY(done[0][1].toString().contains(QStringLiteral("APK 安装成功")));
        QVERIFY(!done[0][1].toString().contains(QStringLiteral("清理失败")));
        QVERIFY(QFileInfo::exists(f));
    }
    void linkedDirectoryRejected() {
#ifdef Q_OS_WIN
        QTemporaryDir dir; QString target=dir.filePath("target"),link=dir.filePath("link"); QVERIFY(QDir().mkdir(target));
        if (!CreateSymbolicLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(link).utf16()),reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(target).utf16()),SYMBOLIC_LINK_FLAG_DIRECTORY | 0x2)) QSKIP("Windows symbolic-link permission unavailable");
        QVERIFY(!OpenList::safeDirectory(link,false)); QVERIFY(!OpenList::safeDirectory(link+"/sub",true));
        QVERIFY(!QFileInfo::exists(target+"/sub"));
        const QString root = OpenList::resolveDownloadRoot(sfxDirectory(), link);
        Network network;
        OpenListService service(nullptr, &network, root);
        OpenList::Entry entry; entry.name = "alpha.apk"; entry.relativePath = entry.name; entry.size = 3;
        QVERIFY(!service.downloadDirect(entry, QUrl("https://files.example.com/package")));
        QVERIFY(network.requests.isEmpty()); QVERIFY(!QFileInfo::exists(target + "/download"));
        QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(link).utf16())));
#endif
    }
    void realZipValidation() {
        const QString tool=qEnvironmentVariable("OPENLIST_7ZIP"); if(tool.isEmpty()) QSKIP("Set OPENLIST_7ZIP for bundled-tool integration test");
        QTemporaryDir dir; QVERIFY(writeFile(dir.filePath("module.prop"),"id=test\nname=Test"));
        QProcess p; p.setWorkingDirectory(dir.path()); p.setProcessChannelMode(QProcess::MergedChannels);
        p.start(tool,{"a","-tzip","fixture.zip","module.prop"}); QVERIFY(p.waitForFinished(10000)); QCOMPARE(p.exitCode(),0);
        p.start(tool,{"l","-slt","-ba","-pOrangeOpenListNoPassword","--",dir.filePath("fixture.zip")}); QVERIFY(p.waitForFinished(10000)); QCOMPARE(p.exitCode(),0);
        QVERIFY(OpenListInstaller::validModuleListing(QString::fromLocal8Bit(p.readAll())));
        p.start(tool,{"t","-bd","-pOrangeOpenListNoPassword","--",dir.filePath("fixture.zip")}); QVERIFY(p.waitForFinished(10000)); QCOMPARE(p.exitCode(),0);
        p.start(tool,{"e","-so","-pOrangeOpenListNoPassword","--",dir.filePath("fixture.zip"),"module.prop"}); QVERIFY(p.waitForFinished(10000)); QCOMPARE(p.exitCode(),0);
        QVERIFY(OpenListInstaller::validModuleProperties(QString::fromLocal8Bit(p.readAll())));
    }
    void deviceDiscoveryFailures() {
        Runner r; OpenListInstaller s(nullptr,&r,"fake-adb","fake-7z");
        QSignalSpy done(&s,&OpenListInstaller::completed), devices(&s,&OpenListInstaller::devicesReady);
        QVERIFY(s.inspectDevices()); r.respond("a\tunauthorized\nb\toffline\n");
        QVERIFY(s.inspectDevices()); r.respond("",-1,false);
        QCOMPARE(done.size(),2); QVERIFY(devices.isEmpty());
        QObject other; QVERIFY(DeviceOperationLease::acquire(&other));
        QVERIFY(!s.inspectDevices()); DeviceOperationLease::release(&other);
    }
    void moduleFailure_data() {
        QTest::addColumn<int>("stage");
        QTest::newRow("invalid-zip")<<0; QTest::newRow("invalid-module")<<1;
        QTest::newRow("push-failed")<<2; QTest::newRow("installer-failed")<<3;
        QTest::newRow("unknown-result")<<4; QTest::newRow("crashed")<<5;
    }
    void moduleFailure() {
        QFETCH(int,stage); QTemporaryDir dir; const QString file=dir.filePath("m.zip");
        QVERIFY(writeFile(file,stage==0 ? QByteArray("ordinary") : QByteArray("PK\x03\x04",4)));
        Runner r; OpenListInstaller s(nullptr,&r,"fake-adb","fake-7z"); QSignalSpy done(&s,&OpenListInstaller::completed);
        s.install(file,true,"phone");
        if(stage>0) {
            r.respond("phone\tdevice"); r.respond(stage==1 ? "Path = nested/module.prop" : "Path = module.prop");
            if(stage>1) {
                r.respond("Everything is Ok"); r.respond("id=test\nname=Test"); r.respond("0\n");
                r.respond("OL_APATCH=/data/adb/ap/bin/apd\n");
                r.respond(stage==2 ? "error: disconnected" : "1 file pushed",stage==2 ? 1 : 0);
                if(stage>2) r.respond(stage==3 ? "OL_INSTALL_SUCCESS\nERROR: denied" : stage==4 ? "" : "OL_INSTALL_SUCCESS",stage==3 ? 1 : 0,stage!=5);
                r.respond("");
                r.respond("phone\tdevice"); r.respond("1 file pushed");
            }
        }
        QCOMPARE(done.size(),1); QVERIFY(!done[0][0].toBool()); QVERIFY(QFileInfo::exists(file));
    }
    void outstandingListingLifetime() {
        Network n; n.handler=[](const QNetworkRequest&r,const QJsonObject&) {return new Reply(r,{},200,{},true);};
        { OpenListService s(nullptr,&n,"unused"); s.refresh(); s.refresh(); }
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    }
    void liveGuestListing() {
        if (!qEnvironmentVariableIsSet("OPENLIST_LIVE_READ")) QSKIP("Read-only cloud integration is opt-in");
        OpenListService s; QSignalSpy ready(&s,&OpenListService::listingReady); s.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(),1,90000);
        QVERIFY2(ready[0][1].toString().isEmpty(),qPrintable(ready[0][1].toString()));
        for (const auto &e : qvariant_cast<QList<OpenList::Entry>>(ready[0][0]))
            QVERIFY(!e.relativePath.startsWith('/'));
    }
    void batchQueue_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("success") << 0;
        QTest::newRow("install-failure") << 1;
        QTest::newRow("download-failure") << 2;
        QTest::newRow("cancel") << 3;
        QTest::newRow("disconnect") << 4;
        QTest::newRow("no-device") << 5;
        QTest::newRow("mixed-apk-module") << 6;
        QTest::newRow("transfer-selected") << 7;
    }
    void batchQueue() {
        QFETCH(int,mode);
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        int downloads = 0;
        network.handler=[&](const QNetworkRequest &r,const QJsonObject &body) {
            if (r.url().path()=="/api/fs/list") return new Reply(r,api({{"content",QJsonArray{}},{"total",0}}),200);
            if (r.url().path()=="/api/fs/get") {
                ++downloads;
                if (mode==2 && downloads==1) return new Reply(r,"bad",500);
                return new Reply(r,api({{"raw_url","https://files.example.com/"+body.value("path").toString().section('/',-1)},{"size",body.value("path").toString().endsWith(".zip") ? 4 : 3}}),200);
            }
            return new Reply(r,r.url().path().endsWith(".zip") ? QByteArray("PK\x03\x04",4) : QByteArray("abc"),200,{},mode==3 && r.url().path()=="/second.apk");
        };
        OpenListService service(nullptr,&network,dir.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        OpenListWindow window(nullptr,&service,&installer);
        QSignalSpy listed(&service,&OpenListService::listingReady);
        QTRY_COMPARE(listed.size(),1);
        OpenList::Entry first; first.name="first.apk"; first.relativePath=first.name; first.remotePath=QStringLiteral("/A秋白工作室/")+first.name;
        auto second=first; second.name="second.apk"; second.relativePath=second.name; second.remotePath=QStringLiteral("/A秋白工作室/")+second.name;
        OpenList::Entry folder; folder.name="folder"; folder.relativePath=folder.name; folder.remotePath=QStringLiteral("/A秋白工作室/folder"); folder.directory=true;
        if (mode==6) { second.name="module.zip"; second.relativePath=second.name; second.remotePath=QStringLiteral("/A秋白工作室/")+second.name; }
        emit service.listingReady(mode==6 ? QList<OpenList::Entry>{first,folder,second} : QList<OpenList::Entry>{first,second,folder},{});
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        QCOMPARE(table->selectionMode(),QAbstractItemView::ExtendedSelection);
        table->selectAll();
        // 本用例只验证两个文件；目录递归由 folderTransfers 单独覆盖。
        table->selectionModel()->select(table->model()->index(mode==6 ? 1 : 2,0),QItemSelectionModel::Deselect|QItemSelectionModel::Rows);
        auto *button=window.findChild<QPushButton*>(mode==7 ? "openListTransferSelected" : "openListInstallSelected"); QVERIFY(button);
        button->click(); QVERIFY(window.isBusy()); QCOMPARE(runner.calls.size(),1);
        button->click(); emit table->doubleClicked(table->model()->index(0, 0)); QCOMPARE(runner.calls.size(),1);
        if (mode==5) {
            runner.respond("phone\tunauthorized"); QTRY_VERIFY(!window.isBusy()); QCOMPARE(downloads,0); return;
        }
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads,2);
        const QString firstFile=dir.filePath(QStringLiteral("软件/first.apk"));
        const QString secondFile=dir.filePath(mode==6 ? QStringLiteral("软件/module.zip") : QStringLiteral("软件/second.apk"));
        if (mode==3) {
            QTRY_VERIFY(QFileInfo::exists(firstFile));
            auto *cancel=window.findChild<QPushButton*>();
            for (auto *candidate : window.findChildren<QPushButton*>()) if (candidate->text()==QStringLiteral("取消下载")) cancel=candidate;
            QVERIFY(cancel->isEnabled()); cancel->click(); QTRY_VERIFY(!window.isBusy());
            QCOMPARE(runner.calls.size(),1); QVERIFY(QFileInfo::exists(firstFile)); QVERIFY(!QFileInfo::exists(secondFile));
            QVERIFY(QDir(dir.filePath(QStringLiteral("软件"))).entryList({"*.part"},QDir::Files).isEmpty()); return;
        }
        QTRY_COMPARE(runner.calls.size(),2);
        QVERIFY(QFileInfo::exists(secondFile));
        if (mode!=2) QVERIFY(QFileInfo::exists(firstFile));
        const int installations=mode==2 ? 1 : 2;
        for (int i=0;i<installations;++i) {
            if (mode==4) {
                runner.respond("other-phone\tdevice");
            } else {
                runner.respond("phone\tdevice");
                if (mode==7) {
                    QCOMPARE(runner.calls.last().args.mid(0,3),QStringList({"-s","phone","push"}));
                    QVERIFY(runner.calls.last().args.last().startsWith("/sdcard/"));
                    runner.respond("1 file pushed");
                } else if (mode==6 && i==1) {
                    QVERIFY(DeviceOperationLease::owner()==&installer);
                    runner.respond("Path = module.prop"); runner.respond("Everything is Ok");
                    runner.respond("id=test\nname=Test"); runner.respond("0\n");
                    runner.respond("OL_APATCH=/data/adb/ap/bin/apd\n");
                    QCOMPARE(runner.calls.last().args.mid(0,3),QStringList({"-s","phone","push"}));
                    runner.respond("1 file pushed"); runner.respond("OL_INSTALL_SUCCESS"); runner.respond("");
                } else {
                    runner.denyApkRoot();
                    QCOMPARE(runner.calls.last().args.mid(0,4),QStringList({"-s","phone","install","-r"}));
                    runner.respond(mode==1 && i==0 ? "Failure [INSTALL_FAILED_USER_RESTRICTED]" : "Success",mode==1 && i==0 ? 1 : 0);
                    if(mode==1 && i==0) { runner.respond("phone\tdevice"); runner.respond("1 file pushed"); }
                }
            }
            if (i+1<installations) QTRY_VERIFY(runner.active);
        }
        QTRY_VERIFY(!window.isBusy()); QVERIFY(button->isEnabled());
        // 下载成功或安装失败的文件都保留；只有下载本身失败时首个文件不存在。
        QCOMPARE(QFileInfo::exists(firstFile),mode!=2);
        QVERIFY(QFileInfo::exists(secondFile));
    }
    void ctrlOnlyMultiSelection() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler=[](const QNetworkRequest &r,const QJsonObject &){
            if (r.url().path()=="/api/fs/list") return new Reply(r,api({{"content",QJsonArray{}},{"total",0}}),200);
            return new Reply(r,QByteArray("abc"),200);
        };
        OpenListService service(nullptr,&network,dir.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        OpenListWindow window(nullptr,&service,&installer,dir.path());
        QSignalSpy listed(&service,&OpenListService::listingReady); QTRY_COMPARE(listed.size(),1);
        QList<OpenList::Entry> entries;
        for (const QString &name : {QStringLiteral("a.apk"),QStringLiteral("b.apk"),QStringLiteral("c.apk")}) {
            OpenList::Entry entry; entry.name=name; entry.relativePath=name;
            entry.remotePath=QStringLiteral("/A秋白工作室/")+name; entry.size=3; entries.append(entry);
        }
        emit service.listingReady(entries,{});
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        window.show(); QTest::qWait(40);
        auto selectedRows=[&] {
            int count=0;
            for (int row=0;row<table->model()->rowCount();++row) if (table->selectionModel()->isSelected(table->model()->index(row, 0))) ++count;
            return count;
        };
        auto clickRow=[&](int row,Qt::KeyboardModifiers modifiers) {
            const QRect rect=table->visualRect(table->model()->index(row, 0));
            QTest::mouseClick(table->viewport(),Qt::LeftButton,modifiers,rect.center());
            QTest::qWait(10);
        };
        auto checkRect=[&](int row) {
            QStyleOptionViewItem option;
            option.initFrom(table);
            option.rect=table->visualRect(table->model()->index(row, 0));
            option.features |= QStyleOptionViewItem::HasCheckIndicator;
            option.checkState=static_cast<Qt::CheckState>(table->model()->index(row, 0).data(Qt::CheckStateRole).toInt());
            return table->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator,&option,table);
        };
        auto clickCheck=[&](int row,Qt::KeyboardModifiers modifiers) {
            const QRect rect=checkRect(row);
            QVERIFY(table->visualRect(table->model()->index(row, 0)).contains(rect));
            QTest::mouseClick(table->viewport(),Qt::LeftButton,modifiers,rect.center());
            QTest::qWait(10);
        };
        clickRow(0,Qt::NoModifier);
        QCOMPARE(selectedRows(),1); QVERIFY(table->selectionModel()->isSelected(table->model()->index(0, 0)));
        clickRow(1,Qt::NoModifier);
        QCOMPARE(selectedRows(),1); QVERIFY(!table->selectionModel()->isSelected(table->model()->index(0, 0))); QVERIFY(table->selectionModel()->isSelected(table->model()->index(1, 0)));
        clickRow(0,Qt::ControlModifier);
        QCOMPARE(selectedRows(),2); QVERIFY(table->selectionModel()->isSelected(table->model()->index(0, 0))); QVERIFY(table->selectionModel()->isSelected(table->model()->index(1, 0)));
        // Shift 不参与范围选择：未按 Ctrl 时仍然是单选。
        clickRow(2,Qt::ShiftModifier);
        QCOMPARE(selectedRows(),1); QVERIFY(table->selectionModel()->isSelected(table->model()->index(2, 0)));
        clickRow(1,Qt::ControlModifier|Qt::ShiftModifier);
        QCOMPARE(selectedRows(),2); QVERIFY(table->selectionModel()->isSelected(table->model()->index(1, 0))); QVERIFY(table->selectionModel()->isSelected(table->model()->index(2, 0)));
        QVERIFY(!table->selectionModel()->isSelected(table->model()->index(0, 0)));
        // 复选框与行点击语义一致：普通点击单选，Ctrl+点击才增减多选。
        clickCheck(0,Qt::NoModifier);
        QCOMPARE(selectedRows(),1); QVERIFY(table->selectionModel()->isSelected(table->model()->index(0, 0)));
        QCOMPARE(table->model()->index(0, 0).data(Qt::CheckStateRole).toInt(),Qt::Checked);
        clickCheck(1,Qt::ControlModifier);
        QCOMPARE(selectedRows(),2); QVERIFY(table->selectionModel()->isSelected(table->model()->index(1, 0)));
        QCOMPARE(table->model()->index(1, 0).data(Qt::CheckStateRole).toInt(),Qt::Checked);
        clickCheck(1,Qt::ControlModifier);
        QCOMPARE(selectedRows(),1); QVERIFY(!table->selectionModel()->isSelected(table->model()->index(1, 0)));
        QCOMPARE(table->model()->index(1, 0).data(Qt::CheckStateRole).toInt(),Qt::Unchecked);
        // 键盘 Shift+方向键同样不扩展范围。
        table->setFocus();
        QTest::keyClick(table,Qt::Key_Down,Qt::ShiftModifier);
        QTest::qWait(10);
        QCOMPARE(selectedRows(),1);
        QTest::keyRelease(table,Qt::Key_Shift);
        QCOMPARE(QGuiApplication::keyboardModifiers(),Qt::KeyboardModifiers(Qt::NoModifier));
        // Plain Space clears the other selected rows and toggles the current row.
        clickRow(0,Qt::NoModifier);
        clickRow(1,Qt::ControlModifier);
        QCOMPARE(selectedRows(),2);
        QTest::keyClick(table,Qt::Key_Space);
        QCOMPARE(selectedRows(),0);
        QTest::keyClick(table,Qt::Key_Space);
        QCOMPARE(selectedRows(),1);
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(1,0)));
        // Ctrl+Space adds/removes the current row while preserving other rows.
        table->selectionModel()->setCurrentIndex(table->model()->index(0,0),QItemSelectionModel::NoUpdate);
        QTest::keyClick(table,Qt::Key_Space,Qt::ControlModifier);
        QCOMPARE(selectedRows(),2);
        QTest::keyClick(table,Qt::Key_Space,Qt::ControlModifier);
        QCOMPARE(selectedRows(),1);
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(1,0)));
        window.close();
    }
    void desktopTransfer() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString desktop=root.filePath("Desktop"); QVERIFY(QDir().mkpath(desktop));
        const QString toolsFolder=QDir(desktop).filePath("Tools Folder");
        Network network; int downloads=0;
        network.handler=[&](const QNetworkRequest &r,const QJsonObject &body){
            if (r.url().path()=="/api/fs/list") return new Reply(r,api({{"content",QJsonArray{}},{"total",0}}),200);
            if (r.url().path()=="/api/fs/get") {
                ++downloads;
                return new Reply(r,api({{"raw_url","https://files.example.com/"+body.value("path").toString().section('/',-1)},{"size",3}}),200);
            }
            return new Reply(r,QByteArray("abc"),200);
        };
        OpenListService service(nullptr,&network,root.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        OpenListWindow window(nullptr,&service,&installer,desktop);
        QSignalSpy listed(&service,&OpenListService::listingReady); QTRY_COMPARE(listed.size(),1);
        OpenList::Entry text; text.name="说明.txt"; text.relativePath=text.name;
        text.remotePath=QStringLiteral("/A秋白工作室/")+text.name; text.size=3;
        auto apk=text; apk.name="app.apk"; apk.relativePath=apk.name;
        apk.remotePath=QStringLiteral("/A秋白工作室/")+apk.name;
        emit service.listingReady({text,apk},{});
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        table->selectAll();
        auto *button=window.findChild<QPushButton*>("openListTransferDesktop"); QVERIFY(button);
        button->click();
        QVERIFY(window.isBusy());
        QVERIFY2(runner.calls.isEmpty(),"桌面传输不应检测手机");
        QTRY_COMPARE(downloads,2);
        QTRY_VERIFY(!window.isBusy());
        QVERIFY(runner.calls.isEmpty());
        QVERIFY(QFileInfo::exists(QDir(toolsFolder).filePath("说明.txt")));
        QVERIFY(QFileInfo::exists(QDir(toolsFolder).filePath("app.apk")));
        QVERIFY(!QFileInfo::exists(QDir(desktop).filePath("说明.txt")));
        QVERIFY(!QFileInfo::exists(QDir(desktop).filePath("app.apk")));
        QVERIFY(!QFileInfo::exists(root.filePath(QStringLiteral("软件/说明.txt"))));
        QVERIFY(!QFileInfo::exists(root.filePath(QStringLiteral("软件/app.apk"))));
        QVERIFY(table->selectionModel()->selectedIndexes().isEmpty());
        // 再次传输同一批文件：桌面 Tools Folder 已有文件时直接复用，不再访问网络。
        table->selectAll();
        button->click();
        QVERIFY(window.isBusy());
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(downloads,2);
        QVERIFY(QFileInfo::exists(QDir(toolsFolder).filePath("说明.txt")));
        QVERIFY(QFileInfo::exists(QDir(toolsFolder).filePath("app.apk")));
    }
    void installReusesExistingLocalFile() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network; int downloads=0;
        network.handler=[&](const QNetworkRequest &r,const QJsonObject &body){
            if (r.url().path()=="/api/fs/list") return new Reply(r,api({{"content",QJsonArray{}},{"total",0}}),200);
            if (r.url().path()=="/api/fs/get") {
                ++downloads;
                return new Reply(r,api({{"raw_url","https://files.example.com/"+body.value("path").toString().section('/',-1)},{"size",3}}),200);
            }
            return new Reply(r,QByteArray("abc"),200);
        };
        OpenListService service(nullptr,&network,dir.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        OpenListWindow window(nullptr,&service,&installer);
        QSignalSpy listed(&service,&OpenListService::listingReady); QTRY_COMPARE(listed.size(),1);
        OpenList::Entry entry; entry.name="app.apk"; entry.relativePath=entry.name;
        entry.remotePath=QStringLiteral("/A秋白工作室/")+entry.name; entry.size=3;
        emit service.listingReady({entry},{});
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        auto *button=window.findChild<QPushButton*>("openListInstallSelected"); QVERIFY(button);
        table->selectRow(0);
        button->click(); QVERIFY(window.isBusy());
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads,1);
        QTRY_VERIFY(runner.active);
        QVERIFY(runner.calls.last().args.contains("devices"));
        runner.respond("phone\tdevice");
        runner.denyApkRoot();
        QVERIFY(runner.calls.last().args.contains("install"));
        runner.respond("Success");
        QTRY_VERIFY(!window.isBusy());
        const QString local=dir.filePath(QStringLiteral("软件/app.apk"));
        QVERIFY(QFileInfo::exists(local));
        // 第二次安装：本地文件已存在，不重新下载，安装成功后也不删除。
        table->selectRow(0);
        button->click(); QVERIFY(window.isBusy());
        runner.respond("phone\tdevice");
        QTRY_VERIFY(runner.active);
        QTRY_VERIFY(runner.calls.last().args.contains("devices"));
        QCOMPARE(downloads,1);
        runner.respond("phone\tdevice");
        runner.denyApkRoot();
        QVERIFY(runner.calls.last().args.contains("install"));
        runner.respond("Success");
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(downloads,1);
        QVERIFY(QFileInfo::exists(local));
    }
    void transferReusesExistingLocalFile() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network; int downloads=0;
        network.handler=[&](const QNetworkRequest &r,const QJsonObject &){
            if (r.url().path()=="/api/fs/list") return new Reply(r,api({{"content",QJsonArray{}},{"total",0}}),200);
            if (r.url().path()=="/api/fs/get") { ++downloads; return new Reply(r,"bad",500); }
            return new Reply(r,QByteArray("abc"),200);
        };
        OpenListService service(nullptr,&network,dir.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        OpenListWindow window(nullptr,&service,&installer);
        QSignalSpy listed(&service,&OpenListService::listingReady); QTRY_COMPARE(listed.size(),1);
        OpenList::Entry entry; entry.name="说明.txt"; entry.relativePath=entry.name;
        entry.remotePath=QStringLiteral("/A秋白工作室/")+entry.name; entry.size=3;
        emit service.listingReady({entry},{});
        const QString local=dir.filePath(QStringLiteral("软件/说明.txt"));
        QVERIFY(QDir().mkpath(QFileInfo(local).absolutePath())); QVERIFY(writeFile(local,"abc"));
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table); table->selectRow(0);
        auto *button=window.findChild<QPushButton*>("openListTransferSelected"); QVERIFY(button);
        button->click(); QVERIFY(window.isBusy());
        runner.respond("phone\tdevice");
        QTRY_VERIFY(runner.active);
        QVERIFY(runner.calls.last().args.contains("devices"));
        QCOMPARE(downloads,0);
        runner.respond("phone\tdevice");
        QVERIFY(runner.calls.last().args.contains("push"));
        QCOMPARE(runner.calls.last().args.last(),QStringLiteral("/sdcard/说明.txt"));
        runner.respond("1 file pushed");
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(downloads,0);
        QVERIFY(QFileInfo::exists(local));
    }
    void parallelDownloadsFinishBeforeInstallingInSelectionOrder() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QStringList requested;
        QHash<QString, QPointer<Reply>> downloads;
        network.handler=[&](const QNetworkRequest &r,const QJsonObject &body){
            if (r.url().path()=="/api/fs/list") return new Reply(r,api({{"content",QJsonArray{}},{"total",0}}),200);
            if (r.url().path()=="/api/fs/get") {
                const QString name = body.value("path").toString().section('/',-1);
                requested.append(name);
                return new Reply(r,api({{"raw_url","https://files.example.com/"+name},{"size",3}}),200);
            }
            const QString name = r.url().fileName();
            auto *reply = new Reply(r, QByteArray("abc"), name == "second.apk" ? 500 : 200, {}, true);
            downloads.insert(name, reply);
            return reply;
        };
        OpenListService service(nullptr,&network,dir.path()); Runner runner;
        OpenListInstaller installer(nullptr,&runner,"fake-adb","fake-7z");
        OpenListWindow window(nullptr,&service,&installer,dir.path());
        QSignalSpy listed(&service,&OpenListService::listingReady); QTRY_COMPARE(listed.size(),1);
        OpenList::Entry first; first.name="first.apk"; first.relativePath=first.name;
        first.remotePath=QStringLiteral("/A秋白工作室/")+first.name; first.size=3;
        auto second=first; second.name="second.apk"; second.relativePath=second.name;
        second.remotePath=QStringLiteral("/A秋白工作室/")+second.name;
        auto third=first; third.name="third.apk"; third.relativePath=third.name;
        third.remotePath=QStringLiteral("/A秋白工作室/")+third.name;
        emit service.listingReady({first,second,third},{});
        auto *table=window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        auto selectRow=[&](int row) {
            table->selectionModel()->select(table->model()->index(row,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
        };
        // Download completion order is reversed; the middle item fails.
        selectRow(2); selectRow(1); selectRow(0);
        QCOMPARE(table->selectionModel()->selectedIndexes().size(),12);
        auto *button=window.findChild<QPushButton*>("openListInstallSelected"); QVERIFY(button);
        button->click(); QVERIFY(window.isBusy());
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads.size(),3);
        QCOMPARE(requested,QStringList({"third.apk","second.apk","first.apk"}));
        downloads.value("first.apk")->finishNow();
        downloads.value("second.apk")->finishNow();
        QTRY_COMPARE(table->model()->index(1, 3).data().toString(), QStringLiteral("失败"));
        QVERIFY(window.isBusy());
        QCOMPARE(runner.calls.size(), 1); // Only initial discovery; no installer call yet.
        downloads.value("third.apk")->finishNow();
        QTRY_VERIFY(runner.active);
        QStringList installed;
        for (int i=0;i<2;++i) {
            runner.respond("phone\tdevice");
            runner.denyApkRoot();
            QVERIFY(runner.calls.last().args.contains("install"));
            installed.append(QFileInfo(runner.calls.last().args.last()).fileName());
            runner.respond("Success");
            if (i+1<2) QTRY_VERIFY(runner.active);
        }
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(installed,QStringList({QStringLiteral("third.apk"),QStringLiteral("first.apk")}));
    }
    void addFilesWhileDownloadingAndInstalling() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        Network network;
        QStringList requested;
        QHash<QString, QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &body) {
            if (request.url().path() == "/api/fs/list")
                return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (request.url().path() == "/api/fs/get") {
                const QString name = body.value("path").toString().section('/', -1);
                requested.append(name);
                return new Reply(request, api({{"raw_url", "https://files.example.com/" + name}, {"size", 3}}), 200);
            }
            auto *reply = new Reply(request, "abc", 200, {}, true);
            downloads.insert(request.url().fileName(), reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer);
        window.show();
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("first.apk"), resourceEntry("folder", true),
                                   resourceEntry("folder/second.apk"), resourceEntry("third.apk"),
                                   resourceEntry("unsubmitted.apk")}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *search = window.findChild<QLineEdit *>("openListSearch");
        auto *up = window.findChild<QPushButton *>("openListUp");
        auto *install = window.findChild<QPushButton *>("openListInstallSelected");
        auto *append = window.findChild<QPushButton *>("openListAddToInstallQueue");
        auto *selectAll = window.findChild<QPushButton *>("openListSelectAll");
        auto *queue = window.findChild<QListView *>("openListQueueScroll");
        QVERIFY(table && search && up && install && append && selectAll && queue);

        table->selectRow(0);
        install->click();
        QVERIFY(window.isBusy());
        QCOMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("已排队"));
        runner.respond("phone\tdevice");
        QTRY_VERIFY(downloads.value("first.apk"));
        QTRY_COMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("下载中"));
        QCOMPARE(queue->model()->rowCount(), 1);
        QSignalSpy resets(queue->model(), &QAbstractItemModel::modelReset);
        QVERIFY(table->isEnabled() && search->isEnabled() && append->isVisible());

        emit table->doubleClicked(table->model()->index(1, 0));
        QCOMPARE(table->model()->rowCount(), 1);
        QVERIFY(up->isEnabled());
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("second.apk"));
        table->selectRow(0);
        QTRY_VERIFY(append->isEnabled());
        append->click();
        QVERIFY(table->selectionModel()->selectedRows().isEmpty());
        QCOMPARE(queue->model()->rowCount(), 2);
        QTRY_VERIFY(downloads.value("second.apk"));

        up->click();
        emit table->doubleClicked(table->model()->index(1, 0));
        const QModelIndex locked = table->model()->index(0, 0);
        QCOMPARE(locked.data().toString(), QStringLiteral("second.apk"));
        QCOMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("下载中"));
        for (int column = 0; column < table->model()->columnCount(); ++column) {
            const auto flags = locked.siblingAtColumn(column).flags();
            QVERIFY(flags.testFlag(Qt::ItemIsEnabled));
            QVERIFY(!flags.testFlag(Qt::ItemIsSelectable));
            QVERIFY(!flags.testFlag(Qt::ItemIsUserCheckable));
        }
        QVERIFY(!locked.data(Qt::CheckStateRole).isValid());
        QVERIFY(!table->model()->setData(locked, Qt::Checked, Qt::CheckStateRole));
        QVERIFY(!selectAll->isEnabled());
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, table->visualRect(locked).center());
        QVERIFY(table->selectionModel()->selectedRows().isEmpty());
        QVERIFY(!append->isEnabled());
        emit table->doubleClicked(locked);
        QCOMPARE(queue->model()->rowCount(), 2);
        QCOMPARE(requested, QStringList({"first.apk", "second.apk"}));
        up->click();

        const auto queuedFirst = table->model()->index(0, 0);
        table->selectRow(2);
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, table->visualRect(queuedFirst).center());
        QCOMPARE(table->selectionModel()->selectedRows(), QModelIndexList{table->model()->index(2, 0)});
        QTest::keyClick(table, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 3);
        QVERIFY(!table->selectionModel()->isSelected(queuedFirst));
        QTRY_VERIFY(selectAll->isChecked());
        selectAll->click();
        QVERIFY(table->selectionModel()->selectedRows().isEmpty());
        selectAll->click();
        QCOMPARE(table->selectionModel()->selectedRows().size(), 3);
        QVERIFY(!table->selectionModel()->isSelected(queuedFirst));
        selectAll->click();
        QVERIFY(table->selectionModel()->selectedRows().isEmpty());

        downloads.value("first.apk")->finishNow();
        QTRY_COMPARE(runner.calls.size(), 2);
        runner.respond("phone\tdevice");
        runner.denyApkRoot();
        QVERIFY(runner.active);
        QCOMPARE(runner.calls.last().args.mid(0, 4), QStringList({"-s", "phone", "install", "-r"}));
        QCOMPARE(QFileInfo(runner.calls.last().args.last()).fileName(), QStringLiteral("first.apk"));
        QCOMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("安装中"));
        const int firstInstallCall = runner.calls.size();

        search->setText("third.apk");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QVERIFY(table->isEnabled());
        emit table->doubleClicked(table->model()->index(0, 0));
        QCOMPARE(queue->model()->rowCount(), 3);
        QTRY_VERIFY(downloads.value("third.apk"));
        downloads.value("third.apk")->finishNow();
        QTRY_VERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("软件/third.apk"))));
        QTRY_COMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("已下载"));
        QVERIFY(!table->model()->index(0, 0).flags().testFlag(Qt::ItemIsSelectable));
        QCOMPARE(runner.calls.size(), firstInstallCall);
        QVERIFY(runner.active);

        runner.respond("Success");
        search->setText("first.apk");
        QTRY_COMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("已安装"));
        QVERIFY(!table->model()->index(0, 0).flags().testFlag(Qt::ItemIsSelectable));
        QCOMPARE(runner.calls.size(), firstInstallCall);
        QVERIFY(window.isBusy());
        search->setText("unsubmitted.apk");
        QTRY_COMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("unsubmitted.apk"));
        table->selectRow(0);
        downloads.value("second.apk")->finishNow();
        for (const QString &name : {QStringLiteral("second.apk"), QStringLiteral("third.apk")}) {
            QTRY_VERIFY(runner.active);
            runner.respond("phone\tdevice");
            runner.denyApkRoot();
            QCOMPARE(runner.calls.last().args.mid(0, 4), QStringList({"-s", "phone", "install", "-r"}));
            QCOMPARE(QFileInfo(runner.calls.last().args.last()).fileName(), name);
            runner.respond("Success");
        }
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(resets.size(), 0);
        QCOMPARE(requested, QStringList({"first.apk", "second.apk", "third.apk"}));
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);

        search->setText("first.apk");
        QTRY_COMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("first.apk"));
        const QModelIndex restored = table->model()->index(0, 0);
        QVERIFY(restored.flags().testFlag(Qt::ItemIsSelectable));
        QVERIFY(restored.flags().testFlag(Qt::ItemIsUserCheckable));
        QCOMPARE(restored.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QCOMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("—"));
        table->selectRow(0);
        QCOMPARE(restored.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    }
    void parallelDownloadLimitRefillsAndCancelsAllActiveFiles() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QList<QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list")
                return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get")
                return new Reply(r, api({{"raw_url", "https://files.example.com/" + body.value("path").toString().section('/', -1)}, {"size", 3}}), 200);
            auto *reply = new Reply(r, QByteArray("abc"), 200, {}, true);
            downloads.append(reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads"));
        Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        QList<OpenList::Entry> entries;
        for (int i = 0; i < 10; ++i) entries.append(resourceEntry(QStringLiteral("file-%1.apk").arg(i)));
        emit service.listingReady(entries, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *install = window.findChild<QPushButton *>("openListInstallSelected");
        auto *cancel = window.findChild<QPushButton *>("openListCancel");
        QVERIFY(table && install && cancel);
        table->selectAll(); install->click();
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads.size(), 8);
        QCOMPARE(runner.calls.size(), 1);
        QDir destination(dir.filePath(QStringLiteral("downloads/软件")));
        QCOMPARE(destination.entryList({"*.part"}, QDir::Files).size(), 8);
        downloads.first()->finishNow();
        QTRY_COMPARE(downloads.size(), 9);
        QCOMPARE(destination.entryList({"*.part"}, QDir::Files).size(), 8);
        QVERIFY(cancel->isEnabled());
        cancel->click();
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(table->model()->index(0, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QVERIFY(table->model()->index(0, 0).flags().testFlag(Qt::ItemIsSelectable));
        QCOMPARE(downloads.size(), 9); // The tenth never starts.
        QCOMPARE(runner.calls.size(), 1); // Cancellation never installs even the completed file.
        QCOMPARE(destination.entryList(QDir::Files), QStringList({"file-0.apk"}));
    }
    void parallelDownloadsReserveDistinctSameNameTargets() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QList<QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/get") {
                const QString folder = body.value("path").toString().section('/', -2, -2);
                return new Reply(r, api({{"raw_url", "https://files.example.com/" + folder}, {"size", 3}}), 200);
            }
            auto *reply = new Reply(r, r.url().path() == "/a" ? QByteArray("aaa") : QByteArray("bbb"), 200, {}, true);
            downloads.append(reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.path());
        const std::unique_ptr<OpenListService> other(service.createDownloadWorker(nullptr));
        QSignalSpy firstReady(&service, &OpenListService::ready), secondReady(other.get(), &OpenListService::ready);
        const QString target = dir.filePath("desktop");
        QVERIFY(service.download(resourceEntry("a/same.txt"), target));
        QVERIFY(other->download(resourceEntry("b/same.txt"), target));
        QVERIFY(!OpenList::safeDirectory(QDir(target).filePath("same.txt"), true));
        QTRY_COMPARE(downloads.size(), 2);
        downloads[1]->finishNow();
        QTRY_COMPARE(secondReady.size(), 1);
        QCOMPARE(firstReady.size(), 0);
        downloads[0]->finishNow();
        QTRY_COMPARE(firstReady.size(), 1);
        QFile first(QDir(target).filePath("same.txt")), second(QDir(target).filePath("same (1).txt"));
        QVERIFY(first.open(QIODevice::ReadOnly)); QVERIFY(second.open(QIODevice::ReadOnly));
        QCOMPARE(first.readAll(), QByteArray("aaa"));
        QCOMPARE(second.readAll(), QByteArray("bbb"));
    }
    void appendDuringTransfer_data() {
        QTest::addColumn<bool>("desktop");
        QTest::newRow("desktop") << true;
        QTest::newRow("phone") << false;
    }
    void appendDuringTransfer() {
        QFETCH(bool, desktop);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        Network network;
        QStringList requested;
        QHash<QString, QPointer<Reply>> downloads;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &body) {
            if (request.url().path() == "/api/fs/list")
                return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (request.url().path() == "/api/fs/get") {
                const auto path = body.value("path").toString();
                requested.append(path);
                return new Reply(request, api({{"raw_url", "https://files.example.com" + path.mid(testRemoteRoot().size())},
                                                {"size", 3}}), 200);
            }
            const QString path = request.url().path().mid(1);
            auto *reply = new Reply(request, path == "same/first.apk" ? "xyz" : "abc", 200, {}, true);
            downloads.insert(path, reply);
            return reply;
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads"));
        Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        window.show();
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("first.apk"), resourceEntry("bundle", true),
                                   resourceEntry("bundle/second.txt"), resourceEntry("third.apk"),
                                   resourceEntry("same", true), resourceEntry("same/first.apk")}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *search = window.findChild<QLineEdit *>("openListSearch");
        auto *transfer = window.findChild<QPushButton *>(desktop ? "openListTransferDesktop" : "openListTransferSelected");
        auto *append = window.findChild<QPushButton *>("openListAddToInstallQueue");
        auto *queue = window.findChild<QListView *>("openListQueueScroll");
        QVERIFY(table && search && transfer && append && queue);

        table->selectRow(0);
        transfer->click();
        QVERIFY(window.isBusy());
        if (!desktop) {
            QCOMPARE(runner.calls.size(), 1);
            runner.respond("phone\tdevice");
        }
        QTRY_VERIFY(downloads.value("first.apk"));
        QVERIFY(table->isEnabled() && append->isVisible());
        QCOMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("下载中"));
        QVERIFY(!table->model()->index(0, 0).flags().testFlag(Qt::ItemIsSelectable));

        table->selectRow(1);
        QTRY_VERIFY(append->isEnabled());
        append->click();
        QCOMPARE(queue->model()->rowCount(), 3);
        QTRY_VERIFY(downloads.value("bundle/second.txt"));
        if (!desktop) {
            downloads.value("first.apk")->finishNow();
            QTRY_VERIFY(runner.active);
            QCOMPARE(runner.calls.last().args, QStringList{"devices"});
            runner.respond("phone\tdevice");
            QCOMPARE(runner.calls.last().args.mid(0, 3), QStringList({"-s", "phone", "push"}));
            QCOMPARE(runner.calls.last().args.last(), QStringLiteral("/sdcard/first.apk"));
        }

        const auto third = table->model()->index(2, 0);
        QCOMPARE(third.data().toString(), QStringLiteral("third.apk"));
        emit table->doubleClicked(third);
        QCOMPARE(queue->model()->rowCount(), 4);
        QVERIFY(!table->model()->index(2, 0).flags().testFlag(Qt::ItemIsUserCheckable));
        QTRY_VERIFY(downloads.value("third.apk"));
        emit table->doubleClicked(table->model()->index(2, 0));
        QCOMPARE(queue->model()->rowCount(), 4);

        search->setText("same");
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QCOMPARE(table->model()->index(1, 0).data(Qt::ToolTipRole).toString(), QStringLiteral("same/first.apk"));
        emit table->doubleClicked(table->model()->index(1, 0));
        QCOMPARE(queue->model()->rowCount(), 5);
        QTRY_VERIFY(downloads.value("same/first.apk"));
        table->selectRow(0);
        QTRY_VERIFY(append->isEnabled());
        append->click();
        QCOMPARE(queue->model()->rowCount(), 5);

        QCOMPARE(requested, QStringList({testRemoteRoot() + "/first.apk", testRemoteRoot() + "/bundle/second.txt",
                                         testRemoteRoot() + "/third.apk", testRemoteRoot() + "/same/first.apk"}));
        search->clear();
        QTRY_COMPARE(table->model()->rowCount(), 4);

        downloads.value("third.apk")->finishNow();
        downloads.value("bundle/second.txt")->finishNow();
        downloads.value("same/first.apk")->finishNow();
        if (desktop) {
            const QString destination = dir.filePath("desktop/Tools Folder");
            QTRY_VERIFY(QFileInfo::exists(QDir(destination).filePath("third.apk")));
            QTRY_COMPARE(table->model()->index(2, 3).data().toString(), QStringLiteral("已传输"));
            downloads.value("first.apk")->finishNow();
            QTRY_VERIFY(QFileInfo::exists(QDir(destination).filePath("first.apk")));
            QTRY_VERIFY(QFileInfo::exists(QDir(destination).filePath("bundle/second.txt")));
            QTRY_VERIFY(QFileInfo::exists(QDir(destination).filePath("first (1).apk")));
            QFile first(QDir(destination).filePath("first.apk"));
            QFile second(QDir(destination).filePath("first (1).apk"));
            QVERIFY(first.open(QIODevice::ReadOnly));
            QVERIFY(second.open(QIODevice::ReadOnly));
            QCOMPARE(first.readAll(), QByteArray("abc"));
            QCOMPARE(second.readAll(), QByteArray("xyz"));
            QVERIFY(runner.calls.isEmpty());
        } else {
            QCOMPARE(runner.calls.last().args.last(), QStringLiteral("/sdcard/first.apk"));
            runner.respond("1 file pushed");
            for (const QString &path : {QStringLiteral("bundle"), QStringLiteral("bundle/second.txt"),
                                        QStringLiteral("third.apk"), QStringLiteral("first (2).apk")}) {
                QTRY_VERIFY(runner.active);
                QCOMPARE(runner.calls.last().args, QStringList{"devices"});
                runner.respond("phone\tdevice");
                if (path.startsWith("bundle")) {
                    QCOMPARE(runner.calls.last().args,
                             QStringList({"-s", "phone", "shell", "mkdir -p " + ShellCommand::quote("/sdcard/bundle")}));
                    runner.respond("");
                    if (path == "bundle") continue;
                }
                QCOMPARE(runner.calls.last().args.mid(0, 3), QStringList({"-s", "phone", "push"}));
                QCOMPARE(runner.calls.last().args.last(), "/sdcard/" + path);
                runner.respond("1 file pushed");
            }
        }
        QTRY_VERIFY(!window.isBusy());
        QVERIFY(table->model()->index(2, 0).flags().testFlag(Qt::ItemIsSelectable));
    }
    void folderTransfers_data() {
        QTest::addColumn<bool>("desktop");
        QTest::newRow("desktop") << true;
        QTest::newRow("phone") << false;
    }
    void folderTransfers() {
        QFETCH(bool, desktop);
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QStringList requested;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list") return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                requested.append(body.value("path").toString());
                return new Reply(r, api({{"raw_url", "https://files.example.com/file"}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads")); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady); QTRY_COMPARE(listed.size(), 1);
        const QList<OpenList::Entry> entries = {resourceEntry("folder", true), resourceEntry("folder/nested", true),
            resourceEntry(QStringLiteral("folder/nested/空目录"), true), resourceEntry("folder/same.txt"),
            resourceEntry("folder/nested/same.txt"), resourceEntry("folder-note.txt")};
        emit service.listingReady(entries, {});
        auto *table = window.findChild<QTableView*>("openListFiles");
        auto *search = window.findChild<QLineEdit*>(); QVERIFY(table); QVERIFY(search);
        search->setText("folder"); QTRY_COMPARE(table->model()->rowCount(), 6);
        // 子文件和子目录先选，再选父目录；最终每个云端条目只传输一次。
        for (int row : {4, 1, 0, 2, 3, 5})
            table->selectionModel()->select(table->model()->index(row, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        auto *button = window.findChild<QPushButton*>(desktop ? "openListTransferDesktop" : "openListTransferSelected");
        QVERIFY(button); button->click(); QVERIFY(window.isBusy());
        if (desktop) QVERIFY(runner.calls.isEmpty());
        else { QCOMPARE(runner.calls.size(), 1); runner.respond("phone\tdevice"); }
        QTRY_COMPARE(requested.size(), 3);
        const QStringList expectedPaths = {"folder", "folder/nested", QStringLiteral("folder/nested/空目录"),
                                           "folder/nested/same.txt", "folder/same.txt", "folder-note.txt"};
        if (!desktop) {
            for (const auto &path : expectedPaths) {
                QTRY_VERIFY(runner.active);
                QCOMPARE(runner.calls.last().args, QStringList({"devices"}));
                runner.respond("phone\tdevice");
                if (path != "folder-note.txt") {
                    const bool directory = path == "folder" || path == "folder/nested" || path.endsWith(QStringLiteral("空目录"));
                    const QString parent = directory ? path : path.left(path.lastIndexOf('/'));
                    QCOMPARE(runner.calls.last().args, QStringList({"-s", "phone", "shell", "mkdir -p " + ShellCommand::quote("/sdcard/" + parent)}));
                    runner.respond("");
                    if (directory) continue;
                }
                QCOMPARE(runner.calls.last().args.mid(0, 3), QStringList({"-s", "phone", "push"}));
                QCOMPARE(runner.calls.last().args.last(), "/sdcard/" + path);
                runner.respond("1 file pushed");
            }
        }
        QTRY_VERIFY(!window.isBusy());
        const QString destination = desktop ? dir.filePath("desktop/Tools Folder") : dir.filePath(QStringLiteral("downloads/软件"));
        QVERIFY(QFileInfo::exists(QDir(destination).filePath("folder/same.txt")));
        QVERIFY(QFileInfo::exists(QDir(destination).filePath("folder/nested/same.txt")));
        QVERIFY(QFileInfo::exists(QDir(destination).filePath("folder-note.txt")));
        if (desktop) {
            QVERIFY(QFileInfo(QDir(destination).filePath(QStringLiteral("folder/nested/空目录"))).isDir());
            QVERIFY(runner.calls.isEmpty());
            // 保留目录结构后，再次传输准确复用每个子目录中的本地文件。
            search->clear(); QTRY_VERIFY(table->isEnabled()); table->selectAll(); button->click();
            QTRY_VERIFY(!window.isBusy()); QCOMPARE(requested.size(), 3);
        }
        QVERIFY(table->selectionModel()->selectedIndexes().isEmpty());
    }
    void folderTransferSameNameRoots() {
        QTemporaryDir dir; Network network; QStringList requested;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list") return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                requested.append(body.value("path").toString());
                return new Reply(r, api({{"raw_url", "https://files.example.com/file"}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads")); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady); QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("A/bundle", true), resourceEntry("A/bundle/same.txt"),
                                  resourceEntry("B/bundle", true), resourceEntry("B/bundle/same.txt")}, {});
        const QString existing = dir.filePath("desktop/Tools Folder/bundle/same.txt");
        QVERIFY(writeFile(existing, "old"));
        window.findChild<QLineEdit*>()->setText("bundle");
        QTRY_VERIFY(window.findChild<QTableView*>("openListFiles")->isEnabled());
        window.findChild<QTableView*>("openListFiles")->selectAll();
        window.findChild<QPushButton*>("openListTransferDesktop")->click();
        QTRY_VERIFY(!window.isBusy());
        QCOMPARE(requested, QStringList({testRemoteRoot() + "/B/bundle/same.txt"}));
        QFile oldFile(existing); QVERIFY(oldFile.open(QIODevice::ReadOnly)); QCOMPARE(oldFile.readAll(), QByteArray("old"));
        QFile newFile(dir.filePath("desktop/Tools Folder/bundle (2)/same.txt"));
        QVERIFY(newFile.open(QIODevice::ReadOnly)); QCOMPARE(newFile.readAll(), QByteArray("abc"));
        QVERIFY(runner.calls.isEmpty());
    }
    void folderDownloadFailureAndCancel_data() {
        QTest::addColumn<bool>("cancel");
        QTest::newRow("failure") << false;
        QTest::newRow("cancel") << true;
    }
    void folderDownloadFailureAndCancel() {
        QFETCH(bool, cancel); QTemporaryDir dir; Network network; int downloads = 0;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list") return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                ++downloads;
                if (body.value("path").toString().endsWith("bad.txt")) return new Reply(r, "failure", 500, {}, cancel);
                return new Reply(r, api({{"raw_url", "https://files.example.com/file"}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.filePath("downloads")); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady); QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("folder", true), resourceEntry("folder/empty", true),
                                  resourceEntry("folder/good.txt"), resourceEntry("folder/bad.txt")}, {});
        window.findChild<QTableView*>("openListFiles")->selectAll();
        window.findChild<QPushButton*>("openListTransferDesktop")->click();
        QTRY_COMPARE(downloads, 2);
        const QString root = dir.filePath("desktop/Tools Folder/folder");
        if (cancel) {
            QTRY_VERIFY(QFileInfo::exists(root + "/good.txt"));
            window.findChild<QPushButton*>("openListCancel")->click();
        }
        QTRY_VERIFY(!window.isBusy());
        QVERIFY(QFileInfo::exists(root + "/good.txt")); QVERIFY(QFileInfo(root + "/empty").isDir());
        QCOMPARE(QDir(root).entryList(QDir::Files), QStringList({"good.txt"}));
        QVERIFY(runner.calls.isEmpty());
    }
    void desktopBatchStopsWhenApplicationExits() {
        if (!qEnvironmentVariableIsSet("OPENLIST_DESKTOP_SHUTDOWN_FIXTURE")) {
            QProcess child;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("OPENLIST_DESKTOP_SHUTDOWN_FIXTURE", "1");
            child.setProcessEnvironment(environment);
            child.start(QCoreApplication::applicationFilePath(),
                        {"desktopBatchStopsWhenApplicationExits", "-platform", QGuiApplication::platformName(), "-o", "-,txt"});
            QVERIFY(child.waitForFinished(15000));
            const auto output = child.readAllStandardOutput() + child.readAllStandardError();
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QVERIFY2(child.exitCode() == 0, output.constData());
            return;
        }
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        QList<QPointer<Reply>> pendingDownloads;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &) {
            if (request.url().path() == "/api/fs/list")
                return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            auto *reply = new Reply(request, {}, 200, {}, true);
            pendingDownloads.append(reply);
            return reply;
        };
        OpenListService activeService(nullptr, &network, dir.filePath("downloads"));
        OpenListService lateService(nullptr, &network, dir.filePath("late-downloads"));
        Runner activeRunner, lateRunner;
        OpenListInstaller activeInstaller(nullptr, &activeRunner, "fake-adb", "fake-7z");
        OpenListInstaller lateInstaller(nullptr, &lateRunner, "fake-adb", "fake-7z");
        OpenListWindow activeWindow(nullptr, &activeService, &activeInstaller, dir.filePath("desktop"));
        OpenListWindow lateWindow(nullptr, &lateService, &lateInstaller, dir.filePath("late-desktop"));
        QSignalSpy activeListed(&activeService, &OpenListService::listingReady);
        QSignalSpy lateListed(&lateService, &OpenListService::listingReady);
        QTRY_COMPARE(activeListed.size(), 1); QTRY_COMPARE(lateListed.size(), 1);
        // Fill all download slots, leaving the last directory queued at shutdown.
        QList<OpenList::Entry> entries{resourceEntry("folder", true)};
        for (int i = 0; i < 8; ++i) entries.append(resourceEntry(QStringLiteral("folder/pending-%1.txt").arg(i)));
        entries.append(resourceEntry("folder/empty", true));
        emit activeService.listingReady(entries, {});
        emit lateService.listingReady({resourceEntry("late-folder", true)}, {});
        activeWindow.findChild<QTableView *>("openListFiles")->selectAll();
        lateWindow.findChild<QTableView *>("openListFiles")->selectAll();
        activeWindow.findChild<QPushButton *>("openListTransferDesktop")->click();
        QTRY_COMPARE(pendingDownloads.size(), 8);
        QVERIFY(activeWindow.isBusy()); QVERIFY(activeService.downloading());
        for (const auto &reply : pendingDownloads) QVERIFY(reply && !reply->done);
        const QString toolsFolder = dir.filePath("desktop/Tools Folder");
        QVERIFY(QFileInfo(toolsFolder + "/folder").isDir());
        QVERIFY(!QFileInfo::exists(toolsFolder + "/folder/empty"));
        QSignalSpy failed(&activeService, &OpenListService::failed);
        const auto requests = network.requests.size();

        DeviceOperationLease::beginApplicationShutdown();
        OpenListInstaller::prepareForApplicationShutdown();
        bool drained = false;
        OpenListService::shutdown(this, [&] { drained = true; });
        QCOMPARE(failed.size(), 1);
        for (const auto &reply : pendingDownloads) QVERIFY(reply && reply->done);
        QVERIFY(!activeService.downloading());
        // Model cleanup removing the already-created directory before the
        // queued advanceBatch runs. It must never recreate the deleted tree.
        QVERIFY(QDir(toolsFolder).removeRecursively());
        auto *lateButton = lateWindow.findChild<QPushButton *>("openListTransferDesktop");
        QVERIFY(lateButton && lateButton->isEnabled());
        lateButton->click();
        QVERIFY(!lateWindow.isBusy());
        QTRY_VERIFY(drained);
        QTest::qWait(30); // Deliver queued batch continuations after the drain callback.
        QVERIFY(!QFileInfo::exists(toolsFolder));
        QVERIFY(!QFileInfo::exists(dir.filePath("late-desktop/Tools Folder")));
        QCOMPARE(network.requests.size(), requests);
        QVERIFY(activeRunner.calls.isEmpty()); QVERIFY(lateRunner.calls.isEmpty());
        OpenListInstaller::finishApplicationShutdown();
    }
    void folderDoubleClickPreservesSelection() {
        QTemporaryDir dir; Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path()); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady); QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("folder", true), resourceEntry("folder/child.txt"), resourceEntry("loose.txt")}, {});
        window.show(); QTest::qWait(20);
        auto *table = window.findChild<QTableView*>("openListFiles");
        auto *footer = window.findChild<QWidget *>("openListCardFooter");
        QVERIFY(footer);
        const auto feedback = [&] { return footer->findChild<QLabel *>()->text(); };
        table->selectRow(1);
        QTRY_VERIFY(feedback().endsWith(QLocale().formattedDataSize(3)));
        const QPoint folderPoint = table->visualRect(table->model()->index(0, 0)).center();
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, folderPoint);
        QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, folderPoint);
        QCOMPARE(table->model()->rowCount(), 1); QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("child.txt"));
        window.findChild<QPushButton*>("openListUp")->click();
        QVERIFY(!table->selectionModel()->isSelected(table->model()->index(0, 0))); QVERIFY(table->selectionModel()->isSelected(table->model()->index(1, 0)));
        QTRY_VERIFY(feedback().contains(QStringLiteral("已选 1 项")));
        QVERIFY(feedback().endsWith(QLocale().formattedDataSize(3)));
        // Ctrl 点击目录的原生复选框可与已有文件混选。
        const QRect folderRect = table->visualRect(table->model()->index(0, 0));
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::ControlModifier, QPoint(folderRect.left() + 10, folderRect.center().y()));
        QCOMPARE(table->model()->index(0, 0).data(Qt::CheckStateRole).toInt(), Qt::Checked);
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(1, 0)));
        QTRY_VERIFY(feedback().contains(QStringLiteral("已选 2 项")));
        QVERIFY(feedback().endsWith(QStringLiteral("大小未知")));
        window.close();
    }
    void folderTransferRequiresCompleteListing() {
        QTemporaryDir dir; Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path()); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady); QTRY_COMPARE(listed.size(), 1);
        emit service.listingReady({resourceEntry("folder", true), resourceEntry("folder/a.apk")}, "incomplete");
        auto *table = window.findChild<QTableView*>("openListFiles"); table->selectAll();
        const int requests = network.requests.size();
        window.findChild<QPushButton*>("openListTransferDesktop")->click();
        QVERIFY(!window.isBusy()); QCOMPARE(network.requests.size(), requests); QVERIFY(runner.calls.isEmpty());
        // 整个目录不会被递归安装或执行。
        emit service.listingReady({resourceEntry("folder", true), resourceEntry("folder/a.apk")}, {});
        table->selectAll(); window.findChild<QPushButton*>("openListInstallSelected")->click();
        QVERIFY(!window.isBusy()); QVERIFY(runner.calls.isEmpty());
    }
    void folderTransferRejectsUnsafeTargets_data() {
        QTest::addColumn<QString>("child");
        QTest::newRow("traversal") << "folder/../outside.txt";
        QTest::newRow("case-collision") << "folder/A.txt";
    }
    void folderTransferRejectsUnsafeTargets() {
        QFETCH(QString, child); QTemporaryDir dir; Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path()); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady); QTRY_COMPARE(listed.size(), 1);
        const auto folder = resourceEntry("folder", true);
        const auto intermediate = resourceEntry("folder/..", true);
        auto entries = QList<OpenList::Entry>{folder, resourceEntry("folder/a.txt"), resourceEntry(child)};
        if (child.contains("..")) entries.append(intermediate);
        emit service.listingReady(entries, {});
        window.findChild<QTableView*>("openListFiles")->selectAll();
        const int requests = network.requests.size();
        window.findChild<QPushButton*>("openListTransferDesktop")->click();
        QVERIFY(!window.isBusy()); QCOMPARE(network.requests.size(), requests); QVERIFY(runner.calls.isEmpty());
        QVERIFY(!QFileInfo::exists(dir.filePath("desktop/Tools Folder")));
    }
    void folderPhoneTransferFailures_data() {
        QTest::addColumn<int>("failure");
        QTest::newRow("disconnect") << 0;
        QTest::newRow("mkdir") << 1;
        QTest::newRow("push") << 2;
        QTest::newRow("empty-folder") << 3;
    }
    void folderPhoneTransferFailures() {
        QFETCH(int, failure); QTemporaryDir dir;
        const QString file = dir.filePath("a.txt"); QVERIFY(writeFile(file, "abc"));
        Runner runner; OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        QSignalSpy done(&installer, &OpenListInstaller::completed);
        QVERIFY(!installer.transfer(file, "phone", "../outside.txt")); QCOMPARE(done.size(), 1); done.clear();
        const QString target = QStringLiteral("中文目录/with 'quote/a.txt");
        if (failure == 3) QVERIFY(installer.transferDirectory(QStringLiteral("中文目录/空目录"), "phone"));
        else QVERIFY(installer.transfer(file, "phone", target));
        runner.respond(failure == 0 ? "other\tdevice" : "phone\tdevice");
        if (failure > 0) {
            QCOMPARE(runner.calls.last().args.at(2), QStringLiteral("shell"));
            runner.respond(failure == 1 ? "Permission denied" : "", failure == 1 ? 1 : 0);
            if (failure == 2) {
                QCOMPARE(runner.calls.last().args.last(), "/sdcard/" + target);
                runner.respond("failed", 1);
                QCOMPARE(runner.calls.last().args.last(), "rm -f " + ShellCommand::quote("/sdcard/" + target));
                runner.respond("");
            }
        }
        QCOMPARE(done.size(), 1); QCOMPARE(done[0][0].toBool(), failure == 3);
        QVERIFY(QFileInfo::exists(file)); QVERIFY(!installer.busy());
    }
    void fileSelectionInsideFolder_data() {
        QTest::addColumn<bool>("transferOnly");
        QTest::newRow("install-file") << false;
        QTest::newRow("transfer-file") << true;
    }
    void fileSelectionInsideFolder() {
        QFETCH(bool,transferOnly);
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        int downloads = 0;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list") return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                ++downloads;
                if (body.value("path").toString() != QStringLiteral("/A秋白工作室/folder/child.apk")) return new Reply(r, "bad path", 400);
                return new Reply(r, api({{"raw_url", "https://files.example.com/child.apk"}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.path()); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        OpenList::Entry folder; folder.name = "folder"; folder.relativePath = folder.name;
        folder.remotePath = QStringLiteral("/A秋白工作室/folder"); folder.directory = true;
        OpenList::Entry child; child.name = "child.apk"; child.relativePath = "folder/child.apk";
        child.remotePath = QStringLiteral("/A秋白工作室/folder/child.apk");
        emit service.listingReady({folder, child}, {});
        auto *table = window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 1);
        QVERIFY(table->model()->index(0, 0).flags().testFlag(Qt::ItemIsSelectable));
        QVERIFY(table->model()->index(0, 0).flags().testFlag(Qt::ItemIsUserCheckable));
        emit table->doubleClicked(table->model()->index(0, 0));
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("child.apk"));
        QVERIFY(table->isEnabled()); QVERIFY(!window.isBusy());
        QVERIFY2(table->model()->index(0, 0).flags().testFlag(Qt::ItemIsSelectable),"child row should be selectable");
        table->selectRow(0); // 选中文件夹内的 child.apk。
        QVERIFY2(table->selectionModel()->isSelected(table->model()->index(0, 0)),"child row should be selected");
        QCOMPARE(table->selectionModel()->selectedIndexes().size(),4);
        auto *button = window.findChild<QPushButton*>(transferOnly ? "openListTransferSelected" : "openListInstallSelected"); QVERIFY(button);
        button->click(); QVERIFY(window.isBusy()); QCOMPARE(runner.calls.size(), 1);
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads, 1);
        QTRY_COMPARE(runner.calls.size(), 2);
        runner.respond("phone\tdevice");
        QTRY_COMPARE(runner.calls.size(), 3);
        if (transferOnly) {
            QCOMPARE(runner.calls.last().args.mid(0,3),QStringList({"-s","phone","push"}));
            QCOMPARE(runner.calls.last().args.last(),QStringLiteral("/sdcard/child.apk"));
            runner.respond("1 file pushed");
        } else {
            runner.denyApkRoot();
            QCOMPARE(runner.calls.last().args.mid(0, 4), QStringList({"-s", "phone", "install", "-r"}));
            runner.respond("Success");
        }
        QTRY_VERIFY(!window.isBusy());
        QVERIFY(table->selectionModel()->selectedIndexes().isEmpty());
        QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("软件/folder/child.apk"))));
    }
    void selectionPersistsAcrossFolders() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        int downloads = 0; QSet<QString> requested;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &body) {
            if (r.url().path() == "/api/fs/list") return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (r.url().path() == "/api/fs/get") {
                ++downloads; requested.insert(body.value("path").toString());
                return new Reply(r, api({{"raw_url", "https://files.example.com/" + body.value("path").toString().section('/', -1)}, {"size", 3}}), 200);
            }
            return new Reply(r, QByteArray("abc"), 200);
        };
        OpenListService service(nullptr, &network, dir.path()); Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        OpenList::Entry folderA; folderA.name = "A"; folderA.relativePath = "A";
        folderA.remotePath = QStringLiteral("/A秋白工作室/A"); folderA.directory = true;
        auto fileA = folderA; fileA.directory = false; fileA.name = "first.apk";
        fileA.relativePath = "A/first.apk"; fileA.remotePath = QStringLiteral("/A秋白工作室/A/first.apk");
        OpenList::Entry folderB; folderB.name = "B"; folderB.relativePath = "B";
        folderB.remotePath = QStringLiteral("/A秋白工作室/B"); folderB.directory = true;
        auto fileB = folderB; fileB.directory = false; fileB.name = "second.apk";
        fileB.relativePath = "B/second.apk"; fileB.remotePath = QStringLiteral("/A秋白工作室/B/second.apk");
        emit service.listingReady({folderA, fileA, folderB, fileB}, {});
        auto *table = window.findChild<QTableView*>("openListFiles"); QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 2); // 根目录仅显示两个文件夹，子文件按父目录过滤。
        auto rowOf = [&](const QString &name) {
            for (int row = 0; row < table->model()->rowCount(); ++row)
                if (table->model()->index(row, 0).data().toString() == name) return row;
            return -1;
        };
        auto *up = window.findChild<QPushButton*>("openListUp"); QVERIFY(up);
        // 进入 A 选择 first.apk，返回后进入 B 选择 second.apk：上次选择必须保留。
        emit table->doubleClicked(table->model()->index(rowOf("A"), 0));
        QCOMPARE(table->model()->rowCount(), 1);
        table->selectRow(0);
        up->click(); QCOMPARE(table->model()->rowCount(), 2);
        emit table->doubleClicked(table->model()->index(rowOf("B"), 0));
        QCOMPARE(table->model()->rowCount(), 1);
        table->selectRow(0);
        // 返回再进入 A：重新渲染后 first.apk 仍处于选中（回显）。
        up->click(); QCOMPARE(table->model()->rowCount(), 2);
        emit table->doubleClicked(table->model()->index(rowOf("A"), 0));
        QCOMPARE(table->model()->rowCount(), 1);
        QVERIFY(table->selectionModel()->isSelected(table->model()->index(rowOf("first.apk"), 0)));
        auto *card = window.findChild<QGroupBox*>("openListFilesCard"); QVERIFY(card);
        const auto feedback = [&] {
            for (auto *label : card->findChildren<QLabel*>())
                if (label->text().contains(QStringLiteral("已选 2 项"))) return true;
            return false;
        };
        QTRY_VERIFY(feedback());
        auto *button = window.findChild<QPushButton*>("openListInstallSelected"); QVERIFY(button);
        button->click(); QVERIFY(window.isBusy()); QCOMPARE(runner.calls.size(), 1);
        runner.respond("phone\tdevice");
        QTRY_COMPARE(downloads, 2);
        QVERIFY(requested.contains(QStringLiteral("/A秋白工作室/A/first.apk")));
        QVERIFY(requested.contains(QStringLiteral("/A秋白工作室/B/second.apk")));
        QTRY_COMPARE(runner.calls.size(), 2);
        for (int i = 0; i < 2; ++i) {
            runner.respond("phone\tdevice"); // Verify 阶段重新检测设备
            runner.denyApkRoot();
            QCOMPARE(runner.calls.last().args.mid(0,4), QStringList({"-s","phone","install","-r"}));
            runner.respond("Success");
            if (i + 1 < 2) QTRY_VERIFY(runner.active);
        }
        QTRY_VERIFY(!window.isBusy());
    }
    void refreshPreservesDirectory_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *scenario : {"success", "failure", "empty", "deleted", "branch-deleted", "navigate"})
            QTest::newRow(scenario) << QString::fromLatin1(scenario);
    }
    void refreshPreservesDirectory() {
        QFETCH(QString, scenario);
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        bool defer = false;
        network.handler = [&](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200, {}, defer);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow window(nullptr, &service, nullptr, dir.filePath("desktop"));
        QSignalSpy listed(&service, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        const auto parent = resourceEntry("parent", true), child = resourceEntry("parent/child", true);
        const auto file = resourceEntry("parent/child/file.txt"), rootFile = resourceEntry("root.txt");
        emit service.listingReady({parent, child, file, rootFile}, {});
        auto *table = window.findChild<QTableView *>("openListFiles");
        auto *crumb = window.findChild<QLabel *>("openListDirectory");
        auto *up = window.findChild<QPushButton *>("openListUp");
        auto *refresh = window.findChild<QPushButton *>("openListRefresh");
        QVERIFY(table && crumb && up && refresh);
        emit table->doubleClicked(table->model()->index(0, 0));
        emit table->doubleClicked(table->model()->index(0, 0));
        defer = true;
        refresh->click();
        const auto verify = [&](const QString &path, const QStringList &names) {
            QCOMPARE(crumb->text(), path.isEmpty() ? QStringLiteral("秋白工作室") : QStringLiteral("秋白工作室 / ") + path);
            QStringList actual;
            for (int row = 0; row < table->model()->rowCount(); ++row)
                actual.append(table->model()->index(row, 0).data().toString());
            QCOMPARE(actual, names);
        };
        verify("parent/child", {"file.txt"});
        emit service.listingCached({parent, rootFile}, QDateTime::currentDateTimeUtc());
        emit service.listingUpdated({resourceEntry("unrelated.txt")});
        verify("parent/child", {});
        if (scenario == "navigate") up->click();
        if (scenario == "deleted" || scenario == "branch-deleted") {
            const bool removedParent = scenario == "branch-deleted";
            emit service.listingReady(removedParent ? QList<OpenList::Entry>{rootFile}
                                                    : QList<OpenList::Entry>{parent, resourceEntry("parent/other.txt")}, {});
            verify(removedParent ? "" : "parent", {removedParent ? "root.txt" : "other.txt"});
        } else if (scenario == "failure") {
            emit service.listingReady({parent, rootFile}, QStringLiteral("offline"));
            verify("parent/child", {});
        } else {
            QList<OpenList::Entry> complete{parent, child, rootFile};
            if (scenario != "empty") complete.append(file);
            emit service.listingReady(complete, {});
            if (scenario == "navigate") verify("parent", {"child"});
            else verify("parent/child", scenario == "empty" ? QStringList{} : QStringList{"file.txt"});
        }
    }
    void logDrawerBatchesUpdatesAndRetainsRecentHistory() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Network network;
        network.handler = [](const QNetworkRequest &request, const QJsonObject &) {
            return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow window(nullptr, &service, &installer);
        window.show();

        auto *log = window.findChild<QPlainTextEdit *>("openListLog");
        auto *trigger = window.findChild<QPushButton *>("openListLogTrigger");
        auto *close = window.findChild<QPushButton *>("openListLogClose");
        auto *clear = window.findChild<QPushButton *>("openListLogClear");
        auto *all = window.findChild<QPushButton *>("openListLogFilter0");
        auto *warnings = window.findChild<QPushButton *>("openListLogFilter3");
        auto *badge = window.findChild<QLabel *>("openListLogCount");
        auto *recent = window.findChild<QWidget *>("openListRecent");
        QVERIFY(log && trigger && close && clear && all && warnings && badge && recent);
        QSignalSpy documentUpdates(log->document(), &QTextDocument::contentsChanged);

        emit installer.log(QStringLiteral("失败 <b>原始文本</b> https://private.example/secret"));
        emit installer.log(QStringLiteral("普通信息-000\n续行"));
        QTRY_COMPARE(badge->text(), QStringLiteral("2"));
        QCOMPARE(documentUpdates.size(), 0);
        const auto recentLabels = recent->findChildren<QLabel *>();
        QVERIFY(std::any_of(recentLabels.cbegin(), recentLabels.cend(), [](const QLabel *label) {
            return label->text().contains(QStringLiteral("普通信息-000"));
        }));

        trigger->click();
        QVERIFY(log->isVisible());
        QTRY_COMPARE(log->document()->blockCount(), 2);
        QVERIFY(log->toPlainText().contains(QStringLiteral("<b>原始文本</b> [地址已隐藏]")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("普通信息-000 续行")));
        warnings->click();
        QTRY_VERIFY(!log->toPlainText().contains(QStringLiteral("普通信息-000")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("<b>原始文本</b>")));

        documentUpdates.clear();
        for (int i = 1; i <= 500; ++i)
            emit installer.log(QStringLiteral("普通信息-%1").arg(i, 3, 10, QLatin1Char('0')));
        QTRY_COMPARE(badge->text(), QStringLiteral("99+"));
        QTRY_VERIFY(log->document()->isEmpty());
        QVERIFY(documentUpdates.size() < 5);

        all->click();
        QTRY_COMPARE(log->document()->blockCount(), 500);
        const QString history = log->toPlainText();
        QCOMPARE(history.count(QLatin1Char('\n')), 499);
        QVERIFY(history.section(QLatin1Char('\n'), 0, 0).endsWith(QStringLiteral("普通信息-001")));
        QVERIFY(history.endsWith(QStringLiteral("普通信息-500")));
        auto *scrollBar = log->verticalScrollBar();
        QTRY_COMPARE(scrollBar->value(), scrollBar->maximum());
        QVERIFY(scrollBar->maximum() > 100);
        scrollBar->setValue(60);

        documentUpdates.clear();
        for (int i = 501; i <= 540; ++i)
            emit installer.log(QStringLiteral("普通信息-%1").arg(i));
        QTRY_VERIFY(log->toPlainText().endsWith(QStringLiteral("普通信息-540")));
        QVERIFY(documentUpdates.size() < 5);
        QCOMPARE(log->document()->blockCount(), 500);
        QVERIFY(scrollBar->value() < scrollBar->maximum());

        close->click();
        documentUpdates.clear();
        emit installer.log(QStringLiteral("抽屉关闭后的消息"));
        QTest::qWait(40);
        QCOMPARE(documentUpdates.size(), 0);
        trigger->click();
        QTRY_VERIFY(log->toPlainText().endsWith(QStringLiteral("抽屉关闭后的消息")));

        emit installer.log(QStringLiteral("尚未绘制的消息"));
        clear->click();
        QCOMPARE(badge->text(), QStringLiteral("0"));
        QTest::qWait(40);
        QVERIFY(log->document()->isEmpty());
        emit installer.log(QStringLiteral("清空后第一条"));
        QTRY_COMPARE(badge->text(), QStringLiteral("1"));
        QTRY_VERIFY(log->toPlainText().endsWith(QStringLiteral("清空后第一条")));
    }
    void folderNavigationAndWindow() {
        QWidget launcher;
        OpenListWindow w(&launcher);
        QVERIFY(!w.parentWidget());
        QCOMPARE(w.minimumSize(), QSize(qRound(866 * 0.9), qRound(729 * 0.9)));
        w.show(); QTest::qWait(50);
        QCOMPARE(w.size(), w.minimumSize());
        QVERIFY((w.frameGeometry().center() - launcher.screen()->availableGeometry().center()).manhattanLength() <= 2);
        #ifdef Q_OS_WIN
        const HWND handle = reinterpret_cast<HWND>(w.winId());
        QVERIFY(GetWindow(handle, GW_OWNER) == nullptr);
        QVERIFY((GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) == 0);
        #endif
        w.showMinimized(); QTRY_VERIFY(w.isMinimized());
        #ifdef Q_OS_WIN
        QTRY_VERIFY(IsIconic(handle));
        #endif
        w.showNormal();
        auto *service = w.findChild<OpenListService*>();
        auto *table = w.findChild<QTableView*>("openListFiles");
        auto *up = w.findChild<QPushButton*>("openListUp");
        OpenList::Entry dir; dir.name = QStringLiteral("中文分类"); dir.relativePath = dir.name; dir.directory = true;
        OpenList::Entry child; child.name = QStringLiteral("嵌套"); child.relativePath = dir.name + "/" + child.name; child.directory = true;
        OpenList::Entry file; file.name = "same.apk"; file.relativePath = child.relativePath + "/same.apk";
        OpenList::Entry empty; empty.name = QStringLiteral("空目录"); empty.relativePath = empty.name; empty.directory = true;
        emit service->listingReady({dir, child, file, empty}, {});
        QCOMPARE(table->model()->rowCount(), 2); QVERIFY(!up->isEnabled());
        emit table->doubleClicked(table->model()->index(0, 0)); QCOMPARE(table->model()->rowCount(), 1); QVERIFY(up->isEnabled()); QVERIFY(!w.isBusy());
        emit table->doubleClicked(table->model()->index(0, 0)); QCOMPARE(table->model()->rowCount(), 1); QCOMPARE(table->model()->index(0, 0).data().toString(), file.name);
        up->click(); up->click(); QCOMPARE(table->model()->rowCount(), 2);
        emit table->doubleClicked(table->model()->index(1, 0)); QCOMPARE(table->model()->rowCount(), 0); QVERIFY(!w.isBusy());
        up->click();
        auto *search = table->parentWidget()->findChild<QLineEdit*>(); QVERIFY(search);
        search->setText("same.apk"); QTRY_COMPARE(table->model()->rowCount(), 1);
        QSignalSpy failed(service, &OpenListService::failed);
        QVERIFY(!service->download(dir)); QVERIFY(failed.isEmpty());
        w.close();
    }
    void runningQueueDoesNotOverlapCancel() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [&](const QNetworkRequest &request, const QJsonObject &) {
            if (request.url().path() == "/api/fs/list")
                return new Reply(request, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
            if (request.url().path() == "/api/fs/get")
                return new Reply(request, api({{"raw_url", "https://files.example.com/queued.apk"}, {"size", 3}}), 200, {}, true);
            return new Reply(request, QByteArray("abc"), 200, {}, true);
        };
        OpenListService service(nullptr, &network, dir.path());
        Runner runner;
        OpenListInstaller installer(nullptr, &runner, "fake-adb", "fake-7z");
        OpenListWindow w(nullptr, &service, &installer);
        QSignalSpy listed(&service, &OpenListService::listingReady);
        w.show();
        QTest::qWait(20);
        QTRY_COMPARE(listed.size(), 1);
        QList<OpenList::Entry> entries;
        for (int i = 1; i <= 20; ++i) {
            OpenList::Entry entry;
            entry.name = QStringLiteral("queued-%1.apk").arg(i);
            entry.relativePath = entry.name;
            entry.remotePath = QStringLiteral("/A秋白工作室/") + entry.name;
            entry.size = 1000000 + i;
            entries.append(entry);
        }
        emit service.listingReady(entries, QString());
        auto *table = w.findChild<QTableView *>("openListFiles");
        auto *install = w.findChild<QPushButton *>("openListInstallSelected");
        QVERIFY(table && install);
        QCOMPARE(table->model()->rowCount(), 20);
        table->selectAll();
        install->click();
        QVERIFY(w.isBusy());
        QTRY_VERIFY(!runner.calls.isEmpty());
        runner.respond(QStringLiteral("phone\tdevice\n"));
        QTest::qWait(40);

        auto *queue = w.findChild<QListView *>("openListQueueScroll");
        auto *cancel = w.findChild<QPushButton *>("openListCancel");
        auto *recent = w.findChild<QWidget *>("openListRecent");
        QVERIFY(queue && cancel && recent);
        QVERIFY(queue->isVisible());
        QVERIFY(cancel->isVisible());
        QVERIFY(!recent->isVisible());
        QTRY_VERIFY(queue->verticalScrollBar()->isVisible());
        QCOMPARE(queue->model()->rowCount(), 20);
        const QRect queueRect(queue->mapTo(&w, QPoint(0, 0)), queue->size());
        const QRect cancelRect(cancel->mapTo(&w, QPoint(0, 0)), cancel->size());
        QVERIFY(!queueRect.intersects(cancelRect));
        QVERIFY(queueRect.bottom() < cancelRect.top());
        w.close();
    }

    void selectionPanelDoesNotOverlapActions() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService listing(nullptr, &network, dir.path());
        OpenListWindow w(nullptr, &listing);
        QSignalSpy listed(&listing, &OpenListService::listingReady);
        QTRY_COMPARE(listed.size(), 1);
        w.show();
        QTest::qWait(20);
        auto *service = &listing;
        QList<OpenList::Entry> entries;
        for (int i = 1; i <= 9; ++i) {
            OpenList::Entry entry;
            entry.name = QStringLiteral("selected-%1.apk").arg(i);
            entry.relativePath = entry.name;
            entry.remotePath = QStringLiteral("/A秋白工作室/") + entry.name;
            entry.size = 1200000 + i;
            entry.modified = QStringLiteral("2026-10-18T00:20:00.000");
            entries.append(entry);
        }
        emit service->listingReady(entries, QString());
        auto *table = w.findChild<QTableView *>("openListFiles");
        QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 9);
        table->selectAll();
        QTest::qWait(30);
        QCOMPARE(table->selectionModel()->selectedIndexes().size(), 36);

        auto *scroll = w.findChild<QScrollArea *>("openListSelectionScroll");
        auto *target = w.findChild<QWidget *>("openListTargetStrip");
        auto *install = w.findChild<QPushButton *>("openListInstallSelected");
        auto *transfer = w.findChild<QPushButton *>("openListTransferSelected");
        auto *desktop = w.findChild<QPushButton *>("openListTransferDesktop");
        QVERIFY(scroll && target && install && transfer && desktop);
        QVERIFY(scroll->isVisible());
        QTRY_VERIFY(scroll->verticalScrollBar()->isVisible());
        const QRect scrollRect(scroll->mapTo(&w, QPoint(0, 0)), scroll->size());
        const QRect targetRect(target->mapTo(&w, QPoint(0, 0)), target->size());
        const QRect installRect(install->mapTo(&w, QPoint(0, 0)), install->size());
        const QRect transferRect(transfer->mapTo(&w, QPoint(0, 0)), transfer->size());
        const QRect desktopRect(desktop->mapTo(&w, QPoint(0, 0)), desktop->size());
        // 多选时已选列表必须被滚动区约束，不能与下方目标设备 / 操作按钮重叠。
        QVERIFY(!scrollRect.intersects(targetRect));
        QVERIFY(!scrollRect.intersects(installRect));
        QVERIFY(!scrollRect.intersects(transferRect));
        QVERIFY(!scrollRect.intersects(desktopRect));
        QVERIFY(targetRect.bottom() < installRect.top());
        QVERIFY(installRect.bottom() < transferRect.top());
        QCOMPARE(transferRect.top(), desktopRect.top());
        w.close();
    }

    void uiSnapshot(){
        QTemporaryDir dir; QVERIFY(dir.isValid()); Network network;
        network.handler = [](const QNetworkRequest &r, const QJsonObject &) {
            return new Reply(r, api({{"content", QJsonArray{}}, {"total", 0}}), 200);
        };
        OpenListService service(nullptr, &network, dir.path());
        OpenListWindow w(nullptr, &service);w.show();QTest::qWait(30);auto *files=w.findChild<QTableView*>("openListFiles");QVERIFY(files);for(auto*label:w.findChildren<QLabel*>())QVERIFY(!label->text().contains("pan.xn--ucy"));OpenList::Entry e; e.name=QStringLiteral("很长的中文软件名称用于检查缩放和省略显示.apk"); e.relativePath=e.name; e.size=12345678;
        auto tool=e; tool.name=QStringLiteral("中文工具脚本.sh"); tool.relativePath=tool.name;
        auto text=tool; text.name="README.txt"; text.relativePath=text.name;
        auto module=tool; module.name="module.zip"; module.relativePath=module.name;
        emit service.listingReady({e,tool,text,module},{});
        QTest::qWait(20); auto img=w.grab();if (!qEnvironmentVariable("OPENLIST_SCREENSHOT").isEmpty()) QVERIFY(img.save(qEnvironmentVariable("OPENLIST_SCREENSHOT")));w.close();}
};
int main(int argc,char **argv) {
    if(argc==2 && QByteArray(argv[1])=="--utf8-fixture") {
#ifdef Q_OS_WIN
        _setmode(_fileno(stdout),_O_BINARY);
#endif
        const QByteArray bytes=QStringLiteral("中文路径/软件/春秋.apk\n📌 模块安装完成\nOL_INSTALL_SUCCESS\n").toUtf8();
        for(char byte:bytes) { std::fwrite(&byte,1,1,stdout); std::fflush(stdout); QThread::msleep(3); }
        return 0;
    }
    qputenv("OPENLIST_DISABLE_LISTING_CACHE", "1");
    QApplication app(argc,argv); OpenListTests tests; return QTest::qExec(&tests,argc,argv);
}
#include "openlisttests.moc"
