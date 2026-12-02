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

class DeviceProbe;
class DeviceInformationQuery;
class DeviceConsoleMonitor;

// 共享设备监控：轮询 ADB/Fastboot，缓存信息，并以信号通知窗口。
// 窗口持有监控租约；刷写分区时暂停监控以避免命令冲突。
class DeviceManager : public QObject
{
    Q_OBJECT

public:
    enum class MonitoringMode { Full, AdbOnly, Connection };
    // ADB identity is read on connection in both modes. Only detail views need periodic updates.
    enum class AdbDetails { OnDemand, Periodic };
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
        MonitoringLease(DeviceManager *manager, MonitoringMode mode, AdbDetails details)
            : m_manager(manager), m_mode(mode), m_details(details) {}
        QPointer<DeviceManager> m_manager;
        MonitoringMode m_mode = MonitoringMode::Connection;
        AdbDetails m_details = AdbDetails::OnDemand;
    };
    MonitoringLease acquireMonitoring(MonitoringMode mode);
    MonitoringLease acquireMonitoring(MonitoringMode mode, AdbDetails details);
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
        QString targetSerial; // 查询绑定的目标。
        bool ready = false;   // 已完成采集；空字段表示本轮未取得该值。
        QString serial, model, codename, androidVersion, versionInfo;
        QString buildDate, kernelVersion, cpu, selinux;
        Slot slot = Slot::Unknown;
        UnlockState unlockState = UnlockState::Unknown;
        bool operator==(const DeviceSnapshot &other) const
        {
            return std::tie(mode, targetSerial, ready, serial, model, codename, androidVersion,
                            versionInfo, buildDate, kernelVersion, cpu, selinux,
                            slot, unlockState)
                == std::tie(other.mode, other.targetSerial, other.ready, other.serial, other.model,
                            other.codename, other.androidVersion, other.versionInfo, other.buildDate,
                            other.kernelVersion, other.cpu, other.selinux,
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
    // 重启命令完成且检测暂停时丢弃旧属性；不启动设备命令。
    // 下次完整查询即使属性相同，也会发布新的就绪快照。
    void invalidateSnapshot();
    // 设备操作租约持有期间监控会暂停；命令执行前仍要复核目标。
    void verifyOperationTarget(DeviceMode mode, const QString &serial, QObject *context,
                               std::function<void(const QString &)> completed);
    // 目标序列号是否仍在指定模式的设备列表中；Unknown 表示探测失败、无法确认。
    enum class TargetPresence { Present, Absent, Unknown };
    void probeTargetPresence(DeviceMode mode, const QString &serial, QObject *context,
                             std::function<void(TargetPresence, const QString &reason)> completed);
    bool monitoringEnabled() const;

    // Subscribe to an existing ADB server while startup prepares the bundled tools.
    void prepareAdbTracking();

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
    // CMD 空闲时可补查当前 Fastboot 目标的首批属性。
    bool beginConsoleSession(QObject *owner);
    void whenConsoleInformationReady(QObject *context, std::function<void(bool)> completed);
    void endConsoleSession(QObject *owner = nullptr);
    bool consoleSessionActive() const;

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
    // 以下转发保留既有元对象入口；运行状态由各组件负责。
    void onProbeWatchdog();
    // 被强杀的探测进程迟迟不退出时，继续回收并恢复轮询。
    void onProbeStuck();
    // CMD 窗口打开期间扫描外部 fastboot，避免与终端命令争用 USB 通道。
    void onConsoleToolWatch();
    // 信息查询总看门狗：防止单步定时器失效后查询链永久悬挂。
    void onInfoWatchdog();
    void updateDeviceInfo();

private:
    friend class DeviceProbe;
    friend class DeviceInformationQuery;
    friend class DeviceConsoleMonitor;
    friend class DeviceOperationTests;
    friend class DeviceInformationTests;
    friend class ScreenCastTests;
    bool hasMonitoringRequests() const;
    void adjustMonitoring(MonitoringMode mode, AdbDetails details, int delta);
    bool channelsReleased() const;
    void waitForChannels(QObject *context, int timeoutMs, std::function<void(bool)> completed);
    bool stopProbeProcesses(const QString &reason, bool markTransportFault = false);
    void syncMonitoring(bool startIfNeeded = false);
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
    void publishSnapshot(DeviceSnapshot snapshot);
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

    DeviceProbe *m_probe = nullptr;
    DeviceInformationQuery *m_information = nullptr;
    DeviceConsoleMonitor *m_console = nullptr;
    enum class RunState { Running, Paused };
    enum class ChannelState { Ready, Draining, DrainingRejected, Rejected };
    RunState m_runState = RunState::Running;
    ChannelState m_channelState = ChannelState::Ready;
    bool paused() const { return m_runState == RunState::Paused; }
    bool draining() const { return m_channelState == ChannelState::Draining || m_channelState == ChannelState::DrainingRejected; }
    bool handoffRejected() const { return m_channelState == ChannelState::Rejected || m_channelState == ChannelState::DrainingRejected; }
    void beginDrain() { m_channelState = handoffRejected() ? ChannelState::DrainingRejected : ChannelState::Draining; }
    void finishDrain() { m_channelState = handoffRejected() ? ChannelState::Rejected : ChannelState::Ready; }
    void rejectHandoff() { m_channelState = draining() ? ChannelState::DrainingRejected : ChannelState::Rejected; }
    void clearHandoffRejection() { m_channelState = draining() ? ChannelState::Draining : ChannelState::Ready; }
    DeviceMode m_currentMode = None;
    int m_fullModeRefCount = 0;
    int m_adbOnlyRefCount = 0;
    int m_connectionRefCount = 0;
    int m_periodicAdbDetailsRefCount = 0;
    quint64 m_drainGeneration = 0;
    bool m_manualPaused = false;
    QSet<QString> m_faultedFastbootSerials;
    QString m_detectionWarning;
    DeviceSnapshot m_snapshot;
    QString m_deviceSerial;
    QString m_deviceDisplayName;
    QStringList m_deviceSerials;
    QVector<DeviceEntry> m_deviceEntries;

};

Q_DECLARE_METATYPE(DeviceManager::DeviceSnapshot)

#endif // DEVICEMANAGER_H
