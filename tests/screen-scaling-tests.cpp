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
#include <qpa/qwindowsysteminterface.h>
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

class TestScreen final : public QPlatformScreen
{
public:
    explicit TestScreen(QPlatformScreen *source)
        : m_geometry(source->geometry().topLeft(), source->geometry().size() * 2),
          m_dpi(source->logicalDpi()) {}
    QRect geometry() const override { return m_geometry; }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_RGB32; }
    QDpi logicalDpi() const override { return m_dpi; }
    QString name() const override { return QStringLiteral("OrangeScalingTestScreen"); }
private:
    QRect m_geometry;
    QDpi m_dpi;
};

void sendScreenChange(QWindow *window, QScreen *screen)
{
    // Match Windows' equal-DPI monitor transition: the screen changes while
    // the native client keeps its size, followed by a geometry notification.
    QWindowSystemInterface::handleWindowScreenChanged<QWindowSystemInterface::SynchronousDelivery>(window, screen);
    QWindowSystemInterface::handleGeometryChange<QWindowSystemInterface::SynchronousDelivery>(
        window, window->handle()->geometry());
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

    void crossScreenScalingPreservesClientSize_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("resizable-widget") << 0;
        QTest::newRow("fixed-widget") << 1;
        QTest::newRow("hidden-widget") << 2;
        QTest::newRow("native-qwindow") << 3;
    }

    void crossScreenScalingPreservesClientSize()
    {
        QFETCH(int, kind);
        if (isDynamicChild()) QSKIP("Cross-screen tests require the live controller.");
        QScreen *source = QGuiApplication::primaryScreen();
        QVERIFY(source && source->handle());
        auto *platformScreen = new TestScreen(source->handle());
        QWindowSystemInterface::handleScreenAdded(platformScreen);
        QPointer<QScreen> target = platformScreen->screen();
        const auto removeScreen = qScopeGuard([&] {
            if (target) QWindowSystemInterface::handleScreenRemoved(target->handle());
        });
        QVERIFY(target);
        settleWindows();
        QVERIFY(qAbs(target->devicePixelRatio() - 2 * source->devicePixelRatio()) < 0.000001);

        QWidget widget;
        QWindow native;
        const QSize designSize(320, 180);
        if (kind == 1) widget.setFixedSize(designSize);
        else widget.resize(designSize);
        native.resize(designSize);
        if (kind == 3) native.show();
        else widget.show();
        QWindow *window = kind == 3 ? &native : widget.windowHandle();
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        if (kind == 2) widget.hide();
        settleWindows();
        const QSize baseline = kind == 3 ? window->size() : widget.size();
        const auto verifySize = [&](QScreen *expectedScreen, const QSize &expectedSize) {
            QCOMPARE(window->screen(), expectedScreen);
            QVERIFY(closeSize(window->size(), expectedSize));
            if (kind != 3) QVERIFY(closeSize(widget.size(), expectedSize));
            QVERIFY(closeSize(window->handle()->geometry().size(),
                              expectedSize * expectedScreen->devicePixelRatio()));
            QCOMPARE(window->isVisible(), kind != 2);
        };
        verifySize(source, baseline);
        for (int round = 0; round < 3; ++round) {
            sendScreenChange(window, target);
            settleWindows();
            verifySize(target, baseline);
            sendScreenChange(window, source);
            settleWindows();
            verifySize(source, baseline);
        }
        // Multiple monitor messages before the deferred correction must retain
        // the first logical size rather than accumulating native rounding.
        sendScreenChange(window, target);
        sendScreenChange(window, source);
        settleWindows();
        verifySize(source, baseline);

        if (kind == 0 || kind == 3) {
            const QSize resized(360, 200);
            if (kind == 3) native.resize(resized);
            else widget.resize(resized);
            settleWindows();
            sendScreenChange(window, target);
            settleWindows();
            verifySize(target, resized);
            sendScreenChange(window, source);
            settleWindows();
            verifySize(source, resized);
        }
        if (kind == 1) {
            QCOMPARE(widget.minimumSize(), designSize);
            QCOMPARE(widget.maximumSize(), designSize);
        }
    }

    void pendingScreenChangeSurvivesDestruction()
    {
        if (isDynamicChild()) QSKIP("Cross-screen tests require the live controller.");
        QScreen *source = QGuiApplication::primaryScreen();
        QVERIFY(source && source->handle());
        auto *platformScreen = new TestScreen(source->handle());
        QWindowSystemInterface::handleScreenAdded(platformScreen);
        QPointer<QScreen> target = platformScreen->screen();
        const auto removeScreen = qScopeGuard([&] {
            if (target) QWindowSystemInterface::handleScreenRemoved(target->handle());
        });
        settleWindows();
        auto *deleted = new QWidget;
        deleted->resize(320, 180);
        deleted->show();
        QVERIFY(QTest::qWaitForWindowExposed(deleted));
        sendScreenChange(deleted->windowHandle(), target);
        delete deleted;
        settleWindows();

        QWidget remaining;
        remaining.resize(320, 180);
        remaining.show();
        QVERIFY(QTest::qWaitForWindowExposed(&remaining));
        const QSize baseline = remaining.size();
        sendScreenChange(remaining.windowHandle(), target);
        QWindowSystemInterface::handleScreenRemoved(target->handle());
        settleWindows();
        QCOMPARE(remaining.windowHandle()->screen(), source);
        QVERIFY(closeSize(remaining.size(), baseline));
        QVERIFY(closeSize(remaining.windowHandle()->handle()->geometry().size(),
                          baseline * source->devicePixelRatio()));
    }

    void crossScreenStateRestore_data()
    {
        QTest::addColumn<int>("state");
        QTest::newRow("maximized") << int(Qt::WindowMaximized);
        QTest::newRow("minimized") << int(Qt::WindowMinimized);
    }

    void crossScreenStateRestore()
    {
        QFETCH(int, state);
        if (isDynamicChild()) QSKIP("Cross-screen tests require the live controller.");
        QScreen *source = QGuiApplication::primaryScreen();
        QVERIFY(source && source->handle());
        auto *platformScreen = new TestScreen(source->handle());
        QWindowSystemInterface::handleScreenAdded(platformScreen);
        QPointer<QScreen> target = platformScreen->screen();
        const auto removeScreen = qScopeGuard([&] {
            if (target) QWindowSystemInterface::handleScreenRemoved(target->handle());
        });
        settleWindows();
        QWidget widget;
        widget.resize(320, 180);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        const QSize baseline = widget.size();
        widget.setWindowState(Qt::WindowStates(state));
        settleWindows();
        sendScreenChange(widget.windowHandle(), target);
        settleWindows();
        QCOMPARE(widget.windowState(), Qt::WindowStates(state));
        sendScreenChange(widget.windowHandle(), source);
        settleWindows();
        QCOMPARE(widget.windowState(), Qt::WindowStates(state));
        widget.showNormal();
        settleWindows();
        QVERIFY2(closeSize(widget.size(), baseline),
                 qPrintable(QStringLiteral("Restored %1x%2, expected %3x%4; normal %5x%6; screen %7; DPR %8")
                     .arg(widget.width()).arg(widget.height()).arg(baseline.width()).arg(baseline.height())
                     .arg(widget.normalGeometry().width()).arg(widget.normalGeometry().height())
                     .arg(widget.screen()->name()).arg(widget.devicePixelRatioF())));
        QVERIFY(closeSize(widget.windowHandle()->handle()->geometry().size(),
                          baseline * source->devicePixelRatio()));
    }

    void fullScreenAcrossNativeScreens()
    {
        if (isDynamicChild()) QSKIP("Cross-screen tests require the live controller.");
        const auto screens = QGuiApplication::screens();
        if (screens.size() < 2) QSKIP("Full-screen migration requires two native monitors.");
        // Windows full screen uses HMONITOR bounds, which a synthetic QScreen
        // cannot replace. Keep this integration test on native monitors.
        QScreen *source = QGuiApplication::primaryScreen();
        QScreen *target = screens.at(0) == source ? screens.at(1) : screens.at(0);
        QWidget widget;
        widget.resize(320, 180);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        const QSize baseline = widget.size();
        widget.showFullScreen();
        settleWindows();
        QVERIFY(widget.isFullScreen());
        for (QScreen *screen : {target, source}) {
            widget.windowHandle()->setScreen(screen);
            widget.windowHandle()->setGeometry(screen->geometry());
            settleWindows();
            QCOMPARE(widget.screen(), screen);
            QVERIFY(widget.isFullScreen());
            QVERIFY(closeSize(widget.windowHandle()->handle()->geometry().size(),
                              screen->handle()->geometry().size()));
        }
        widget.showNormal();
        settleWindows();
        QVERIFY(closeSize(widget.size(), baseline));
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
        for (qreal factor : {2.0, 0.75, 2.5, 1.25}) {
            ScreenScaling::applyFactor(screen, factor);
            settleWindows();
            QVERIFY(window.isMinimized());
            QVERIFY(qAbs(window.devicePixelRatioF() - factor) < 0.000001);
        }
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
