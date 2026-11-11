#include <QtTest>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include "scaled-window-content.h"

class ScaledWindowDialogTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("OrangeToolsTests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QDir::tempPath() + QStringLiteral("/settings"));
    }

    void ownedDialogStaysNative_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("custom-dialog") << 0;
        QTest::newRow("message-box") << 1;
        QTest::newRow("file-dialog") << 2;
    }

    void ownedDialogStaysNative()
    {
        QFETCH(int, kind);
        QWidget host;
        ScaledWindowContent view(&host, 0.90);
        auto *page = new QWidget(view.content());
        auto *layout = new QVBoxLayout(view.content());
        layout->addWidget(page);
        view.content()->setFixedSize(320, 180);
        view.resizeContent(view.content()->size());
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        QPointer<QDialog> dialog;
        if (kind == 0) dialog = new QDialog(page);
        else if (kind == 1)
            dialog = new QMessageBox(QMessageBox::Warning, QStringLiteral("Device changed"),
                QStringLiteral("Review the connected device before continuing."), QMessageBox::Ok, page);
        else {
            auto *picker = new QFileDialog(page);
            picker->setOption(QFileDialog::DontUseNativeDialog);
            dialog = picker;
        }
        // Callers may replace the flags after construction, as UIHelper does.
        dialog->setWindowFlags(Qt::Dialog | Qt::WindowStaysOnTopHint);
        dialog->setWindowModality(Qt::ApplicationModal);
        dialog->setMinimumSize(500, 360);
        dialog->move(host.screen()->availableGeometry().center() - QPoint(250, 180));
        dialog->show();
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        QCOMPARE(dialog->parentWidget(), &host);
        QVERIFY(!dialog->graphicsProxyWidget());
        QVERIFY(!dialog->testAttribute(Qt::WA_DontShowOnScreen));
        if (kind != 1) {
            QVERIFY(dialog->width() > host.width());
            QVERIFY(dialog->height() > host.height());
        }
        QCOMPARE(QApplication::activeModalWidget(), dialog.data());
        QVERIFY(dialog->windowHandle());
        QCOMPARE(dialog->windowHandle()->transientParent(), host.windowHandle());
        delete dialog.data();
        QVERIFY(dialog.isNull());
        QVERIFY(!QApplication::activeModalWidget());
        QVERIFY(host.isVisible());
    }

    void dialogExecKeepsNativeSurface()
    {
        QWidget host;
        ScaledWindowContent view(&host, 0.95);
        view.content()->setFixedSize(320, 180);
        view.resizeContent(view.content()->size());
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QDialog dialog(view.content());
        dialog.setMinimumSize(500, 360);
        bool exposed = false;
        bool native = false;
        QTimer::singleShot(0, &dialog, [&] {
            exposed = QTest::qWaitForWindowExposed(&dialog);
            native = !dialog.graphicsProxyWidget()
                && !dialog.testAttribute(Qt::WA_DontShowOnScreen);
            dialog.accept();
        });
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QVERIFY(exposed);
        QVERIFY(native);
        QVERIFY(!QApplication::activeModalWidget());
    }

    void hostOwnsNativeDialogLifetime()
    {
        auto *host = new QWidget;
        auto *view = new ScaledWindowContent(host, 0.90);
        view->content()->setFixedSize(320, 180);
        view->resizeContent(view->content()->size());
        QPointer<QDialog> dialog(new QDialog(view->content()));
        QPointer<QDialog> nested(new QDialog(dialog));
        QCOMPARE(dialog->parentWidget(), host);
        QCOMPARE(nested->parentWidget(), dialog.data());
        host->show();
        QVERIFY(QTest::qWaitForWindowExposed(host));
        dialog->show();
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        nested->show();
        QVERIFY(QTest::qWaitForWindowExposed(nested));
        QVERIFY(!dialog->graphicsProxyWidget());
        QVERIFY(!nested->graphicsProxyWidget());
        QCOMPARE(nested->windowHandle()->transientParent(), dialog->windowHandle());
        delete host;
        QVERIFY(dialog.isNull());
        QVERIFY(nested.isNull());
    }
};

QTEST_MAIN(ScaledWindowDialogTests)
#include "scaled-window-dialog-tests.moc"
