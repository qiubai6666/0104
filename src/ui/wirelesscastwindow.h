#ifndef WIRELESSCASTWINDOW_H
#define WIRELESSCASTWINDOW_H

#include <QWidget>
#include <QProcess>
#include <QTimer>
#include <QStringList>

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QFrame;
class QShowEvent;
class QHideEvent;
class QResizeEvent;
class ScreenCastController;
class WirelessDiscovery;
class QColor;

// 无线投屏控制中心子页：自动发现无线调试地址，直连已授权设备；
// 未授权时通过 adb pair 配对，连接成功后复用 ScreenCastController 启动 scrcpy。
class WirelessCastWindow : public QWidget
{
    Q_OBJECT

public:
    explicit WirelessCastWindow(QWidget *parent = nullptr,
                                ScreenCastController *castController = nullptr);
    ~WirelessCastWindow() override;

    // 关闭当前配对/帮助浮层；返回是否消费了本次 Esc 或返回操作。
    bool dismissOverlay();
    bool hasOpenOverlay() const;

    // 页面显示前与投屏控制器同步；重新显示时刷新自动发现地址。
    void prepareForShow();
    // 主菜单投屏卡停止无线会话时调用，避免页面把主动停止误判为断线重连。
    void notifyExternalCastStop();
    // Freeze reconnects before the shared process drain and directory cleanup.
    void prepareForApplicationShutdown();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    friend class ScreenCastTests;
    bool m_applicationShuttingDown = false;

    enum class View { Direct, Connecting, Streaming, Error };
    enum class AdbAction { None, Pair, Connect, Disconnect };

    void setupUI();
    QWidget *buildHero();
    QWidget *buildDirectView();
    QWidget *buildAddressEditor(QLineEdit **ipEdit, QLineEdit **portEdit,
                                QLabel **helperLabel, const QString &objectPrefix);
    QWidget *buildConnectingView();
    QWidget *buildStreamingView();
    QWidget *buildErrorView();
    QWidget *buildFoot();
    void buildPairSheet();
    void buildHelpSheet();

    void setView(View view);
    void updateHeroTone(const QString &tone, const QString &iconName,
                        const QColor &iconColor, const QString &title,
                        const QString &subtitle, const QString &pill,
                        const QString &pillTone);
    void setFootText(const QString &text, const QString &tone);
    void setFieldsEnabled(bool enabled);
    void setDirectHelper(const QString &text, const QString &tone = QString());
    void setErrorHelper(const QString &text, const QString &tone = QString());
    void setPairError(const QString &text = QString());
    void setPairBusy(bool busy);
    void updateSessionFromManager();
    void updateStreamAddress();
    void showToast(const QString &text);

    bool validateIpPort(const QString &ip, const QString &port,
                        QString *error = nullptr) const;
    bool validatePairInput(QString *error = nullptr) const;
    static bool validIp(const QString &ip);
    static bool validPort(const QString &port);
    static bool validAddress(const QString &address);

    void startConnect();
    void startConnectTo(const QString &ip, const QString &port);
    void cancelConnection();
    void startPair();
    void completePairing(const QString &pairAddress);
    void startDiscovery();
    void startDisconnect();
    void startAdb(AdbAction action, const QStringList &arguments, int timeoutMs);
    void cancelAdb();
    void handleAdbFinished(AdbAction action, int exitCode,
                           QProcess::ExitStatus exitStatus, const QString &output);
    void handleAdbFailure(AdbAction action, const QString &message);
    void handleConnectSuccess();
    void handleConnectFailure(const QString &output);
    void handlePairSuccess(const QString &pairAddress);
    void handlePairFailure(const QString &output);
    void handleDiscoveryOutput(const QString &output);
    void applyDiscoveredAddress(const QString &ip, const QString &port);

    void handleCastStateChanged();
    void handleCastStartFailed(const QString &message);
    void scheduleReconnect();
    void beginReconnect();
    void stopWirelessSession(bool disconnect);
    void resetToDirect();
    void setErrorState(const QString &title, const QString &message,
                       const QString &address = QString());

    void openPairSheet();
    void closePairSheet();
    void openHelpSheet();
    void closeHelpSheet();
    void positionOverlays();

    void loadSavedAddress();
    void saveAddress();
    void cancelPendingConnect();

    ScreenCastController *m_castController = nullptr;

    QFrame *m_hero = nullptr;
    QLabel *m_heroIcon = nullptr;
    QLabel *m_heroTitle = nullptr;
    QLabel *m_heroSub = nullptr;
    QWidget *m_heroPill = nullptr;
    QWidget *m_foot = nullptr;
    QWidget *m_footDot = nullptr;
    QLabel *m_footText = nullptr;

    QStackedWidget *m_stack = nullptr;
    QWidget *m_directView = nullptr;
    QWidget *m_connectingView = nullptr;
    QWidget *m_streamingView = nullptr;
    QWidget *m_errorView = nullptr;

    QLineEdit *m_ipEdit = nullptr;
    QLineEdit *m_portEdit = nullptr;
    QLabel *m_directHelper = nullptr;
    QPushButton *m_connectButton = nullptr;
    QPushButton *m_pairEntryButton = nullptr;
    QPushButton *m_helpEntryButton = nullptr;

    QLabel *m_connectingSub = nullptr;
    QLabel *m_connectingTitle = nullptr;
    QPushButton *m_cancelButton = nullptr;

    QLabel *m_sessionName = nullptr;
    QLabel *m_sessionAddress = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_disconnectButton = nullptr;

    QLabel *m_errorTitle = nullptr;
    QLabel *m_errorDesc = nullptr;
    QLineEdit *m_errorIpEdit = nullptr;
    QLineEdit *m_errorPortEdit = nullptr;
    QLabel *m_errorHelper = nullptr;
    QPushButton *m_retryButton = nullptr;
    QPushButton *m_errorPairButton = nullptr;
    QPushButton *m_errorHelpButton = nullptr;

    QWidget *m_pairOverlay = nullptr;
    QWidget *m_pairSheet = nullptr;
    QLineEdit *m_pairAddressEdit = nullptr;
    QLineEdit *m_pairCodeEdit = nullptr;
    QLabel *m_pairError = nullptr;
    QPushButton *m_pairButton = nullptr;
    QPushButton *m_pairCloseButton = nullptr;

    QWidget *m_helpOverlay = nullptr;
    QWidget *m_helpSheet = nullptr;
    QPushButton *m_helpCloseButton = nullptr;
    QPushButton *m_helpDoneButton = nullptr;

    QLabel *m_toast = nullptr;
    QTimer m_toastTimer;

    QProcess *m_adbProcess = nullptr;
    WirelessDiscovery *m_discovery = nullptr;
    AdbAction m_adbAction = AdbAction::None;
    QString m_adbOutput;
    QTimer m_adbTimeout;
    bool m_adbBusy = false;

    bool m_userEditedAddress = false;
    bool m_wantsSession = false;
    bool m_userStopping = false;
    bool m_sessionStarted = false;
    bool m_awaitingStream = false;
    bool m_reconnecting = false;
    QString m_lastCastError;
    QString m_sessionSerial;
    QString m_sessionNameText;
    QTimer m_reconnectTimer;

    View m_view = View::Direct;
};

#endif // WIRELESSCASTWINDOW_H
