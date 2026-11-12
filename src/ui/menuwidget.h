#ifndef MENUWIDGET_H
#define MENUWIDGET_H

#include "devicemanager.h"

#include <QWidget>
#include <QVector>
#include <QHash>
#include <QProcess>
#include <QTimer>

class QPushButton;
class QStackedWidget;
class QVBoxLayout;
class QLabel;
class ScreenCastController;
class QTimer;
class DevicePicker;
class ElidedLabel;
class RepairWindow;
class PayloadWindow;
class DeviceCheckWindow;
class ConfigWindow;
class FloatingBall;
class ScreenCastNavBar;
class OpenListService;
class WirelessCastWindow;
class ScaledWindowContent;

// 控制中心面板：平时隐藏，由悬浮球（FloatingBall）唤起。
// 主页提供投屏开关行、设备行与六个功能 tile；四个子窗口以嵌入页方式翻页展示。
class MenuWidget : public QWidget
{
    Q_OBJECT

public:
    explicit MenuWidget(QWidget *parent = nullptr);
    ~MenuWidget();

    // 仅显示悬浮球；控制中心面板保持隐藏。
    void showBall();

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void setVisible(bool visible) override;

private slots:
    void onButtonClicked();
    void onLsProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onPullProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    friend class DeviceOperationTests;
    friend class ScreenCastTests;
    // 与 setupUI() 中按钮顺序对应，避免在业务代码中直接使用数字索引。
    enum MenuAction {
        ScreenCast, RepairTools, Payload, ExtractImg, DeviceCheck,
        Configuration, ContactAuthor, Exit, Minimize, WirelessCast
    };

    void updateScreenCastButton();
    void paintScreenCastSpinner();
    void setupUI();
    QWidget *buildHomePage();
    void toggleSubmenu(MenuAction action, QWidget *window);
    void showSubmenu(MenuAction action, QWidget *window);
    void showHome();
    void collapsePanel();
    void togglePanel();
    void updateMenuSelection();
    QWidget *fileDropSurface(QWidget *widget);
    bool handleFileDrop(QWidget *surface, QEvent *event);
    bool canAcceptFileTransfer() const;
    void updatePosition();
    void positionPanel();
    void extractImg();
    void startImgCommand(const QStringList &arguments, bool listing);
    void finishImgExtraction(const QString &error = QString());
    void onImgTimeout();
    void cleanupAndExit();
    void openAuthorImage();
    void updateDeviceRow();
    void scheduleDeviceRowUpdate();
    QString targetDisplayName() const;
    bool isTargetLocked() const;
    void refreshDeviceRowChrome();
    void toggleDevicePicker();
    void closeDevicePicker();
    void positionDevicePicker();
    void setDeviceRowOpen(bool open);
    void showDeviceToast(const QString &text, bool warning = false);

    RepairWindow *ensureRepairWindow();
    PayloadWindow *ensurePayloadWindow();
    DeviceCheckWindow *ensureDeviceCheckWindow();
    ConfigWindow *ensureConfigWindow();
    WirelessCastWindow *ensureWirelessCastWindow();
    void openWirelessCast();

    ScaledWindowContent *contentView = nullptr;
    DeviceManager::MonitoringLease m_monitoring;
    QVBoxLayout *mainLayout;
    QStackedWidget *pages = nullptr;
    QWidget *homePage = nullptr;
    QWidget *header = nullptr;
    QPushButton *backButton = nullptr;
    QLabel *pageTitle = nullptr;
    ElidedLabel *screenCastSubtitle = nullptr;
    QLabel *screenCastPill = nullptr;
    QPushButton *wirelessCastEntry = nullptr;
    QLabel *screenCastIconLabel = nullptr;
    QLabel *devicePill = nullptr;
    QPushButton *deviceRowButton = nullptr;
    QLabel *deviceAvatar = nullptr;
    QLabel *devicePresenceDot = nullptr;
    QLabel *deviceEndmark = nullptr;
    ElidedLabel *deviceSerialLabel = nullptr;
    ElidedLabel *deviceNameLabel = nullptr;
    DevicePicker *devicePicker = nullptr;
    bool deviceRowOpen = false;
    bool deviceRowUpdatePending = false;
    bool deviceChromeOpen = false;
    bool deviceChromeLocked = false;
    quint64 deviceChromePalette = 0;
    qreal deviceChromeRatio = 0;
    QString castIconTone;
    quint64 castIconPalette = 0;
    qreal castIconRatio = 0;
    QLabel *deviceToast = nullptr;
    QTimer *deviceToastTimer = nullptr;
    QHash<QWidget *, QString> pageTitles;
    FloatingBall *ball = nullptr;
    QVector<QPushButton*> buttons;
    ScreenCastController *screenCastController;
    // 投屏导航条（返回/主页/多任务/亮屏·息屏），生命周期跟随 screenCastController 会话。
    ScreenCastNavBar *screenCastNavBar = nullptr;
    QTimer *screenCastSpinnerTimer;
    int screenCastSpinnerAngle = 0;
    RepairWindow *repairWindow;
    PayloadWindow *payloadWindow;
    DeviceCheckWindow *deviceCheckWindow;
    ConfigWindow *configWindow;
    WirelessCastWindow *wirelessCastWindow = nullptr;
    OpenListService *openListService;

    QProcess *imgProcess;
    QString imgSerial;
    QTimer imgWatchdog;
    int imgTimeoutMs = 120000;
#ifdef ORANGE_DEVICE_OPERATION_TEST_HOOKS
    QString imgDesktopForTest;
#endif
    QString latestImgFile;
    QString imgOutputPath;
};

#endif // MENUWIDGET_H
