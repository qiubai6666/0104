#ifndef SCREENCASTCONTROLLER_H
#define SCREENCASTCONTROLLER_H

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <optional>

// A button-owned auto-cast session: retain intent across disconnections and
// retry scrcpy until explicitly stopped. Never stop shared ADB or unrelated tools.
class ScreenCastController : public QObject
{
    Q_OBJECT
public:
    enum State { Idle, WaitingForDevice, Starting, Streaming, Stopping };
    Q_ENUM(State)
    explicit ScreenCastController(QObject *parent = nullptr);
    ~ScreenCastController() override;
    State state() const { return m_state; }
    QString statusText() const { return m_statusText; }
    bool isWireless() const { return m_wireless; }
    QString currentSerial() const { return m_serial; }
    bool hasLaunchPlacement() const { return m_hasLaunchPlacement; }
    std::optional<bool> topMostPreference() const { return m_topMostPreference; }
    void setTopMostPreference(bool topMost) { m_topMostPreference = topMost; }
    void toggle();
    void stop();
    // 无线投屏：ADB 无线串号（IP:端口）已连接后，直接启动 scrcpy。
    // 不复用 USB 自动重连，也不要求该串号成为 DeviceManager 的当前目标。
    // resuming 表示无线页自动恢复，保留本次逻辑会话的置顶选择。
    bool startWireless(const QString &serial, QString *error = nullptr, bool resuming = false);
    // 导航条按键：向当前会话设备发送 adb input keyevent；
    // 仅在流式会话中有效，其余状态静默忽略。
    void sendNavigationKey(int keyCode);

signals:
    void stateChanged();
    // 会话窗口（scrcpy 进程）出现/结束，供投屏导航条跟随显示与隐藏。
    void sessionWindowAppeared(qint64 pid);
    void sessionEnded();
    // 无线会话启动失败（进程未启动、立即退出或超时），供投屏页显示原因。
    void wirelessStartFailed(const QString &message);

private:
    friend class ScreenCastTests;
    void tryStart();
    void checkDevice();
    void stopCurrentProcess();
    // 设备操作 lease 获取时暂停 USB 投屏；无线投屏不处理。
    bool suspendForDeviceOperation(int timeoutMs = 1500);
    void setState(State state, const QString &status);
    void finish(QProcess *process, const QString &status, bool normalExit = false);
    bool startScrcpyProcess();
    bool m_autoCastEnabled = false;
    bool m_wireless = false;
    bool m_suspendedForOperation = false;
    bool m_hasLaunchPlacement = false;
    // Only an explicit new session resets the user's pin choice; process retries retain it.
    std::optional<bool> m_topMostPreference;
    State m_state = Idle;
    QString m_statusText = QStringLiteral("点击开始投屏");
    QString m_serial;
    QString m_stopStatus;
    QProcess *m_process = nullptr;
    QTimer m_startTimer;
    QTimer m_retryTimer;
    // 首次尝试保留声音；音频端点不可用时本会话降级为 --no-audio。
    bool m_audioDisabled = false;
    QByteArray m_scrcpyError;
};

#endif
