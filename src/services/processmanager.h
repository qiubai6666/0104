#ifndef PROCESSMANAGER_H
#define PROCESSMANAGER_H

#include <QProcess>
#include <QString>
#include <QStringList>
#include <QPointer>
#include <QVector>
#include <functional>
#include <memory>
#include <utility>

// 默认只管理通过本服务创建并持有的 QProcess，不接管共享的派生服务。
// 按名称清理必须显式调用 stopProcessesByNameAsync，不用于普通退出清理。
class ProcessManager : public QObject
{
    Q_OBJECT
public:
    enum class Role { DeviceOperation, Monitor, ExternalTool };
    struct FastbootTrace {
        bool open = false, waitingForExit = false;
        QString source, serial, pendingOutput, pendingReason;
        QStringList arguments;
        qint64 startedAt = 0, pid = 0;
        quint64 generation = 0;
        QPointer<QObject> observer;
    };
    struct Registration {
        Role role = Role::DeviceOperation;
        bool managed = false, releasePending = false, disposalStarted = false;
        quint64 probeGeneration = 0;
        QString verificationOutput, traceOutput;
        FastbootTrace fastbootTrace;
        QVector<QMetaObject::Connection> businessConnections;
    };
    // The typed record survives reparenting; observers are independent of business callbacks.
    static Registration &registration(QProcess *process);
    static void setRole(QProcess *process, Role role);
    static void setReleasePending(QProcess *process, bool pending = true);
    static ProcessManager *events();
    template <typename Signal, typename Context, typename Slot>
    static QMetaObject::Connection connectBusiness(QProcess *process, Signal signal,
                                                   Context *context, Slot &&slot)
    {
        auto connection = QObject::connect(process, signal, context, std::forward<Slot>(slot));
        registration(process).businessConnections.append(connection);
        return connection;
    }
    static void disconnectBusiness(QProcess *process);
    // 创建可复用的受管进程；生命周期仍由调用方指定的 QObject 父对象管理。
    // nonBlockingTool 标记常驻外部工具（不占用设备通道，仅受退出管理）。
    static QProcess *createProcess(QObject *parent, bool newConsole = false,
                                   bool nonBlockingTool = false);

    // Exit-exempt operations are stopped and reaped too. Protected operations
    // are left untouched; the caller must check exit protection before cleanup.
    static void stopAllProcessesAsync(QObject *context, std::function<void()> completed);
    // Explicit opt-in: also ends matching processes started by other applications.
    // Waits for successfully terminated matches; failures are logged and skipped.
    // Destroying context cancels the callback and releases pending handles.
    static void stopProcessesByNameAsync(const QStringList &executableNames, QObject *context,
                                        std::function<void()> completed);
    static void startProcessAsync(const QString &program, const QStringList &arguments,
                                  const QString &workingDirectory, QObject *context,
                                  std::function<void(QProcess *, const QString &)> completed,
                                  bool newConsole = false, bool nonBlockingTool = false);
    static bool hasPendingDeviceReleases();
    static bool hasActiveDeviceProcesses();
    static QVector<QPointer<QProcess>> managedProcesses();

signals:
    void deviceProcessesChanged();

private:
    explicit ProcessManager(QObject *parent = nullptr) : QObject(parent) {}
};

#endif // PROCESSMANAGER_H
