#ifndef PROCESSMANAGER_H
#define PROCESSMANAGER_H

#include <QProcess>
#include <QString>
#include <QStringList>
#include <functional>

// 只管理通过本服务创建并持有的 QProcess，不读取 PID 文件或按名称枚举进程。
// 不接管派生进程（尤其是可能被其他工具共享的 ADB Server）。
class ProcessManager
{
public:
    // 创建可复用的受管进程；生命周期仍由调用方指定的 QObject 父对象管理。
    // nonBlockingTool 标记常驻外部工具（不占用设备通道，仅受退出管理）。
    static QProcess *createProcess(QObject *parent, bool newConsole = false,
                                   bool nonBlockingTool = false);

    // 同步兼容接口，仅供非界面调用；界面使用下方 Async 接口。
    // 启动外部工具并持续持有进程对象，结束后自动释放；启动失败返回 nullptr。
    // Windows 下 newConsole 用于直接打开独立 CMD 窗口，而不是通过 start 脱离管理。
    static QProcess *startProcess(const QString &program, const QStringList &arguments,
                                  const QString &workingDirectory, bool newConsole = false,
                                  bool nonBlockingTool = false);

    // 同步兼容接口，仅供非界面调用。仅结束存活的受管进程，不凭历史 PID 查找。
    static void stopAllProcesses();
    // Exit-exempt operations are stopped and reaped too. Protected operations
    // are left untouched; the caller must check exit protection before cleanup.
    static void stopAllProcessesAsync(QObject *context, std::function<void()> completed);
    static void startProcessAsync(const QString &program, const QStringList &arguments,
                                  const QString &workingDirectory, QObject *context,
                                  std::function<void(QProcess *, const QString &)> completed,
                                  bool newConsole = false, bool nonBlockingTool = false);
    static bool hasPendingDeviceReleases();
    static bool hasActiveDeviceProcesses();

private:
    ProcessManager() = default;
};

#endif // PROCESSMANAGER_H
