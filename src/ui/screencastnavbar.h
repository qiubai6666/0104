#ifndef SCREENCASTNAVBAR_H
#define SCREENCASTNAVBAR_H

#include <QWidget>
#include <QTimer>
#include <QVariantMap>
#include <memory>
#include <optional>

class QPushButton;

// 投屏导航条：贴在 scrcpy 窗口右侧的导航、电源及置顶按钮。
// 导航和电源通过 adb input keyevent 驱动设备，图钉控制电脑上的窗口。
// 窗口自身不抢焦点（WS_EX_NOACTIVATE），
// 生命周期完全跟随投屏会话：attachToSession 等待 scrcpy 窗口出现后先按所在显示器
// 工作区做一次尺寸适配，再跟随定位；detach 停止跟踪并隐藏，不独立存活。
class ScreenCastNavBar : public QWidget
{
    Q_OBJECT
public:
    enum class NavAction { Back, Home, Recents, Power };
    Q_ENUM(NavAction)

    explicit ScreenCastNavBar(QWidget *parent = nullptr);
    ~ScreenCastNavBar() override;

    // 跟随投屏会话：pid 为 scrcpy 进程；窗口尚未出现时持续轮询等待。
    void attachToSession(qint64 pid, const QString &deviceSerial = QString(),
                         std::optional<bool> topMostPreference = std::nullopt,
                         bool hasLaunchPlacement = false);
    // 会话结束：停止跟踪并隐藏。
    void detach();

    bool isTracking() const { return m_targetPid != 0; }
    bool hasCastWindow() const { return m_castHwnd != 0; }

    // 按键语义 → Android keycode（纯逻辑，供测试）。
    static int androidKeyCode(NavAction action);
    // 导航条逻辑尺寸（物理像素由调用方按 Qt 界面倍率换算）。
    static QSize preferredSize();
    // 物理像素下计算导航条位置：首选投屏窗口右侧、次选左侧、
    // 兜底贴工作区右缘，垂直居中并整体钳制在工作区内（纯逻辑，供测试）。
    static QRect computePlacement(const QRect &castRect, const QRect &workArea, const QSize &navSize);
    // 投屏窗口候选过滤（纯逻辑，供测试）：控制台、最小化、工具窗口和屏外
    // 窗口都不属于投屏画面，避免跟随到 scrcpy 的控制台或隐藏辅助窗口。
    static bool isCastWindowCandidate(bool visible, bool iconic, bool toolWindow,
                                      const QRect &windowRect, const QString &className);
    // 初始外框限宽 40%、限高 70%，保持画面比例并给导航条留空。
    static QRect fitWindowRect(const QRect &windowRect, const QSize &clientSize,
                               const QRect &workArea, const QSize &navSize = QSize(0, 0));

signals:
    void keyRequested(int keyCode);
    void topMostRequested(bool topMost);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    friend class ScreenCastTests;
    void buildButtons();
    void updatePinButton(bool topMost);
    void persistPendingPlacement();
#ifdef Q_OS_WIN
    class WindowEvents;
    void *findCastWindow() const;
    void tryAttach();
    void updatePlacement(bool checkStacking = true);
    void stopWindowEvents();
    void suspendPlacement();
    // 每个新投屏窗口只适配一次：之后用户手动拖拽缩放不再被覆盖。
    void applyAutoFit(void *castWindow);
    void captureCurrentGeometry();
    void observeWindowGeometry(const QRect &outer, const QSize &client,
                               const QRect &workArea, const wchar_t *monitorName);
    void setTopMost(bool topMost);
    bool syncCastTopMost(void *castWindow);
    // 把导航条插到投屏窗口正上方：既不浮到无关应用之上，也不会被画面盖住。
    void raiseAboveCast(void *navWindow, void *castWindow, bool castTopMost);
    std::unique_ptr<WindowEvents> m_windowEvents;
    QTimer m_followTimer;
    bool m_checkStacking = false;
    bool m_castDestroyed = false;
    bool m_castVisible = false;
    bool m_castCovered = false;
#endif
    QTimer m_attachTimer;
    QTimer m_pollTimer;
    QTimer m_saveTimer;
    QPushButton *m_pinButton = nullptr;
    qint64 m_targetPid = 0;
    void *m_castHwnd = nullptr;
    std::optional<bool> m_topMostPreference;
    void *m_autoFitHwnd = nullptr;
    bool m_hasLaunchPlacement = false;
    QString m_deviceSerial;
    QRect m_lastWindowRect;
    bool m_lastLandscape = false;
    bool m_pendingLandscape = false;
    QVariantMap m_pendingPlacement;
};

#endif
