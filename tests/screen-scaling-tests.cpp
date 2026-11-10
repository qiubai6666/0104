#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QLineEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QWindow>
#include <private/qhighdpiscaling_p.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include "apptheme.h"
#include "passworddialog.h"
#include "screen-scaling.h"

namespace {
QHash<QByteArray, QByteArray> inheritedEnvironment;

bool isDynamicChild()
{
    return qEnvironmentVariableIsSet("ORANGE_SCALING_DYNAMIC_CHILD");
}

void settleWindows()
{
    QCoreApplication::processEvents();
    QTest::qWait(30);
    QCoreApplication::processEvents();
}

bool closeGeometry(const QRect &actual, const QRect &expected)
{
    return qAbs(actual.x() - expected.x()) <= 1 && qAbs(actual.y() - expected.y()) <= 1
        && qAbs(actual.width() - expected.width()) <= 1
        && qAbs(actual.height() - expected.height()) <= 1;
}

bool closeSize(const QSize &actual, const QSize &expected)
{
    return qAbs(actual.width() - expected.width()) <= 1
        && qAbs(actual.height() - expected.height()) <= 1;
}
}

class ScreenScalingTests final : public QObject
{
    Q_OBJECT

private slots:
    void factorForSize_data()
    {
        QTest::addColumn<QSize>("physicalSize");
        QTest::addColumn<qreal>("expected");
        QTest::newRow("1366x768") << QSize(1366, 768) << qreal(768.0 / 864.0);
        QTest::newRow("1536x864") << QSize(1536, 864) << qreal(1);
        QTest::newRow("1920x1080") << QSize(1920, 1080) << qreal(1.25);
        QTest::newRow("2560x1440") << QSize(2560, 1440) << qreal(5.0 / 3.0);
        QTest::newRow("3840x2160") << QSize(3840, 2160) << qreal(2.5);
        QTest::newRow("portrait") << QSize(1080, 1920) << qreal(1080.0 / 1536.0);
        QTest::newRow("ultrawide") << QSize(3440, 1440) << qreal(5.0 / 3.0);
        QTest::newRow("empty") << QSize(0, 0) << qreal(1);
        QTest::newRow("zero-width") << QSize(0, 1080) << qreal(1);
        QTest::newRow("zero-height") << QSize(1920, 0) << qreal(1);
        QTest::newRow("negative") << QSize(-1920, 1080) << qreal(1);
    }

    void factorForSize()
    {
        QFETCH(QSize, physicalSize);
        QFETCH(qreal, expected);
        QVERIFY(qAbs(ScreenScaling::factorForSize(physicalSize) - expected) < 0.000001);
    }

    void installedScaleMatchesPhysicalResolution()
    {
        if (isDynamicChild()) QSKIP("The child intentionally excludes the live controller.");
        for (auto it = inheritedEnvironment.cbegin(); it != inheritedEnvironment.cend(); ++it) {
            QCOMPARE(qgetenv(it.key().constData()), it.value());
            QCOMPARE(qEnvironmentVariableIsSet(it.key().constData()), !it.value().isNull());
        }
        QCOMPARE(QFontInfo(QFont(QStringLiteral("Microsoft YaHei UI"), 12)).pixelSize(), 16);
        QVERIFY(!QGuiApplication::screens().isEmpty());
        for (QScreen *screen : QGuiApplication::screens()) {
            QVERIFY(screen->handle());
            const QSize physicalSize = screen->handle()->geometry().size();
            const qreal expected = ScreenScaling::factorForSize(physicalSize);
            QVERIFY(qAbs(QHighDpiScaling::factor(screen) - expected) < 0.000001);
            QVERIFY(qAbs(screen->devicePixelRatio() - expected) < 0.000001);
            QVERIFY(qAbs(screen->logicalDotsPerInch() - 96) < 0.01);
            const QSize reconstructed = screen->geometry().size() * screen->devicePixelRatio();
            QVERIFY(qAbs(reconstructed.width() - physicalSize.width()) <= 1);
            QVERIFY(qAbs(reconstructed.height() - physicalSize.height()) <= 1);
        }
        // Reinstalling must preserve factors and avoid creating another controller.
        const auto controllerCount = qApp->findChildren<QObject *>(QString(), Qt::FindDirectChildrenOnly).size();
        ScreenScaling::install(*qApp);
        QCOMPARE(qApp->findChildren<QObject *>(QString(), Qt::FindDirectChildrenOnly).size(), controllerCount);
        QTest::qWait(80);
        for (QScreen *screen : QGuiApplication::screens())
            QVERIFY(qAbs(QHighDpiScaling::factor(screen)
                - ScreenScaling::factorForSize(screen->handle()->geometry().size())) < 0.000001);
    }

    void scalingPreservesOriginalLayoutInSubprocess()
    {
        if (isDynamicChild()) QSKIP("Only the parent launches a subprocess.");
        QProcess child;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("ORANGE_SCALING_DYNAMIC_CHILD", "1");
        // Startup must ignore inherited DPI overrides as well as Windows scaling.
        environment.insert("QT_FONT_DPI", "192");
        environment.insert("QT_ENABLE_HIGHDPI_SCALING", "0");
        environment.insert("QT_USE_PHYSICAL_DPI", "1");
        environment.insert("QT_SCALE_FACTOR", "2.25");
        environment.insert("QT_SCREEN_SCALE_FACTORS", "9");
        environment.insert("QT_SCALE_FACTOR_ROUNDING_POLICY", "Round");
        child.setProcessEnvironment(environment);
        child.setProcessChannelMode(QProcess::MergedChannels);
        QTemporaryDir logDirectory;
        QVERIFY(logDirectory.isValid());
        const QString childLog = logDirectory.filePath(QStringLiteral("scaling-child.log"));
        child.start(QCoreApplication::applicationFilePath(),
                    {"dynamicScalingPreservesOriginalLayout", "-o", childLog + ",txt"});
        QVERIFY(child.waitForStarted());
        QVERIFY(child.waitForFinished(30000));
        QFile logFile(childLog);
        QVERIFY(logFile.open(QIODevice::ReadOnly));
        const QByteArray output = logFile.readAll() + child.readAll();
        QVERIFY2(child.exitStatus() == QProcess::NormalExit, output.constData());
        QVERIFY2(child.exitCode() == 0, output.constData());
    }

    void dynamicScalingPreservesOriginalLayout()
    {
        if (!isDynamicChild()) QSKIP("The isolated child exercises manual screen factors.");
        QScreen *screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        const qreal originalFactor = QHighDpiScaling::factor(screen);
        const auto restore = qScopeGuard([screen, originalFactor] {
            ScreenScaling::applyFactor(screen, originalFactor);
        });
        ScreenScaling::applyFactor(screen, 1);
        PasswordDialog dialog;
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        settleWindows();
        QCOMPARE(dialog.size(), QSize(300, 164));
        auto *input = dialog.findChild<QLineEdit *>();
        QVERIFY(input);
        QPushButton *cancel = nullptr;
        for (auto *button : dialog.findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("取消")) cancel = button;
        QVERIFY(cancel);
        const auto children = dialog.findChildren<QWidget *>();
        QHash<QWidget *, QRect> originalGeometry;
        for (QWidget *child : children) originalGeometry.insert(child, child->geometry());
        const QFont pointFont(QStringLiteral("Microsoft YaHei UI"), 12);
        const qreal baselineAdvance = QFontMetricsF(pointFont).horizontalAdvance(QStringLiteral("Screen scale 文字"));
        const int baselineFontPixels = QFontInfo(pointFont).pixelSize();
        const QSize designSize(300, 164);
        const QList<qreal> factors = {
            ScreenScaling::factorForSize(QSize(1366, 768)), 1,
            ScreenScaling::factorForSize(QSize(1920, 1080)), 1.5,
            ScreenScaling::factorForSize(QSize(2560, 1440)),
            ScreenScaling::factorForSize(QSize(3840, 2160)), 1,
            ScreenScaling::factorForSize(QSize(1366, 768)), 2.5, 1};
        for (qreal factor : factors) {
            ScreenScaling::applyFactor(screen, factor);
            settleWindows();
            QVERIFY2(qAbs(dialog.devicePixelRatioF() - factor) < 0.000001,
                     qPrintable(QStringLiteral("Expected factor %1; widget DPR %2; window DPR %3; screen DPR %4; internal factor %5")
                         .arg(factor).arg(dialog.devicePixelRatioF()).arg(dialog.windowHandle()->devicePixelRatio())
                         .arg(screen->devicePixelRatio()).arg(QHighDpiScaling::factor(screen))));
            QVERIFY(qAbs(dialog.width() - designSize.width()) <= 1);
            QVERIFY(qAbs(dialog.height() - designSize.height()) <= 1);
            QCOMPARE(dialog.minimumSize(), designSize);
            QCOMPARE(dialog.maximumSize(), designSize);
            for (QWidget *child : children)
                QVERIFY2(closeGeometry(child->geometry(), originalGeometry.value(child)),
                         qPrintable(QStringLiteral("Geometry drift in %1 at scale %2")
                             .arg(child->metaObject()->className()).arg(factor)));
            const auto buttons = dialog.findChildren<QPushButton *>();
            for (QPushButton *button : buttons) {
                const QRect bounds(button->mapTo(&dialog, QPoint()), button->size());
                QVERIFY(dialog.rect().contains(bounds));
                for (QPushButton *other : buttons) {
                    if (other == button) continue;
                    QVERIFY(!bounds.intersects(QRect(other->mapTo(&dialog, QPoint()), other->size())));
                }
            }
            QCOMPARE(QFontInfo(pointFont).pixelSize(), baselineFontPixels);
            QVERIFY(qAbs(QFontMetricsF(pointFont).horizontalAdvance(QStringLiteral("Screen scale 文字"))
                         - baselineAdvance) < 0.01);
            const QPixmap snapshot = dialog.grab();
            QVERIFY(qAbs(snapshot.width() - qRound(dialog.width() * factor)) <= 1);
            QVERIFY(qAbs(snapshot.height() - qRound(dialog.height() * factor)) <= 1);
            QVERIFY(qAbs(snapshot.devicePixelRatioF() - factor) < 0.000001);
            // Measured before resolution scaling: 300x164 at 125% on 1080p.
            if (qFuzzyCompare(factor, ScreenScaling::factorForSize(QSize(1920, 1080))))
                QCOMPARE(snapshot.size(), QSize(375, 205));
            cancel->setFocus();
            QTest::mouseClick(dialog.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                              input->mapTo(&dialog, input->rect().center()));
            QVERIFY(input->hasFocus());
            QSignalSpy pressed(cancel, &QPushButton::pressed);
            QTest::mousePress(dialog.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                             cancel->mapTo(&dialog, cancel->rect().center()));
            QCOMPARE(pressed.size(), 1);
            // Release away from the button so the real cancel handler stays untouched.
            QTest::mouseRelease(dialog.windowHandle(), Qt::LeftButton, Qt::NoModifier, QPoint(3, 3));
            QVERIFY(dialog.isVisible());
            const QString snapshotDirectory = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
            if (!snapshotDirectory.isEmpty())
                QVERIFY(snapshot.save(QDir(snapshotDirectory).filePath(
                    QStringLiteral("password-scale-%1.png").arg(qRound(factor * 1000)))));
        }
        QSignalSpy rejected(&dialog, &QDialog::rejected);
        QTest::mouseClick(dialog.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                          cancel->mapTo(&dialog, cancel->rect().center()));
        QCOMPARE(rejected.size(), 1);
        QVERIFY(!dialog.isVisible());

        QWidget window;
        window.resize(320, 180);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QSize normalSize = window.size();
        window.hide();
        ScreenScaling::applyFactor(screen, 1.5);
        settleWindows();
        QVERIFY(!window.isVisible());
        QVERIFY(qAbs(window.devicePixelRatioF() - 1.5) < 0.000001);
        QVERIFY(qAbs(window.width() - normalSize.width()) <= 1);
        QVERIFY(qAbs(window.height() - normalSize.height()) <= 1);
        window.showMinimized();
        QTRY_VERIFY(window.isMinimized());
        ScreenScaling::applyFactor(screen, 2);
        settleWindows();
        QVERIFY(window.isMinimized());
        QVERIFY(qAbs(window.devicePixelRatioF() - 2) < 0.000001);
        window.showNormal();
        QTRY_VERIFY(!window.isMinimized());
        settleWindows();
        QVERIFY(qAbs(window.width() - normalSize.width()) <= 1);
        QVERIFY(qAbs(window.height() - normalSize.height()) <= 1);
        window.showMaximized();
        QTRY_VERIFY(window.isMaximized());
        settleWindows();
        ScreenScaling::applyFactor(screen, 768.0 / 1080.0);
        settleWindows();
        QVERIFY(window.isMaximized());
        QVERIFY(qAbs(window.devicePixelRatioF() - 768.0 / 1080.0) < 0.000001);
        QVERIFY(closeSize(window.size(), window.windowHandle()->size()));
        QVERIFY(closeSize(window.grab().size(), window.windowHandle()->handle()->geometry().size()));
        ScreenScaling::applyFactor(screen, 1);
        settleWindows();
        QVERIFY(window.isMaximized());
        QVERIFY(closeSize(window.size(), window.windowHandle()->size()));
        QVERIFY(closeSize(window.grab().size(), window.windowHandle()->handle()->geometry().size()));
        window.hide();
        ScreenScaling::applyFactor(screen, 1.5);
        settleWindows();
        QVERIFY(!window.isVisible());
        QVERIFY(window.isMaximized());
        window.show();
        settleWindows();
        QVERIFY(window.isMaximized());
        QVERIFY(closeSize(window.size(), window.windowHandle()->size()));
        ScreenScaling::applyFactor(screen, 1);
        settleWindows();
        window.showNormal();
        settleWindows();
        QVERIFY2(qAbs(window.width() - normalSize.width()) <= 1,
                 qPrintable(QStringLiteral("Restored width %1 instead of %2; normal geometry %3x%4")
                     .arg(window.width()).arg(normalSize.width()).arg(window.normalGeometry().width())
                     .arg(window.normalGeometry().height())));
        QVERIFY2(qAbs(window.height() - normalSize.height()) <= 1,
                 qPrintable(QStringLiteral("Restored height %1 instead of %2")
                     .arg(window.height()).arg(normalSize.height())));
        window.showFullScreen();
        QTRY_VERIFY(window.isFullScreen());
        settleWindows();
        for (qreal factor : {768.0 / 1080.0, 1.5, 1.0}) {
            ScreenScaling::applyFactor(screen, factor);
            settleWindows();
            QVERIFY(window.isFullScreen());
            QVERIFY(qAbs(window.devicePixelRatioF() - factor) < 0.000001);
            QVERIFY(closeSize(window.size(), window.windowHandle()->size()));
            QVERIFY(closeSize(window.grab().size(), window.windowHandle()->handle()->geometry().size()));
        }
        window.hide();
        ScreenScaling::applyFactor(screen, 1.5);
        settleWindows();
        QVERIFY(!window.isVisible());
        QVERIFY(window.isFullScreen());
        window.show();
        settleWindows();
        QVERIFY(window.isFullScreen());
        QVERIFY(closeSize(window.size(), window.windowHandle()->size()));
        ScreenScaling::applyFactor(screen, 1);
        settleWindows();
        window.showNormal();
        settleWindows();
        QVERIFY(closeSize(window.size(), normalSize));
    }
};

int main(int argc, char **argv)
{
    for (const auto *name : {"QT_FONT_DPI", "QT_SCALE_FACTOR", "QT_SCREEN_SCALE_FACTORS",
                             "QT_SCALE_FACTOR_ROUNDING_POLICY", "QT_USE_PHYSICAL_DPI",
                             "QT_ENABLE_HIGHDPI_SCALING"})
        inheritedEnvironment.insert(name, qgetenv(name));
    ScreenScaling::prepare();
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    if (!isDynamicChild()) ScreenScaling::install(application);
    applyLightAppearance(application);
    ScreenScalingTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "screen-scaling-tests.moc"
