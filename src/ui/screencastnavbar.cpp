#include "app-logging.h"
#include "../app/apptheme.h"
#include "screencastnavbar.h"
#include "screencast-window-state.h"
#include "uihelper.h"

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPushButton>
#include <QRegion>
#include <QScreen>
#include <QSignalBlocker>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <array>
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {
// 紧凑竖条布局：容器 6px 边距、36px 图标按钮、间距 4，整体 48×208。
constexpr int kMargin = 6;
constexpr int kSpacing = 4;
constexpr int kButtonSize = 36;
constexpr int kPlacementGap = 8; // 与投屏窗口的间隙（物理像素）
constexpr int kPlacementSaveDelayMs = 500;

constexpr int kFallbackFollowIntervalMs = 16;
constexpr int kWindowCheckIntervalMs = 200;
constexpr int kAttachIntervalMs = 100;
// Win32 把最小化窗口放在 -32000 附近；这类窗口不能当作投屏画面。
constexpr int kMinimizedCoordinate = -10000;

int actionKeyCode(ScreenCastNavBar::NavAction action)
{
    switch (action) {
    case ScreenCastNavBar::NavAction::Back: return 4;    // KEYCODE_BACK
    case ScreenCastNavBar::NavAction::Home: return 3;    // KEYCODE_HOME
    case ScreenCastNavBar::NavAction::Recents: return 187; // KEYCODE_APP_SWITCH
    case ScreenCastNavBar::NavAction::Power: return 26;  // KEYCODE_POWER（亮屏/息屏）
    }
    return 0;
}

#ifdef Q_OS_WIN
void applyNoActivate(HWND hwnd)
{
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!(exStyle & WS_EX_NOACTIVATE))
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
}

bool hasTopMostStyle(HWND hwnd)
{
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

bool setWindowTopMost(HWND hwnd, bool topMost)
{
    return SetWindowPos(hwnd, topMost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

QRect fromNativeRect(const RECT &rect)
{
    return QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}

// 其他虚拟桌面上的窗口仍然 IsWindowVisible，但 DWM 会将其 cloaked；
// 不排除就会在切换桌面后只看到按钮、看不到投屏。
bool isCloaked(HWND hwnd)
{
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
           cloaked != 0;
}

// 可见画面边界：GetWindowRect 含不可见的缩放边框，最大化时还会超出工作区；
// DWM 扩展边框才是用户实际看到、也真正挡住导航条的区域。
QRect extendedFrameRect(HWND hwnd, const QRect *knownOuter = nullptr)
{
    RECT rc{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        const QRect frame = fromNativeRect(rc);
        if (frame.width() > 0 && frame.height() > 0)
            return frame;
    }
    if (knownOuter) return *knownOuter;
    if (GetWindowRect(hwnd, &rc))
        return fromNativeRect(rc);
    return QRect();
}

BOOL CALLBACK collectMonitorBounds(HMONITOR, HDC, LPRECT bounds, LPARAM context)
{
    *reinterpret_cast<QRegion *>(context) += fromNativeRect(*bounds);
    return TRUE;
}

QRect opaqueWindowBounds(HWND window, const QRect &outer)
{
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (style & WS_EX_TRANSPARENT)
        return {};
    if (style & WS_EX_LAYERED) {
        BYTE alpha = 0;
        DWORD flags = 0;
        if (!GetLayeredWindowAttributes(window, nullptr, &alpha, &flags) ||
            (flags & LWA_COLORKEY) || ((flags & LWA_ALPHA) && alpha < 255))
            return {};
    }
    QRect frame = extendedFrameRect(window);
    RECT bounds{};
    switch (GetWindowRgnBox(window, &bounds)) {
    case NULLREGION:
    case COMPLEXREGION: // The bounding box alone may contain holes.
        return {};
    case SIMPLEREGION:
        frame &= fromNativeRect(bounds).translated(outer.topLeft());
        break;
    }
    return frame;
}

bool isCastCovered(HWND cast, HWND nav, const QRect &frame, const QRect &monitor)
{
    QRegion exposed(frame);
    if (!monitor.contains(frame)) {
        QRegion displays;
        if (EnumDisplayMonitors(nullptr, nullptr, collectMonitorBounds,
                                reinterpret_cast<LPARAM>(&displays)) && !displays.isEmpty())
            exposed &= displays;
    }

    // Only windows above the cast can cover it. Bound the walk because the desktop Z order
    // can change during a poll. Leave the bar visible when coverage cannot be established.
    constexpr int maxWindows = 256;
    HWND window = GetWindow(cast, GW_HWNDPREV);
    for (int i = 0; !exposed.isEmpty() && window && i < maxWindows;
         ++i, window = GetWindow(window, GW_HWNDPREV)) {
        if (window == nav || window == cast || !IsWindowVisible(window) || IsIconic(window))
            continue;
        RECT bounds{};
        if (!GetWindowRect(window, &bounds))
            continue;
        const QRect outer = fromNativeRect(bounds);
        if (!exposed.intersects(outer) || isCloaked(window))
            continue;
        exposed -= opaqueWindowBounds(window, outer);
    }
    return exposed.isEmpty();
}

struct EnumContext {
    DWORD pid = 0;
    void *best = nullptr;
    long bestArea = 0;
};

BOOL CALLBACK collectPidWindows(HWND hwnd, LPARAM lparam)
{
    auto *ctx = reinterpret_cast<EnumContext *>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (isCloaked(hwnd)) return TRUE;
    RECT rc{};
    const bool hasRect = GetWindowRect(hwnd, &rc) != FALSE;
    const QRect rect = hasRect
        ? QRect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top) : QRect();
    wchar_t className[128]{};
    GetClassNameW(hwnd, className, 127);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!ScreenCastNavBar::isCastWindowCandidate(
            IsWindowVisible(hwnd) != FALSE, IsIconic(hwnd) != FALSE,
            (exStyle & WS_EX_TOOLWINDOW) != 0, rect, QString::fromWCharArray(className)))
        return TRUE;
    const long area = rect.width() * rect.height();
    if (area > ctx->bestArea) {
        ctx->bestArea = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

void *largestPidWindow(DWORD pid)
{
    EnumContext ctx;
    ctx.pid = pid;
    EnumWindows(collectPidWindows, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

QSize physicalNavSize(HWND cast, const MONITORINFOEXW &monitor)
{
    const UINT dpi = GetDpiForWindow(cast);
    qreal scale = dpi > 0 ? dpi / 96.0 : 1.0;
    for (QScreen *screen : QGuiApplication::screens()) {
        if (screen->geometry().topLeft() == QPoint(monitor.rcMonitor.left, monitor.rcMonitor.top)) {
            scale = screen->devicePixelRatio();
            break;
        }
    }
    const QSize logical = ScreenCastNavBar::preferredSize();
    return QSize(qRound(logical.width() * scale), qRound(logical.height() * scale));
}

struct CastGeometry {
    QRect outer;
    QSize client;
    MONITORINFOEXW monitor{};
    QRect workArea() const {
        return QRect(monitor.rcWork.left, monitor.rcWork.top,
                     monitor.rcWork.right - monitor.rcWork.left,
                     monitor.rcWork.bottom - monitor.rcWork.top);
    }
};

bool readCastGeometry(HWND cast, CastGeometry &geometry)
{
    RECT outer{}, client{};
    geometry.monitor.cbSize = sizeof(geometry.monitor);
    if (!GetWindowRect(cast, &outer) || !GetClientRect(cast, &client) ||
        !GetMonitorInfoW(MonitorFromWindow(cast, MONITOR_DEFAULTTONEAREST),
                         reinterpret_cast<MONITORINFO *>(&geometry.monitor)))
        return false;
    geometry.outer = QRect(outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top);
    geometry.client = QSize(client.right - client.left, client.bottom - client.top);
    return !geometry.outer.isEmpty() && !geometry.client.isEmpty();
}

bool isNormalCastWindow(HWND cast)
{
    return IsWindow(cast) && IsWindowVisible(cast) && !IsIconic(cast) && !IsZoomed(cast)
        && !isCloaked(cast) && (GetWindowLongPtrW(cast, GWL_STYLE) & WS_CAPTION) != 0;
}

bool restoreMonitor(const QString &name, MONITORINFOEXW &monitor)
{
    struct Search { QString name; MONITORINFOEXW info{}; bool found = false; } search{name};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR handle, HDC, LPRECT, LPARAM parameter) -> BOOL {
        auto *search = reinterpret_cast<Search *>(parameter);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(handle, reinterpret_cast<MONITORINFO *>(&info)) &&
            search->name == QString::fromWCharArray(info.szDevice)) {
            search->info = info;
            search->found = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    if (search.found) monitor = search.info;
    return search.found;
}
#endif
}

#ifdef Q_OS_WIN
class ScreenCastNavBar::WindowEvents
{
public:
    ~WindowEvents()
    {
        for (auto hook : m_hooks) {
            if (hook) {
                routes.remove(hook);
                UnhookWinEvent(hook);
            }
        }
    }

    bool start(ScreenCastNavBar *nav, DWORD pid)
    {
        m_hooks[0] = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_LOCATIONCHANGE,
                                    nullptr, onEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
        m_hooks[1] = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
                                    nullptr, onEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
        m_hooks[2] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                    nullptr, onEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!m_hooks[0] || !m_hooks[1] || !m_hooks[2]) return false;
        for (auto hook : m_hooks) routes.insert(hook, nav);
        return true;
    }

private:
    static void CALLBACK onEvent(HWINEVENTHOOK hook, DWORD event, HWND window,
                                 LONG object, LONG child, DWORD, DWORD)
    {
        auto *nav = routes.value(hook);
        if (!nav || object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (event != EVENT_SYSTEM_FOREGROUND && window != nav->m_castHwnd) return;

        switch (event) {
        case EVENT_OBJECT_DESTROY:
            nav->m_castDestroyed = true;
            break;
        case EVENT_SYSTEM_FOREGROUND:
        case EVENT_SYSTEM_MINIMIZESTART:
        case EVENT_SYSTEM_MINIMIZEEND:
        case EVENT_OBJECT_HIDE:
        case EVENT_OBJECT_SHOW:
            nav->m_checkStacking = true;
            break;
        case EVENT_OBJECT_LOCATIONCHANGE:
            break;
        default:
            return;
        }
        // OUTOFCONTEXT delivers on the installing UI thread. Defer native
        // queries and window changes until the accessibility callback returns.
        if (!nav->m_followTimer.isActive()) nav->m_followTimer.start();
    }

    std::array<HWINEVENTHOOK, 3> m_hooks{};
    static inline thread_local QHash<HWINEVENTHOOK, ScreenCastNavBar *> routes;
};
#endif

ScreenCastNavBar::ScreenCastNavBar(QWidget *parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFixedSize(preferredSize());
#ifdef Q_OS_WIN
    // 提前创建原生窗口并加上不抢焦点扩展样式：点击按钮不会把键盘焦点
    // 从 scrcpy 窗口夺走（否则投屏的键盘控制会“莫名失效”）。
    applyNoActivate(reinterpret_cast<HWND>(winId()));
#endif
    setCursor(Qt::PointingHandCursor);
    buildButtons();

#ifdef Q_OS_WIN
    m_attachTimer.setInterval(kAttachIntervalMs);
    connect(&m_attachTimer, &QTimer::timeout, this, &ScreenCastNavBar::tryAttach);
    m_pollTimer.setInterval(kWindowCheckIntervalMs);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] { updatePlacement(); });
    connect(&m_followTimer, &QTimer::timeout, this, [this] { updatePlacement(false); });
#endif
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(kPlacementSaveDelayMs);
    connect(&m_saveTimer, &QTimer::timeout, this, &ScreenCastNavBar::persistPendingPlacement);
}

ScreenCastNavBar::~ScreenCastNavBar()
{
    detach();
}

void ScreenCastNavBar::buildButtons()
{
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    const QColor ink(dark ? "#e9edf3" : "#1f1f1f");
    const QColor buttonBorder(dark ? "#4a5a68" : "#e0e0e0");
    const QString hover = dark ? QStringLiteral("#42616e") : AppTheme::qssRgba(AppTheme::Accent, 30);
    const QString pressed = dark ? QStringLiteral("#4c6e7d") : AppTheme::qssRgba(AppTheme::Accent, 50);
    const QString style = QStringLiteral(
        "QPushButton { background:transparent; border:1px solid %1; border-radius:9px;"
        " color:%2; }"
        "QPushButton:hover { border-color:%3; background:%4; }"
        "QPushButton:pressed { background:%5; }"
        "QPushButton:checked { border-color:%6; background:%4; }")
        .arg(buttonBorder.name(), ink.name(), ink.name(), hover, pressed, AppTheme::Accent.name());

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(kMargin, kMargin, kMargin, kMargin);
    layout->setSpacing(kSpacing);
    struct Entry { const char *icon; QString label; NavAction action; };
    const Entry entries[] = {
        {"corner-up-left", QStringLiteral("返回"), NavAction::Back},
        {"home", QStringLiteral("主页"), NavAction::Home},
        {"recents", QStringLiteral("多任务"), NavAction::Recents},
        {"power", QStringLiteral("亮屏/息屏"), NavAction::Power},
    };
    for (const Entry &entry : entries) {
        auto *button = new QPushButton(this);
        button->setAccessibleName(entry.label);
        button->setToolTip(entry.label);
        button->setIcon(UIHelper::menuIcon(QString::fromLatin1(entry.icon), ink, devicePixelRatioF()));
        button->setIconSize(QSize(16, 16));
        button->setFixedSize(kButtonSize, kButtonSize);
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(style);
        connect(button, &QPushButton::clicked, this, [this, entry] {
            emit keyRequested(actionKeyCode(entry.action));
        });
        layout->addWidget(button);
    }
    m_pinButton = new QPushButton(this);
    m_pinButton->setObjectName(QStringLiteral("screenCastPinButton"));
    m_pinButton->setCheckable(true);
    m_pinButton->setIcon(UIHelper::menuIcon(QStringLiteral("pin"), ink, devicePixelRatioF()));
    m_pinButton->setIconSize(QSize(16, 16));
    m_pinButton->setFixedSize(kButtonSize, kButtonSize);
    m_pinButton->setCursor(Qt::PointingHandCursor);
    m_pinButton->setStyleSheet(style);
    m_pinButton->setEnabled(false);
    updatePinButton(true);
#ifdef Q_OS_WIN
    connect(m_pinButton, &QPushButton::clicked, this, &ScreenCastNavBar::setTopMost);
#endif
    layout->addWidget(m_pinButton);
}

void ScreenCastNavBar::updatePinButton(bool topMost)
{
    const QString label = topMost ? QStringLiteral("取消置顶") : QStringLiteral("置顶");
    if (m_pinButton->isChecked() == topMost && m_pinButton->accessibleName() == label) return;
    const QSignalBlocker blocker(m_pinButton);
    m_pinButton->setChecked(topMost);
    m_pinButton->setAccessibleName(label);
    m_pinButton->setToolTip(topMost ? QStringLiteral("已置顶，点击取消") : QStringLiteral("点击置顶"));
}

void ScreenCastNavBar::persistPendingPlacement()
{
    m_saveTimer.stop();
    if (m_pendingPlacement.isEmpty()) return;
    ScreenCastWindowState::save(m_deviceSerial, m_pendingLandscape, m_pendingPlacement);
    m_pendingPlacement.clear();
}

int ScreenCastNavBar::androidKeyCode(NavAction action)
{
    return actionKeyCode(action);
}

QSize ScreenCastNavBar::preferredSize()
{
    return QSize(kButtonSize + kMargin * 2,
                 kButtonSize * 5 + kSpacing * 4 + kMargin * 2);
}

QRect ScreenCastNavBar::computePlacement(const QRect &castRect, const QRect &workArea, const QSize &navSize)
{
    int x = castRect.right() + 1 + kPlacementGap;
    if (x + navSize.width() - 1 > workArea.right()) {
        x = castRect.left() - kPlacementGap - navSize.width();
        if (x < workArea.left())
            x = workArea.right() + 1 - navSize.width(); // 兜底：贴工作区右缘
    }
    int y = castRect.top() + (castRect.height() - navSize.height()) / 2;
    y = qBound(workArea.top(), y, workArea.bottom() + 1 - navSize.height());
    return QRect(QPoint(x, y), navSize);
}

QRect ScreenCastNavBar::fitWindowRect(const QRect &windowRect, const QSize &clientSize,
                                      const QRect &workArea, const QSize &navSize)
{
    return ScreenCastWindowState::initialRect(windowRect, clientSize, workArea, navSize);
}

bool ScreenCastNavBar::isCastWindowCandidate(bool visible, bool iconic, bool toolWindow,
                                             const QRect &windowRect, const QString &className)
{
    if (!visible || iconic || toolWindow) return false;
    if (windowRect.width() <= 0 || windowRect.height() <= 0) return false;
    if (windowRect.left() <= kMinimizedCoordinate || windowRect.top() <= kMinimizedCoordinate)
        return false;
    // scrcpy 是控制台程序；手动从终端启动时控制台可能比画面窗口更大。
    if (className == QLatin1String("ConsoleWindowClass") ||
        className == QLatin1String("PseudoConsoleWindow"))
        return false;
    return true;
}

void ScreenCastNavBar::attachToSession(qint64 pid, const QString &deviceSerial,
                                     std::optional<bool> topMostPreference, bool hasLaunchPlacement)
{
#ifdef Q_OS_WIN
    detach();
    if (pid <= 0) return;
    m_targetPid = pid;
    m_deviceSerial = deviceSerial.trimmed();
    m_topMostPreference = topMostPreference;
    m_hasLaunchPlacement = hasLaunchPlacement;
    m_attachTimer.start();
    tryAttach(); // 窗口可能已经创建，立即尝试一次
#else
    Q_UNUSED(pid);
    Q_UNUSED(deviceSerial);
    Q_UNUSED(topMostPreference);
    Q_UNUSED(hasLaunchPlacement);
#endif
}

void ScreenCastNavBar::detach()
{
#ifdef Q_OS_WIN
    captureCurrentGeometry();
    stopWindowEvents();
#endif
    persistPendingPlacement();
#ifdef Q_OS_WIN
    const HWND nav = reinterpret_cast<HWND>(winId());
    if (hasTopMostStyle(nav)) {
        SetWindowPos(nav, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
#endif
    m_topMostPreference.reset();
    m_targetPid = 0;
    m_castHwnd = nullptr;
    m_autoFitHwnd = nullptr;
    m_hasLaunchPlacement = false;
    m_lastWindowRect = QRect();
    m_deviceSerial.clear();
    m_pinButton->setEnabled(false);
    updatePinButton(true);
    m_attachTimer.stop();
    m_pollTimer.stop();
    if (isVisible()) hide();
}

void ScreenCastNavBar::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    painter.fillPath(path, dark ? QColor(43, 57, 71, 245) : QColor(245, 249, 250, 245));
    painter.setPen(QPen(dark ? QColor("#42525f") : QColor("#d8d8d8"), 1));
    painter.drawPath(path);
}

#ifdef Q_OS_WIN
void *ScreenCastNavBar::findCastWindow() const
{
    return largestPidWindow(static_cast<DWORD>(m_targetPid));
}

void ScreenCastNavBar::applyAutoFit(void *castWindow)
{
    HWND cast = static_cast<HWND>(castWindow);
    if (!cast || !isNormalCastWindow(cast)) return;
    CastGeometry geometry;
    if (!readCastGeometry(cast, geometry)) return;
    persistPendingPlacement();
    const bool landscape = geometry.client.width() > geometry.client.height();
    const QVariantMap saved = ScreenCastWindowState::load(m_deviceSerial, landscape);
    // 先选择保存的显示器；显示器移除时按当前工作区恢复并钳制。
    if (!saved.isEmpty())
        restoreMonitor(saved.value(QStringLiteral("monitor")).toString(), geometry.monitor);
    QRect target = ScreenCastWindowState::restoreRect(
        geometry.outer, geometry.client, geometry.workArea(), physicalNavSize(cast, geometry.monitor), saved);
    if (target.isEmpty()) {
        target = fitWindowRect(geometry.outer, geometry.client, geometry.workArea(),
                               physicalNavSize(cast, geometry.monitor));
    }
    if (target.isEmpty()) return;
    if (target != geometry.outer && !SetWindowPos(cast, nullptr, target.x(), target.y(), target.width(), target.height(),
                      SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER)) {
        qCWarning(AppLogging::userInterface()) << "投屏窗口自动适配失败";
    }
    // 自动布局只执行一次；后续正常矩形变化才进入延迟保存流程。
    if (readCastGeometry(cast, geometry)) {
        m_lastWindowRect = geometry.outer;
        m_lastLandscape = geometry.client.width() > geometry.client.height();
    }
}

void ScreenCastNavBar::captureCurrentGeometry()
{
    HWND cast = static_cast<HWND>(m_castHwnd);
    if (m_deviceSerial.isEmpty() || !isNormalCastWindow(cast)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(cast, &pid);
    if (pid != static_cast<DWORD>(m_targetPid)) return;
    CastGeometry geometry;
    if (readCastGeometry(cast, geometry))
        observeWindowGeometry(geometry.outer, geometry.client, geometry.workArea(), geometry.monitor.szDevice);
}

void ScreenCastNavBar::observeWindowGeometry(const QRect &outer, const QSize &client,
                                            const QRect &workArea, const wchar_t *monitorName)
{
    if (outer.isEmpty() || client.isEmpty()) return;
    const bool landscape = client.width() > client.height();
    if (outer == m_lastWindowRect && landscape == m_lastLandscape) return;
    if (!m_lastWindowRect.isEmpty()) {
        if (landscape != m_lastLandscape) persistPendingPlacement();
        m_pendingPlacement = ScreenCastWindowState::capture(
            outer, client, workArea, QString::fromWCharArray(monitorName));
        m_pendingLandscape = landscape;
        m_saveTimer.start();
    }
    m_lastWindowRect = outer;
    m_lastLandscape = landscape;
}

void ScreenCastNavBar::setTopMost(bool topMost)
{
    const HWND cast = static_cast<HWND>(m_castHwnd);
    DWORD pid = 0;
    if (cast) GetWindowThreadProcessId(cast, &pid);
    if (!cast || pid != static_cast<DWORD>(m_targetPid) || !IsWindow(cast)) {
        m_pinButton->setEnabled(false);
        return;
    }
    m_topMostPreference = topMost;
    updatePlacement();
    if (hasTopMostStyle(cast) != topMost) {
        qCWarning(AppLogging::userInterface()) << "投屏窗口置顶切换失败";
    }
    emit topMostRequested(topMost);
}

void ScreenCastNavBar::tryAttach()
{
    if (!m_targetPid) return;
    if (void *found = findCastWindow()) {
        m_attachTimer.stop();
        m_castHwnd = found;
        auto events = std::make_unique<WindowEvents>();
        if (events->start(this, static_cast<DWORD>(m_targetPid))) {
            m_windowEvents = std::move(events);
            m_followTimer.setSingleShot(true);
            m_followTimer.setInterval(0);
        }
        if (m_autoFitHwnd != found) {
            m_autoFitHwnd = found;
            // The first scrcpy window already applied its remembered layout before showing.
            if (!m_hasLaunchPlacement)
                applyAutoFit(found);
            m_hasLaunchPlacement = false;
        }
        updatePlacement();
        if (m_castHwnd && !m_pollTimer.isActive()) m_pollTimer.start();
    } else if (isVisible()) {
        hide();
    }
}

void ScreenCastNavBar::suspendPlacement()
{
    if (isVisible()) hide();
    if (!m_windowEvents) m_followTimer.stop();
}

void ScreenCastNavBar::stopWindowEvents()
{
    m_windowEvents.reset();
    m_followTimer.stop();
    m_followTimer.setSingleShot(false);
    m_followTimer.setInterval(kFallbackFollowIntervalMs);
    m_checkStacking = false;
    m_castDestroyed = false;
    m_castVisible = false;
    m_castCovered = false;
}

void ScreenCastNavBar::updatePlacement(bool checkStacking)
{
    if (!m_targetPid) return;
    const HWND cast = static_cast<HWND>(m_castHwnd);
    DWORD windowPid = 0;
    const bool valid = cast && !m_castDestroyed && GetWindowThreadProcessId(cast, &windowPid)
        && windowPid == static_cast<DWORD>(m_targetPid);
    if (!valid) {
        // scrcpy 退出、重建窗口或句柄被其他进程复用时，重新按进程查找。
        m_castHwnd = nullptr;
        m_autoFitHwnd = nullptr;
        stopWindowEvents();
        if (isVisible()) hide();
        m_pollTimer.stop();
        if (!m_attachTimer.isActive()) m_attachTimer.start();
        return;
    }
    checkStacking = checkStacking || m_checkStacking || !m_castVisible;
    m_checkStacking = false;
    m_castVisible = false;
    if (!IsWindowVisible(cast) || IsIconic(cast) || isCloaked(cast)) {
        suspendPlacement();
        return;
    }
    RECT outer{};
    const bool trackGeometry = !m_deviceSerial.isEmpty() && !IsZoomed(cast)
        && (GetWindowLongPtrW(cast, GWL_STYLE) & WS_CAPTION) != 0 && GetWindowRect(cast, &outer);
    const QRect outerRect = fromNativeRect(outer);
    const QRect castRect = extendedFrameRect(cast, trackGeometry ? &outerRect : nullptr);
    if (castRect.isEmpty()) {
        suspendPlacement();
        return;
    }
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    const HMONITOR monitor = MonitorFromWindow(cast, MONITOR_DEFAULTTONEAREST);
    if (!monitor || !GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO *>(&info))) {
        suspendPlacement();
        return;
    }
    const QRect workArea(info.rcWork.left, info.rcWork.top,
                         info.rcWork.right - info.rcWork.left,
                         info.rcWork.bottom - info.rcWork.top);
    // The followed HWND, visibility and monitor were already checked above.
    RECT client{};
    if (trackGeometry && GetClientRect(cast, &client))
        observeWindowGeometry(outerRect, fromNativeRect(client).size(), workArea, info.szDevice);
    m_castVisible = true;
    HWND nav = reinterpret_cast<HWND>(winId());
    bool castTopMost = false;
    if (checkStacking) {
        castTopMost = syncCastTopMost(cast);
        m_castCovered = isCastCovered(cast, nav, castRect, fromNativeRect(info.rcMonitor));
        if (m_castCovered && hasTopMostStyle(nav) != castTopMost)
            setWindowTopMost(nav, castTopMost);
    }
    if (m_castCovered) {
        suspendPlacement();
        return;
    }
    const QRect placement = computePlacement(castRect, workArea, physicalNavSize(cast, info));
    if (!m_windowEvents && !m_followTimer.isActive()) m_followTimer.start();

    // 位置全部走原生 SetWindowPos（物理像素），绕开 Qt 逻辑像素换算。
    if (!isVisible()) {
        show();
        nav = reinterpret_cast<HWND>(winId());
        applyNoActivate(nav); // 原生窗口重建后扩展样式可能丢失
    }
    RECT current{};
    const bool hasCurrent = GetWindowRect(nav, &current) != FALSE;
    if (!hasCurrent || current.left != placement.left() || current.top != placement.top() ||
        current.right - current.left != placement.width() ||
        current.bottom - current.top != placement.height()) {
        SetWindowPos(nav, nullptr, placement.x(), placement.y(),
                     placement.width(), placement.height(),
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    }
    if (checkStacking) raiseAboveCast(nav, cast, castTopMost);
}

bool ScreenCastNavBar::syncCastTopMost(void *castWindow)
{
    const HWND cast = static_cast<HWND>(castWindow);
    bool castTopMost = hasTopMostStyle(cast);
    // 用户的本次会话选择优先于窗口重建或原生样式变化；失败时下一轮继续重试。
    if (m_topMostPreference && castTopMost != *m_topMostPreference) {
        setWindowTopMost(cast, *m_topMostPreference);
        castTopMost = hasTopMostStyle(cast);
    }
    m_pinButton->setEnabled(true);
    updatePinButton(castTopMost);
    return castTopMost;
}

void ScreenCastNavBar::raiseAboveCast(void *navWindow, void *castWindow, bool castTopMost)
{
    const HWND nav = static_cast<HWND>(navWindow);
    const HWND cast = static_cast<HWND>(castWindow);
    // 邻接的窗口仍可能分属置顶和普通层，必须先核对实际样式，不能只比较历史状态。
    if (hasTopMostStyle(nav) != castTopMost) {
        if (!setWindowTopMost(nav, castTopMost) ||
            hasTopMostStyle(nav) != castTopMost)
            return;
    }
    if (GetWindow(cast, GW_HWNDPREV) == nav)
        return;
    HWND above = GetWindow(cast, GW_HWNDPREV);
    // 投屏窗口是普通窗口中的最上层时，above 属于置顶层，不能把导航条也带成置顶。
    if (!castTopMost && above && hasTopMostStyle(above))
        above = nullptr;
    // 插到“投屏窗口上方”而不是 HWND_TOP：用户切到其他应用时导航条仍留在其下，
    // 但任何情况下都不会被投屏画面盖住。
    SetWindowPos(nav, above ? above : HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
#endif
