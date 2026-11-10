#include "screen-scaling.h"

#include <QGuiApplication>
#include <QHash>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QWindow>
#include <QWidget>
#include <private/qhighdpiscaling_p.h>
#include <private/qwindow_p.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

QHash<QByteArray, QByteArray> savedEnvironment;

void setNormalGeometry(QWindow *window, const QRect &geometry)
{
#ifdef Q_OS_WIN
    const HWND handle = reinterpret_cast<HWND>(window->winId());
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!GetWindowPlacement(handle, &placement)) return;
    const QRect native = QHighDpi::toNativeWindowGeometry(geometry, window);
    RECT frame{native.x(), native.y(), native.x() + native.width(), native.y() + native.height()};
    const LONG style = GetWindowLongW(handle, GWL_STYLE) & ~(WS_MAXIMIZE | WS_MINIMIZE);
    const LONG extendedStyle = GetWindowLongW(handle, GWL_EXSTYLE);
    AdjustWindowRectExForDpi(&frame, style, GetMenu(handle) != nullptr, extendedStyle,
                            GetDpiForWindow(handle));
    // WINDOWPLACEMENT uses workspace coordinates except for tool windows.
    if (!(extendedStyle & WS_EX_TOOLWINDOW)) {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor)) {
            const int x = monitor.rcWork.left - monitor.rcMonitor.left;
            const int y = monitor.rcWork.top - monitor.rcMonitor.top;
            OffsetRect(&frame, -x, -y);
        }
    }
    placement.rcNormalPosition = frame;
    if (!window->isVisible()) placement.showCmd = SW_HIDE;
    SetWindowPlacement(handle, &placement);
#else
    window->setGeometry(geometry);
#endif
}

class ScreenScaleController : public QObject
{
public:
    explicit ScreenScaleController(QGuiApplication &application) : QObject(&application)
    {
        connect(&application, &QGuiApplication::screenAdded, this,
                [this](QScreen *screen) { watch(screen); });
        for (QScreen *screen : application.screens()) watch(screen);
    }

private:
    void watch(QScreen *screen)
    {
        connect(screen, &QScreen::geometryChanged, this, [this, screen] { schedule(screen); });
        connect(screen, &QScreen::logicalDotsPerInchChanged, this,
                [this, screen] { schedule(screen); });
        apply(screen);
    }

    void schedule(QScreen *screen)
    {
        if (m_pending.contains(screen)) return;
        m_pending.insert(screen);
        // Scaling itself emits screen changes; defer until the native geometry has settled.
        QTimer::singleShot(0, this, [this, identity = screen, screen = QPointer<QScreen>(screen)] {
            m_pending.remove(identity);
            if (screen) apply(screen);
        });
    }

    static void apply(QScreen *screen)
    {
        if (!screen->handle()) return;
        // Read native pixels directly to avoid rounding feedback from our own scale factor.
        const qreal factor = ScreenScaling::factorForSize(screen->handle()->geometry().size());
        ScreenScaling::applyFactor(screen, factor);
    }

    QSet<QScreen *> m_pending;
};

}

qreal ScreenScaling::factorForSize(const QSize &physicalSize)
{
    if (physicalSize.isEmpty()) return 1.0;
    // Preserve the original size at 1920x1080 / 125%, then keep that screen share.
    // This baseline is fixed; multiplying each monitor's DPI would change the share.
    constexpr qreal baselineScale = 1.25;
    return baselineScale * qMin(physicalSize.width() / 1920.0, physicalSize.height() / 1080.0);
}

void ScreenScaling::applyFactor(QScreen *screen, qreal factor)
{
    if (!screen || !screen->handle() || factor <= 0 || !qIsFinite(factor)
        || qFuzzyCompare(QHighDpiScaling::factor(screen), factor)) return;
    struct WindowState {
        QPointer<QWindow> window;
        QRect geometry;
        QRect normalGeometry;
        Qt::WindowStates states;
        QPointer<QWidget> widget;
        bool updatesEnabled;
    };
    QList<WindowState> windows;
    for (QWindow *window : QGuiApplication::topLevelWindows())
        if (window->screen() == screen && window->handle()) {
            QWidget *widget = QWidget::find(window->winId());
            const QRect normalGeometry = widget && widget->normalGeometry().isValid()
                ? widget->normalGeometry()
                : QHighDpi::fromNativeWindowGeometry(window->handle()->normalGeometry(), window);
            windows.append({window, window->geometry(),
                normalGeometry,
                window->windowStates(), widget, widget && widget->updatesEnabled()});
        }
    // Windows emulates full screen with a private saved frame rectangle. Refresh
    // that rectangle through the normal state before restoring full screen.
    for (const auto &entry : windows) {
        if (!entry.window || !(entry.states & Qt::WindowFullScreen)) continue;
        if (entry.widget) {
            entry.widget->setUpdatesEnabled(false);
            entry.widget->setWindowState(Qt::WindowNoState);
        } else entry.window->setWindowStates(Qt::WindowNoState);
    }
    QHighDpiScaling::setScreenFactor(screen, factor);
    // Qt's per-screen setter only updates QScreen. Refresh existing native windows
    // and reapply logical geometry so their entire contents scale together.
    for (const auto &entry : windows) {
        QWindow *window = entry.window;
        if (!window) continue;
        QWindowPrivate::get(window)->updateDevicePixelRatio();
        if (!entry.window) continue;
        if (entry.states & Qt::WindowFullScreen) {
            window->setGeometry(entry.normalGeometry);
            if (entry.widget) {
                entry.widget->setWindowState(entry.states);
                entry.widget->setUpdatesEnabled(entry.updatesEnabled);
            } else window->setWindowStates(entry.states);
        } else if (entry.states & (Qt::WindowMaximized | Qt::WindowMinimized)) {
            setNormalGeometry(window, entry.normalGeometry);
        } else window->setGeometry(entry.geometry);
        if (entry.window && entry.window->handle())
            QWindowSystemInterface::handleGeometryChange<QWindowSystemInterface::SynchronousDelivery>(
                entry.window, entry.window->handle()->geometry());
    }
}

void ScreenScaling::prepare()
{
    if (!savedEnvironment.isEmpty()) return;
    for (const auto *name : {"QT_FONT_DPI", "QT_SCALE_FACTOR", "QT_SCREEN_SCALE_FACTORS",
                             "QT_SCALE_FACTOR_ROUNDING_POLICY", "QT_USE_PHYSICAL_DPI",
                             "QT_ENABLE_HIGHDPI_SCALING"})
        savedEnvironment.insert(name, qgetenv(name));
    // Resolution determines our size. Keep Windows DPI and Qt overrides from multiplying it.
    qputenv("QT_FONT_DPI", "96");
    qputenv("QT_SCALE_FACTOR", "1");
    qputenv("QT_USE_PHYSICAL_DPI", "0");
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "1");
    qunsetenv("QT_SCREEN_SCALE_FACTORS");
    qputenv("QT_SCALE_FACTOR_ROUNDING_POLICY", "PassThrough");
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
}

void ScreenScaling::install(QGuiApplication &application)
{
    static QPointer<ScreenScaleController> controller;
    if (!controller) controller = new ScreenScaleController(application);
    // Qt cached these settings during startup. Restore them for external tools we launch.
    for (auto it = savedEnvironment.cbegin(); it != savedEnvironment.cend(); ++it) {
        if (it.value().isNull()) qunsetenv(it.key().constData());
        else qputenv(it.key().constData(), it.value());
    }
    savedEnvironment.clear();
}
