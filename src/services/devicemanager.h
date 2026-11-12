#ifndef DEVICEMANAGER_H
#define DEVICEMANAGER_H

#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QElapsedTimer>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QSet>
#include <functional>
#include <tuple>

// 共享设备监控：轮询 ADB/Fastboot，缓存信息，并以信号通知窗口。
// 窗口持有监控租约；刷写分区时暂停监控以避免命令冲突。
class DeviceManager : public QObject
{
    Q_OBJECT

public:
    enum class MonitoringMode { Full, AdbOnly, Connection };
    class MonitoringLease {
    public:
        MonitoringLease() = default;
        ~MonitoringLease() { reset(); }
        MonitoringLease(MonitoringLease &&other) noexcept;
        MonitoringLease &operator=(MonitoringLease &&other) noexcept;
        MonitoringLease(const MonitoringLease &) = delete;
        MonitoringLease &operator=(const MonitoringLease &) = delete;
        void reset();
        explicit operator bool() const { return !m_manager.isNull(); }
    private:
        friend class DeviceManager;
        MonitoringLease(DeviceManager *manager, MonitoringMode mode) : m_manager(manager), m_mode(mode) {}
        QPointer<DeviceManager> m_manager;
        MonitoringMode m_mode = MonitoringMode::Connection;
    };
    MonitoringLease acquireMonitoring(MonitoringMode mode);
    // 获取单例实例
    static DeviceManager* instance();

    // 设备模式枚举
    enum DeviceMode {
        None,
        ADB,
        Fastboot
    };

    enum class Slot { Unknown, None, A, B };
    enum class UnlockState { Unknown, Locked, Unlocked };
    struct DeviceSnapshot {
        DeviceMode mode = None;
        QString targetSerial; // 查询绑定的目标，独立于设备报告的序列号。
        bool ready = false;   // 已完成采集；空字段表示本轮未取得该值。
        QString serial, model, codename, androidVersion, versionInfo;
        QString buildDate, kernelVersion, cpu, selinux, verifiedBootState;
        Slot slot = Slot::Unknown;
        UnlockState unlockState = UnlockState::Unknown;
        bool operator==(const DeviceSnapshot &other) const
        {
            return std::tie(mode, targetSerial, ready, serial, model, codename, androidVersion,
                            versionInfo, buildDate, kernelVersion, cpu, selinux, verifiedBootState,
                            slot, unlockState)
                == std::tie(other.mode, other.targetSerial, other.ready, other.serial, other.model,
                            other.codename, other.androidVersion, other.versionInfo, other.buildDate,
                            other.kernelVersion, other.cpu, other.selinux, other.verifiedBootState,
                            other.slot, other.unlockState);
        }
    };

    // 选择器展示项：在线设备可操作，未授权/离线设备仅展示并给出提示。
    struct DeviceEntry {
        QString serial;
        QString model;
        QString state;
        bool isOperable() const
        {
            return state == QStringLiteral("device") || state == QStringLiteral("fastboot");
        }
        bool operator==(const DeviceEntry &other) const
        {
            return serial == other.serial && model == other.model && state == other.state;
        }
    };

    // 获取当前设备模式
    DeviceMode currentMode() const { return m_currentMode; }

    // 获取设备信息
    DeviceSnapshot deviceSnapshot() const { return m_snapshot; }
    QString deviceSerial() const { return m_deviceSerial; }
    QStringList deviceSerials() const { return m_deviceSerials; }
    QVector<DeviceEntry> deviceEntries() const { return m_deviceEntries; }
    // 目标设备的用户可见名称；优先取扩展信息，其次取 ADB 列表型号。
    QString deviceDisplayName() const { return m_deviceDisplayName; }
    QString detectionWarning() const { return m_detectionWarning; }
    QString uniqueDeviceSerial(QString *error = nullptr) const;
    bool hasUniqueOperableDevice() const { return !uniqueDeviceSerial().isEmpty(); }
    // 多设备场景下选择目标；仅接受当前列表中可操作的序列号。
    bool selectDevice(const QString &serial, QString *error = nullptr);
    // 返回当前选中的可操作设备，不要求全机唯一。
    QString operableDeviceSerial(QString *error = nullptr) const;
    // 立即重新枚举设备列表；暂停或未监控时为空操作。
    void refreshDevices();
    // Monitoring is paused while a lease is held. Re-enumerate before each command.
    void verifyOperationTarget(DeviceMode mode, const QString &serial, QObject *context,
                               std::function<void(const QString &)> completed);
    // 目标序列号是否仍在指定模式的设备列表中；Unknown 表示探测失败、无法确认。
    enum class TargetPresence { Present, Absent, Unknown };
    void probeTargetPresence(DeviceMode mode, const QString &serial, QObject *context,
                             std::function<void(TargetPresence, const QString &reason)> completed);
    bool monitoringEnabled() const { return m_checkTimer->isActive(); }

    // 确保监控已启动（引用计数）
    // 启动全模式监控（ADB + Fastboot）- 调用时增加引用计数
    void ensureMonitoring();
    // 释放全模式监控 - 调用时减少引用计数
    void releaseFullModeMonitoring();
    // 启动仅 ADB 模式监控（不检测 Fastboot）- 调用时增加引用计数
    void ensureAdbOnlyMonitoring();
    // 释放 ADB-only 模式监控 - 调用时减少引用计数
    void releaseAdbOnlyMonitoring();
    // 检测 ADB/Fastboot 连接状态，Fastboot 详细属性仅在全模式窗口需要时采集。
    void ensureConnectionMonitoring();
    void releaseConnectionMonitoring();

    // 停止监控
    void stopMonitoring();

    // 暂停/恢复监控（用于刷入镜像等操作，避免fastboot冲突）
    void pauseMonitoring();
    // Only an owning legacy mode-wait may temporarily permit read-only polling.
    void resumeMonitoring(QObject *waitingOwner = nullptr);
    // 用户手动暂停检测：保留最后快照，允许设备操作，恢复后继续刷新。
    void setManualPause(bool paused);
    bool manuallyPaused() const { return m_manualPaused; }
    // 暂停监控并等待探测/信息进程退出；交接时被迫中断 Fastboot 则拒绝刷写。
    void quiesceDeviceChannels(QObject *context, std::function<void(bool)> completed,
                               int timeoutMs = 1500);
    // Commands must wait for an outstanding monitor drain before using USB.
    void whenChannelsReady(QObject *context, std::function<void(bool)> completed);
    // 应用内 CMD 窗口打开期间只限制并发窗口；检测照常运行，终端真正执行
    // fastboot 时由活动监控临时让路，命令结束后自动恢复。
    bool beginConsoleSession(QObject *owner);
    void endConsoleSession(QObject *owner = nullptr);
    bool consoleSessionActive() const { return m_consoleSessionActive; }

    // 读取缓存的连接状态；不会在此发起新的设备检测。
    bool isDeviceConnected() const;
    // 是否存在应用之外的 fastboot 进程（终端/其他工具）正在使用设备通道。
    bool externalFastbootRunning() const;

signals:
    // 设备状态改变信号
    void deviceModeChanged(DeviceMode mode);

    // 设备信息更新信号
    void deviceSnapshotUpdated(const DeviceManager::DeviceSnapshot &snapshot);
    // 设备列表（含未授权/离线项）或当前目标发生变化，供选择器刷新。
    void deviceListChanged();
    void deviceSelectionChanged(const QString &serial);
    // 用户手动暂停/恢复检测状态变化。
    void manualPauseChanged(bool paused);
    void detectionWarningChanged(const QString &warning);
    void channelStateChanged();

private slots:
    void checkDeviceStatus();
    void onAdbCheckFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onAdbCheckError(QProcess::ProcessError error);
    void onFastbootCheckFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onFastbootCheckError(QProcess::ProcessError error);
    // 探测看门狗：adb/fastboot 卡死时强制结束进程并复位 m_isChecking。
    void onProbeWatchdog();
    // 被强杀的探测进程迟迟不退出时，继续回收并恢复轮询。
    void onProbeStuck();
    // CMD 窗口打开期间扫描外部 fastboot，避免与终端命令争用 USB 通道。
    void onConsoleToolWatch();
    // 信息查询总看门狗：防止单步定时器失效后查询链永久悬挂。
    void onInfoWatchdog();
    void updateDeviceInfo();

private:
    friend class DeviceOperationTests;
    friend class DeviceInformationTests;
    friend class ScreenCastTests;
    bool hasMonitoringRequests() const;
    bool channelsReleased() const;
    void waitForChannels(QObject *context, int timeoutMs, std::function<void(bool)> completed);
    bool stopProbeProcesses(const QString &reason, bool markTransportFault = false);
    void syncMonitoring(bool startIfNeeded = false);
    // 统一的探测启动入口：断开旧连接、重连信号、启动看门狗并执行 `xx devices`。
    void startProbe(QProcess *process, const QString &tool,
                    void (DeviceManager::*onFinished)(int, QProcess::ExitStatus),
                    void (DeviceManager::*onError)(QProcess::ProcessError),
                    bool longListing = false);
    void setDetectedDevice(DeviceMode mode, const QString &serial);
    void setDetectedDevices(DeviceMode mode, const QStringList &serials);
    void setDetectedEntries(DeviceMode mode, const QVector<DeviceEntry> &entries);
    // 请求取消查询；返回当前进程是否已经退出，不等待。
    bool cancelInfoQuery();
    // 查询链无法收尾时，至少发布“未知”快照，避免界面永久“获取中…”。
    void publishDetailsFallback();
    // 仅在没有任何详情快照时发布“未知”，不覆盖最后已知信息。
    void publishUnknownDetailsFallback();
    void updatePolledDeviceInfo();
    void startInfoStep(int step);
    void finishInfoStep(bool success, const QString &output);
    void finishAdbInfoQuery(const QString &output);
    void publishSnapshot(DeviceSnapshot snapshot);
    void invalidateSnapshot();
    void completeAdbProbe(bool success, const QString &output, const QString &diagnostics);
    bool holdMissingAdbTarget(const QVector<DeviceEntry> &entries);
    void setDetectionWarning(const QString &warning);
    bool isCurrentInfoQuery(quint64 generation, QProcess *process, int step) const;
    // 探测结果是否属于当前轮次；暂停/模式切换后丢弃旧结果。
    bool isCurrentProbe(QProcess *process) const;
    void markFastbootInfoFault(const QString &serial, const QString &reason);
    explicit DeviceManager(QObject *parent = nullptr);
    ~DeviceManager();

    // 禁止拷贝
    DeviceManager(const DeviceManager&) = delete;
    DeviceManager& operator=(const DeviceManager&) = delete;

    static DeviceManager* m_instance;

    QTimer *m_checkTimer;
    QTimer *m_probeWatchdog = nullptr;
    QTimer *m_probeStuck = nullptr;
    QTimer *m_infoWatchdog = nullptr;
    int m_probeStuckAttempts = 0;
    QProcess *m_adbCheckProcess;
    QProcess *m_fastbootCheckProcess;
    QProcess *m_infoProcess;  // 用于异步获取设备信息
    DeviceMode m_currentMode;
    bool m_isChecking;
    bool m_adbOnly;
    int m_fullModeRefCount;   // 全模式监控的引用计数
    int m_adbOnlyRefCount;    // ADB-only 模式监控的引用计数
    int m_connectionRefCount = 0; // 连接状态监控的引用计数，不触发 Fastboot 属性查询
    bool m_isPaused;          // 监控是否被暂停
    bool m_pauseInterruptedFastboot = false;
    // Preserve a failed channel's snapshot without repeatedly sending getvar.
    QSet<QString> m_faultedFastbootSerials;
    bool m_drainPending = false;
    quint64 m_drainGeneration = 0;
    bool m_manualPaused = false;
    quint64 m_probeGeneration = 0;
    // 应用内 CMD 会话：owner 匹配才允许结束，避免其他窗口误恢复。
    bool m_consoleSessionActive = false;
    QPointer<QObject> m_consoleSessionOwner;
    QMetaObject::Connection m_consoleDestroyedConnection;
    // CMD 打开期间的外部 fastboot 活动监控。
    QTimer *m_consoleToolWatch = nullptr;
    bool m_externalToolPaused = false;
    // Fastboot 目标短暂缺席的连续轮次；达到确认次数前保持原状态，避免界面闪烁。
    int m_fastbootMissStreak = 0;
    int m_adbMissStreak = 0;
    QString m_detectionWarning;
    DeviceSnapshot m_snapshot;
    QString m_deviceSerial;
    QString m_deviceDisplayName;
    QStringList m_deviceSerials;
    QVector<DeviceEntry> m_deviceEntries;
    // ADB 目标暂时缺席时先查 Fastboot，再决定回退到其余 ADB 设备。
    QVector<DeviceEntry> m_pendingAdbEntries;
    bool m_pendingAdbValid = false;
    QTimer *m_infoTimer;
    QElapsedTimer m_infoRefreshTimer;
    quint64 m_infoGeneration = 0;
    bool m_infoQueryActive = false;
    DeviceMode m_infoMode = None;
    QString m_infoSerial;
    int m_infoStep = 0;

    // 异步设备信息查询中间变量
    DeviceSnapshot m_pendingSnapshot;
};

Q_DECLARE_METATYPE(DeviceManager::DeviceSnapshot)

#endif // DEVICEMANAGER_H
