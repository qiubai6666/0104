#include "passworddialog.h"
#include "uihelper.h"
#include "version.h"
#include "resourceextractor.h"
#include "integritychecker.h"
#include "startuppreparation.h"
#include "widgets/menu-widgets.h"
#include <QThread>
#include <QTemporaryDir>

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

// 只测试本地界面和资源；资源仅释放到显式的项目 TEMP，不连接设备、访问网络或执行工具。
class ReadabilityTests : public QObject
{
    Q_OBJECT

private slots:
    void embeddedToolsMatchSourceFiles();
    void isolatedStartupResourceExtraction();
    void measureStartupPreparation();
    void authorizationGatesBackgroundPreparation();
    void applicationNameUsesOrangeTools();
    void menuButtonsKeepOrderAndPresentation();
    void menuButtonsHandleEmptyList();
    void passwordDialogKeepsPresentation();
    void passwordAcceptsConfiguredDefault();
    void passwordPreparationKeepsDialog_data();
    void passwordPreparationKeepsDialog();
    void preparationCompletionRequiresPassword();
    void emptyPasswordDoesNotConsumeAttempt();
    void incorrectPasswordCanBeRetried();
    void threeIncorrectPasswordsRejectDialog();
    void keyboardPasswordSubmission_data();
    void keyboardPasswordSubmission();
    void cancelButtonStillRejectsDialog();
};

void ReadabilityTests::embeddedToolsMatchSourceFiles()
{
    // 先从构建目录向上定位项目，避免 Qt Test 在中文路径下的源码路径编码问题。
    QString manifestPath;
    QDir directory(QCoreApplication::applicationDirPath());
    do {
        if (directory.exists("OrangeTools.pro") && directory.exists("resources.qrc")) {
            manifestPath = directory.filePath("resources.qrc");
            break;
        }
    } while (directory.cdUp());
    if (manifestPath.isEmpty()) {
        manifestPath = QFINDTESTDATA("../resources.qrc");
    }
    QVERIFY2(!manifestPath.isEmpty(), "Cannot find resource manifest");
    QFile manifest(manifestPath);
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const QDir projectDirectory(QFileInfo(manifestPath).absolutePath());
    QXmlStreamReader xml(&manifest);
    int verifiedFiles = 0;

    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != QLatin1String("file")) {
            continue;
        }
        const QString relativePath = xml.readElementText();
        QFile source(projectDirectory.filePath(relativePath));
        QFile embedded(":/qiubai/" + relativePath);
        QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(source.fileName()));
        QVERIFY2(embedded.open(QIODevice::ReadOnly), qPrintable(embedded.fileName()));
        QCOMPARE(embedded.size(), source.size());
        QCOMPARE(QCryptographicHash::hash(embedded.readAll(), QCryptographicHash::Sha256),
                 QCryptographicHash::hash(source.readAll(), QCryptographicHash::Sha256));
        ++verifiedFiles;
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QVERIFY(verifiedFiles > 0);
    // Documentation stays in source / release licenses, not the extracted tool tree.
    for (const QString &relative : {QStringLiteral("bin/README.md"),
                                   QStringLiteral("bin/lpmake/LICENSE-AOSP.txt"),
                                   QStringLiteral("bin/7zip/License.txt")}) {
        QVERIFY2(!QFile::exists(":/qiubai/qiubai/" + relative), qPrintable(relative));
    }
    qInfo() << "Verified embedded resource files:" << verifiedFiles;
}

void ReadabilityTests::applicationNameUsesOrangeTools()
{
    QCOMPARE(QString::fromUtf8(APP_NAME), QStringLiteral("Orange Tools"));
}

void ReadabilityTests::authorizationGatesBackgroundPreparation()
{
    QTemporaryDir work(QDir::tempPath() + "/authorization-XXXXXX");
    QVERIFY(work.isValid());
    const QString marker = work.path() + "/released.txt";
    bool completed = false;
    auto prepare = [marker] {
        QThread::msleep(180);
        QFile file(marker);
        StartupPreparation::Result result;
        result.success = file.open(QIODevice::WriteOnly) && file.write("authorized") == 10;
        return result;
    };
    StartupPreparation::start(false, this, prepare, [&completed](const StartupPreparation::Result &) {
        completed = true;
    });
    QTest::qWait(220);
    QVERIFY(!completed);
    QVERIFY(!QFile::exists(marker));
    int heartbeats = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++heartbeats; });
    heartbeat.start();
    StartupPreparation::start(true, this, prepare, [&](const StartupPreparation::Result &result) {
        completed = result.success;
    });
    QVERIFY(!QFile::exists(marker));
    QTRY_VERIFY(completed);
    QVERIFY(QFile::exists(marker));
    QVERIFY2(heartbeats >= 5, "Resource preparation must keep the UI event loop running");
}

void ReadabilityTests::menuButtonsKeepOrderAndPresentation()
{
    QWidget panel;
    QVBoxLayout *layout = new QVBoxLayout(&panel);
    const QStringList labels = {"投屏", "提取IMG", "退出"};
    const QVector<QPushButton *> buttons = UIHelper::createMenuButtons(&panel, layout, labels);

    QCOMPARE(buttons.size(), labels.size());
    QCOMPARE(layout->count(), labels.size());
    for (int index = 0; index < buttons.size(); ++index) {
        QCOMPARE(buttons[index]->text(), labels[index]);
        QCOMPARE(buttons[index]->height(), int(UIHelper::MenuButtonHeight));
        QCOMPARE(buttons[index]->minimumWidth(), 120);
        QCOMPARE(buttons[index]->cursor().shape(), Qt::PointingHandCursor);
        QCOMPARE(buttons[index]->styleSheet(), UIHelper::getButtonStyle(index, labels.size()));
        QCOMPARE(layout->itemAt(index)->widget(), buttons[index]);
        QCOMPARE(buttons[index]->parentWidget(), &panel);
    }
}

void ReadabilityTests::menuButtonsHandleEmptyList()
{
    QWidget panel;
    QVBoxLayout *layout = new QVBoxLayout(&panel);
    QVERIFY(UIHelper::createMenuButtons(&panel, layout, {}).isEmpty());
    QCOMPARE(layout->count(), 0);
}

void ReadabilityTests::passwordDialogKeepsPresentation()
{
    PasswordDialog dialog;
    QCOMPARE(dialog.size(), QSize(300, 164));
    QCOMPARE(dialog.findChild<QLineEdit *>()->echoMode(), QLineEdit::Password);
    QVERIFY(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
    QVERIFY(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
}

void ReadabilityTests::passwordAcceptsConfiguredDefault()
{
    PasswordDialog dialog;
    QSignalSpy verified(&dialog, &PasswordDialog::passwordVerified);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.findChild<QLineEdit *>()->setText(DEFAULT_PASSWORD);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    QCOMPARE(verified.count(), 1);
    QCOMPARE(accepted.count(), 0);
    dialog.finishPreparation(true);
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
}

void ReadabilityTests::passwordPreparationKeepsDialog_data()
{
    QTest::addColumn<bool>("success");
    QTest::newRow("ready") << true;
    QTest::newRow("failed") << false;
}

void ReadabilityTests::passwordPreparationKeepsDialog()
{
    QFETCH(bool, success);
    PasswordDialog dialog;
    QSignalSpy verified(&dialog, &PasswordDialog::passwordVerified);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    bool completed = false;
    bool stayedVisible = false;
    int preparations = 0;
    int heartbeats = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++heartbeats; });
    connect(&dialog, &PasswordDialog::passwordVerified, &dialog, [&] {
        ++preparations;
        StartupPreparation::start(true, &dialog, [success] {
            QThread::msleep(180);
            StartupPreparation::Result result;
            result.success = success;
            return result;
        }, [&](const StartupPreparation::Result &result) {
            stayedVisible = dialog.isVisible();
            dialog.finishPreparation(result.success);
            completed = true;
        });
    });
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QLineEdit *input = dialog.findChild<QLineEdit *>();
    input->setText("wrong");
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(preparations, 0);
    input->setText(DEFAULT_PASSWORD);
    const QRect geometry = dialog.geometry();
    heartbeat.start();
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(verified.count(), 1);
    QCOMPARE(accepted.count(), 0);
    QCOMPARE(rejected.count(), 0);
    QVERIFY(dialog.isVisible());
    QCOMPARE(dialog.geometry(), geometry);
    QVERIFY(input->isReadOnly());
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
        QVERIFY(!button->isEnabled());
        button->click();
    }
    QTest::keyClick(&dialog, Qt::Key_Return);
    QTest::keyClick(&dialog, Qt::Key_Enter);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    QTest::keyClick(&dialog, Qt::Key_Escape);
    dialog.close();
    QCOMPARE(preparations, 1);
    QCOMPARE(rejected.count(), 0);
    QVERIFY(dialog.isVisible());
    for (QWidget *window : QApplication::topLevelWidgets()) {
        if (window != &dialog)
            QVERIFY(!window->isVisible());
    }
    QTRY_VERIFY(completed);
    QVERIFY(stayedVisible);
    QVERIFY2(heartbeats >= 5, "Password dialog must keep processing events during preparation");
    QVERIFY(!dialog.isVisible());
    QCOMPARE(accepted.count(), success ? 1 : 0);
    QCOMPARE(rejected.count(), success ? 0 : 1);
    dialog.finishPreparation(success);
    dialog.reject();
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    QCOMPARE(verified.count(), 1);
    QCOMPARE(accepted.count(), success ? 1 : 0);
    QCOMPARE(rejected.count(), success ? 0 : 1);
}

void ReadabilityTests::preparationCompletionRequiresPassword()
{
    PasswordDialog dialog;
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    dialog.finishPreparation(true);
    dialog.finishPreparation(false);
    QCOMPARE(accepted.count(), 0);
    QCOMPARE(rejected.count(), 0);
}

void ReadabilityTests::emptyPasswordDoesNotConsumeAttempt()
{
    PasswordDialog dialog;
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    for (int attempt = 0; attempt < 3; ++attempt) {
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    }
    QLineEdit *input = dialog.findChild<QLineEdit *>();
    input->setText("wrong");
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    bool foundRetryMessage = false;
    for (QLabel *label : dialog.findChildren<QLabel *>()) {
        foundRetryMessage |= label->text().contains("还有 2 次机会");
    }
    QVERIFY(foundRetryMessage);
    input->setText(DEFAULT_PASSWORD);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    dialog.finishPreparation(true);
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(rejected.count(), 0);
}

void ReadabilityTests::incorrectPasswordCanBeRetried()
{
    PasswordDialog dialog;
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QLineEdit *input = dialog.findChild<QLineEdit *>();
    input->setText("wrong");
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    QVERIFY(input->text().isEmpty());
    QCOMPARE(accepted.count(), 0);
    input->setText(DEFAULT_PASSWORD);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    dialog.finishPreparation(true);
    QCOMPARE(accepted.count(), 1);
}

void ReadabilityTests::threeIncorrectPasswordsRejectDialog()
{
    PasswordDialog dialog;
    QSignalSpy verified(&dialog, &PasswordDialog::passwordVerified);
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    QLineEdit *input = dialog.findChild<QLineEdit *>();
    for (int attempt = 0; attempt < 3; ++attempt) {
        input->setText("wrong");
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    }
    input->setText(DEFAULT_PASSWORD);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
    QCOMPARE(verified.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 1, 2500);
    QCOMPARE(dialog.result(), int(QDialog::Rejected));
}

void ReadabilityTests::keyboardPasswordSubmission_data()
{
    QTest::addColumn<int>("key");
    QTest::addColumn<bool>("emptyFirst");
    QTest::addColumn<bool>("exhaustAttempts");
    for (int key : {int(Qt::Key_Return), int(Qt::Key_Enter)}) {
        const QByteArray name = key == Qt::Key_Return ? "return" : "keypad-enter";
        QTest::newRow((name + "-retry").constData()) << key << false << false;
        QTest::newRow((name + "-empty-retry").constData()) << key << true << false;
        QTest::newRow((name + "-three-errors").constData()) << key << false << true;
    }
}

void ReadabilityTests::keyboardPasswordSubmission()
{
    QFETCH(int, key);
    QFETCH(bool, emptyFirst);
    QFETCH(bool, exhaustAttempts);
    PasswordDialog dialog;
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    QLineEdit *input = dialog.findChild<QLineEdit *>();
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    dialog.activateWindow();
    input->setFocus();
    QTRY_VERIFY(input->hasFocus());

    if (emptyFirst) {
        for (int attempt = 0; attempt < 3; ++attempt) {
            QTest::keyClick(input, Qt::Key(key));
            QCOMPARE(rejected.count(), 0);
            QVERIFY(dialog.isVisible());
        }
    }
    for (int attempt = 0; attempt < (exhaustAttempts ? 3 : 2); ++attempt) {
        input->setText("wrong");
        QTest::keyClick(input, Qt::Key(key));
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(rejected.count(), 0);
        QVERIFY(dialog.isVisible());
        if (attempt < 2) {
            QVERIFY(input->text().isEmpty());
            QVERIFY(input->hasFocus());
            bool foundRetryMessage = false;
            for (QLabel *label : dialog.findChildren<QLabel *>()) {
                foundRetryMessage |= label->text().contains(
                    QString("还有 %1 次机会").arg(2 - attempt));
            }
            QVERIFY(foundRetryMessage);
        }
    }
    if (exhaustAttempts) {
        QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 1, 2500);
        QVERIFY(!dialog.isVisible());
    } else {
        input->setText(DEFAULT_PASSWORD);
        QTest::keyClick(input, Qt::Key(key));
        dialog.finishPreparation(true);
        QCOMPARE(accepted.count(), 1);
        QCOMPARE(rejected.count(), 0);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }
}

void ReadabilityTests::cancelButtonStillRejectsDialog()
{
    PasswordDialog dialog;
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("取消")) {
            button->click();
            QCOMPARE(rejected.count(), 1);
            return;
        }
    }
    QFAIL("Cannot find cancel button");
}
void ReadabilityTests::isolatedStartupResourceExtraction()
{
    const auto integrity = IntegrityChecker::verifyIntegrity();
    QVERIFY2(integrity.success, qPrintable(integrity.errorMessage));
    const QString root = QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("TEMP")));
    QVERIFY2(!root.isEmpty() && root.contains("/TEMP/", Qt::CaseInsensitive), "Set TEMP to a private project TEMP subdirectory");
    QTemporaryDir work(root + "/startup-XXXXXX");
    QVERIFY(work.isValid());
    const QString target = work.path() + "/resources";
    QVERIFY(ResourceExtractor::extractResources(target, work.path() + "/Neil.jpg"));
    for (const QString &name : IntegrityChecker::getCriticalFiles()) {
        QFile extracted(target + "/" + name);
        QFile embedded(":/qiubai/qiubai/" + name);
        QVERIFY(extracted.open(QIODevice::ReadOnly));
        QVERIFY(embedded.open(QIODevice::ReadOnly));
        QCOMPARE(QCryptographicHash::hash(extracted.readAll(), QCryptographicHash::Sha256),
                 QCryptographicHash::hash(embedded.readAll(), QCryptographicHash::Sha256));
    }
}

void ReadabilityTests::measureStartupPreparation()
{
    if (!qEnvironmentVariableIsSet("ORANGE_MEASURE_STARTUP"))
        QSKIP("Set ORANGE_MEASURE_STARTUP to run the startup measurements.");
#ifndef Q_OS_WIN
    QSKIP("The locked-file sample requires Windows sharing rules.");
#else
    const QString root = QDir::fromNativeSeparators(QDir::tempPath());
    QVERIFY2(root.contains("/TEMP/", Qt::CaseInsensitive), "Use a private project TEMP subdirectory.");
    QTemporaryDir work(root + "/startup-bench-XXXXXX");
    QVERIFY(work.isValid());
    QHash<QString, qint64> resourceBytes;
    QDirIterator files(":/qiubai/qiubai", QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QFileInfo resource = files.nextFileInfo();
        resourceBytes.insert(resource.filePath(), resource.size());
    }
    const auto groupBytes = [&resourceBytes](std::initializer_list<const char *> names) {
        qint64 total = 0;
        for (const char *name : names)
            total += resourceBytes.value(QStringLiteral(":/qiubai/qiubai/") + QString::fromLatin1(name));
        return total;
    };
    qint64 total = 0;
    for (const qint64 size : resourceBytes) total += size;
    qInfo() << "startup resource bytes" << total
            << "scrcpy and its bundled libraries" << groupBytes({"scrcpy.exe", "scrcpy-server",
                "avcodec-62.dll", "avformat-62.dll", "avutil-60.dll", "swresample-6.dll", "SDL3.dll"})
            << "7zip" << groupBytes({"bin/7zip/7z.exe", "bin/7zip/7z.dll"});

    class MeasuredBall final : public FloatingBall {
    public:
        qint64 firstPaint = -1;
        const QElapsedTimer *startTime = nullptr;
        void paintEvent(QPaintEvent *event) override {
            FloatingBall::paintEvent(event);
            if (firstPaint < 0) firstPaint = startTime->nsecsElapsed();
        }
    };
    for (const QString &scenario : {QStringLiteral("cold"), QStringLiteral("locked-identical"),
                                    QStringLiteral("changed")}) {
        for (int sample = 0; sample < 5; ++sample) {
            QTemporaryDir fixture(work.path() + "/sample-XXXXXX");
            QVERIFY(fixture.isValid());
            const QString target = fixture.filePath("qiubai");
            const QString image = fixture.filePath("Neil.jpg");
            if (scenario != "cold") QVERIFY(ResourceExtractor::extractResources(target, image));
            HANDLE locked = INVALID_HANDLE_VALUE;
            if (scenario == "locked-identical") {
                const auto path = QDir::toNativeSeparators(target + "/adb.exe");
                locked = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                     FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                QVERIFY(locked != INVALID_HANDLE_VALUE);
            } else if (scenario == "changed") {
                QFile modified(target + "/source.properties");
                QVERIFY(modified.open(QIODevice::WriteOnly));
                QCOMPARE(modified.write("changed"), qint64(7));
            }
            const auto releaseLock = qScopeGuard([&] {
                if (locked != INVALID_HANDLE_VALUE) CloseHandle(locked);
            });

            QElapsedTimer authorization;
            qint64 extractionStart = 0;
            qint64 extractionEnd = 0;
            PasswordDialog dialog;
            bool prepared = false;
            bool success = false;
            connect(&dialog, &PasswordDialog::passwordVerified, &dialog, [&] {
                authorization.start();
                StartupPreparation::start(true, &dialog, [&] {
                    extractionStart = authorization.nsecsElapsed();
                    StartupPreparation::Result result;
                    result.success = ResourceExtractor::extractResources(target, image, &result.failedFiles);
                    extractionEnd = authorization.nsecsElapsed();
                    return result;
                }, [&](const StartupPreparation::Result &result) {
                    success = result.success;
                    prepared = true;
                    dialog.finishPreparation(success);
                });
            });
            dialog.show();
            dialog.findChild<QLineEdit *>()->setText(DEFAULT_PASSWORD);
            QVERIFY(QMetaObject::invokeMethod(&dialog, "onOkClicked", Qt::DirectConnection));
            // Wait in a nested event loop without QTRY's fixed polling delay on the measured path.
            if (!prepared) {
                QEventLoop loop;
                connect(&dialog, &QDialog::finished, &loop, &QEventLoop::quit);
                QTimer::singleShot(15000, &loop, &QEventLoop::quit);
                loop.exec();
            }
            QVERIFY(prepared && success);
            MeasuredBall ball;
            ball.startTime = &authorization;
            bool activated = false;
            ball.activated = [&] { activated = true; };
            ball.show();
            QTRY_VERIFY_WITH_TIMEOUT(ball.firstPaint >= 0, 5000);
            QTest::mouseClick(&ball, Qt::LeftButton);
            QVERIFY(activated);
            qInfo() << "startup" << scenario << sample + 1
                    << "worker-wait-ms" << extractionStart / 1e6
                    << "extraction-ms" << (extractionEnd - extractionStart) / 1e6
                    << "authorization-to-paint-ms" << ball.firstPaint / 1e6;
        }
    }
#endif
}
QTEST_MAIN(ReadabilityTests)
#include "readabilitytests.moc"
