#include "processmanager.h"
#include "deviceoperationlease.h"
#include "asyncprocess.h"

#include <QCoreApplication>
#include <QDebug>
#include <QList>
#include <QPointer>
#include <QVariant>
#include <algorithm>
#include <memory>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
QList<QPointer<QProcess>> &ownedProcesses()
{
    static QList<QPointer<QProcess>> processes;
    return processes;
}

void discardDestroyedProcesses()
{
    auto &processes = ownedProcesses();
    processes.erase(std::remove_if(processes.begin(), processes.end(),
                                   [](const QPointer<QProcess> &process) { return process.isNull(); }),
                    processes.end());
}
}

QProcess *ProcessManager::createProcess(QObject *parent, bool newConsole, bool nonBlockingTool)
{
    discardDestroyedProcesses();
    QProcess *process = new QProcess(parent);
    if (nonBlockingTool) {
        // 常驻外部工具（如下载器）不占用设备通道，仅受退出管理。
        process->setProperty("orangeNonBlockingTool", true);
    }
#ifdef Q_OS_WIN
    if (newConsole) {
        // 用户交互控制台、投屏等只受退出管理，不视为占用设备通道的后台操作。
        process->setProperty("orangeNonBlockingTool", true);
        // 让 CMD 本身成为受管进程，并使用新控制台的标准输入/输出。
        process->setProcessChannelMode(QProcess::ForwardedChannels);
        process->setInputChannelMode(QProcess::ForwardedInputChannel);
        process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags &= ~CREATE_NO_WINDOW;
            args->flags |= CREATE_NEW_CONSOLE;
            args->startupInfo->dwFlags &= ~(STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW);
        });
    }
#else
    Q_UNUSED(newConsole);
#endif
    ownedProcesses().append(process);
    return process;
}

QProcess *ProcessManager::startProcess(const QString &program, const QStringList &arguments,
                                      const QString &workingDirectory, bool newConsole,
                                      bool nonBlockingTool)
{
    if (DeviceOperationLease::applicationShuttingDown() || DeviceOperationLease::owner()) return nullptr;
    QProcess *process = createProcess(QCoreApplication::instance(), newConsole, nonBlockingTool);
    process->setWorkingDirectory(workingDirectory);

    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     process, &QObject::deleteLater);
    process->start(program, arguments);
    if (!process->waitForStarted(3000)) {
        qWarning() << "启动受管进程失败:" << program << process->errorString();
        delete process;
        return nullptr;
    }
    return process;
}

void ProcessManager::stopAllProcesses()
{
    if (DeviceOperationLease::owner()) return;
    discardDestroyedProcesses();
    const auto processes = ownedProcesses();
    QList<bool> signalsWereBlocked;

    // 先屏蔽所有完成回调，避免退出时多步骤操作继续启动下一条命令。
    for (const auto &process : processes) {
        signalsWereBlocked.append(process ? process->blockSignals(true) : false);
    }
    for (const auto &process : processes) {
        if (!process) {
            continue;
        }
        if (process->state() == QProcess::Starting) {
            process->waitForStarted(1000);
        }
        if (process->state() != QProcess::NotRunning) {
            // QProcess 在 Windows 持有实际进程句柄，不会因 PID 复用结束其他实例。
            process->kill();
        }
    }
    for (int i = 0; i < processes.size(); ++i) {
        const auto &process = processes.at(i);
        if (!process) {
            continue;
        }
        if (process->state() != QProcess::NotRunning && !process->waitForFinished(1000)) {
            qWarning() << "等待受管进程退出超时:" << process->program();
        }
        process->blockSignals(signalsWereBlocked.at(i));
    }
    // 不枚举或终止派生进程，也不向共享 ADB Server 发送 kill-server。
}

void ProcessManager::startProcessAsync(const QString &program, const QStringList &arguments,
                                      const QString &workingDirectory, QObject *context,
                                      std::function<void(QProcess *, const QString &)> completed,
                                      bool newConsole, bool nonBlockingTool)
{
    if (DeviceOperationLease::applicationShuttingDown()) {
        completed(nullptr, QStringLiteral("程序正在退出，未启动新的工具"));
        return;
    }
    if (DeviceOperationLease::owner()) {
        completed(nullptr, QStringLiteral("设备通道正在使用中"));
        return;
    }
    QProcess *process = createProcess(QCoreApplication::instance(), newConsole, nonBlockingTool);
    process->setWorkingDirectory(workingDirectory);
    auto *timeout = new QTimer(process);
    timeout->setSingleShot(true);
    auto done = std::make_shared<bool>(false);
    const auto finish = [process, timeout, done, completed](bool started, const QString &error) {
        if (*done) return;
        *done = true;
        timeout->stop();
        if (DeviceOperationLease::applicationShuttingDown()) {
            AsyncProcess::dispose(process);
            return;
        }
        if (!started) AsyncProcess::dispose(process);
        completed(started ? process : nullptr, error);
    };
    QObject::connect(process, &QProcess::started, context, [finish] { finish(true, QString()); });
    QObject::connect(process, &QProcess::errorOccurred, context, [process, finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false, process->errorString());
    });
    QObject::connect(timeout, &QTimer::timeout, context, [finish] {
        finish(false, QStringLiteral("启动工具超时"));
    });
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     process, &QObject::deleteLater);
    // Even when the requesting window disappears, retain and reap the process.
    QObject::connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) process->deleteLater();
    });
    timeout->start(3000);
    process->start(program, arguments);
}

void ProcessManager::stopAllProcessesAsync(QObject *context, std::function<void()> completed)
{
    if (DeviceOperationLease::blocksApplicationExit()) {
        completed();
        return;
    }
    discardDestroyedProcesses();
    const auto processes = ownedProcesses();
    for (const auto &process : processes) {
        if (!process) continue;
        // Prevent finished callbacks from advancing a multi-step operation.
        QObject::disconnect(process, nullptr, nullptr, nullptr);
        if (process->state() != QProcess::NotRunning) {
            QObject::connect(process, &QProcess::started, process, [process] { process->kill(); });
            process->kill();
        }
    }
    QVector<QPointer<QProcess>> pending;
    for (const auto &process : processes) pending.append(process);
    AsyncProcess::waitForStopped(pending, context, -1, [completed](bool) { completed(); });
}

bool ProcessManager::hasPendingDeviceReleases()
{
    discardDestroyedProcesses();
    for (const auto &process : ownedProcesses()) {
        if (process && process->state() != QProcess::NotRunning
            && process->property("orangeDeviceReleasePending").toBool()) return true;
    }
    return false;
}
bool ProcessManager::hasActiveDeviceProcesses()
{
    discardDestroyedProcesses();
    for (const auto &p : ownedProcesses()) {
        if (p && p->state()!=QProcess::NotRunning && !p->property("orangeNonBlockingTool").toBool()
            && !(p->parent() && p->parent()->inherits("DeviceManager"))) return true;
    }
    return false;
}
