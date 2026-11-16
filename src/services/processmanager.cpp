#include "processmanager.h"
#include "deviceoperationlease.h"
#include "asyncprocess.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QList>
#include <QHash>
#include <QPointer>
#include <QVariant>
#include <algorithm>
#include <memory>

#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#include <QWinEventNotifier>
#endif

namespace {
QHash<QProcess *, std::shared_ptr<ProcessManager::Registration>> &registrations()
{
    static QHash<QProcess *, std::shared_ptr<ProcessManager::Registration>> records;
    return records;
}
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

#ifdef Q_OS_WIN
class NamedProcessStopOperation : public QObject
{
public:
    NamedProcessStopOperation(QStringList names, QObject *context, std::function<void()> completed)
        : QObject(context), m_names(std::move(names)), m_completed(std::move(completed)) {}

    ~NamedProcessStopOperation() override
    {
        for (const auto &process : m_processes) {
            process.notifier->setEnabled(false);
            process.notifier->setHandle(nullptr);
            if (process.handle) CloseHandle(process.handle);
        }
    }

    void start()
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            qWarning() << "Cannot enumerate processes for named cleanup:" << GetLastError();
            finish();
            return;
        }
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry)) {
            do {
                const QString name = QString::fromWCharArray(entry.szExeFile);
                if (entry.th32ProcessID == GetCurrentProcessId()
                    || !m_names.contains(name, Qt::CaseInsensitive)) continue;
                stopProcess(entry.th32ProcessID, name);
            } while (Process32NextW(snapshot, &entry));
        } else if (GetLastError() != ERROR_NO_MORE_FILES) {
            qWarning() << "Cannot read process snapshot for named cleanup:" << GetLastError();
        }
        CloseHandle(snapshot);
        if (m_pending == 0) finish();
    }

private:
    struct ProcessWait {
        HANDLE handle = nullptr;
        QWinEventNotifier *notifier = nullptr;
    };

    void stopProcess(DWORD pid, const QString &snapshotName)
    {
        const HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE
                                               | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) {
            qWarning() << "Cannot open process for named cleanup:" << snapshotName << pid << GetLastError();
            return;
        }
        wchar_t path[32768];
        DWORD length = DWORD(sizeof(path) / sizeof(path[0]));
        if (!QueryFullProcessImageNameW(process, 0, path, &length)) {
            qWarning() << "Cannot verify process for named cleanup:" << snapshotName << pid << GetLastError();
            CloseHandle(process);
            return;
        }
        // Recheck through the opened handle: a PID may have been reused since the snapshot.
        const QString actualName = QFileInfo(QString::fromWCharArray(path, int(length))).fileName();
        if (actualName.compare(snapshotName, Qt::CaseInsensitive) != 0) {
            qWarning() << "Process identity changed before named cleanup:" << snapshotName << pid;
            CloseHandle(process);
            return;
        }
        if (!TerminateProcess(process, 1)) {
            qWarning() << "Cannot terminate process for named cleanup:" << actualName << pid << GetLastError();
            CloseHandle(process);
            return;
        }
        // TerminateProcess is asynchronous. Keep this exact process handle until exit.
        auto *notifier = new QWinEventNotifier(process, this);
        const int index = m_processes.size();
        m_processes.append({process, notifier});
        ++m_pending;
        connect(notifier, &QWinEventNotifier::activated, this, [this, index](HANDLE) {
            auto &process = m_processes[index];
            if (!process.handle) return;
            process.notifier->setEnabled(false);
            process.notifier->setHandle(nullptr);
            CloseHandle(process.handle);
            process.handle = nullptr;
            if (--m_pending == 0) finish();
        });
    }

    void finish()
    {
        auto completed = std::move(m_completed);
        deleteLater();
        if (completed) completed();
    }

    QStringList m_names;
    std::function<void()> m_completed;
    QVector<ProcessWait> m_processes;
    int m_pending = 0;
};
#endif
}

ProcessManager *ProcessManager::events()
{
    static auto *manager = new ProcessManager(QCoreApplication::instance());
    return manager;
}

ProcessManager::Registration &ProcessManager::registration(QProcess *process)
{
    Q_ASSERT(process);
    auto &record = registrations()[process];
    if (!record) {
        record = std::make_shared<Registration>();
        QObject::connect(process, &QProcess::stateChanged, events(), [](QProcess::ProcessState) {
            emit events()->deviceProcessesChanged();
        });
        QObject::connect(process, &QObject::destroyed, events(), [process] {
            registrations().remove(process);
            emit events()->deviceProcessesChanged();
        });
    }
    return *record;
}

void ProcessManager::setRole(QProcess *process, Role role)
{
    registration(process).role = role;
    emit events()->deviceProcessesChanged();
}

void ProcessManager::setReleasePending(QProcess *process, bool pending)
{
    registration(process).releasePending = pending;
    emit events()->deviceProcessesChanged();
}

void ProcessManager::disconnectBusiness(QProcess *process)
{
    if (!process) return;
    auto &connections = registration(process).businessConnections;
    for (const auto &connection : std::as_const(connections)) QObject::disconnect(connection);
    connections.clear();
}

QProcess *ProcessManager::createProcess(QObject *parent, bool newConsole, bool nonBlockingTool)
{
    discardDestroyedProcesses();
    QProcess *process = new QProcess(parent);
    registration(process).managed = true;
    if (nonBlockingTool) {
        // 常驻外部工具（如下载器）不占用设备通道，仅受退出管理。
        setRole(process, Role::ExternalTool);
    }
#ifdef Q_OS_WIN
    if (newConsole) {
        // 用户交互控制台、投屏等只受退出管理，不视为占用设备通道的后台操作。
        setRole(process, Role::ExternalTool);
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
    connectBusiness(process, &QProcess::started, context, [finish] { finish(true, QString()); });
    connectBusiness(process, &QProcess::errorOccurred, context, [process, finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false, process->errorString());
    });
    registration(process).businessConnections.append(QObject::connect(timeout, &QTimer::timeout, context, [finish] {
        finish(false, QStringLiteral("启动工具超时"));
    }));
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
        disconnectBusiness(process);
        if (process->state() != QProcess::NotRunning) {
            if (process->state() == QProcess::Starting) {
                auto *stopper = new QObject(process);
                QObject::connect(process, &QProcess::started, stopper, [process] { process->kill(); });
                QObject::connect(process, &QProcess::stateChanged, stopper, [process, stopper](QProcess::ProcessState state) {
                    if (state != QProcess::NotRunning) return;
                    QObject::disconnect(process, nullptr, stopper, nullptr);
                    stopper->deleteLater();
                });
            }
            process->kill();
        }
    }
    QVector<QPointer<QProcess>> pending;
    for (const auto &process : processes) pending.append(process);
    AsyncProcess::waitForStopped(pending, context, -1, [completed](bool) { completed(); });
}

void ProcessManager::stopProcessesByNameAsync(const QStringList &executableNames, QObject *context,
                                             std::function<void()> completed)
{
    if (!context) return;
#ifdef Q_OS_WIN
    auto *operation = new NamedProcessStopOperation(executableNames, context, std::move(completed));
    QTimer::singleShot(0, operation, [operation] { operation->start(); });
#else
    Q_UNUSED(executableNames);
    QTimer::singleShot(0, context, [completed = std::move(completed)] { if (completed) completed(); });
#endif
}

bool ProcessManager::hasPendingDeviceReleases()
{
    discardDestroyedProcesses();
    for (const auto &process : ownedProcesses()) {
        if (process && process->state() != QProcess::NotRunning
            && registration(process).releasePending) return true;
    }
    return false;
}
bool ProcessManager::hasActiveDeviceProcesses()
{
    discardDestroyedProcesses();
    for (const auto &p : ownedProcesses()) {
        if (p && p->state() != QProcess::NotRunning
            && registration(p).role == Role::DeviceOperation) return true;
    }
    return false;
}

QVector<QPointer<QProcess>> ProcessManager::managedProcesses()
{
    discardDestroyedProcesses();
    QVector<QPointer<QProcess>> processes;
    for (const auto &process : ownedProcesses()) processes.append(process);
    return processes;
}
