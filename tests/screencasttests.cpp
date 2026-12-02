#include "device-probe.h"
#include "device-information-query.h"
#include "fixtures/process-test-support.h"
#include <QtTest>
#include <QApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMimeData>
#include <QNetworkProxy>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QUrl>
#include <QUuid>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include "menuwidget.h"
#include "scaled-window-content.h"
#include "page-transition.h"
#include <QPropertyAnimation>
#include "mirrorcomparedialog.h"
#include <QFocusEvent>
#include <QStackedWidget>
#include "repairwindow.h"
#include "payloadwindow.h"
#include "configwindow.h"
#include "uihelper.h"
#include <QLayout>
#include <QLabel>
#include <QPainter>
#include <QProxyStyle>
#include <QStyleFactory>
#include "devicecheckwindow.h"
#include "devicepicker.h"
#include "elidedlabel.h"
#include "wirelesscastwindow.h"
#include "wirelessdiscovery.h"
#include "screencastcontroller.h"
#include "screencastnavbar.h"
#include "screencast-window-state.h"
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "resourceextractor.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {
QString fixturePath;
QByteArray readFile(const QString &path) {
    QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
bool writeFile(const QString &path, const QByteArray &value) {
    QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(value) == value.size();
}
class PolishCounter : public QProxyStyle {
public:
    PolishCounter() : QProxyStyle(QStyleFactory::create("Fusion")) {}
    void polish(QWidget *widget) override { ++polishes; QProxyStyle::polish(widget); }
    void unpolish(QWidget *widget) override { ++unpolishes; QProxyStyle::unpolish(widget); }
    int polishes = 0;
    int unpolishes = 0;
};
class UpdateCounter : public QObject {
public:
    int updates = 0;
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::UpdateRequest) ++updates;
        return false;
    }
};
#ifdef Q_OS_WIN
HWND windowByTitle(DWORD pid, const wchar_t *wanted)
{
    struct Context { DWORD pid; const wchar_t *wanted; HWND found; } context{pid, wanted, nullptr};
    EnumWindows([](HWND hwnd, LPARAM lparam) -> BOOL {
        auto *context = reinterpret_cast<Context *>(lparam);
        DWORD windowPid = 0;
        GetWindowThreadProcessId(hwnd, &windowPid);
        if (windowPid != context->pid || !IsWindowVisible(hwnd)) return TRUE;
        wchar_t title[256]{};
        GetWindowTextW(hwnd, title, 255);
        if (wcscmp(title, context->wanted) == 0) {
            context->found = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    return context.found;
}
QRect visibleFrame(HWND hwnd)
{
    RECT rc{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc))))
        return QRect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
    if (GetWindowRect(hwnd, &rc))
        return QRect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
    return QRect();
}
QRect nativeWindowRect(HWND hwnd)
{
    RECT rect{};
    return GetWindowRect(hwnd, &rect)
        ? QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top) : QRect();
}
QSize nativeClientSize(HWND hwnd)
{
    RECT rect{};
    return GetClientRect(hwnd, &rect)
        ? QSize(rect.right - rect.left, rect.bottom - rect.top) : QSize();
}
QRect nativeWorkArea(HWND hwnd)
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    return GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info)
        ? QRect(info.rcWork.left, info.rcWork.top,
                info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top) : QRect();
}
bool navigationPlacementMatches(HWND nav, HWND cast)
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT actual{};
    if (!GetMonitorInfoW(MonitorFromWindow(cast, MONITOR_DEFAULTTONEAREST), &info) ||
        !GetWindowRect(nav, &actual)) return false;
    const QRect work(info.rcWork.left, info.rcWork.top,
                     info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top);
    const QWidget *navbar = QWidget::find(reinterpret_cast<WId>(nav));
    if (!navbar) return false;
    const qreal scale = navbar->devicePixelRatioF();
    const QSize logical = ScreenCastNavBar::preferredSize();
    const QSize physical(qRound(logical.width() * scale), qRound(logical.height() * scale));
    const QRect expected = ScreenCastNavBar::computePlacement(visibleFrame(cast), work, physical);
    return qAbs(actual.left - expected.left()) <= 2 &&
           qAbs(actual.top - expected.top()) <= 2 &&
           qAbs(actual.right - actual.left - expected.width()) <= 2 &&
           qAbs(actual.bottom - actual.top - expected.height()) <= 2;
}
bool nativeWindowIsAbove(HWND upper, HWND lower)
{
    for (HWND window = GetWindow(upper, GW_HWNDNEXT); window;
         window = GetWindow(window, GW_HWNDNEXT)) {
        if (window == lower) return true;
    }
    return false;
}
class FakeCastWindow : public QWidget {
public:
    explicit FakeCastWindow(bool recreate = false, bool topMost = false)
        : m_recreate(recreate), m_topMost(topMost) {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowFlag(Qt::WindowStaysOnTopHint, topMost);
        setWindowTitle(QStringLiteral("FakeCastWindow"));
        setGeometry(200, 120, 420, 640);
    }
protected:
    void closeEvent(QCloseEvent *event) override {
        // Create before the old native handle is destroyed so this exercises
        // reattachment, independently of Windows handle reuse.
        if (m_recreate) {
            m_recreate = false;
            (new FakeCastWindow(false, m_topMost))->show();
        }
        QWidget::closeEvent(event);
    }
private:
    bool m_recreate;
    bool m_topMost;
};
#endif
}
QString ResourceExtractor::getResourcePath() { return fixturePath; }
QString ResourceExtractor::getAdbPath() { return fixturePath + "/adb.exe"; }
QString ResourceExtractor::getFastbootPath() { return fixturePath + "/fastboot.exe"; }
QString ResourceExtractor::getNeilImagePath() { return fixturePath + "/Neil.jpg"; }

class ScreenCastTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        // UI tests exercise fake tools; background list preload stays offline.
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 1));
        QCoreApplication::setOrganizationName("OrangeToolsTests");
        QCoreApplication::setApplicationName("ScreenCastTests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::tempPath() + "/settings");
        DeviceOperationLease::setIdleCheck([] { return !ProcessManager::hasActiveDeviceProcesses(); });
        DeviceOperationLease::setReadyCheck([](QObject *context, DeviceOperationLease::ReadyCallback done) {
            DeviceManager::instance()->whenChannelsReady(context, std::move(done));
        });
        connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, [](bool held) {
            if (held) DeviceManager::instance()->pauseMonitoring();
            else DeviceManager::instance()->resumeMonitoring();
        });
    }
    void init() {
        DeviceRebootSupport::cleanupToolsForTest() = [](const QStringList &, QObject *context,
                                                     std::function<void()> done) {
            QTimer::singleShot(0, context, std::move(done));
        };
        fixture.reset(new QTemporaryDir(QDir::tempPath() + "/ScreenCastTests-XXXXXX"));
        QVERIFY(fixture->isValid());
        fixture->setAutoRemove(false);
        fixturePath = fixture->path();
        for (const QString name : {"adb", "fastboot", "scrcpy"})
            QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixturePath + "/" + name + ".exe"));
        QVERIFY(writeFile(fixturePath + "/devices.txt", ""));
        // Keep configuration preload local for every UI regression.
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QSettings().clear();
        auto *manager = DeviceManager::instance();
        manager->stopMonitoring();
        manager->setDetectedDevice(DeviceManager::None, {});
    }
    void cleanup() {
        QVERIFY(!DeviceOperationLease::owner());
        DeviceManager::instance()->stopMonitoring();
        ProcessTestSupport::stopAllProcesses();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(DeviceManager::instance()->m_adbOnlyRefCount, 0);
        QCOMPARE(DeviceManager::instance()->m_fullModeRefCount, 0);
        QCOMPARE(DeviceManager::instance()->m_connectionRefCount, 0);
        fixture.reset();
        DeviceRebootSupport::cleanupToolsForTest() = {};
    }
    void unrelatedPropertiesDoNotRepolishMenu() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        freeze(menu);
        PolishCounter style;
        QPushButton child(&menu);
        child.setStyle(&style);
        child.setStyleSheet("QPushButton { color: #22364a; font-size: 13px; }");
        child.ensurePolished();
        style.polishes = style.unpolishes = 0;
        // Metadata and Qt's internal stylesheet properties are not UI state.
        child.setProperty("operationProgress", 1);
        child.setProperty("operationProgress", 2);
        child.setProperty("_q_testStyleMetadata", true);
        QCOMPARE(style.polishes, 0);
        QCOMPARE(style.unpolishes, 0);
    }
    void menuPageWarmupPreservesCurrentPage() {
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        QVERIFY(!menu.deviceCheckWindow);
        menu.warmNextPage();
        QVERIFY(!menu.deviceCheckWindow);
        QTRY_VERIFY_WITH_TIMEOUT(menu.deviceCheckWindow, 2500);
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
        QVERIFY(!menu.deviceCheckWindow->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(menu.payloadWindow, 2500);
        QVERIFY(!menu.payloadWindow->isVisible());
        auto *prepared = menu.deviceCheckWindow;
        menu.buttons[MenuWidget::DeviceCheck]->click();
        QCOMPARE(menu.deviceCheckWindow, prepared);
        QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(prepared));
        menu.hide();
        QVERIFY(!menu.pageWarmupTimer.isActive());
    }
    void pageTransitionKeepsInputAndClearsOnHide() {
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.panelReveal->setCurrentTime(menu.panelReveal->duration());
        QTest::qWait(40);
        auto *page = menu.ensurePayloadWindow();
        menu.showSubmenu(MenuWidget::Payload, page);
        QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(page));
        QVERIFY(menu.pageTransition->testAttribute(Qt::WA_TransparentForMouseEvents));
        const QPoint back = menu.contentView->viewport()->mapFrom(&menu,
            menu.contentView->mapFromContent(menu.backButton, menu.backButton->rect().center()));
        QTest::mouseClick(menu.contentView->viewport(), Qt::LeftButton, Qt::NoModifier, back);
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
        menu.showSubmenu(MenuWidget::Payload, page);
        menu.showHome();
        menu.showSubmenu(MenuWidget::DeviceCheck, menu.ensureDeviceCheckWindow());
        QTRY_VERIFY_WITH_TIMEOUT(!menu.pageTransition->isVisible(), 1000);
        QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(menu.deviceCheckWindow));
        menu.backButton->click();
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
        QVERIFY(!menu.pageTransition->isVisible());
        menu.hide();
        QVERIFY(!menu.pageTransition->isVisible());
        QCOMPARE(menu.windowOpacity(), qreal(1.0));
        menu.show();
        QTRY_COMPARE_WITH_TIMEOUT(menu.windowOpacity(), qreal(1.0), 1000);
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    }
    void menuPageWarmupResumesAfterMinimize() {
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.showMinimized();
        QTest::qWait(1000);
        QVERIFY(!menu.deviceCheckWindow);
        menu.showNormal();
        QTRY_VERIFY_WITH_TIMEOUT(menu.deviceCheckWindow, 2500);
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
        QVERIFY(!menu.deviceCheckWindow->isVisible());
    }
    void menuColdAndIdleWarmPaintBenchmark() {
        if (qEnvironmentVariableIntValue("ORANGE_MENU_BENCHMARK") != 1)
            QSKIP("Enable ORANGE_MENU_BENCHMARK=1 for visible-window timing");
        const QString output = qEnvironmentVariable("ORANGE_MENU_BENCHMARK_OUTPUT");
        QVERIFY2(!output.isEmpty(), "Set a benchmark JSON output path inside the task TEMP directory");
        const bool transitions = qEnvironmentVariable("ORANGE_MENU_BENCHMARK_TRANSITIONS") != "0";
        QJsonArray records;
        // Observe a real target-page Paint, then queue completion after the
        // enclosing native viewport Paint has returned. Snapshot paints of the
        // outgoing home page cannot satisfy this probe.
        class PaintCompletion final : public QObject {
        public:
            std::function<bool(QObject *)> accepts;
            QElapsedTimer *clock = nullptr;
            bool armed = false;
            bool queued = false;
            double completedMs = -1;
            bool eventFilter(QObject *object, QEvent *event) override {
                if (armed && !queued && event->type() == QEvent::Paint && accepts(object)) {
                    queued = true;
                    QTimer::singleShot(0, this, [this] {
                        completedMs = clock->nsecsElapsed() / 1e6;
                        armed = false;
                    });
                }
                return false;
            }
        };
        for (int round = 0; round < 5; ++round) {
            for (const auto action : {MenuWidget::DeviceCheck, MenuWidget::Payload}) {
                // Alternate cold/warm order to reduce within-process ordering bias.
                for (bool warmed : {bool(round % 2), !bool(round % 2)}) {
                    MenuWidget menu;
                    // Test-only comparison of the outgoing snapshot cost.
                    if (!transitions) menu.pageTransition = nullptr;
                    freeze(menu);
                    menu.show();
                    if (!warmed) menu.pageWarmupTimer.stop();
                    QVERIFY(QTest::qWaitForWindowExposed(&menu));
                    QTRY_COMPARE_WITH_TIMEOUT(menu.windowOpacity(), qreal(1.0), 1500);
                    auto target = [&]() -> QWidget * {
                        return action == MenuWidget::DeviceCheck
                            ? static_cast<QWidget *>(menu.deviceCheckWindow)
                            : static_cast<QWidget *>(menu.payloadWindow);
                    };
                    double warmupMaxHeartbeatMs = 0;
                    if (warmed) {
                        // Use the production idle timer; do not manufacture the
                        // target by calling ensure* or warmNextPage directly.
                        QElapsedTimer warmupHeartbeatClock;
                        QTimer warmupHeartbeat;
                        warmupHeartbeat.setInterval(5);
                        warmupHeartbeat.setTimerType(Qt::PreciseTimer);
                        connect(&warmupHeartbeat, &QTimer::timeout, &menu, [&] {
                            warmupMaxHeartbeatMs = qMax(warmupMaxHeartbeatMs,
                                warmupHeartbeatClock.nsecsElapsed() / 1e6);
                            warmupHeartbeatClock.restart();
                        });
                        warmupHeartbeatClock.start();
                        warmupHeartbeat.start();
                        QTRY_VERIFY_WITH_TIMEOUT(target(), 4500);
                        QTest::qWait(30);
                        warmupHeartbeat.stop();
                        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
                        QVERIFY(!target()->isVisible());
                    } else {
                        QVERIFY(!target());
                    }
                    menu.pageWarmupTimer.stop();
                    QTest::qWait(60);
                    QElapsedTimer clock, heartbeatClock;
                    QTimer heartbeat;
                    heartbeat.setInterval(5);
                    heartbeat.setTimerType(Qt::PreciseTimer);
                    double maxHeartbeatMs = 0;
                    connect(&heartbeat, &QTimer::timeout, &menu, [&] {
                        maxHeartbeatMs = qMax(maxHeartbeatMs, heartbeatClock.nsecsElapsed() / 1e6);
                        heartbeatClock.restart();
                    });
                    PaintCompletion probe;
                    probe.clock = &clock;
                    probe.accepts = [&](QObject *object) {
                        QWidget *widget = qobject_cast<QWidget *>(object);
                        QWidget *page = target();
                        return widget && page && menu.pages->currentWidget() == page
                            && (widget == page || page->isAncestorOf(widget));
                    };
                    qApp->installEventFilter(&probe);
                    const auto removeProbe = qScopeGuard([&] { qApp->removeEventFilter(&probe); });
                    clock.start();
                    heartbeatClock.start();
                    heartbeat.start();
                    probe.armed = true;
                    menu.buttons[action]->click();
                    const double synchronousMs = clock.nsecsElapsed() / 1e6;
                    QCOMPARE(menu.pages->currentWidget(), target());
                    QTRY_VERIFY_WITH_TIMEOUT(probe.completedMs >= 0, 2500);
                    // Include the short page transition and post-layout tail in
                    // the heartbeat observation, not only the synchronous slot.
                    QTest::qWait(200);
                    heartbeat.stop();
                    records.append(QJsonObject{
                        {QStringLiteral("round"), round},
                        {QStringLiteral("page"), action == MenuWidget::DeviceCheck
                            ? QStringLiteral("device") : QStringLiteral("payload")},
                        {QStringLiteral("idle_warmed"), warmed},
                        {QStringLiteral("snapshot_transition"), transitions},
                        {QStringLiteral("dpr"), menu.devicePixelRatioF()},
                        {QStringLiteral("click_sync_ms"), synchronousMs},
                        {QStringLiteral("first_target_paint_ms"), probe.completedMs},
                        {QStringLiteral("max_heartbeat_ms"), maxHeartbeatMs},
                        {QStringLiteral("idle_warmup_max_heartbeat_ms"), warmed
                            ? QJsonValue(warmupMaxHeartbeatMs) : QJsonValue(QJsonValue::Null)}
                    });
                    QVERIFY(writeFile(output, QJsonDocument(QJsonObject{
                        {QStringLiteral("qt"), QString::fromLatin1(qVersion())},
                        {QStringLiteral("records"), records}
                    }).toJson()));
                    menu.hide();
                    freeze(menu);
                }
            }
        }
        QCOMPARE(records.size(), 20);
    }
    void pageTransitionKeepsSurfaceAndCornerAlpha() {
        QWidget host;
        host.setWindowFlags(Qt::FramelessWindowHint);
        host.setAttribute(Qt::WA_TranslucentBackground);
        ScaledWindowContent view(&host, 0.95);
        QWidget *surface = view.content();
        UIHelper::applyControlCenterSurface(surface);
        auto *layout = new QVBoxLayout(surface);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *pages = new QStackedWidget(surface);
        layout->addWidget(pages);
        for (const QString &name : {QStringLiteral("Old"), QStringLiteral("New")}) {
            auto *page = new QWidget(pages);
            auto *button = new QPushButton(name, page);
            button->setGeometry(30, 40, 120, 40);
            pages->addWidget(page);
        }
        view.resizeContent(QSize(420, 560));
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QTest::qWait(30);
        PageTransition transition(pages);
        auto *animation = transition.findChild<QVariantAnimation *>();
        QVERIFY(animation);
        const QImage before = surface->grab().toImage();
        const QList<QPoint> points = {QPoint(0, 0), QPoint(2, 2), QPoint(20, 2),
            QPoint(210, 290), QPoint(417, 557)};
        auto physicalPoint = [](const QImage &image, QPoint point) {
            return QPoint(qBound(0, qRound(point.x() * image.devicePixelRatio()), image.width() - 1),
                          qBound(0, qRound(point.y() * image.devicePixelRatio()), image.height() - 1));
        };
        QCOMPARE(before.pixelColor(physicalPoint(before, QPoint(210, 290))).alpha(), 216);
        QCOMPARE(before.pixelColor(physicalPoint(before, QPoint(0, 0))).alpha(), 0);
        const QPixmap frame = transition.capture();
        const QImage captured = frame.toImage();
        QCOMPARE(captured.pixelColor(physicalPoint(captured, QPoint(210, 290))).alpha(), 0);
        pages->setCurrentIndex(1);
        transition.start(frame);
        for (int time : {0, 70, 139}) {
            animation->setCurrentTime(time);
            const QImage during = surface->grab().toImage();
            for (const QPoint &point : points)
                QCOMPARE(during.pixelColor(physicalPoint(during, point)),
                         before.pixelColor(physicalPoint(before, point)));
        }
        // Retargeting an active transition captures its current foreground;
        // blank and rounded areas must still leave the fixed surface alone.
        const QPixmap interrupted = transition.capture();
        pages->setCurrentIndex(0);
        transition.start(interrupted, true);
        animation->setCurrentTime(70);
        const QImage restarted = surface->grab().toImage();
        for (const QPoint &point : points)
            QCOMPARE(restarted.pixelColor(physicalPoint(restarted, point)),
                     before.pixelColor(physicalPoint(before, point)));
        animation->setCurrentTime(animation->duration());
        QVERIFY(!transition.isVisible());
        host.hide();
    }
    void statusPillRefreshesWithoutRecursivePolish() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        freeze(menu);
        PolishCounter style;
        QLabel pill(&menu);
        pill.setStyle(&style);
        pill.setObjectName("statusPill");
        pill.setProperty("state", "off");
        pill.setStyleSheet("QLabel { font-size: 13px; }"
                          "QLabel[state=\"off\"] { color: #9aa8b5; }"
                          "QLabel[state=\"ok\"] { color: #22c55e; }");
        pill.ensurePolished();
        style.polishes = style.unpolishes = 0;
        pill.setProperty("state", "ok");
        QCOMPARE(pill.palette().color(QPalette::WindowText), QColor("#22c55e"));
        QCOMPARE(style.polishes, 1);
        QCOMPARE(style.unpolishes, 1);
        pill.setProperty("state", "off");
        QCOMPARE(pill.palette().color(QPalette::WindowText), QColor("#9aa8b5"));
        QCOMPARE(style.polishes, 2);
        QCOMPARE(style.unpolishes, 2);
    }
    void idleMenuStopsRepainting() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        QTest::qWait(200);
        UpdateCounter counter;
        menu.installEventFilter(&counter);
        QTest::qWait(300);
        qInfo() << "Idle panel update requests in 300 ms:" << counter.updates;
        QVERIFY2(counter.updates <= 2, "Idle panel continuously requests repaints");
        QVERIFY(!menu.screenCastSpinnerTimer->isActive());
    }
    void unchangedMenuStatusReusesStylesAndIcons() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        PolishCounter style;
        MenuWidget menu;
        freeze(menu);
        const QList<QWidget *> styledWidgets = {menu.deviceRowButton,
            menu.deviceAvatar, menu.deviceEndmark, menu.screenCastIconLabel};
        for (QWidget *widget : styledWidgets) {
            widget->setStyle(&style);
            widget->ensurePolished();
        }
        menu.updateDeviceRow();
        const qint64 castIcon = menu.buttons[MenuWidget::ScreenCast]->icon().cacheKey();
        const qint64 avatar = menu.deviceAvatar->pixmap().cacheKey();
        const qint64 endmark = menu.deviceEndmark->pixmap().cacheKey();
        style.polishes = style.unpolishes = 0;
        for (int update = 0; update < 20; ++update) menu.updateDeviceRow();
        QCOMPARE(style.polishes, 0);
        QCOMPARE(style.unpolishes, 0);
        QCOMPARE(menu.buttons[MenuWidget::ScreenCast]->icon().cacheKey(), castIcon);
        QCOMPARE(menu.deviceAvatar->pixmap().cacheKey(), avatar);
        QCOMPARE(menu.deviceEndmark->pixmap().cacheKey(), endmark);
    }
    void deviceStatusSignalsUseLatestSnapshot() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        freeze(menu);
        menu.updateDeviceRow();
        auto *manager = DeviceManager::instance();
        manager->setDetectedEntries(DeviceManager::ADB, {
            {QStringLiteral("serial-a"), QStringLiteral("Phone A"), QStringLiteral("device")}});
        manager->setDetectedEntries(DeviceManager::ADB, {
            {QStringLiteral("serial-b"), QStringLiteral("Phone B"), QStringLiteral("device")}});
        QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("未连接"));
        QTRY_COMPARE(menu.deviceSerialLabel->text(), QStringLiteral("serial-b"));
        QCOMPARE(menu.deviceNameLabel->text(), QStringLiteral("Phone B"));
        QCOMPARE(menu.devicePill->text(), QStringLiteral("已连接"));
        QVERIFY(menu.screenCastSubtitle->text().contains(QStringLiteral("Phone B")));
    }
    void loadingStatusRefreshKeepsSpinnerDeadline() {
        MenuWidget menu;
        freeze(menu);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(menu.screenCastSpinnerTimer->isActive());
        const int timerId = menu.screenCastSpinnerTimer->timerId();
        const qint64 icon = menu.buttons[MenuWidget::ScreenCast]->icon().cacheKey();
        for (int update = 0; update < 20; ++update) menu.updateDeviceRow();
        QCOMPARE(menu.screenCastSpinnerTimer->timerId(), timerId);
        QCOMPARE(menu.buttons[MenuWidget::ScreenCast]->icon().cacheKey(), icon);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QVERIFY(!menu.screenCastSpinnerTimer->isActive());
    }
    void menuVisualCacheTracksPaletteAndDpiEvents() {
        const QPalette original = QApplication::palette();
        const auto restorePalette = qScopeGuard([&] { QApplication::setPalette(original); });
        MenuWidget menu;
        freeze(menu);
        menu.updateDeviceRow();
        const QString originalRowStyle = menu.deviceRowButton->styleSheet();
        QPalette palette = original;
        palette.setColor(QPalette::Window, original.color(QPalette::Window).lightness() < 128
            ? QColor(Qt::white) : QColor(Qt::black));
        QApplication::setPalette(palette);
        QTRY_VERIFY(menu.deviceRowButton->styleSheet() != originalRowStyle);
        const qint64 icon = menu.buttons[MenuWidget::ScreenCast]->icon().cacheKey();
        QEvent dpiChange(QEvent::DevicePixelRatioChange);
        QApplication::sendEvent(&menu, &dpiChange);
        QTRY_VERIFY(menu.buttons[MenuWidget::ScreenCast]->icon().cacheKey() != icon);
        QApplication::setPalette(original);
        QTRY_COMPARE(menu.deviceRowButton->styleSheet(), originalRowStyle);
    }
    void wirelessConnectingSpinnerFollowsVisibility() {
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        auto *wireless = menu.ensureWirelessCastWindow();
        auto *timer = wireless->findChild<QTimer *>(QStringLiteral("wirelessConnectingSpinnerTimer"));
        QVERIFY(timer);
        QVERIFY(!timer->isActive());
        menu.showSubmenu(MenuWidget::WirelessCast, wireless);
        QVERIFY(!timer->isActive());
        wireless->m_wantsSession = true;
        wireless->setView(WirelessCastWindow::View::Connecting);
        QVERIFY(timer->isActive());
        menu.showHome();
        QVERIFY(!timer->isActive());
        menu.showSubmenu(MenuWidget::WirelessCast, wireless);
        QVERIFY(timer->isActive());
        menu.hide();
        QVERIFY(!timer->isActive());
        menu.show();
        QVERIFY(timer->isActive());
        wireless->setView(WirelessCastWindow::View::Streaming);
        QVERIFY(!timer->isActive());
        wireless->setView(WirelessCastWindow::View::Connecting);
        QVERIFY(timer->isActive());
        wireless->setView(WirelessCastWindow::View::Error);
        QVERIFY(!timer->isActive());
    }
    void deviceTargetPickerSelectsAndCloses() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        auto *manager = DeviceManager::instance();
        manager->setDetectedEntries(DeviceManager::ADB, {
            {QStringLiteral("serial-a"), QStringLiteral("Phone A"), QStringLiteral("device")},
            {QStringLiteral("serial-b"), QStringLiteral("Phone B"), QStringLiteral("device")}});
        QCOMPARE(manager->deviceSerial(), QStringLiteral("serial-a"));
        QTRY_COMPARE(menu.deviceSerialLabel->text(), QStringLiteral("serial-a"));
        QCOMPARE(menu.deviceNameLabel->text(), QStringLiteral("Phone A"));
        QCOMPARE(menu.devicePill->text(), QStringLiteral("2 台在线"));
        QVERIFY(menu.devicePicker);
        QCOMPARE(menu.devicePicker->onlineCount(), 2);
        QCOMPARE(menu.deviceRowButton->height(), 48);
        QVERIFY(menu.contentView->content()->rect().contains(menu.deviceRowButton->geometry()));
        QVERIFY(!menu.devicePicker->isVisible());

        menu.deviceRowButton->click();
        QVERIFY(menu.devicePicker->isVisible());
        QCOMPARE(menu.devicePicker->x(), menu.deviceRowButton->x());
        QVERIFY(menu.devicePicker->y() >= menu.deviceRowButton->geometry().bottom());
        QVERIFY(menu.devicePicker->geometry().right() < menu.contentView->content()->width());
        QVERIFY(menu.devicePicker->geometry().bottom() < menu.contentView->content()->height());

        auto item = [&menu](const QString &serial) -> QPushButton * {
            for (auto *button : menu.devicePicker->findChildren<QPushButton *>(
                     QStringLiteral("devicePickerItem")))
                if (button->property("deviceSerial").toString() == serial) return button;
            return nullptr;
        };
        auto *second = item(QStringLiteral("serial-b"));
        QVERIFY(second);
        QCOMPARE(second->accessibleDescription(), QStringLiteral("serial-b，在线"));
        auto clickThroughView = [&menu](QWidget *widget, const QPoint &position) {
            QCoreApplication::processEvents();
            auto *view = menu.contentView;
            const QPoint point = view->viewport()->mapFrom(&menu,
                view->mapFromContent(widget, position));
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        };
        QList<std::shared_ptr<QSignalSpy>> underlyingClicks;
        for (auto *button : menu.buttons)
            underlyingClicks.append(std::make_shared<QSignalSpy>(button, &QPushButton::clicked));
        clickThroughView(menu.devicePicker, QPoint(4, menu.devicePicker->height() / 2));
        QVERIFY(menu.devicePicker->isVisible());
        clickThroughView(menu.deviceRowButton, menu.deviceRowButton->rect().center());
        QVERIFY(!menu.devicePicker->isVisible());
        clickThroughView(menu.deviceRowButton, menu.deviceRowButton->rect().center());
        QVERIFY(menu.devicePicker->isVisible());
        clickThroughView(second, second->rect().center());
        for (const auto &clicks : underlyingClicks) QCOMPARE(clicks->count(), 0);
        QTRY_COMPARE(manager->deviceSerial(), QStringLiteral("serial-b"));
        QVERIFY(!menu.devicePicker->isVisible());
        QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("serial-b"));
        QCOMPARE(menu.deviceNameLabel->text(), QStringLiteral("Phone B"));
        QVERIFY(menu.screenCastSubtitle->text().contains(QStringLiteral("Phone B")));
        QVERIFY(menu.deviceToast->isVisible());
        QVERIFY(menu.deviceToast->text().contains(QStringLiteral("Phone B")));

        // 操作通道被占用时只提示，不改变目标，也不关闭浮层。
        manager->stopMonitoring();
        QTRY_VERIFY(!ProcessManager::hasActiveDeviceProcesses());
        QObject owner;
        QString leaseError;
        QVERIFY2(DeviceOperationLease::acquire(&owner, &leaseError), qPrintable(leaseError));
        clickThroughView(menu.deviceRowButton, menu.deviceRowButton->rect().center());
        QVERIFY(menu.devicePicker->isVisible());
        auto *first = item(QStringLiteral("serial-a"));
        QVERIFY(first);
        clickThroughView(first, first->rect().center());
        for (const auto &clicks : underlyingClicks) QCOMPARE(clicks->count(), 0);
        QCOMPARE(manager->deviceSerial(), QStringLiteral("serial-b"));
        QVERIFY(menu.devicePicker->isVisible());
        auto *hint = menu.devicePicker->findChild<QLabel *>(QStringLiteral("devicePickerHint"));
        QVERIFY(hint);
        QVERIFY(hint->text().contains(QStringLiteral("操作进行中")));
        DeviceOperationLease::release(&owner);
        QTest::keyClick(&menu, Qt::Key_Escape);
        QVERIFY(!menu.devicePicker->isVisible());
        QVERIFY(menu.isVisible());
        clickThroughView(menu.deviceRowButton, menu.deviceRowButton->rect().center());
        auto *close = menu.devicePicker->findChild<QPushButton *>(QStringLiteral("devicePickerClose"));
        QVERIFY(close);
        clickThroughView(close, close->rect().center());
        QVERIFY(!menu.devicePicker->isVisible());
        clickThroughView(menu.deviceRowButton, menu.deviceRowButton->rect().center());
        clickThroughView(menu.wirelessCastEntry, menu.wirelessCastEntry->rect().center());
        QVERIFY(!menu.devicePicker->isVisible());
        QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(menu.wirelessCastWindow));
    }
    void devicePickerCoversUnderlyingControls_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void devicePickerCoversUnderlyingControls() {
        QFETCH(bool, dark);
        const QPalette originalPalette = QApplication::palette();
        const auto restorePalette = qScopeGuard([originalPalette] {
            QApplication::setPalette(originalPalette);
        });
        QPalette palette = originalPalette;
        palette.setColor(QPalette::Window, dark ? QColor("#182430") : QColor(Qt::white));
        QApplication::setPalette(palette);
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        auto *picker = menu.devicePicker;
        auto *manager = DeviceManager::instance();
        manager->setDetectedEntries(DeviceManager::ADB, {
            {QStringLiteral("serial-a"), QStringLiteral("Phone A"), QStringLiteral("device")},
            {QStringLiteral("serial-b"), QStringLiteral("Phone B"), QStringLiteral("device")}});
        menu.deviceRowButton->click();
        QVERIFY(picker->isVisible());
        auto *tools = menu.homePage->findChild<QWidget *>(QStringLiteral("toolGroup"));
        QVERIFY(tools);
        tools->setStyleSheet(QStringLiteral("QFrame#toolGroup { background:#00ff00; }"));
        QCoreApplication::processEvents();
        const QImage rendered = menu.grab().toImage();
        const qreal ratio = rendered.devicePixelRatio();
        const QRect overlap = picker->geometry().adjusted(16, 16, -16, -16)
            .intersected(tools->geometry());
        QVERIFY(!overlap.isEmpty());
        const QPoint topLeft = menu.contentView->mapFromContent(menu.homePage, overlap.topLeft());
        const QPoint bottomRight = menu.contentView->mapFromContent(menu.homePage, overlap.bottomRight());
        const QRect sample(qRound(topLeft.x() * ratio), qRound(topLeft.y() * ratio),
            qRound((bottomRight.x() - topLeft.x()) * ratio),
            qRound((bottomRight.y() - topLeft.y()) * ratio));
        QVERIFY(rendered.rect().contains(sample));
        // Full captures hide the graphics effect's missing background during
        // partial updates; narrow captures exercise the same exposed regions.
        for (int y = 0; y < menu.height(); y += 16) {
            const QRect region(0, y, menu.width(), qMin(16, menu.height() - y));
            const QPoint origin(0, qRound(y * ratio));
            const QRect strip(0, origin.y(), rendered.width(), qRound(region.height() * ratio));
            const QRect covered = sample.intersected(strip);
            if (covered.isEmpty()) continue;
            picker->update();
            const QImage partial = menu.grab(region).toImage();
            QVERIFY(partial.rect().contains(covered.translated(-origin)));
            for (int py = covered.top(); py <= covered.bottom(); ++py) {
                for (int px = covered.left(); px <= covered.right(); ++px) {
                    const QColor a = partial.pixelColor(QPoint(px, py) - origin);
                    const QColor b = rendered.pixelColor(px, py);
                    // Clipping can round the translucent row gradient by one
                    // channel level; exposed underlying controls differ widely.
                    QVERIFY2(qAbs(a.red() - b.red()) <= 2 && qAbs(a.green() - b.green()) <= 2 &&
                             qAbs(a.blue() - b.blue()) <= 2 && qAbs(a.alpha() - b.alpha()) <= 2,
                             "Partial repaint reveals the controls beneath the device picker");
                }
            }
        }
    }
    void menuTracksFastbootAndAdbWithoutOpeningDevicePage() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", "phone-a\tfastboot\n"));
        auto *manager = DeviceManager::instance();
        {
            MenuWidget menu;
            QVERIFY(!menu.deviceCheckWindow);
            QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("Fastboot"), 5000);
            QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("phone-a"));
            QCOMPARE(toolCommands("fastboot", "getvar").size(), 0);

            QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", ""));
            QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("未连接"), 5000);
            QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("未连接"));

            QVERIFY(writeFile(fixturePath + "/devices.txt", "phone-a\tdevice model:Phone_A\n"));
            QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("已连接"), 5000);
            QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("phone-a"));

            QVERIFY(writeFile(fixturePath + "/devices.txt", ""));
            QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", "phone-a\tfastboot\n"));
            QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("Fastboot"), 5000);
            QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("phone-a"));

            QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", ""));
            QVERIFY(writeFile(fixturePath + "/devices.txt", "phone-a\tdevice model:Phone_A\n"));
            QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("已连接"), 5000);
            QCOMPARE(menu.deviceSerialLabel->text(), QStringLiteral("phone-a"));
            QCOMPARE(toolCommands("fastboot", "getvar").size(), 0);
            QVERIFY(!menu.deviceCheckWindow);
        }
        QVERIFY(!manager->monitoringEnabled());
    }
    void menuKeepsFastbootMonitoringAfterDevicePageCloses() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", "phone-a\tfastboot\n"));
        MenuWidget menu;
        auto *manager = DeviceManager::instance();
        QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("Fastboot"), 5000);
        DeviceCheckWindow window;
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(!toolCommands("fastboot", "getvar").isEmpty()
                                && !manager->m_information->active(), 5000);
        window.close();
        QVERIFY(manager->monitoringEnabled());
        const auto queries = toolCommands("fastboot", "getvar").size();

        QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", "phone-b\tfastboot\n"));
        QTRY_COMPARE_WITH_TIMEOUT(menu.deviceSerialLabel->text(), QStringLiteral("phone-b"), 5000);
        QCOMPARE(menu.devicePill->text(), QStringLiteral("Fastboot"));
        QCOMPARE(toolCommands("fastboot", "getvar").size(), queries);

        QVERIFY(writeFile(fixturePath + "/fastboot-devices.txt", ""));
        QTRY_COMPARE_WITH_TIMEOUT(menu.devicePill->text(), QStringLiteral("未连接"), 5000);
        QCOMPARE(toolCommands("fastboot", "getvar").size(), queries);
    }
    void fastbootTargetRowUsesAmberModeBadge() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        auto *manager = DeviceManager::instance();
        manager->setDetectedEntries(DeviceManager::Fastboot, {
            {QStringLiteral("fastboot-a"), QStringLiteral("Fastboot Phone"), QStringLiteral("fastboot")}});
        QCOMPARE(manager->deviceSerial(), QStringLiteral("fastboot-a"));
        QTRY_COMPARE(menu.devicePill->text(), QStringLiteral("Fastboot"));
        QCOMPARE(menu.devicePill->property("state").toString(), QStringLiteral("warn"));
        QVERIFY(menu.devicePresenceDot->property("fastboot").toBool());
        QVERIFY(menu.devicePresenceDot->styleSheet().contains(QStringLiteral("#D28B22")));
        const QString snapshotDir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (!snapshotDir.isEmpty()) {
            QVERIFY(QDir().mkpath(snapshotDir));
            QCoreApplication::processEvents();
            QVERIFY(menu.deviceRowButton->grab().save(snapshotDir + "/device-target-fastboot.png"));
        }
        manager->setDetectedEntries(DeviceManager::Fastboot, {
            {QStringLiteral("fastboot-a"), QStringLiteral("Fastboot Phone"), QStringLiteral("fastboot")},
            {QStringLiteral("fastboot-b"), QStringLiteral("Fastboot Pad"), QStringLiteral("fastboot")}});
        QTRY_COMPARE(menu.devicePill->text(), QStringLiteral("2 台 Fastboot"));
        QCOMPARE(menu.devicePill->property("state").toString(), QStringLiteral("warn"));
        if (!snapshotDir.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(menu.deviceRowButton->grab().save(snapshotDir + "/device-target-fastboot-multi.png"));
        }
        manager->setDetectedEntries(DeviceManager::ADB, {
            {QStringLiteral("fastboot-a"), QStringLiteral("Fastboot Phone"), QStringLiteral("device")}});
        QTRY_COMPARE(menu.devicePill->text(), QStringLiteral("已连接"));
        QCOMPARE(menu.devicePill->property("state").toString(), QStringLiteral("ok"));
        QVERIFY(!menu.devicePresenceDot->property("fastboot").toBool());
        QVERIFY(menu.devicePresenceDot->styleSheet().contains(QStringLiteral("#1C9D5B")));
    }
    void castTargetsSelectedDeviceAmongMany() {
        QVERIFY(writeFile(fixturePath + "/devices.txt",
                          "PHONE_A\tdevice\nPHONE_B\tdevice\n"));
        MenuWidget menu;
        auto *manager = DeviceManager::instance();
        QTRY_COMPARE(manager->deviceSerials().size(), 2);
        QVERIFY(manager->selectDevice(QStringLiteral("PHONE_B")));
        QTRY_COMPARE(menu.deviceSerialLabel->text(), QStringLiteral("PHONE_B"));

        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QCOMPARE(scrcpyCommands().first(), QJsonArray({"scrcpy", "--always-on-top", "--max-size", "1024",
            "--video-bit-rate", "4M", "--serial", "PHONE_B"}));

        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        QTest::qWait(250);
        QCOMPARE(scrcpyCommands().size(), 1);
    }
    void compactMenuAndUniformDrawers() {
        // A local empty config prevents the constructor from downloading anything.
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        QCOMPARE(menu.size(), QSize(281, 429));
        QCOMPARE(menu.contentView->content()->size(), QSize(UIHelper::ControlCenterWidth, UIHelper::ControlCenterHeight));
        for (auto *button : menu.buttons) {
            QVERIFY(!button->icon().isNull());
            QVERIFY2(!button->accessibleName().isEmpty(),
                     qPrintable(QString("missing accessible name at %1,%2").arg(button->x()).arg(button->y())));
            const QString bounds = QString("menu=%1x%2 button=%3,%4 %5x%6")
                .arg(menu.width()).arg(menu.height()).arg(button->x()).arg(button->y())
                .arg(button->width()).arg(button->height());
            const QPoint topLeft = menu.contentView->mapFromContent(button, QPoint());
            const QPoint bottomRight = menu.contentView->mapFromContent(button, button->rect().bottomRight());
            QVERIFY2(menu.rect().contains(QRect(topLeft, bottomRight)), qPrintable(bounds));
        }
        RepairWindow repair;
        PayloadWindow payload;
        DeviceCheckWindow device;
        ConfigWindow config;
        const QList<QWidget *> drawers = { &repair, &payload, &device, &config };
        for (auto *drawer : drawers) {
            drawer->setAttribute(Qt::WA_DontShowOnScreen);
            drawer->show();
            drawer->layout()->activate();
            UIHelper::positionDrawer(drawer, menu.geometry());
            if (drawer == &config) {
                QCOMPARE(drawer->width(), int(UIHelper::DrawerWidth));
                QVERIFY(drawer->height() >= int(UIHelper::DrawerHeight));
            } else {
                const int drawerHeight = drawer == &device ? 406 : int(UIHelper::DrawerHeight);
                QCOMPARE(drawer->size(), QSize(UIHelper::DrawerWidth, drawerHeight));
            }
            QVERIFY(drawer->height() < menu.height());
            QVERIFY(drawer->y() > menu.y());
            QVERIFY(drawer->geometry().bottom() < menu.geometry().bottom());
            QVERIFY2(drawer->layout()->minimumSize().height() <= drawer->height(),
                     qPrintable(drawer->windowTitle() + " layout overflows"));
            QCOMPARE(drawer->property("surfaceRadius").toInt(), 28);
            for (auto *button : drawer->findChildren<QPushButton *>()) {
                const QRect bounds(button->mapTo(drawer, QPoint()), button->size());
                QVERIFY2(drawer->rect().contains(bounds), qPrintable(button->text()));
            }
        }
        auto *directory = config.findChild<QPushButton *>(QStringLiteral("drawerAction10"));
        auto *geek = config.findChild<QPushButton *>(QStringLiteral("drawerAction6"));
        auto *compare = config.findChild<QPushButton *>(QStringLiteral("drawerAction9"));
        QVERIFY(directory && geek && compare);
        QCOMPARE(directory->text(), QStringLiteral("打开配置目录"));
        QCOMPARE(directory->geometry().left(), geek->geometry().left());
        QCOMPARE(directory->geometry().right(), compare->geometry().right());
        QVERIFY(directory->geometry().top() > compare->geometry().bottom());
        QVERIFY(directory->fontMetrics().horizontalAdvance(directory->text()) + 16 <= directory->width());
        DeviceManager::instance()->stopMonitoring();
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "TEST1234");
        DeviceManager::DeviceSnapshot deviceInfo;
        deviceInfo.mode = DeviceManager::ADB;
        deviceInfo.targetSerial = QStringLiteral("TEST1234");
        deviceInfo.ready = true;
        deviceInfo.model = QStringLiteral("测试设备");
        deviceInfo.codename = QStringLiteral("TEST");
        deviceInfo.androidVersion = QStringLiteral("16");
        deviceInfo.slot = DeviceManager::Slot::A;
        deviceInfo.unlockState = DeviceManager::UnlockState::Unlocked;
        QVERIFY(QMetaObject::invokeMethod(&device, "onDeviceInfoUpdated", Qt::DirectConnection,
            Q_ARG(DeviceManager::DeviceSnapshot, deviceInfo)));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        device.layout()->activate();
        QCOMPARE(device.size(), QSize(296, 406));
        QCOMPARE(device.findChild<QLabel *>(QStringLiteral("deviceName"))->text(),
                 QStringLiteral("测试设备"));
        QCOMPARE(device.findChild<QLabel *>(QStringLiteral("deviceSerial"))->text(),
                 QStringLiteral("TEST1234"));
        QCOMPARE(device.findChild<QLabel *>(QStringLiteral("deviceCodenameValue"))->text(),
                 QStringLiteral("TEST"));
        QCOMPARE(device.findChild<QLabel *>(QStringLiteral("deviceSlotValue"))->text(),
                 QStringLiteral("A"));
        QCOMPARE(device.findChild<QLabel *>(QStringLiteral("deviceUnlockValue"))->text(),
                 QStringLiteral("已解锁"));
        QVERIFY(device.findChild<QPushButton *>(QStringLiteral("deviceDetailsButton"))->isVisible());
        // Toggling a submenu reuses the same dimensions and still hides it.
        menu.repairWindow = new RepairWindow;
        menu.repairWindow->setAttribute(Qt::WA_DontShowOnScreen);
        menu.buttons[MenuWidget::RepairTools]->click();
        QVERIFY(menu.repairWindow->isVisible());
        QCOMPARE(menu.repairWindow->size(), QSize(296, 336));
        menu.buttons[MenuWidget::RepairTools]->click();
        QVERIFY(!menu.repairWindow->isVisible());
        const QString output = qEnvironmentVariable("COMPACT_MENU_PREVIEW");
        if (!output.isEmpty()) {
            const int menuY = 48;
            const int menuX = 16;
            const int drawerStep = UIHelper::DrawerWidth + 18;
            const int drawerX = menuX + menu.width() + 18;
            QImage sheet(drawerX + drawers.size() * 2 * drawerStep, menuY + menu.height() + 20,
                         QImage::Format_ARGB32_Premultiplied);
            sheet.fill(QColor("#dce8ed"));
            QPainter painter(&sheet);
            painter.setPen(QColor("#385565"));
            painter.setFont(QFont("Microsoft YaHei", 10));
            painter.drawText(16, 26, QStringLiteral("控制中心 281 × 429px / 嵌入子页（真实样式）+ 独立抽屉（测试替身）"));
            menu.render(&painter, QPoint(menuX, menuY));
            for (int i = 0; i < drawers.size(); ++i) {
                const int centeredY = menuY + (menu.height() - drawers[i]->height()) / 2;
                drawers[i]->render(&painter, QPoint(drawerX + i * drawerStep, centeredY));
            }
            // 嵌入态子页预览：带 parent 构造即真实应用中的面板内翻页样式。
            RepairWindow embeddedRepair(&menu);
            PayloadWindow embeddedPayload(&menu);
            DeviceCheckWindow embeddedDevice(&menu);
            ConfigWindow embeddedConfig(&menu);
            const QList<QWidget *> embedded = {
                &embeddedRepair, &embeddedPayload, &embeddedDevice, &embeddedConfig};
            const int embeddedX = drawerX + drawers.size() * drawerStep;
            for (int i = 0; i < embedded.size(); ++i) {
                embedded[i]->resize(UIHelper::DrawerWidth, UIHelper::ControlCenterHeight);
                embedded[i]->layout()->activate();
                embedded[i]->render(&painter, QPoint(embeddedX + i * drawerStep, menuY));
            }
            painter.end();
            QVERIFY(sheet.save(output));
        }
    }
    void closingDrawersWithMouseFocusRestoresButton()
    {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        menu.repairWindow = new RepairWindow;
        menu.payloadWindow = new PayloadWindow;
        menu.deviceCheckWindow = new DeviceCheckWindow;
        menu.configWindow = new ConfigWindow;
        const QList<QPair<int, QWidget *>> drawers = {
            {MenuWidget::RepairTools, menu.repairWindow}, {MenuWidget::Payload, menu.payloadWindow},
            {MenuWidget::DeviceCheck, menu.deviceCheckWindow}, {MenuWidget::Configuration, menu.configWindow}};
        for (const auto &entry : drawers) {
            entry.second->setAttribute(Qt::WA_DontShowOnScreen);
            auto *button = menu.buttons[entry.first];
            QEvent leave(QEvent::Leave);
            QCoreApplication::sendEvent(button, &leave);
            QTest::qWait(200);
            const auto resting = button->grab().toImage();
            QFocusEvent mouseFocus(QEvent::FocusIn, Qt::MouseFocusReason);
            QCoreApplication::sendEvent(button, &mouseFocus);
            button->click();
            QVERIFY(entry.second->isVisible());
            QVERIFY(button->property("menuSelected").toBool());
            button->click();
            QVERIFY(!entry.second->isVisible());
            QVERIFY(!button->property("menuSelected").toBool());
            QCoreApplication::sendEvent(button, &leave);
            QTest::qWait(200);
            QCOMPARE(button->grab().toImage(), resting);
        }
    }
    void castingSelectionSurvivesDrawerChanges()
    {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.repairWindow = new RepairWindow;
        menu.repairWindow->setAttribute(Qt::WA_DontShowOnScreen);
        auto *castButton = menu.buttons[MenuWidget::ScreenCast];
        auto *drawerButton = menu.buttons[MenuWidget::RepairTools];
        castButton->click();
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(castButton->property("menuSelected").toBool());
        drawerButton->click();
        QVERIFY(menu.repairWindow->isVisible());
        QVERIFY(drawerButton->property("menuSelected").toBool());
        QVERIFY(castButton->property("menuSelected").toBool());
        drawerButton->click();
        QVERIFY(!menu.repairWindow->isVisible());
        QVERIFY(!drawerButton->property("menuSelected").toBool());
        QVERIFY(castButton->property("menuSelected").toBool());
        castButton->click();
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        QVERIFY(!castButton->property("menuSelected").toBool());
    }
    void waitingSpinnerAndCancel() {
        MenuWidget menu;
        const auto topLevels = QApplication::topLevelWidgets().size();
        auto *button = menu.buttons[MenuWidget::ScreenCast];
        button->click();
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(button->text().isEmpty());
        QVERIFY(!button->icon().isNull());
        QVERIFY(button->property("menuSelected").toBool());
        QVERIFY(button->isEnabled());
        QVERIFY(menu.screenCastSpinnerTimer->isActive());
        const auto firstFrame = button->icon().pixmap(24, 24).toImage();
        QTest::qWait(90);
        QVERIFY(firstFrame != button->icon().pixmap(24, 24).toImage());
        QCOMPARE(QApplication::topLevelWidgets().size(), topLevels);
        QVERIFY(scrcpyCommands().isEmpty());
        button->click();
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        QVERIFY(button->text().isEmpty());
        QVERIFY(!button->icon().isNull());
        QVERIFY(!menu.screenCastSpinnerTimer->isActive());
        QVERIFY(!button->property("menuSelected").toBool());
        QCOMPARE(button->accessibleName(), QStringLiteral("投屏"));
    }
    void authorizedAdbStartsAndSecondClickStops() {
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        MenuWidget menu;
        auto *button = menu.buttons[MenuWidget::ScreenCast];
        button->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QCOMPARE(scrcpyCommands().first(), QJsonArray({"scrcpy", "--always-on-top", "--max-size", "1024", "--video-bit-rate", "4M", "--serial", "PHONE_A"}));
        QVERIFY(button->text().isEmpty());
        QVERIFY(!button->icon().isNull());
        QVERIFY(!menu.screenCastSpinnerTimer->isActive());
        QVERIFY(!ProcessManager::hasActiveDeviceProcesses());
        button->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        QTest::qWait(250);
        QCOMPARE(scrcpyCommands().size(), 1); // Detection updates cannot restart a cancelled session.
    }
    void delayedAuthorization() {
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tunauthorized\nPHONE_B\toffline\n"));
        MenuWidget menu;
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTest::qWait(1200);
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(scrcpyCommands().isEmpty());
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(), ScreenCastController::Streaming, 4000);
    }
    void fastbootDoesNotStart() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::Fastboot, "PHONE_A");
        controller.toggle();
        QTest::qWait(80);
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(scrcpyCommands().isEmpty());
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
    }
    void canceledWaitCannotStartLater() {
        ScreenCastController controller;
        controller.toggle(); controller.toggle();
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTest::qWait(100);
        QCOMPARE(controller.state(), ScreenCastController::Idle);
        QVERIFY(scrcpyCommands().isEmpty());
    }
    void navigationKeyCodesMatchAndroidConstants() {
        QCOMPARE(ScreenCastNavBar::androidKeyCode(ScreenCastNavBar::NavAction::Back), 4);
        QCOMPARE(ScreenCastNavBar::androidKeyCode(ScreenCastNavBar::NavAction::Home), 3);
        QCOMPARE(ScreenCastNavBar::androidKeyCode(ScreenCastNavBar::NavAction::Recents), 187);
        QCOMPARE(ScreenCastNavBar::androidKeyCode(ScreenCastNavBar::NavAction::Power), 26);
    }
    void navigationBarPlacementMath() {
        const QSize nav = ScreenCastNavBar::preferredSize();
        QCOMPARE(nav, QSize(48, 208));
        // 右侧有空间：贴右侧、相对投屏窗口垂直居中。
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(100, 100, 400, 300), QRect(0, 0, 800, 600), nav),
                 QRect(508, 146, 48, 208));
        // 右侧越界、左侧有空间：回退到左侧。
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(500, 100, 280, 400), QRect(0, 0, 800, 600), nav),
                 QRect(444, 196, 48, 208));
        // 两侧都放不下（全屏）：贴工作区右缘。
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(0, 0, 800, 600), QRect(0, 0, 800, 600), nav),
                 QRect(752, 196, 48, 208));
        // 垂直越出工作区下方：钳制在工作区内。
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(100, 400, 400, 500), QRect(0, 0, 800, 600), nav),
                 QRect(508, 392, 48, 208));
        // 垂直越出工作区上方：钳制在工作区内。
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(100, -300, 400, 300), QRect(0, 0, 800, 600), nav),
                 QRect(508, 0, 48, 208));
        // 高 DPI 左侧副屏使用物理像素，保留负坐标和两侧回退。
        const QSize scaled(96, 416);
        const QRect leftWork(-2560, 0, 2560, 1440);
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(-2000, 200, 800, 1200), leftWork, scaled),
                 QRect(-1192, 592, 96, 416));
        QCOMPARE(ScreenCastNavBar::computePlacement(QRect(-600, 100, 560, 1000), leftWork, scaled),
                 QRect(-704, 392, 96, 416));
    }
    void navigationBarWindowCandidateFilter() {
        const QRect regular(100, 100, 400, 700);
        QVERIFY(ScreenCastNavBar::isCastWindowCandidate(true, false, false, regular, "SDL_app"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(false, false, false, regular, "SDL_app"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(true, true, false, regular, "SDL_app"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(true, false, true, regular, "SDL_app"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(true, false, false, QRect(0, 0, 0, 0), "SDL_app"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(true, false, false,
                                                         QRect(-32000, -32000, 199, 34), "ConsoleWindowClass"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(true, false, false, regular, "ConsoleWindowClass"));
        QVERIFY(!ScreenCastNavBar::isCastWindowCandidate(true, false, false, regular, "PseudoConsoleWindow"));
    }
    void autoFitWindowRectMath() {
        const QRect work(0, 0, 1920, 1040);
        const QSize nav = ScreenCastNavBar::preferredSize();
        const QRect portrait(300, 200, 460, 1024);
        const QSize portraitClient(444, 985); // 左右边框各 8px，标题栏和边框合计 39px。
        // 竖屏手机默认放大至工作区 85% 高度，并让画面本身居中。
        const QRect fitted = ScreenCastNavBar::fitWindowRect(portrait, portraitClient, work, nav);
        QVERIFY(fitted.height() < portrait.height());
        QVERIFY(qAbs(fitted.height() - qRound(work.height() * 0.85)) <= 1);
        QVERIFY(fitted.width() <= qRound(work.width() * 0.40));
        QVERIFY(work.contains(fitted));
        QVERIFY(qAbs(fitted.center().x() - work.center().x()) <= 1);
        QVERIFY(qAbs(fitted.center().y() - work.center().y()) <= 1);
        QVERIFY(work.contains(ScreenCastNavBar::computePlacement(fitted, work, nav)));
        const qreal portraitAspect = qreal(fitted.width() - 16) / (fitted.height() - 39);
        QVERIFY(qAbs(portraitAspect - qreal(portraitClient.width()) / portraitClient.height()) < 0.01);

        // 横屏平板先受 40% 宽度限制，不能再占满桌面。
        const QSize wideClient(1600, 1000);
        const QRect wide = ScreenCastNavBar::fitWindowRect(QRect(0, 0, 1616, 1039), wideClient, work, nav);
        QVERIFY(qAbs(wide.width() - qRound(work.width() * 0.40)) <= 1);
        QVERIFY(wide.height() <= qRound(work.height() * 0.70));
        const qreal wideAspect = qreal(wide.width() - 16) / (wide.height() - 39);
        QVERIFY(qAbs(wideAspect - qreal(wideClient.width()) / wideClient.height()) < 0.01);
        QVERIFY(work.contains(wide));
        QVERIFY(qAbs(wide.center().x() - work.center().x()) <= 1);
        QVERIFY(qAbs(wide.center().y() - work.center().y()) <= 1);
        QVERIFY(work.contains(ScreenCastNavBar::computePlacement(wide, work, nav)));

        // 正方形画面沿用横屏高度上限，不能被误判为竖屏手机。
        const QRect square = ScreenCastNavBar::fitWindowRect(
            QRect(0, 0, 616, 639), QSize(600, 600), work, nav);
        QVERIFY(qAbs(square.height() - qRound(work.height() * 0.70)) <= 1);
        QVERIFY(qAbs(square.center().x() - work.center().x()) <= 1);
        QVERIFY(qAbs(square.center().y() - work.center().y()) <= 1);

        // 左侧高 DPI 副屏用物理像素计算，为放大的导航条保留空间。
        const QRect leftWork(-2560, 40, 2560, 1400);
        const QSize scaledNav(96, 416);
        const QRect onLeft = ScreenCastNavBar::fitWindowRect(portrait, portraitClient, leftWork, scaledNav);
        QVERIFY(leftWork.contains(onLeft));
        QVERIFY(onLeft.left() < 0);
        QVERIFY(qAbs(onLeft.center().x() - leftWork.center().x()) <= 1);
        QVERIFY(qAbs(onLeft.center().y() - leftWork.center().y()) <= 1);
        QVERIFY(leftWork.contains(ScreenCastNavBar::computePlacement(onLeft, leftWork, scaledNav)));

        // 工作区过窄时，居中位置须向左退让，为放大的导航条留出完整空间。
        const QRect narrowWork(40, 60, 240, 600);
        const QRect narrow = ScreenCastNavBar::fitWindowRect(
            portrait, portraitClient, narrowWork, scaledNav);
        QVERIFY(narrowWork.contains(narrow));
        QVERIFY(narrow.center().x() < narrowWork.center().x());
        QVERIFY(qAbs(narrow.center().y() - narrowWork.center().y()) <= 1);
        QCOMPARE(narrow.right() + 1 + 8 + scaledNav.width() + 8, narrowWork.right() + 1);
        QVERIFY(narrowWork.contains(ScreenCastNavBar::computePlacement(narrow, narrowWork, scaledNav)));

        // 无效输入原样返回。
        QCOMPARE(ScreenCastNavBar::fitWindowRect(QRect(10, 10, 0, 0), portraitClient, work, nav),
                 QRect(10, 10, 0, 0));
        QCOMPARE(ScreenCastNavBar::fitWindowRect(portrait, QSize(), work, nav), portrait);
    }
    void rememberedCastGeometryTracksWorkAreaAndDevice() {
        const QString serial = QStringLiteral("GEOMETRY_WORK_AREA_PHONE");
        const QRect work(0, 0, 1920, 1040);
        const QRect userRect(220, 140, 640, 480);
        const QSize client(624, 441);
        const QSize nav = ScreenCastNavBar::preferredSize();
        const QVariantMap portrait = ScreenCastWindowState::capture(userRect, client, work, QStringLiteral("DISPLAY1"));
        QVERIFY(!portrait.isEmpty());
        ScreenCastWindowState::save(serial, false, portrait);
        QCOMPARE(ScreenCastWindowState::load(serial, false), portrait);
        QVERIFY(ScreenCastWindowState::load(QStringLiteral("GEOMETRY_OTHER_PHONE"), false).isEmpty());
        QVERIFY(ScreenCastWindowState::load(serial, true).isEmpty());

        const QRect restored = ScreenCastWindowState::restoreRect(userRect, client, work, nav, portrait);
        QVERIFY(qAbs(restored.x() - userRect.x()) <= 1);
        QVERIFY(qAbs(restored.y() - userRect.y()) <= 1);
        QVERIFY(qAbs(restored.width() - userRect.width()) <= 1);
        QVERIFY(qAbs(restored.height() - userRect.height()) <= 1);

        // 工作区变小、位于主屏左侧时，恢复相对位置并避免画面或按钮越界。
        const QRect smallerWork(-1280, 40, 1280, 760);
        const QRect smaller = ScreenCastWindowState::restoreRect(userRect, client, smallerWork, nav, portrait);
        QVERIFY(smallerWork.contains(smaller));
        QVERIFY(smaller.left() < 0);
        QVERIFY(smaller.width() < userRect.width());
        QVERIFY(smaller.right() + 1 + 8 + nav.width() + 8 <= smallerWork.right() + 1);
        const qreal smallerAspect = qreal(smaller.width() - 16) / (smaller.height() - 39);
        QVERIFY(qAbs(smallerAspect - qreal(client.width()) / client.height()) < 0.01);

        // 同一设备的横竖屏与另一个设备各自保留记录，含特殊字符的串号也不串组。
        const QVariantMap landscape = ScreenCastWindowState::capture(
            QRect(100, 200, 900, 600), QSize(884, 561), work, QStringLiteral("DISPLAY2"));
        ScreenCastWindowState::save(serial, true, landscape);
        ScreenCastWindowState::save(QStringLiteral("192.168.1.23:37099/phone"), false, landscape);
        QCOMPARE(ScreenCastWindowState::load(serial, false), portrait);
        QCOMPARE(ScreenCastWindowState::load(serial, true), landscape);
        QCOMPARE(ScreenCastWindowState::load(QStringLiteral("192.168.1.23:37099/phone"), false), landscape);
        QVERIFY(ScreenCastWindowState::load(QStringLiteral("192.168.1.23:37099"), false).isEmpty());
    }
    void rememberedCastGeometryRejectsCorruptGeometry() {
        const QRect work(0, 0, 1920, 1040);
        const QRect userRect(220, 140, 640, 480);
        const QSize client(624, 441);
        const QSize nav = ScreenCastNavBar::preferredSize();
        const QString serial = QStringLiteral("VALID_SAVED_PHONE");
        const QVariantMap valid = ScreenCastWindowState::capture(userRect, client, work, QStringLiteral("DISPLAY1"));
        ScreenCastWindowState::save(serial, true, valid);

        QVariantMap invalid = valid;
        invalid[QStringLiteral("clientWidthRatio")] = QStringLiteral("not-a-number");
        QVERIFY(ScreenCastWindowState::restoreRect(userRect, client, work, nav, invalid).isEmpty());
        ScreenCastWindowState::save(serial, true, invalid);
        QCOMPARE(ScreenCastWindowState::load(serial, true), valid);
        invalid = valid;
        invalid[QStringLiteral("version")] = 999;
        QVERIFY(ScreenCastWindowState::restoreRect(userRect, client, work, nav, invalid).isEmpty());
        ScreenCastWindowState::save(QString(), true, valid);
        QVERIFY(ScreenCastWindowState::load(QString(), true).isEmpty());
    }
    void rememberedCastGeometryIgnoresPersistentSettings() {
        const QString serial = QStringLiteral("LEGACY_GEOMETRY_PHONE");
        const QString key = QStringLiteral("ScreenCast/window-state/v1/") +
            QString::fromLatin1(QCryptographicHash::hash(serial.toUtf8(), QCryptographicHash::Sha256).toHex()) +
            QStringLiteral("/portrait");
        const QRect work(0, 0, 1920, 1040);
        const QVariantMap previous = ScreenCastWindowState::capture(
            QRect(220, 140, 640, 480), QSize(624, 441), work, QStringLiteral("DISPLAY1"));
        QSettings settings;
        settings.setValue(key, previous);
        settings.sync();
        QCOMPARE(settings.status(), QSettings::NoError);
        const QStringList originalKeys = settings.allKeys();
        QVERIFY(ScreenCastWindowState::load(serial, false).isEmpty());

        const QVariantMap current = ScreenCastWindowState::capture(
            QRect(100, 200, 900, 600), QSize(884, 561), work, QStringLiteral("DISPLAY2"));
        ScreenCastWindowState::save(serial, false, current);
        ScreenCastWindowState::save(QStringLiteral("MEMORY_ONLY_GEOMETRY_PHONE"), true, current);
        QCOMPARE(ScreenCastWindowState::load(serial, false), current);
        QCOMPARE(ScreenCastWindowState::load(QStringLiteral("MEMORY_ONLY_GEOMETRY_PHONE"), true), current);
        settings.sync();
        QCOMPARE(settings.allKeys(), originalKeys);
        QCOMPARE(settings.value(key).toMap(), previous);
    }
    void rememberedCastGeometryDoesNotSurviveApplicationExit() {
        const QString settingsPath = fixturePath + QStringLiteral("/window-state-settings");
        const QString serial = QStringLiteral("PROCESS_GEOMETRY_PHONE");
        // Both launches share the same settings directory and device. The first
        // retains its layout until exit; the second must start without it.
        for (const QString mode : {QStringLiteral("save"), QStringLiteral("check-empty")}) {
            QProcess application;
            application.start(QCoreApplication::applicationFilePath(),
                              {QStringLiteral("--cast-window-state-helper"), mode, settingsPath, serial});
            QVERIFY(application.waitForStarted(5000));
            QVERIFY(application.waitForFinished(5000));
            QCOMPARE(application.exitStatus(), QProcess::NormalExit);
            QCOMPARE(application.exitCode(), 0);
        }
    }
    void castWindowAutoFitsOncePerSession() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.setProgram(QCoreApplication::applicationFilePath());
        helper.setArguments({QStringLiteral("--fake-cast-window")});
        helper.start();
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));

        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr,
            5000);
        // 使用真实非客户区尺寸，独立验证画面外框位于工作区中央。
        QVERIFY(SetWindowPos(cast, nullptr, 120, 120, 300, 360, SWP_NOACTIVATE | SWP_NOZORDER));

        ScreenCastNavBar navbar;
        const QRect work = nativeWorkArea(cast);
        const qreal scale = navbar.devicePixelRatioF();
        const QSize navSize(qRound(ScreenCastNavBar::preferredSize().width() * scale),
                            qRound(ScreenCastNavBar::preferredSize().height() * scale));
        const QRect expected = ScreenCastNavBar::fitWindowRect(
            nativeWindowRect(cast), nativeClientSize(cast), work, navSize);
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow(), 5000);

        const QRect fitted = nativeWindowRect(cast);
        QVERIFY(work.contains(fitted));
        QVERIFY(qAbs(fitted.center().x() - work.center().x()) <= 2);
        QVERIFY(qAbs(fitted.center().y() - work.center().y()) <= 2);
        QVERIFY(qAbs(fitted.x() - expected.x()) <= 2);
        QVERIFY(qAbs(fitted.y() - expected.y()) <= 2);
        QVERIFY(qAbs(fitted.width() - expected.width()) <= 2);
        QVERIFY(qAbs(fitted.height() - expected.height()) <= 2);
        QVERIFY(fitted.width() <= qRound(work.width() * 0.40) + 2);
        QVERIFY(fitted.height() <= qRound(work.height() * 0.85) + 2);

        // 每个会话只适配一次：用户手动拖拽缩放后不再被拉回。
        QVERIFY(SetWindowPos(cast, nullptr, 60, 60, 500, 700, SWP_NOACTIVATE | SWP_NOZORDER));
        QTest::qWait(300);
        RECT after{};
        QVERIFY(GetWindowRect(cast, &after));
        QCOMPARE(after.right - after.left, 500);
        QCOMPARE(after.bottom - after.top, 700);

        navbar.detach();
        helper.kill();
        QVERIFY(helper.waitForFinished(3000));
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void castWindowRestoresManualGeometryForSameDevice() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--fake-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        const QString serial = QStringLiteral("REMEMBERED_PHONE");
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId(), serial);
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow(), 5000);
        const QRect work = nativeWorkArea(cast);
        QRect desired(work.x() + 80, work.y() + 90,
                      qMin(420, work.width() / 3), qMin(600, work.height() * 2 / 3));
        QVERIFY(SetWindowPos(cast, nullptr, desired.x(), desired.y(), desired.width(), desired.height(),
                             SWP_NOACTIVATE | SWP_NOZORDER));
        const qreal expectedWidthRatio = qreal(nativeClientSize(cast).width()) / work.width();
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(ScreenCastWindowState::load(serial, false)
            .value(QStringLiteral("clientWidthRatio")).toDouble() - expectedWidthRatio) < 0.001, 2500);
        // 结束前最后一次移动不等待轮询或500ms防抖，detach仍须抓住最新位置。
        desired.translate(37, 29);
        QVERIFY(SetWindowPos(cast, nullptr, desired.x(), desired.y(), 0, 0,
                             SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE));
        navbar.detach();
        const QVariantMap saved = ScreenCastWindowState::load(serial, false);
        QVERIFY(!saved.isEmpty());

        // 新会话从同一方向恢复人工尺寸与位置，不受默认初始布局覆盖。
        QVERIFY(SetWindowPos(cast, nullptr, work.x() + 20, work.y() + 20, 0, 0,
                             SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE));
        ScreenCastNavBar nextSession;
        nextSession.attachToSession(helper.processId(), serial);
        QTRY_VERIFY_WITH_TIMEOUT(nextSession.hasCastWindow(), 5000);
        const QRect restored = nativeWindowRect(cast);
        QVERIFY(qAbs(restored.x() - desired.x()) <= 2);
        QVERIFY(qAbs(restored.y() - desired.y()) <= 2);
        QVERIFY(qAbs(restored.width() - desired.width()) <= 2);
        QVERIFY(qAbs(restored.height() - desired.height()) <= 2);
        nextSession.detach();

        // 另一个设备使用默认布局，不能继承前一设备的人工位置。
        const QString otherSerial = QStringLiteral("ANOTHER_PHONE");
        QVERIFY(ScreenCastWindowState::load(otherSerial, false).isEmpty());
        ScreenCastNavBar otherDevice;
        otherDevice.attachToSession(helper.processId(), otherSerial);
        QTRY_VERIFY_WITH_TIMEOUT(otherDevice.hasCastWindow(), 5000);
        QVERIFY(qAbs(nativeWindowRect(cast).x() - desired.x()) > 20);
        QCOMPARE(ScreenCastWindowState::load(serial, false), saved);
        otherDevice.detach();

        // Simulate a first window already placed by scrcpy. Its true frame can differ
        // from the saved one (for example, if the phone rotated before reconnecting).
        const QRect launchRect = desired.translated(65, 28);
        QVERIFY(SetWindowPos(cast, HWND_TOP, launchRect.x(), launchRect.y(), launchRect.width(), launchRect.height(),
                             SWP_NOACTIVATE));
        ScreenCastNavBar positionedSession;
        positionedSession.attachToSession(helper.processId(), serial, std::nullopt, true);
        QTRY_VERIFY_WITH_TIMEOUT(positionedSession.isVisible(), 1000);
        QCOMPARE(nativeWindowRect(cast), launchRect);
        QVERIFY(navigationPlacementMatches(reinterpret_cast<HWND>(positionedSession.winId()), cast));
        positionedSession.detach();
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void rememberedLayoutIsPassedToScrcpyAtLaunch() {
#ifdef Q_OS_WIN
        const QString serial = QStringLiteral("LAUNCH_LAYOUT_PHONE");
        const QRect work = nativeWorkArea(GetDesktopWindow());
        QVERIFY(work.width() > 640 && work.height() > 480);
        RECT frame{};
        QVERIFY(AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem()));
        const QSize border(frame.right - frame.left, frame.bottom - frame.top);
        const QPoint position = work.topLeft() + QPoint(91, 78);
        const QSize portrait(240, 320);
        const QSize landscape(444, 224);
        ScreenCastWindowState::save(serial, false, ScreenCastWindowState::capture(
            QRect(position, portrait + border), portrait, work, {}));
        ScreenCastWindowState::save(serial, true, ScreenCastWindowState::capture(
            QRect(position, landscape + border), landscape, work, {}));

        MenuWidget menu;
        freeze(menu);
        auto *controller = menu.screenCastController;
        QVERIFY(controller->startWireless(serial));
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        QVERIFY(controller->hasLaunchPlacement());
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QCOMPARE(scrcpyCommands().first(), QJsonArray({"scrcpy", "--always-on-top", "--max-size", "1024",
            "--video-bit-rate", "4M", "--serial", serial,
            "--window-x", QString::number(position.x() - frame.left),
            "--window-y", QString::number(position.y() - frame.top), "--window-height", "224"}));
        controller->stop();
        QTRY_COMPARE(controller->state(), ScreenCastController::Idle);
#else
        QSKIP("Windows-only native window placement");
#endif
    }
    void rememberedCastWindowIgnoresNonNormalGeometry_data() {
        QTest::addColumn<bool>("maximized");
        QTest::newRow("maximized") << true;
        QTest::newRow("minimized") << false;
    }
    void rememberedCastWindowIgnoresNonNormalGeometry() {
#ifdef Q_OS_WIN
        QFETCH(bool, maximized);
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--fake-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        const QString serial = maximized ? QStringLiteral("MAXIMIZED_GEOMETRY_PHONE")
                                         : QStringLiteral("MINIMIZED_GEOMETRY_PHONE");
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId(), serial);
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow(), 5000);
        const QRect work = nativeWorkArea(cast);
        const QRect desired(work.x() + 80, work.y() + 90,
                            qMin(420, work.width() / 3), qMin(600, work.height() * 2 / 3));
        QVERIFY(SetWindowPos(cast, nullptr, desired.x(), desired.y(), desired.width(), desired.height(),
                             SWP_NOACTIVATE | SWP_NOZORDER));
        const qreal expectedWidthRatio = qreal(nativeClientSize(cast).width()) / work.width();
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(ScreenCastWindowState::load(serial, false)
            .value(QStringLiteral("clientWidthRatio")).toDouble() - expectedWidthRatio) < 0.001, 2500);
        const QVariantMap normal = ScreenCastWindowState::load(serial, false);
        QVERIFY(!normal.isEmpty());
        ShowWindow(cast, maximized ? SW_MAXIMIZE : SW_MINIMIZE);
        QTRY_VERIFY_WITH_TIMEOUT(maximized ? IsZoomed(cast) != FALSE : IsIconic(cast) != FALSE, 1500);
        QTest::qWait(750);
        QCOMPARE(ScreenCastWindowState::load(serial, false), normal);
        navbar.detach();
        QCOMPARE(ScreenCastWindowState::load(serial, false), normal);
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void pinButtonTogglesOnlyDesktopWindows() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--fake-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        QVERIFY(SetWindowPos(cast, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        ScreenCastNavBar navbar;
        auto *pin = navbar.findChild<QPushButton *>(QStringLiteral("screenCastPinButton"));
        QVERIFY(pin);
        QVERIFY(pin->isChecked());
        QSignalSpy phoneKeys(&navbar, &ScreenCastNavBar::keyRequested);
        QSignalSpy pinRequests(&navbar, &ScreenCastNavBar::topMostRequested);
        navbar.attachToSession(helper.processId(), QStringLiteral("PIN_PHONE"));
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow(), 5000);
        QVERIFY(pin->isCheckable());
        QVERIFY(!pin->icon().isNull());
        HWND nav = reinterpret_cast<HWND>(navbar.winId());
        QTRY_VERIFY_WITH_TIMEOUT(pin->isChecked() &&
            (GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, 1000);
        QVERIFY(saveSnapshot(&navbar, QStringLiteral("screencast-navbar-pinned.png")));

        pin->click();
        QTRY_VERIFY_WITH_TIMEOUT(!pin->isChecked() &&
            (GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 &&
            (GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, 1000);
        QTest::qWait(200);
        QVERIFY(!pin->isChecked());
        QVERIFY((GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
        QCOMPARE(phoneKeys.count(), 0);
        QCOMPARE(pinRequests.count(), 1);
        QCOMPARE(pinRequests.first().first().toBool(), false);
        QVERIFY(saveSnapshot(&navbar, QStringLiteral("screencast-navbar-unpinned.png")));

        pin->click();
        QTRY_VERIFY_WITH_TIMEOUT(pin->isChecked() &&
            (GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 &&
            (GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, 1000);
        QCOMPARE(phoneKeys.count(), 0);
        QCOMPARE(pinRequests.count(), 2);
        QCOMPARE(pinRequests.last().first().toBool(), true);
        navbar.detach();
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void navigationBarRepairsNativeTopMostDrift_data() {
        QTest::addColumn<bool>("castTopMost");
        QTest::addColumn<bool>("detachWithoutPolling");
        QTest::newRow("normal-cast-topmost-navigation") << false << false;
        QTest::newRow("topmost-cast-normal-navigation") << true << false;
        QTest::newRow("detach-topmost-navigation") << false << true;
    }
    void navigationBarRepairsNativeTopMostDrift() {
#ifdef Q_OS_WIN
        QFETCH(bool, castTopMost);
        QFETCH(bool, detachWithoutPolling);
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--fake-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        QVERIFY(SetWindowPos(cast, castTopMost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow() && navbar.isVisible(), 5000);
        const HWND nav = reinterpret_cast<HWND>(navbar.winId());
        QTRY_COMPARE_WITH_TIMEOUT((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0,
                                  castTopMost, 1000);
        navbar.m_pollTimer.stop();

        // Qt show/recreation and native window operations can change this
        // window's band independently of the cast window's last known state.
        QVERIFY(SetWindowPos(nav, castTopMost ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QVERIFY(SetWindowPos(cast, castTopMost ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QCOMPARE((GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, castTopMost);
        QCOMPARE((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, !castTopMost);

        if (detachWithoutPolling) {
            navbar.detach();
            QVERIFY(!navbar.isVisible());
            QVERIFY((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
            return;
        }
        navbar.updatePlacement();
        QCOMPARE((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, castTopMost);
        QCOMPARE(reinterpret_cast<quintptr>(GetWindow(cast, GW_HWNDPREV)),
                 reinterpret_cast<quintptr>(nav));
        auto *pin = navbar.findChild<QPushButton *>(QStringLiteral("screenCastPinButton"));
        QVERIFY(pin);
        QCOMPARE(pin->isChecked(), castTopMost);
        navbar.detach();
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void menuPinChoiceReachesControllerAndReplacementWindow() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(),
                     {QStringLiteral("--fake-cast-window"), QStringLiteral("--topmost-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        MenuWidget menu;
        freeze(menu);
        auto *controller = menu.screenCastController;
        auto *navbar = menu.screenCastNavBar;
        QVERIFY(!controller->topMostPreference().has_value());
        controller->sessionWindowAppeared(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar->hasCastWindow() && navbar->isVisible(), 5000);
        auto *pin = navbar->findChild<QPushButton *>(QStringLiteral("screenCastPinButton"));
        QVERIFY(pin);
        QVERIFY(pin->isChecked());
        pin->click();
        QTRY_VERIFY_WITH_TIMEOUT(controller->topMostPreference() == std::optional<bool>(false), 1000);
        controller->sessionEnded();
        QVERIFY(!navbar->isTracking());
        QVERIFY(SetWindowPos(cast, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        controller->sessionWindowAppeared(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar->hasCastWindow() && !pin->isChecked() &&
            (GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, 1500);
        controller->sessionEnded();
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void unpinnedNavigationStaysBehindCoveringWindow() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--fake-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        QVERIFY(SetWindowPos(cast, HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow() && navbar.isVisible(), 5000);
        const HWND nav = reinterpret_cast<HWND>(navbar.winId());
        QWidget coveringWindow(nullptr, Qt::Window | Qt::FramelessWindowHint);
        coveringWindow.setAttribute(Qt::WA_ShowWithoutActivating);
        coveringWindow.setWindowTitle(QStringLiteral("Unrelated covering window"));
        coveringWindow.show();
        const HWND covering = reinterpret_cast<HWND>(coveringWindow.winId());
        const QRect frame = visibleFrame(cast);
        QVERIFY(!frame.isEmpty());
        const auto moveCover = [covering](const QRect &rect) {
            return SetWindowPos(covering, HWND_TOP, rect.x(), rect.y(), rect.width(), rect.height(),
                                SWP_NOACTIVATE);
        };
        QRect partial = frame;
        // Leave the side of the cast opposite the bar visible, while covering the bar itself.
        if (nativeWindowRect(nav).center().x() > frame.center().x())
            partial.setLeft(frame.center().x());
        else
            partial.setRight(frame.center().x());
        QVERIFY(moveCover(partial.united(nativeWindowRect(nav))));
        QVERIFY(SetWindowPos(cast, covering, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QVERIFY((GetWindowLongPtrW(covering, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
        QTRY_VERIFY_WITH_TIMEOUT(nativeWindowIsAbove(covering, nav) &&
                                 GetWindow(cast, GW_HWNDPREV) == nav, 1000);
        QTest::qWait(200);
        QVERIFY(navbar.isVisible());
        QVERIFY(nativeWindowIsAbove(covering, nav));
        QVERIFY(nativeWindowIsAbove(covering, cast));
        QVERIFY((GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
        QVERIFY((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);

        // Cover the entire cast without touching the bar, as when another tool sits over the video.
        QVERIFY(moveCover(frame));
        QVERIFY(visibleFrame(covering).contains(frame));
        QVERIFY(!visibleFrame(covering).intersects(nativeWindowRect(nav)));
        QTRY_VERIFY_WITH_TIMEOUT(!navbar.isVisible(), 1000);
        QVERIFY(navbar.hasCastWindow());
        QVERIFY(IsWindowVisible(cast));
        QVERIFY(!IsIconic(cast));
        QVERIFY(SetWindowPos(nav, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QTRY_VERIFY_WITH_TIMEOUT((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, 1000);
        QVERIFY(!navbar.isVisible());

        // Moving the cover away exposes the cast even though the cover is still higher in Z order.
        QVERIFY(moveCover(frame.translated(frame.width(), 0)));
        QTRY_VERIFY_WITH_TIMEOUT(navbar.isVisible(), 1000);
        QTRY_VERIFY_WITH_TIMEOUT(GetWindow(cast, GW_HWNDPREV) == nav, 1000);
        QVERIFY(nativeWindowIsAbove(covering, nav));

        QVERIFY(moveCover(frame));
        QTRY_VERIFY_WITH_TIMEOUT(!navbar.isVisible(), 1000);
        QVERIFY(SetWindowPos(covering, cast, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QTRY_VERIFY_WITH_TIMEOUT(navbar.isVisible() && GetWindow(cast, GW_HWNDPREV) == nav, 1000);
        QVERIFY(nativeWindowIsAbove(cast, covering));
        navbar.detach();
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void unpinChoiceSurvivesCastWindowChanges_data() {
        QTest::addColumn<bool>("recreate");
        QTest::addColumn<bool>("restore");
        QTest::newRow("native-topmost-drift") << false << false;
        QTest::newRow("restored-window") << false << true;
        QTest::newRow("same-process-replacement") << true << false;
    }
    void unpinChoiceSurvivesCastWindowChanges() {
#ifdef Q_OS_WIN
        QFETCH(bool, recreate);
        QFETCH(bool, restore);
        QProcess helper;
        QStringList arguments{QStringLiteral("--fake-cast-window"), QStringLiteral("--topmost-cast-window")};
        if (recreate) arguments.append(QStringLiteral("--recreate-cast-window"));
        helper.start(QCoreApplication::applicationFilePath(), arguments);
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow() && navbar.isVisible(), 5000);
        auto *pin = navbar.findChild<QPushButton *>(QStringLiteral("screenCastPinButton"));
        QVERIFY(pin);
        QVERIFY(pin->isChecked());
        const HWND nav = reinterpret_cast<HWND>(navbar.winId());
        pin->click();
        QTRY_VERIFY_WITH_TIMEOUT(!pin->isChecked() &&
            (GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 &&
            (GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, 1000);

        if (recreate) {
            const HWND original = cast;
            QVERIFY(PostMessageW(cast, WM_CLOSE, 0, 0));
            QTRY_VERIFY_WITH_TIMEOUT(
                (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr &&
                cast != original && navbar.m_castHwnd == cast, 5000);
        } else {
            if (restore) {
                ShowWindow(cast, SW_MINIMIZE);
                QTRY_VERIFY_WITH_TIMEOUT(!navbar.isVisible(), 1000);
            }
            QVERIFY(SetWindowPos(cast, HWND_TOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
            QVERIFY(SetWindowPos(nav, HWND_TOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
            if (restore) ShowWindow(cast, SW_RESTORE);
        }
        QTRY_VERIFY_WITH_TIMEOUT(navbar.isVisible() && !pin->isChecked() &&
            (GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 &&
            (GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, 1500);
        QTest::qWait(250);
        QVERIFY(!pin->isChecked());
        QVERIFY((GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
        QVERIFY((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);

        navbar.detach();
        QVERIFY(SetWindowPos(cast, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        navbar.attachToSession(helper.processId(), QString(), false);
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow() && !pin->isChecked() &&
            (GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 &&
            (GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, 1500);
        navbar.detach();
        QVERIFY(SetWindowPos(cast, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QTRY_VERIFY_WITH_TIMEOUT((GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, 1000);
        navbar.attachToSession(helper.processId());
        QTRY_COMPARE_WITH_TIMEOUT(static_cast<HWND>(navbar.m_castHwnd), cast, 1500);
        QVERIFY((GetWindowLongPtrW(cast, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
        QTRY_VERIFY_WITH_TIMEOUT(pin->isChecked(), 1500);
        QTRY_VERIFY_WITH_TIMEOUT((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, 1500);
        navbar.detach();
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void navigationBarFollowsForeignCastWindow() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.setProgram(QCoreApplication::applicationFilePath());
        helper.setArguments({QStringLiteral("--fake-cast-window")});
        helper.start();
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));

        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow(), 5000);
        QVERIFY(navbar.isTracking());

        HWND cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow");
        QVERIFY(cast);
        HWND nav = reinterpret_cast<HWND>(navbar.winId());

        // 导航条应贴在画面窗口右侧，并在画面移动后继续跟随，而不是停在原处。
        QVERIFY(SetWindowPos(cast, nullptr, 120, 120, 420, 640, SWP_NOACTIVATE | SWP_NOZORDER));
        QTRY_VERIFY_WITH_TIMEOUT(
            qAbs(visibleFrame(nav).left() - (visibleFrame(cast).right() + 1 + 8)) <= 2, 2000);
        const int firstLeft = visibleFrame(nav).left();
        QVERIFY(SetWindowPos(cast, nullptr, 520, 160, 420, 640, SWP_NOACTIVATE | SWP_NOZORDER));
        QTRY_VERIFY_WITH_TIMEOUT(
            visibleFrame(nav).left() != firstLeft &&
            qAbs(visibleFrame(nav).left() - (visibleFrame(cast).right() + 1 + 8)) <= 2, 2000);

        // 导航条必须位于画面窗口正上方：画面盖住按钮原位置时按钮仍然可点。
        QTRY_COMPARE_WITH_TIMEOUT(
            reinterpret_cast<quintptr>(GetWindow(cast, GW_HWNDPREV)),
            reinterpret_cast<quintptr>(nav), 2000);

        navbar.detach();
        QVERIFY(!navbar.hasCastWindow());
        helper.kill();
        QVERIFY(helper.waitForFinished(3000));
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void navigationBarUsesWindowEvents_data() {
        QTest::addColumn<bool>("minimized");
        QTest::addColumn<bool>("nativeEvents");
        QTest::newRow("hidden") << false << true;
        QTest::newRow("minimized") << true << true;
        QTest::newRow("polling-fallback") << false << false;
    }
    void navigationBarUsesWindowEvents() {
#ifdef Q_OS_WIN
        QFETCH(bool, minimized);
        QFETCH(bool, nativeEvents);
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--fake-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow() && navbar.isVisible(), 5000);
        HWND cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow");
        QVERIFY(cast);
        HWND nav = reinterpret_cast<HWND>(navbar.winId());
        QVERIFY(navbar.m_windowEvents);
        QCOMPARE(navbar.m_pollTimer.interval(), 200);
        if (nativeEvents) {
            // The watchdog cannot account for any movement or visibility change in these rows.
            navbar.m_pollTimer.stop();
        } else {
            navbar.stopWindowEvents();
            navbar.updatePlacement();
            QVERIFY(navbar.m_followTimer.isActive());
            QVERIFY(navbar.m_followTimer.interval() <= 20);
        }

        ShowWindow(cast, minimized ? SW_MINIMIZE : SW_HIDE);
        QTRY_VERIFY_WITH_TIMEOUT(!navbar.isVisible(), 1000);
        QVERIFY(navbar.hasCastWindow());
        QTRY_VERIFY(!navbar.m_followTimer.isActive());

        // Re-read geometry when the window becomes visible and follow subsequent movement.
        QElapsedTimer restored;
        restored.start();
        ShowWindow(cast, minimized ? SW_RESTORE : SW_SHOWNOACTIVATE);
        // Expose the restored window even if a different application has focus.
        QVERIFY(SetWindowPos(cast, HWND_TOP, 80, 90, 360, 520, SWP_NOACTIVATE));
        QTRY_VERIFY_WITH_TIMEOUT(navbar.isVisible() && navigationPlacementMatches(nav, cast), 750);
        QVERIFY2(restored.elapsed() < 750, "Restoring a cast window must promptly resume navigation");
        qInfo() << "Navigation restore latency:" << restored.elapsed() << "ms";
        QVERIFY(SetWindowPos(cast, nullptr, 220, 160, 400, 580, SWP_NOACTIVATE | SWP_NOZORDER));
        QTRY_VERIFY_WITH_TIMEOUT(navigationPlacementMatches(nav, cast), 500);
        if (nativeEvents) {
            QTRY_VERIFY(!navbar.m_followTimer.isActive());
            QSignalSpy checks(&navbar.m_followTimer, &QTimer::timeout);
            QTest::qWait(250);
            QCOMPARE(checks.count(), 0);
        } else {
            QVERIFY(navbar.m_followTimer.isActive());
        }

        navbar.detach();
        QVERIFY(!navbar.isTracking());
        QVERIFY(!navbar.isVisible());
        QVERIFY(!navbar.m_pollTimer.isActive());
        QVERIFY(!navbar.m_followTimer.isActive());
        QVERIFY(!navbar.m_attachTimer.isActive());
        QVERIFY(!navbar.m_windowEvents);
        helper.kill();
        QVERIFY(helper.waitForFinished(3000));
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void navigationBarReattachesAfterInactiveWindowRecreation() {
#ifdef Q_OS_WIN
        QProcess helper;
        helper.start(QCoreApplication::applicationFilePath(),
                     {QStringLiteral("--fake-cast-window"), QStringLiteral("--recreate-cast-window")});
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) { helper.kill(); helper.waitForFinished(3000); }
        });
        QVERIFY(helper.waitForStarted(5000));
        HWND cast = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (cast = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr, 5000);
        QVERIFY(SetWindowPos(cast, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        ScreenCastNavBar navbar;
        navbar.attachToSession(helper.processId());
        QTRY_VERIFY_WITH_TIMEOUT(navbar.hasCastWindow() && navbar.isVisible(), 5000);
        HWND nav = reinterpret_cast<HWND>(navbar.winId());
        QTRY_VERIFY_WITH_TIMEOUT((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, 1000);
        ShowWindow(cast, SW_MINIMIZE);
        QTRY_VERIFY_WITH_TIMEOUT(!navbar.isVisible() && navbar.m_pollTimer.interval() >= 100, 1000);
        QVERIFY(PostMessageW(cast, WM_CLOSE, 0, 0));
        QTRY_VERIFY_WITH_TIMEOUT(!IsWindow(cast), 3000);
        HWND replacement = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (replacement = windowByTitle(static_cast<DWORD>(helper.processId()), L"FakeCastWindow")) != nullptr,
            3000);
        QVERIFY(replacement != cast);
        QTRY_VERIFY_WITH_TIMEOUT(navbar.m_castHwnd == replacement && navbar.isVisible(), 1500);
        QTRY_VERIFY_WITH_TIMEOUT(navigationPlacementMatches(nav, replacement), 1000);
        QVERIFY(navbar.m_windowEvents);
        QCOMPARE(navbar.m_pollTimer.interval(), 200);
        QVERIFY((GetWindowLongPtrW(nav, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
        QVERIFY(!navbar.m_attachTimer.isActive());

        navbar.detach();
        helper.kill();
        QVERIFY(helper.waitForFinished(3000));
#else
        QSKIP("Windows-only native window tracking");
#endif
    }
    void navigationKeysFollowSessionLifecycle() {
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        MenuWidget menu;
        auto *controller = menu.screenCastController;
        auto *navbar = menu.screenCastNavBar;
        navbar->setAttribute(Qt::WA_DontShowOnScreen);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        // 会话开始即进入跟踪；替身 scrcpy 无窗口，导航条等待而不显示。
        QVERIFY(navbar->isTracking());
        QVERIFY(!navbar->hasCastWindow());
        QVERIFY(!navbar->isVisible());
        // 点击导航条按钮：通过 adb input keyevent 发送对应按键。
        QPushButton *back = nullptr; QPushButton *home = nullptr; QPushButton *recents = nullptr;
        QPushButton *power = nullptr;
        for (QPushButton *button : navbar->findChildren<QPushButton *>()) {
            if (button->accessibleName() == QStringLiteral("返回")) back = button;
            if (button->accessibleName() == QStringLiteral("主页")) home = button;
            if (button->accessibleName() == QStringLiteral("多任务")) recents = button;
            if (button->accessibleName() == QStringLiteral("亮屏/息屏")) power = button;
        }
        QVERIFY(back && home && recents && power);
        back->click();
        QTRY_COMPARE(adbKeyCommands().size(), 1);
        QCOMPARE(adbKeyCommands().first(), QJsonArray({"adb", "-s", "PHONE_A",
            "shell", "input", "keyevent", "4"}));
        home->click();
        recents->click();
        QTRY_COMPARE(adbKeyCommands().size(), 3);
        QVERIFY(adbKeyCommands().contains(QJsonArray({"adb", "-s", "PHONE_A",
            "shell", "input", "keyevent", "3"})));
        QVERIFY(adbKeyCommands().contains(QJsonArray({"adb", "-s", "PHONE_A",
            "shell", "input", "keyevent", "187"})));
        power->click();
        QTRY_COMPARE(adbKeyCommands().size(), 4);
        QVERIFY(adbKeyCommands().contains(QJsonArray({"adb", "-s", "PHONE_A",
            "shell", "input", "keyevent", "26"})));
        // 会话结束：停止跟踪，按键不再发送。
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(controller->state(), ScreenCastController::Idle);
        QVERIFY(!navbar->isTracking());
        QVERIFY(!navbar->hasCastWindow());
        back->click();
        QTest::qWait(200);
        QCOMPARE(adbKeyCommands().size(), 4);
    }
    void failedStartKeepsAutoCastAndRetries() {
        QVERIFY(QFile::rename(fixturePath + "/scrcpy.exe", fixturePath + "/missing-scrcpy.exe"));
        MenuWidget menu;
        freeze(menu);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        auto *button = menu.buttons[MenuWidget::ScreenCast];
        button->click();
        QTRY_VERIFY(menu.screenCastController->m_retryTimer.isActive());
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(menu.screenCastController->m_autoCastEnabled);
        QVERIFY(button->text().isEmpty());
        QVERIFY(button->isEnabled());
        QVERIFY(menu.screenCastSpinnerTimer->isActive());
        QVERIFY(button->toolTip().contains(QStringLiteral("无法启动")));
        QVERIFY(QFile::rename(fixturePath + "/missing-scrcpy.exe", fixturePath + "/scrcpy.exe"));
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Streaming);
    }
    void normalWindowCloseRestartsWithoutBackoff() {
        ScreenCastController controller;
        // An exaggerated failure delay proves normal closes do not use it.
        controller.m_retryTimer.setInterval(10000);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QElapsedTimer reopening;
        bool usedBackoff = false;
        connect(&controller, &ScreenCastController::stateChanged, this, [&] {
            if (controller.state() == ScreenCastController::WaitingForDevice) {
                reopening.start();
                usedBackoff |= controller.m_retryTimer.isActive();
            }
        });
        for (int close = 0; close < 3; ++close) {
            reopening.invalidate();
            QVERIFY(writeFile(fixturePath + "/close-request.txt", "close"));
            QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), close + 2, 1500);
            QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
            QVERIFY(reopening.isValid());
            QVERIFY(!usedBackoff);
            QVERIFY2(reopening.elapsed() < 1500, "Normal window close was delayed by failure backoff");
            qInfo() << "Normal close-to-restart:" << reopening.elapsed() << "ms";
            // Device-info notifications must not launch another replacement.
            for (int update = 0; update < 5; ++update) controller.checkDevice();
            QTest::qWait(100);
            QCOMPARE(scrcpyCommands().size(), close + 2);
        }
        QCOMPARE(controller.m_retryTimer.interval(), 10000);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        QTest::qWait(150);
        QCOMPARE(scrcpyCommands().size(), 4);
    }
    void manualCancelDuringImmediateRestartRemainsStopped() {
        MenuWidget menu;
        freeze(menu);
        auto *controller = menu.screenCastController;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        auto *button = menu.buttons[MenuWidget::ScreenCast];
        button->click();
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        bool canceled = false;
        connect(controller, &ScreenCastController::stateChanged, this, [&] {
            if (controller->state() == ScreenCastController::WaitingForDevice) {
                canceled = true;
                button->click();
            }
        });
        QVERIFY(writeFile(fixturePath + "/close-request.txt", "close"));
        QTRY_COMPARE(controller->state(), ScreenCastController::Idle);
        QVERIFY(canceled);
        QVERIFY(!controller->m_autoCastEnabled);
        QVERIFY(!controller->m_retryTimer.isActive());
        QTest::qWait(250);
        QCOMPARE(scrcpyCommands().size(), 1);
    }
    void automaticUsbRestartRetainsManualTopMostChoice() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QVERIFY(scrcpyCommands().first().contains(QStringLiteral("--always-on-top")));
        controller.setTopMostPreference(false);
        QVERIFY(controller.topMostPreference().has_value());
        QVERIFY(controller.topMostPreference() == std::optional<bool>(false));
        QVERIFY(writeFile(fixturePath + "/close-request.txt", "close"));
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 2, 1500);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        int topMostLaunches = 0;
        for (const auto &command : scrcpyCommands())
            if (command.contains(QStringLiteral("--always-on-top"))) ++topMostLaunches;
        QCOMPARE(topMostLaunches, 1);
        QVERIFY(controller.topMostPreference() == std::optional<bool>(false));

        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 3);
        topMostLaunches = 0;
        for (const auto &command : scrcpyCommands())
            if (command.contains(QStringLiteral("--always-on-top"))) ++topMostLaunches;
        QCOMPARE(topMostLaunches, 2);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void leaseSuspendsCastAndDefersRestart() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(10000);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(
            &operation, nullptr, DeviceOperationLease::OperationKind::Fastboot));
        QTRY_COMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller.m_retryTimer.isActive());
        QTest::qWait(150);
        QCOMPARE(scrcpyCommands().size(), 1);
        DeviceOperationLease::release(&operation);
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 2, 1500);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
    }
    void leaseReleaseWithoutSignalStillRestarts() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(80);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(
            &operation, nullptr, DeviceOperationLease::OperationKind::Fastboot));
        QTRY_COMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller.m_retryTimer.isActive());
        QTest::qWait(150);
        QCOMPARE(scrcpyCommands().size(), 1);
        // Simulate a missed/dropped lease release notification: the periodic
        // fallback must still recover the cast instead of waiting forever.
        {
            QSignalBlocker blocker(DeviceOperationLease::instance());
            DeviceOperationLease::release(&operation);
        }
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 2, 1500);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void leaseSuspendsActiveUsbCastBeforeOperation() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QPointer<QProcess> oldProcess = controller.m_process;
        QVERIFY(oldProcess);
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(
            &operation, nullptr, DeviceOperationLease::OperationKind::Fastboot));
        bool ready = false;
        DeviceOperationLease::whenReady(this, [&](bool ok) {
            QVERIFY(ok);
            QVERIFY(!oldProcess || oldProcess->state() == QProcess::NotRunning);
            ready = true;
        });
        QTRY_VERIFY(ready);
        QVERIFY(!controller.m_process);
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller.m_autoCastEnabled);
        QVERIFY(controller.m_retryTimer.isActive());
        QCOMPARE(scrcpyCommands().size(), 1);
        DeviceOperationLease::release(&operation);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ScreenCastController::Streaming, 2000);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void leaseHeldDoesNotRestartCastUntilRelease() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(50);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(
            &operation, nullptr, DeviceOperationLease::OperationKind::Fastboot));
        QTest::qWait(300);
        controller.tryStart();
        controller.checkDevice();
        QCOMPARE(scrcpyCommands().size(), 1);
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        DeviceOperationLease::release(&operation);
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ScreenCastController::Streaming, 2000);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        controller.toggle();
    }
    void releaseWhileFastbootDoesNotRestartCast() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(
            &operation, nullptr, DeviceOperationLease::OperationKind::Fastboot));
        DeviceManager::instance()->setDetectedDevice(DeviceManager::Fastboot, "PHONE_A");
        DeviceOperationLease::release(&operation);
        QTest::qWait(800);
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller.m_autoCastEnabled);
        QCOMPARE(scrcpyCommands().size(), 1);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void leaseLeavesWirelessCastRunning() {
        ScreenCastController controller;
        QString error;
        QVERIFY(controller.startWireless(QStringLiteral("192.168.1.23:37099"), &error));
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QPointer<QProcess> process = controller.m_process;
        QVERIFY(process);
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(
            &operation, nullptr, DeviceOperationLease::OperationKind::Fastboot));
        QTest::qWait(300);
        QCOMPARE(controller.state(), ScreenCastController::Streaming);
        QVERIFY(controller.m_process);
        QCOMPARE(scrcpyCommands().size(), 1);
        DeviceOperationLease::release(&operation);
        QTest::qWait(300);
        QCOMPARE(controller.state(), ScreenCastController::Streaming);
        QCOMPARE(scrcpyCommands().size(), 1);
        controller.stop();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void genericLeaseKeepsUsbCastRunning() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QPointer<QProcess> process = controller.m_process;
        QVERIFY(process);
        QObject operation;
        // 安装/文件传输等 Generic 操作不占 Fastboot 端点，投屏应继续。
        QVERIFY(DeviceOperationLease::acquire(&operation));
        QTest::qWait(300);
        QCOMPARE(controller.state(), ScreenCastController::Streaming);
        QVERIFY(controller.m_process);
        QCOMPARE(scrcpyCommands().size(), 1);
        DeviceOperationLease::release(&operation);
        QTest::qWait(300);
        QCOMPARE(controller.state(), ScreenCastController::Streaming);
        QCOMPARE(scrcpyCommands().size(), 1);
        controller.stop();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void failedRestartAfterNormalCloseStillBacksOff() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(600);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QVERIFY(writeFile(fixturePath + "/behavior.txt", "fail"));
        QVERIFY(writeFile(fixturePath + "/close-request.txt", "close"));
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 2, 1500);
        QTRY_VERIFY(controller.m_retryTimer.isActive());
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QCOMPARE(controller.m_retryTimer.interval(), 600);
        QVERIFY(writeFile(fixturePath + "/behavior.txt", ""));
        for (int update = 0; update < 5; ++update) controller.checkDevice();
        QTest::qWait(100);
        QCOMPARE(scrcpyCommands().size(), 2);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 3);
    }
    void fastRestartRechecksDeviceBeforeLaunch() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(10000);
        auto *manager = DeviceManager::instance();
        manager->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        connect(&controller, &ScreenCastController::stateChanged, this, [&] {
            if (controller.state() == ScreenCastController::WaitingForDevice)
                manager->setDetectedDevice(DeviceManager::None, {});
        });
        QVERIFY(writeFile(fixturePath + "/close-request.txt", "close"));
        QTRY_COMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(!controller.m_retryTimer.isActive());
        QTest::qWait(150);
        QCOMPARE(scrcpyCommands().size(), 1);
        manager->setDetectedDevice(DeviceManager::ADB, "PHONE_B");
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 2, 1500);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QVERIFY(scrcpyCommands().contains(QJsonArray{"scrcpy", "--always-on-top", "--max-size", "1024",
            "--video-bit-rate", "4M", "--serial", "PHONE_B"}));
    }
    void processExitAutomaticallyRestarts_data() {
        QTest::addColumn<QByteArray>("behavior");
        QTest::newRow("start-failed") << QByteArray("fail");
        QTest::newRow("crashed") << QByteArray("crash");
    }
    void processExitAutomaticallyRestarts() {
        QFETCH(QByteArray, behavior);
        QVERIFY(writeFile(fixturePath + "/behavior.txt", behavior));
        MenuWidget menu;
        freeze(menu);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Streaming);
        QTRY_VERIFY(menu.screenCastController->m_retryTimer.isActive());
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(menu.screenCastController->m_autoCastEnabled);
        QVERIFY(menu.buttons[MenuWidget::ScreenCast]->text().isEmpty());
        QVERIFY(menu.screenCastSpinnerTimer->isActive());
        QCOMPARE(scrcpyCommands().size(), 1);
        QVERIFY(writeFile(fixturePath + "/behavior.txt", ""));
        // Information refresh must not bypass the backoff or launch duplicates.
        for (int i = 0; i < 5; ++i) menu.screenCastController->checkDevice();
        QTest::qWait(100);
        QCOMPARE(scrcpyCommands().size(), 1);
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        QVERIFY(!menu.screenCastController->m_autoCastEnabled);
        QVERIFY(!menu.screenCastController->m_retryTimer.isActive());
    }
    void audioFailureFallsBackToNoAudio() {
        QVERIFY(writeFile(fixturePath + "/behavior.txt", "audio-fail"));
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_VERIFY_WITH_TIMEOUT(controller.state() == ScreenCastController::Streaming
                                     && controller.statusText().contains(QStringLiteral("无声音")),
                                 5000);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        int withAudio = 0;
        int withoutAudio = 0;
        for (const auto &command : scrcpyCommands()) {
            if (command.contains(QStringLiteral("--no-audio"))) ++withoutAudio;
            else ++withAudio;
        }
        QCOMPARE(withAudio, 1);
        QCOMPARE(withoutAudio, 1);

        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        QVERIFY(writeFile(fixturePath + "/behavior.txt", ""));
        controller.toggle();
        QTRY_COMPARE_WITH_TIMEOUT(controller.state(), ScreenCastController::Streaming, 5000);
        QTRY_COMPARE(scrcpyCommands().size(), 3);
        withAudio = withoutAudio = 0;
        for (const auto &command : scrcpyCommands()) {
            if (command.contains(QStringLiteral("--no-audio"))) ++withoutAudio;
            else ++withAudio;
        }
        QCOMPARE(withAudio, 2);
        QCOMPARE(withoutAudio, 1);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void wirelessAudioFailureFallsBackToNoAudio() {
        QVERIFY(writeFile(fixturePath + "/behavior.txt", "audio-fail"));
        ScreenCastController controller;
        QVERIFY(controller.startWireless("PHONE_A"));
        QTRY_VERIFY_WITH_TIMEOUT(controller.state() == ScreenCastController::Streaming
                                     && controller.statusText().contains(QStringLiteral("无声音")),
                                 5000);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        QVERIFY(controller.isWireless());
        QCOMPARE(controller.currentSerial(), QString("PHONE_A"));
        int withoutAudio = 0;
        for (const auto &command : scrcpyCommands())
            if (command.contains(QStringLiteral("--no-audio"))) ++withoutAudio;
        QCOMPARE(withoutAudio, 1);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
    }
    void disconnectAndReplacementReconnectCurrentSession_data() {
        QTest::addColumn<int>("mode"); QTest::addColumn<QString>("serial");
        QTest::newRow("disconnect") << int(DeviceManager::None) << QString();
        QTest::newRow("replacement") << int(DeviceManager::ADB) << QString("PHONE_B");
        QTest::newRow("mode-change") << int(DeviceManager::Fastboot) << QString("PHONE_A");
    }
    void disconnectAndReplacementReconnectCurrentSession() {
        QFETCH(int, mode); QFETCH(QString, serial);
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        DeviceManager::instance()->setDetectedDevice(static_cast<DeviceManager::DeviceMode>(mode), serial);
        QTRY_COMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller.m_autoCastEnabled);
        QVERIFY(!controller.m_process);
        QTest::qWait(80);
        QCOMPARE(scrcpyCommands().size(), 1);
        const QString returningSerial = mode == int(DeviceManager::ADB) ? serial : QString("PHONE_A");
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, returningSerial);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        QVERIFY(scrcpyCommands().contains(QJsonArray{"scrcpy", "--always-on-top", "--max-size", "1024",
            "--video-bit-rate", "4M", "--serial", returningSerial}));
    }
    void leaseDefersStartAndDoesNotBlockStop() {
        ScreenCastController controller;
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(&operation));
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTest::qWait(80);
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(scrcpyCommands().isEmpty());
        DeviceOperationLease::release(&operation);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QVERIFY(DeviceOperationLease::acquire(&operation));
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        QCOMPARE(DeviceOperationLease::owner(), &operation);
        DeviceOperationLease::release(&operation);
    }
    void cancelDuringProcessStart() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        // Windows may emit started synchronously from start(). Cancel when the
        // controller announces Starting, including the pre-launch interval.
        bool canceled = false;
        connect(&controller, &ScreenCastController::stateChanged, this, [&] {
            if (controller.state() == ScreenCastController::Starting) {
                canceled = true; controller.toggle();
            }
        });
        controller.toggle(); controller.tryStart();
        QVERIFY(canceled);
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        QVERIFY(!controller.m_process);
        QVERIFY(scrcpyCommands().isEmpty());
    }
    void startupTimeoutAutomaticallyRetries() {
        ScreenCastController controller;
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        // Suppress only the fake process's start notification to emulate an
        // uncompleted OS launch; the real timeout path must kill this process.
        bool suppressFirstStart = true;
        connect(&controller, &ScreenCastController::stateChanged, this, [&] {
            if (suppressFirstStart && controller.state() == ScreenCastController::Starting) {
                suppressFirstStart = false;
                QObject::disconnect(controller.m_process, &QProcess::started, &controller, nullptr);
            }
        });
        controller.m_startTimer.setInterval(40);
        controller.toggle(); controller.tryStart();
        QCOMPARE(controller.state(), ScreenCastController::Starting);
        QTRY_COMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller.m_autoCastEnabled);
        QVERIFY(controller.statusText().contains(QStringLiteral("超时")));
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
    }
    void cancelRetryCannotRestartLater() {
        QVERIFY(QFile::rename(fixturePath + "/scrcpy.exe", fixturePath + "/missing-scrcpy.exe"));
        MenuWidget menu;
        freeze(menu);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        auto *controller = menu.screenCastController;
        controller->m_retryTimer.setInterval(120);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_VERIFY(controller->m_retryTimer.isActive());
        menu.buttons[MenuWidget::ScreenCast]->click();
        QCOMPARE(controller->state(), ScreenCastController::Idle);
        QVERIFY(!controller->m_autoCastEnabled);
        QVERIFY(!controller->m_retryTimer.isActive());
        QVERIFY(QFile::rename(fixturePath + "/missing-scrcpy.exe", fixturePath + "/scrcpy.exe"));
        DeviceManager::instance()->setDetectedDevice(DeviceManager::None, {});
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTest::qWait(300);
        QVERIFY(scrcpyCommands().isEmpty());
        QCOMPARE(controller->state(), ScreenCastController::Idle);
    }
    void manualCancelWhileDisconnectIsStopping() {
        MenuWidget menu;
        freeze(menu);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        auto *controller = menu.screenCastController;
        controller->m_retryTimer.setInterval(80);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        bool canceled = false;
        connect(controller, &ScreenCastController::stateChanged, this, [&] {
            if (!canceled && controller->state() == ScreenCastController::Stopping) {
                canceled = true;
                QVERIFY(menu.buttons[MenuWidget::ScreenCast]->isEnabled());
                menu.buttons[MenuWidget::ScreenCast]->click();
            }
        });
        DeviceManager::instance()->setDetectedDevice(DeviceManager::None, {});
        QTRY_COMPARE(controller->state(), ScreenCastController::Idle);
        QVERIFY(canceled);
        QVERIFY(!controller->m_autoCastEnabled);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTest::qWait(200);
        QCOMPARE(scrcpyCommands().size(), 1);
        QCOMPARE(controller->state(), ScreenCastController::Idle);
    }
    void repeatedRebootsReconnectUntilExplicitCancel() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(80);
        auto *manager = DeviceManager::instance();
        manager->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        for (int reboot = 0; reboot < 3; ++reboot) {
            manager->setDetectedDevice(DeviceManager::None, {});
            QTRY_COMPARE(controller.state(), ScreenCastController::WaitingForDevice);
            QVERIFY(controller.m_autoCastEnabled);
            manager->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
            QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
            QTRY_COMPARE(scrcpyCommands().size(), reboot + 2);
        }
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        manager->setDetectedDevice(DeviceManager::None, {});
        manager->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTest::qWait(250);
        QCOMPARE(scrcpyCommands().size(), 4);
        QCOMPARE(controller.state(), ScreenCastController::Idle);
    }
    void retryRespectsLeaseAndCancellation() {
        QVERIFY(writeFile(fixturePath + "/behavior.txt", "fail"));
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(80);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_VERIFY(controller.m_retryTimer.isActive());
        QObject operation;
        QVERIFY(DeviceOperationLease::acquire(&operation));
        QVERIFY(writeFile(fixturePath + "/behavior.txt", ""));
        QTest::qWait(180);
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        QCOMPARE(scrcpyCommands().size(), 1);
        DeviceOperationLease::release(&operation);
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Idle);
        QVERIFY(DeviceOperationLease::acquire(&operation));
        controller.toggle();
        QCOMPARE(controller.state(), ScreenCastController::WaitingForDevice);
        controller.toggle();
        QCOMPARE(controller.state(), ScreenCastController::Idle);
        DeviceOperationLease::release(&operation);
        QTest::qWait(180);
        QCOMPARE(scrcpyCommands().size(), 2);
    }
    void rebootFromDeviceCheckReconnectsWithRealPolling() {
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        MenuWidget menu;
        auto *manager = DeviceManager::instance();
        manager->m_probe->pollTimer->setInterval(80);
        auto *controller = menu.screenCastController;
        controller->m_retryTimer.setInterval(120);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        DeviceCheckWindow deviceWindow;
        // Drain the current query without accelerated polling immediately restarting it.
        // Resume real polling after reboot releases its device-operation lease.
        manager->m_probe->pollTimer->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active() && !manager->m_information->active(), 10000);
        QVERIFY(QMetaObject::invokeMethod(&deviceWindow, "onRebootButtonClicked", Qt::DirectConnection));
        QTRY_VERIFY(QFile::exists(fixturePath + "/reboot.txt"));
        QTRY_VERIFY(!deviceWindow.isOperationInProgress());
        manager->m_probe->pollTimer->start(80);
        QTRY_COMPARE(manager->currentMode(), DeviceManager::None);
        QTRY_COMPARE(controller->state(), ScreenCastController::WaitingForDevice);
        QVERIFY(controller->m_autoCastEnabled);
        QVERIFY(menu.screenCastSpinnerTimer->isActive());
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tunauthorized\n"));
        QTest::qWait(200);
        QCOMPARE(controller->state(), ScreenCastController::WaitingForDevice);
        QCOMPARE(scrcpyCommands().size(), 1);
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        menu.buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(controller->state(), ScreenCastController::Idle);
        QVERIFY(writeFile(fixturePath + "/devices.txt", ""));
        QTRY_COMPARE(manager->currentMode(), DeviceManager::None);
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        QTRY_COMPARE(manager->currentMode(), DeviceManager::ADB);
        QTest::qWait(250);
        QCOMPARE(scrcpyCommands().size(), 2);
    }
    void rapidReconnectDuringStopStartsOnlyOneReplacement() {
        ScreenCastController controller;
        controller.m_retryTimer.setInterval(100);
        auto *manager = DeviceManager::instance();
        manager->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller.toggle();
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        // Both events can arrive before the old process reports finished.
        manager->setDetectedDevice(DeviceManager::None, {});
        manager->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTRY_COMPARE(controller.state(), ScreenCastController::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 2);
        QTest::qWait(250);
        QCOMPARE(scrcpyCommands().size(), 2);
    }
    void destroyingPendingRetryCannotStartLater() {
        QVERIFY(QFile::rename(fixturePath + "/scrcpy.exe", fixturePath + "/missing-scrcpy.exe"));
        auto controller = std::unique_ptr<ScreenCastController>(new ScreenCastController);
        controller->m_retryTimer.setInterval(150);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        controller->toggle();
        QTRY_VERIFY(controller->m_retryTimer.isActive());
        controller.reset();
        QVERIFY(QFile::rename(fixturePath + "/missing-scrcpy.exe", fixturePath + "/scrcpy.exe"));
        QTest::qWait(350);
        QVERIFY(scrcpyCommands().isEmpty());
    }
    void destroyingMenuStopsItsSessionOnly() {
        auto menu = std::unique_ptr<MenuWidget>(new MenuWidget);
        freeze(*menu);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        menu->buttons[MenuWidget::ScreenCast]->click();
        QTRY_COMPARE(menu->screenCastController->state(), ScreenCastController::Streaming);
        QPointer<QProcess> owned = menu->screenCastController->m_process;
        QProcess unrelated;
        unrelated.start(fixturePath + "/scrcpy.exe", {"--serial", "OTHER"});
        QVERIFY(unrelated.waitForStarted());
        menu.reset();
        QTRY_VERIFY(owned.isNull());
        QCOMPARE(unrelated.state(), QProcess::Running);
        unrelated.kill(); QVERIFY(unrelated.waitForFinished());
    }
    void uiSnapshots() {
        const QString output = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (output.isEmpty()) QSKIP("No snapshot directory requested");
        MenuWidget menu;
        freeze(menu);
        menu.show(); QTest::qWait(80);
        QVERIFY(saveSnapshot(&menu, QStringLiteral("idle.png")));
        menu.buttons[MenuWidget::ScreenCast]->click(); QTest::qWait(80);
        QVERIFY(saveSnapshot(&menu, QStringLiteral("waiting.png")));
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "PHONE_A");
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Streaming);
        QVERIFY(saveSnapshot(&menu, QStringLiteral("streaming.png")));
    }
    void wirelessEntryConnectsAndStops() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/mdns.txt",
            "adb-test-device _adb-tls-connect._tcp. 192.168.1.23:37099\n"));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        QVERIFY(menu.wirelessCastEntry);
        QCOMPARE(menu.wirelessCastEntry->accessibleName(), QStringLiteral("无线调试投屏"));
        QVERIFY(saveSnapshot(&menu, QStringLiteral("wireless-home-entry.png")));
        QTest::mouseClick(menu.wirelessCastEntry, Qt::LeftButton);
        QCOMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        QVERIFY(menu.wirelessCastWindow);
        auto *page = menu.wirelessCastWindow;
        QCOMPARE(menu.pages->currentWidget(), page);
        QCOMPARE(menu.pageTitle->text(), QStringLiteral("无线投屏"));
        QCOMPARE(page->size(), QSize(296, 406));
        QVERIFY(page->m_view == WirelessCastWindow::View::Direct);
        QTRY_COMPARE_WITH_TIMEOUT(page->m_ipEdit->text(), QStringLiteral("192.168.1.23"), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(page->m_portEdit->text(), QStringLiteral("37099"), 5000);
        QVERIFY(page->m_directHelper->text().contains(QStringLiteral("自动发现")));
        QVERIFY(adbCommands(QStringLiteral("mdns")).isEmpty());
        QVERIFY(saveSnapshot(&menu, QStringLiteral("wireless-page-direct.png")));
        page->m_helpEntryButton->click();
        QVERIFY(page->m_helpOverlay->isVisible());
        QVERIFY(saveSnapshot(&menu, QStringLiteral("wireless-page-help.png")));
        page->dismissOverlay();
        QVERIFY(!page->hasOpenOverlay());

        page->m_connectButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!adbCommands(QStringLiteral("connect")).isEmpty(), 4000);
        QCOMPARE(adbCommands(QStringLiteral("connect")).first(),
                 QJsonArray({"adb", "connect", "192.168.1.23:37099"}));
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(),
                                  ScreenCastController::Streaming, 4000);
        QVERIFY(menu.screenCastController->isWireless());
        QVERIFY(page->m_view == WirelessCastWindow::View::Streaming);
        QTRY_COMPARE(scrcpyCommands().size(), 1);
        QCOMPARE(scrcpyCommands().first(),
                 QJsonArray({"scrcpy", "--always-on-top", "--max-size", "1024", "--video-bit-rate", "4M",
                             "--serial", "192.168.1.23:37099"}));
        QVERIFY(saveSnapshot(&menu, QStringLiteral("wireless-page-stream.png")));

        page->m_stopButton->click();
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(),
                                  ScreenCastController::Idle, 4000);
        QVERIFY(page->m_view == WirelessCastWindow::View::Direct);
        QVERIFY(!page->hasOpenOverlay());
        QTest::qWait(300);
        QCOMPARE(adbCommands(QStringLiteral("connect")).size(), 1);
    }
    void wirelessEntryBlockedByUsbCast() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/devices.txt", "PHONE_A\tdevice\n"));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, QStringLiteral("PHONE_A"));
        auto *controller = menu.screenCastController;
        controller->toggle();
        QTRY_COMPARE(controller->state(), ScreenCastController::Streaming);
        QTest::mouseClick(menu.wirelessCastEntry, Qt::LeftButton);
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
        QVERIFY(menu.deviceToast->isVisible());
        QVERIFY(menu.deviceToast->text().contains(QStringLiteral("请先停止当前投屏")));
        QVERIFY(!menu.wirelessCastWindow);
        QVERIFY(adbCommands(QStringLiteral("mdns")).isEmpty());
        controller->toggle();
        QTRY_COMPARE(controller->state(), ScreenCastController::Idle);
    }
    void wirelessDiscoveryOnlyRunsOnVisibleUntouchedPage() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/mdns.txt",
                          "adb-test-device _adb-tls-connect._tcp. 192.168.1.23:37099\n"));
        WirelessCastWindow page;
        page.setAttribute(Qt::WA_DontShowOnScreen);
        page.startDiscovery();
        QVERIFY(!page.m_discovery->isActive());
        page.show();
        QVERIFY(page.m_discovery->isActive());
        page.hide();
        QVERIFY(!page.m_discovery->isActive());
        QTest::qWait(60);
        QVERIFY(page.m_ipEdit->text().isEmpty());
        page.show();
        QVERIFY(page.m_discovery->isActive());
        QTest::keyClicks(page.m_ipEdit, "192.168.1.99");
        QVERIFY(!page.m_discovery->isActive());
        QTest::qWait(60);
        QCOMPARE(page.m_ipEdit->text(), QStringLiteral("192.168.1.99"));
        QVERIFY(adbCommands(QStringLiteral("mdns")).isEmpty());
    }
    void rebootMenuCoversUnderlyingControls_data() {
        QTest::addColumn<int>("selectedIndex");
        QTest::newRow("system") << 0;
        QTest::newRow("fastbootd") << 2;
    }
    void rebootMenuCoversUnderlyingControls() {
        QFETCH(int, selectedIndex);
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        auto *page = menu.ensureDeviceCheckWindow();
        menu.showSubmenu(MenuWidget::DeviceCheck, page);
        freeze(menu);
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB,
                                                     QStringLiteral("PHONE_A"));
        auto *select = page->findChild<QPushButton *>(QStringLiteral("deviceRebootSelect"));
        auto *popup = page->findChild<QWidget *>(QStringLiteral("deviceRebootMenu"));
        auto *flash = page->findChild<QWidget *>(QStringLiteral("deviceFlashSection"));
        QVERIFY(select && popup && flash);
        QVERIFY(select->isEnabled());
        select->click();
        QVERIFY(popup->isVisible());
        auto *option = popup->findChild<QPushButton *>(
            QStringLiteral("deviceRebootOption%1").arg(selectedIndex));
        QVERIFY(option);
        option->click();
        QVERIFY(!popup->isVisible());
        QCOMPARE(select->text(), option->text());
        select->click();
        QVERIFY(popup->isVisible());

        flash->setAttribute(Qt::WA_StyledBackground);
        flash->setStyleSheet(QStringLiteral("QWidget#deviceFlashSection { background:#00ff00; }"));
        QCoreApplication::processEvents();
        QCOMPARE(menu.contentView->contentScale(), qreal(0.95));
        const QImage rendered = menu.grab().toImage();
        const qreal ratio = rendered.devicePixelRatio();
        const QRect overlap = popup->geometry().intersected(flash->geometry())
            .intersected(popup->geometry().adjusted(14, 14, -14, -14));
        QVERIFY(!overlap.isEmpty());
        const QPoint topLeft = menu.contentView->mapFromContent(page, overlap.topLeft());
        const QPoint bottomRight = menu.contentView->mapFromContent(page, overlap.bottomRight());
        const QRect sample(qRound(topLeft.x() * ratio), qRound(topLeft.y() * ratio),
            qRound((bottomRight.x() - topLeft.x()) * ratio),
            qRound((bottomRight.y() - topLeft.y()) * ratio));
        QVERIFY(rendered.rect().contains(sample));
        // Hover updates expose only part of the proxy widget. A full grab masks
        // the child shadow effect's missing background in these narrow regions.
        for (int y = 0; y < menu.height(); y += 16) {
            const QRect region(0, y, menu.width(), qMin(16, menu.height() - y));
            const QPoint origin(0, qRound(y * ratio));
            const QRect strip(0, origin.y(), rendered.width(), qRound(region.height() * ratio));
            const QRect covered = sample.intersected(strip);
            if (covered.isEmpty()) continue;
            popup->update();
            const QImage partial = menu.grab(region).toImage();
            QVERIFY2(partial.copy(covered.translated(-origin)) == rendered.copy(covered),
                     "Partial repaint reveals the flash controls beneath the reboot menu");
        }
        QVERIFY(toolCommands("adb", "reboot").isEmpty());
    }
    void wirelessSheetsRenderWithinBounds_data() {
        QTest::addColumn<bool>("help");
        QTest::addColumn<bool>("pairError");
        QTest::newRow("pair") << false << false;
        QTest::newRow("pair-error") << false << true;
        QTest::newRow("help") << true << false;
    }
    void wirelessSheetsRenderWithinBounds() {
        QFETCH(bool, help);
        QFETCH(bool, pairError);
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        menu.wirelessCastEntry->click();
        auto *page = menu.wirelessCastWindow;
        QVERIFY(page);
        page->m_discovery->stop();
        if (help) {
            page->openHelpSheet();
        } else {
            page->openPairSheet();
            page->m_pairAddressEdit->setText(QStringLiteral("192.168.31.164:37105"));
            page->m_pairCodeEdit->setText(QStringLiteral("482913"));
            page->m_pairAddressEdit->selectAll();
            if (pairError)
                page->setPairError(QStringLiteral("配对失败，请检查配对地址和配对码"));
        }
        QCoreApplication::processEvents();
        auto *overlay = help ? page->m_helpOverlay : page->m_pairOverlay;
        auto *sheet = help ? page->m_helpSheet : page->m_pairSheet;
        QVERIFY(overlay->isVisible());
        QCOMPARE(menu.contentView->contentScale(), qreal(0.95));
        QList<QWidget *> controls;
        if (help) {
            controls = {page->m_helpCloseButton, page->m_helpDoneButton,
                sheet->findChild<QWidget *>(QStringLiteral("wirelessHelpScroll"))};
        } else {
            controls = {page->m_pairAddressEdit->parentWidget(),
                page->m_pairCodeEdit->parentWidget(), page->m_pairButton,
                page->m_pairCloseButton,
                sheet->findChild<QWidget *>(QStringLiteral("wirelessPairNote"))};
            if (pairError) controls.append(page->m_pairError);
        }

        auto *view = menu.contentView;
        const QImage rendered = menu.grab().toImage();
        const qreal ratio = rendered.devicePixelRatio();
        // Child graphics effects ignored the menu's 0.95 transform: geometry
        // stayed correct while the sheet's controls painted beyond their bounds.
        auto *button = help ? page->m_helpDoneButton : page->m_pairButton;
        const QPoint buttonRight = view->mapFromContent(button,
            QPoint(button->width() - 1, button->height() / 2));
        for (int offset : {4, 6, 8}) {
            const QPoint sample(qRound((buttonRight.x() + offset) * ratio),
                                qRound(buttonRight.y() * ratio));
            QVERIFY(rendered.rect().contains(sample));
            const QColor color = rendered.pixelColor(sample);
            QVERIFY2(color.red() > 220 && color.green() > 220 && color.blue() > 220,
                qPrintable(QStringLiteral("Sheet button paints outside its geometry at %1,%2: %3")
                    .arg(sample.x()).arg(sample.y()).arg(color.name())));
        }

        QCOMPARE(overlay->size(), page->size());
        controls.prepend(sheet);
        for (QWidget *control : controls) {
            QVERIFY(control->isVisible());
            const QRect bounds(control->mapTo(overlay, QPoint()), control->size());
            QVERIFY2(overlay->rect().contains(bounds), qPrintable(
                QStringLiteral("%1 exceeds overlay: %2,%3 %4x%5 inside %6x%7")
                    .arg(control->objectName()).arg(bounds.x()).arg(bounds.y())
                    .arg(bounds.width()).arg(bounds.height())
                    .arg(overlay->width()).arg(overlay->height())));
        }
    }
    void wirelessPairingFlow() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/mdns.txt",
            "adb-test-device _adb-tls-connect._tcp. 192.168.1.23:37099\n"));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        menu.wirelessCastEntry->click();
        auto *page = menu.wirelessCastWindow;
        QVERIFY(page);
        QTRY_COMPARE_WITH_TIMEOUT(page->m_ipEdit->text(), QStringLiteral("192.168.1.23"), 5000);

        page->m_pairEntryButton->click();
        QVERIFY(page->m_pairOverlay->isVisible());
        QVERIFY(page->m_pairAddressEdit->text().startsWith(QStringLiteral("192.168.1.23:")));
        page->m_pairAddressEdit->setText(QStringLiteral("192.168.1.23:37105"));
        page->m_pairCodeEdit->setText(QStringLiteral("000000"));
        page->m_pairButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(page->m_pairError->isVisible(), 4000);
        QVERIFY(page->m_pairError->text().contains(QStringLiteral("配对码")));
        QVERIFY(page->m_pairOverlay->isVisible());

        page->m_pairCodeEdit->setText(QStringLiteral("482913"));
        QVERIFY(saveSnapshot(&menu, QStringLiteral("wireless-page-pair.png")));
        page->m_pairButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!page->m_pairOverlay->isVisible(), 4000);
        QCOMPARE(page->m_ipEdit->text(), QStringLiteral("192.168.1.23"));
        QTRY_VERIFY_WITH_TIMEOUT(page->m_directHelper->text().contains(QStringLiteral("自动发现")),
                                 4000);
        const auto pairCommands = adbCommands(QStringLiteral("pair"));
        QCOMPARE(pairCommands.size(), 2);
        QVERIFY(pairCommands.contains(QJsonArray({"adb", "pair", "192.168.1.23:37105", "000000"})));
        QVERIFY(pairCommands.contains(QJsonArray({"adb", "pair", "192.168.1.23:37105", "482913"})));
        QVERIFY(menu.screenCastController->state() == ScreenCastController::Idle);
    }
    void wirelessConnectFailureRetries() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/mdns.txt",
            "adb-test-device _adb-tls-connect._tcp. 192.168.1.23:37099\n"));
        QVERIFY(writeFile(fixturePath + "/connect-fail.txt", "yes"));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        menu.wirelessCastEntry->click();
        auto *page = menu.wirelessCastWindow;
        QVERIFY(page);
        QTRY_COMPARE_WITH_TIMEOUT(page->m_ipEdit->text(), QStringLiteral("192.168.1.23"), 5000);
        page->m_userEditedAddress = true;
        page->m_portEdit->setText(QStringLiteral("37099"));
        page->m_connectButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(page->m_view == WirelessCastWindow::View::Error, 4000);
        QVERIFY(page->m_errorTitle->text().contains(QStringLiteral("不可达")));
        QVERIFY(saveSnapshot(&menu, QStringLiteral("wireless-page-error.png")));
        QVERIFY(QFile::remove(fixturePath + "/connect-fail.txt"));
        page->m_retryButton->click();
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(),
                                  ScreenCastController::Streaming, 5000);
        QVERIFY(page->m_view == WirelessCastWindow::View::Streaming);
        page->m_stopButton->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
    }
    void wirelessSessionRecoversWhenWindowCloses() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        QVERIFY(writeFile(fixturePath + "/mdns.txt",
            "adb-test-device _adb-tls-connect._tcp. 192.168.1.23:37099\n"));
        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.layout()->activate();
        menu.wirelessCastEntry->click();
        auto *page = menu.wirelessCastWindow;
        QVERIFY(page);
        QTRY_COMPARE_WITH_TIMEOUT(page->m_ipEdit->text(), QStringLiteral("192.168.1.23"), 5000);
        page->m_connectButton->click();
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(),
                                  ScreenCastController::Streaming, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 1, 2000);
        QVERIFY(scrcpyCommands().first().contains(QStringLiteral("--always-on-top")));
        menu.screenCastController->setTopMostPreference(false);
        QVERIFY(writeFile(fixturePath + "/close-request.txt", "yes"));
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 2, 7000);
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(),
                                  ScreenCastController::Streaming, 4000);
        QVERIFY(page->m_view == WirelessCastWindow::View::Streaming);
        QCOMPARE(adbCommands(QStringLiteral("connect")).size(), 2);
        int topMostLaunches = 0;
        for (const auto &command : scrcpyCommands())
            if (command.contains(QStringLiteral("--always-on-top"))) ++topMostLaunches;
        QCOMPARE(topMostLaunches, 1);
        QVERIFY(menu.screenCastController->topMostPreference() == std::optional<bool>(false));
        page->m_stopButton->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
        page->m_connectButton->click();
        QTRY_COMPARE_WITH_TIMEOUT(menu.screenCastController->state(),
                                  ScreenCastController::Streaming, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(scrcpyCommands().size(), 3, 2000);
        topMostLaunches = 0;
        for (const auto &command : scrcpyCommands())
            if (command.contains(QStringLiteral("--always-on-top"))) ++topMostLaunches;
        QCOMPARE(topMostLaunches, 2);
        page->m_stopButton->click();
        QTRY_COMPARE(menu.screenCastController->state(), ScreenCastController::Idle);
    }
    void configPageShowsMirrorCompareAndDirectoryEntries() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        MenuWidget menu;
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        ConfigWindow page(&menu);
        page.resize(UIHelper::DrawerWidth, UIHelper::ControlCenterHeight - menu.header->height());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        page.layout()->activate();

        auto *geek = page.findChild<QPushButton *>(QStringLiteral("drawerAction6"));
        auto *disk = page.findChild<QPushButton *>(QStringLiteral("drawerAction7"));
        auto *ndm = page.findChild<QPushButton *>(QStringLiteral("drawerAction8"));
        auto *compare = page.findChild<QPushButton *>(QStringLiteral("drawerAction9"));
        auto *directory = page.findChild<QPushButton *>(QStringLiteral("drawerAction10"));
        QVERIFY(geek && disk && ndm && compare && directory);
        QCOMPARE(compare->text(), QStringLiteral("镜像对比"));
        QVERIFY(!compare->icon().isNull());
        QCOMPARE(geek->y(), disk->y());
        QCOMPARE(ndm->y(), compare->y());
        QVERIFY(ndm->y() > geek->y());
        QVERIFY(compare->width() < page.width() / 2);
        QVERIFY(qAbs(compare->width() - ndm->width()) <= 1);
        QCOMPARE(directory->text(), QStringLiteral("打开配置目录"));
        QVERIFY(!directory->icon().isNull());
        QCOMPARE(directory->geometry().left(), geek->geometry().left());
        QCOMPARE(directory->geometry().right(), compare->geometry().right());
        QVERIFY(directory->geometry().top() > compare->geometry().bottom());
        QVERIFY(directory->fontMetrics().horizontalAdvance(directory->text())
                + directory->iconSize().width() + 24 <= directory->width());
        for (auto *button : page.findChildren<QPushButton *>()) {
            const QRect bounds(button->mapTo(&page, QPoint()), button->size());
            QVERIFY2(page.rect().contains(bounds), qPrintable(button->text()));
        }
        QVERIFY2(page.layout()->minimumSize().height() <= page.height(),
                 "config page layout overflows");
    }
    void configDirectoryEntryOpensResourceDirectory() {
        QVERIFY(writeFile(fixturePath + "/download_config.txt", ""));
        struct RestoreDesktopEnvironment {
            QString currentDirectory = QDir::currentPath();
            ~RestoreDesktopEnvironment() {
                QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
                QDir::setCurrent(currentDirectory);
            }
        } restoreEnvironment;
        openedFileUrls.clear();
        QDesktopServices::setUrlHandler(QStringLiteral("file"), this, "captureOpenedFileUrl");
        const QString workingDirectory = fixturePath + "/different-working-directory";
        QVERIFY(QDir().mkpath(workingDirectory));
        QVERIFY(QDir::setCurrent(workingDirectory));
        QVERIFY(ResourceExtractor::getResourcePath() != QDir::currentPath());
        QVERIFY(ResourceExtractor::getResourcePath() != QCoreApplication::applicationDirPath());

        MenuWidget menu;
        freeze(menu);
        menu.setAttribute(Qt::WA_DontShowOnScreen);
        menu.show();
        menu.buttons[MenuWidget::Configuration]->click();
        QVERIFY(menu.configWindow);
        auto *directory = menu.configWindow->findChild<QPushButton *>(QStringLiteral("drawerAction10"));
        QVERIFY(directory);
        QVERIFY(directory->isVisible());
        QVERIFY(directory->isEnabled());
        directory->click();

        QCOMPARE(openedFileUrls.size(), 1);
        QVERIFY(openedFileUrls.first().isLocalFile());
        QCOMPARE(openedFileUrls.first().toLocalFile(), ResourceExtractor::getResourcePath());
        QVERIFY(openedFileUrls.first().toLocalFile() != QCoreApplication::applicationDirPath());
        QVERIFY(openedFileUrls.first().toLocalFile() != QDir::currentPath());
    }
    void mirrorCompareDialogOpensCentered() {
        MirrorCompareDialog dialog;
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        dialog.show();
        QCoreApplication::processEvents();
        QScreen *screen = dialog.screen() ? dialog.screen() : QGuiApplication::primaryScreen();
        QVERIFY(screen);
        const QPoint center = dialog.geometry().center();
        const QPoint target = screen->availableGeometry().center();
        QVERIFY2(qAbs(center.x() - target.x()) <= 2,
                 qPrintable(QString("x %1 vs %2").arg(center.x()).arg(target.x())));
        QVERIFY2(qAbs(center.y() - target.y()) <= 2,
                 qPrintable(QString("y %1 vs %2").arg(center.y()).arg(target.y())));
        dialog.close();
    }
    void mirrorCompareDialogReportsResults() {
        const QByteArray data(4096, 'A');
        QByteArray changed = data;
        changed[100] = 'B';
        QVERIFY(writeFile(fixturePath + "/same-a.img", data));
        QVERIFY(writeFile(fixturePath + "/same-b.img", data));
        QVERIFY(writeFile(fixturePath + "/changed.img", changed));

        MirrorCompareDialog dialog;
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        auto *pathA = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorPathA"));
        auto *pathB = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorPathB"));
        auto *start = dialog.findChild<QPushButton *>(QStringLiteral("mirrorStartButton"));
        auto *status = dialog.findChild<QLabel *>(QStringLiteral("mirrorStatusLabel"));
        auto *shaA = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorSha256A"));
        auto *shaB = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorSha256B"));
        auto *diffOffset = dialog.findChild<QLabel *>(QStringLiteral("mirrorDiffOffset"));
        QVERIFY(pathA && pathB && start && status && shaA && shaB && diffOffset);
        QVERIFY(!start->isEnabled());

        pathA->setText(QDir::toNativeSeparators(fixturePath + "/same-a.img"));
        pathB->setText(QDir::toNativeSeparators(fixturePath + "/same-b.img"));
        QVERIFY(start->isEnabled());
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("● 文件完全一致"), 10000);
        const QString expected = QString::fromLatin1(
            QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        QCOMPARE(shaA->text(), expected);
        QCOMPARE(shaB->text(), expected);
        QCOMPARE(diffOffset->text(), QStringLiteral("无差异"));
        QVERIFY(start->isEnabled());

        pathB->setText(QDir::toNativeSeparators(fixturePath + "/changed.img"));
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("● 文件不一致"), 10000);
        QVERIFY2(diffOffset->text().contains(QStringLiteral("100 字节")), qPrintable(diffOffset->text()));
        QVERIFY2(diffOffset->text().contains(QStringLiteral("0x00000064")), qPrintable(diffOffset->text()));
        QCOMPARE(shaB->text(), QString::fromLatin1(
            QCryptographicHash::hash(changed, QCryptographicHash::Sha256).toHex()));

        pathB->setText(QDir::toNativeSeparators(fixturePath + "/missing.img"));
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("● 无法开始对比"), 10000);
        auto *errorBox = dialog.findChild<QWidget *>(QStringLiteral("mirrorErrorBox"));
        QVERIFY(errorBox);
        QVERIFY(errorBox->isVisibleTo(&dialog));
    }
    void mirrorCompareDialogAcceptsSingleFileDrop() {
        const QString file = fixturePath + "/drop.img";
        QVERIFY(writeFile(file, "payload"));
        MirrorCompareDialog dialog;
        auto *pathA = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorPathA"));
        auto *pathB = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorPathB"));
        QVERIFY(pathA && pathB);

        QMimeData single;
        single.setUrls({QUrl::fromLocalFile(file)});
        QDragEnterEvent singleEnter(QPoint(4, 4), Qt::CopyAction, &single,
                                    Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(pathA, &singleEnter);
        QVERIFY(singleEnter.isAccepted());
        QDropEvent singleDrop(QPointF(4, 4), Qt::CopyAction, &single,
                              Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(pathA, &singleDrop);
        QVERIFY(singleDrop.isAccepted());
        QCOMPARE(singleDrop.dropAction(), Qt::CopyAction);
        QCOMPARE(pathA->text(), QDir::toNativeSeparators(file));

        QMimeData multi;
        multi.setUrls({QUrl::fromLocalFile(file), QUrl::fromLocalFile(file)});
        QDragEnterEvent multiEnter(QPoint(4, 4), Qt::CopyAction, &multi,
                                   Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(pathB, &multiEnter);
        QVERIFY(!multiEnter.isAccepted());

        QMimeData folder;
        folder.setUrls({QUrl::fromLocalFile(fixturePath)});
        QDragEnterEvent folderEnter(QPoint(4, 4), Qt::CopyAction, &folder,
                                    Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(pathB, &folderEnter);
        QVERIFY(!folderEnter.isAccepted());
        QVERIFY(pathB->text().isEmpty());
    }
    void mirrorCompareDialogPreview() {
        const QString dir = qEnvironmentVariable("MIRROR_COMPARE_PREVIEW");
        if (dir.isEmpty()) QSKIP("MIRROR_COMPARE_PREVIEW not set");
        QVERIFY(QDir().mkpath(dir));
        const QByteArray data(512 * 1024, 'M');
        QByteArray changed = data;
        changed[12345] = 'X';
        QVERIFY(writeFile(fixturePath + "/preview-a.img", data));
        QVERIFY(writeFile(fixturePath + "/preview-b.img", data));
        QVERIFY(writeFile(fixturePath + "/preview-diff.img", changed));

        MirrorCompareDialog dialog;
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        dialog.show();
        dialog.layout()->activate();
        QCoreApplication::processEvents();
        QVERIFY(dialog.grab().save(dir + "/dialog-idle.png"));

        auto *pathA = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorPathA"));
        auto *pathB = dialog.findChild<QLineEdit *>(QStringLiteral("mirrorPathB"));
        auto *start = dialog.findChild<QPushButton *>(QStringLiteral("mirrorStartButton"));
        auto *status = dialog.findChild<QLabel *>(QStringLiteral("mirrorStatusLabel"));
        QVERIFY(pathA && pathB && start && status);
        pathA->setText(QDir::toNativeSeparators(fixturePath + "/preview-a.img"));
        pathB->setText(QDir::toNativeSeparators(fixturePath + "/preview-b.img"));
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("● 文件完全一致"), 10000);
        QCoreApplication::processEvents();
        QVERIFY(dialog.grab().save(dir + "/dialog-identical.png"));

        pathB->setText(QDir::toNativeSeparators(fixturePath + "/preview-diff.img"));
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("● 文件不一致"), 10000);
        QCoreApplication::processEvents();
        QVERIFY(dialog.grab().save(dir + "/dialog-different.png"));

        pathB->setText(QDir::toNativeSeparators(fixturePath + "/preview-missing.img"));
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("● 无法开始对比"), 10000);
        QCoreApplication::processEvents();
        QVERIFY(dialog.grab().save(dir + "/dialog-error.png"));
        dialog.close();
    }
public slots:
    void captureOpenedFileUrl(const QUrl &url) { openedFileUrls.append(url); }
private:
    bool saveSnapshot(QWidget *widget, const QString &name) const {
        const QString dir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (dir.isEmpty()) return true;
        if (!QDir().mkpath(dir)) return false;
        QCoreApplication::processEvents();
        if (auto *menu = qobject_cast<MenuWidget *>(widget)) {
            QElapsedTimer settleTimer;
            settleTimer.start();
            while (menu->windowOpacity() != qreal(1.0) ||
                   (menu->pageTransition && menu->pageTransition->isVisible())) {
                if (settleTimer.elapsed() >= 1000) return false;
                QTest::qWait(10);
            }
            QCoreApplication::processEvents();
        }
        return widget->grab().save(dir + "/" + name);
    }
    void freeze(MenuWidget &) { DeviceManager::instance()->stopMonitoring(); }
    QList<QJsonArray> scrcpyCommands() const {
        QList<QJsonArray> commands;
        for (const QFileInfo &file : QDir(fixturePath).entryInfoList({"command-*.json"}, QDir::Files)) {
            auto array = QJsonDocument::fromJson(readFile(file.absoluteFilePath())).array();
            if (!array.isEmpty() && array.at(0).toString() == "scrcpy") commands.append(array);
        }
        return commands;
    }
    QList<QJsonArray> adbKeyCommands() const {
        QList<QJsonArray> commands;
        for (const QFileInfo &file : QDir(fixturePath).entryInfoList({"command-*.json"}, QDir::Files)) {
            auto array = QJsonDocument::fromJson(readFile(file.absoluteFilePath())).array();
            if (!array.isEmpty() && array.at(0).toString() == "adb" &&
                array.contains(QStringLiteral("keyevent"))) commands.append(array);
        }
        return commands;
    }
    QList<QJsonArray> adbCommands(const QString &verb) const {
        return toolCommands(QStringLiteral("adb"), verb);
    }
    QList<QJsonArray> toolCommands(const QString &tool, const QString &verb) const {
        QList<QJsonArray> commands;
        for (const QFileInfo &file : QDir(fixturePath).entryInfoList({"command-*.json"}, QDir::Files)) {
            auto array = QJsonDocument::fromJson(readFile(file.absoluteFilePath())).array();
            if (!array.isEmpty() && array.at(0).toString() == tool &&
                array.contains(verb)) commands.append(array);
        }
        return commands;
    }
    std::unique_ptr<QTemporaryDir> fixture;
    QList<QUrl> openedFileUrls;
};

// Fake tool executables never access a phone, network or shared ADB server.
int helperMain(QCoreApplication &application) {
    const QString base = QFileInfo(application.applicationFilePath()).baseName();
    const QString directory = application.applicationDirPath();
    QJsonArray command; command.append(base);
    auto args = application.arguments().mid(1);
    for (const auto &arg : args) command.append(arg);
    QFile audit(directory + "/command-" + QUuid::createUuid().toString(QUuid::Id128) + ".json");
    if (!audit.open(QIODevice::WriteOnly)) return 90;
    audit.write(QJsonDocument(command).toJson(QJsonDocument::Compact)); audit.close();
    if (base == "scrcpy") {
        QTimer closeRequest;
        closeRequest.setInterval(10);
        QObject::connect(&closeRequest, &QTimer::timeout, &application, [&] {
            if (QFile::remove(directory + "/close-request.txt")) application.exit(0);
        });
        closeRequest.start();
        const auto behavior = readFile(directory + "/behavior.txt").trimmed();
        if (behavior == "audio-fail" && !args.contains(QStringLiteral("--no-audio"))) {
            std::fputs("Could not open audio device: WASAPI can't find requested audio endpoint: Element not found\n", stderr);
            std::fflush(stderr);
            QTimer::singleShot(300, &application, [&application] { application.exit(1); });
        } else if (behavior == "fail") {
            QTimer::singleShot(300, &application, [&application] { application.exit(1); });
        } else if (behavior == "crash") QTimer::singleShot(300, &application, [] { std::abort(); });
        return application.exec();
    }
    if (args.value(0) == "mdns" && args.value(1) == "services") {
        std::fputs("List of discovered mdns services\n", stdout);
        const QByteArray services = readFile(directory + "/mdns.txt");
        std::fwrite(services.constData(), 1, services.size(), stdout);
        return 0;
    }
    if (args.value(0) == "pair") {
        if (args.value(2) == "000000") {
            std::fputs("Failed: Wrong password\n", stdout);
            return 1;
        }
        std::fputs(qPrintable(QStringLiteral("Successfully paired to %1 [guid=adb-test]\n")
                                  .arg(args.value(1))), stdout);
        return 0;
    }
    if (args.value(0) == "connect") {
        const QString address = args.value(1);
        const bool fail = readFile(directory + "/connect-fail.txt").trimmed() == "yes" ||
                          address.endsWith(QStringLiteral(":1"));
        if (fail) {
            std::fputs(qPrintable(QStringLiteral("failed to connect to '%1': cannot connect\n")
                                      .arg(address)), stdout);
            return 1;
        }
        std::fputs(qPrintable(QStringLiteral("connected to %1\n").arg(address)), stdout);
        return 0;
    }
    if (args.value(0) == "disconnect") {
        std::fputs(qPrintable(QStringLiteral("disconnected %1\n").arg(args.value(1))), stdout);
        return 0;
    }
    if (args.value(0) == "devices") {
        if (base == "adb") std::fputs("List of devices attached\n", stdout);
        const auto devices = readFile(directory + (base == "fastboot"
                                      ? "/fastboot-devices.txt" : "/devices.txt"));
        std::fwrite(devices.constData(), 1, devices.size(), stdout); return 0;
    }
    if (args.value(0) == "-s") { args.removeFirst(); args.removeFirst(); }
    if (args.value(0) == "reboot") {
        writeFile(directory + "/devices.txt", "");
        writeFile(directory + "/reboot.txt", "yes");
        return 0;
    }
    if (args.value(0) == "shell") {
        const QString property = args.last();
        std::puts(property.contains("slot") ? "_a" : property.contains("bootstate") ? "orange" : "mock");
    }
    return 0;
}
int main(int argc, char **argv) {
    const QString base = QFileInfo(QString::fromLocal8Bit(argv[0])).baseName();
    if (base == "adb" || base == "fastboot" || base == "scrcpy") {
        QCoreApplication application(argc, argv); return helperMain(application);
    }
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    if (application.arguments().value(1) == QStringLiteral("--cast-window-state-helper")) {
        const QStringList arguments = application.arguments();
        if (arguments.size() != 5) return 2;
        QCoreApplication::setOrganizationName("OrangeToolsTests");
        QCoreApplication::setApplicationName("ScreenCastTests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, arguments.at(3));
        const QString serial = arguments.at(4);
        if (arguments.at(2) == QStringLiteral("check-empty"))
            return ScreenCastWindowState::load(serial, false).isEmpty() &&
                   ScreenCastWindowState::load(serial, true).isEmpty() ? 0 : 1;
        if (arguments.at(2) != QStringLiteral("save")) return 2;
        const QVariantMap saved = ScreenCastWindowState::capture(
            QRect(220, 140, 640, 480), QSize(624, 441), QRect(0, 0, 1920, 1040), QStringLiteral("DISPLAY1"));
        ScreenCastWindowState::save(serial, false, saved);
        ScreenCastWindowState::save(serial, true, saved);
        QSettings().sync();
        return ScreenCastWindowState::load(serial, false) == saved &&
               ScreenCastWindowState::load(serial, true) == saved ? 0 : 1;
    }
#ifdef Q_OS_WIN
    // 回归测试替身：供 navigationBarFollowsForeignCastWindow 在一个独立
    // 进程里创建“投屏画面”窗口，测试 PID 跟随和 Z 序，不连接真实设备。
    if (application.arguments().contains(QStringLiteral("--fake-cast-window"))) {
        auto *cast = new FakeCastWindow(
            application.arguments().contains(QStringLiteral("--recreate-cast-window")),
            application.arguments().contains(QStringLiteral("--topmost-cast-window")));
        cast->show();
        return application.exec();
    }
#endif
    ScreenCastTests tests; return QTest::qExec(&tests, argc, argv);
}
#include "screencasttests.moc"
