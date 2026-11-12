#ifndef PROCESS_TEST_SUPPORT_H
#define PROCESS_TEST_SUPPORT_H

#include "processmanager.h"
#include "deviceoperationlease.h"
#include <QCoreApplication>

// Blocking adapters belong to isolated helper tests, never application code.
namespace ProcessTestSupport {
inline QProcess *startProcess(const QString &program, const QStringList &arguments,
                              const QString &workingDirectory, bool newConsole = false,
                              bool nonBlockingTool = false)
{
    if (DeviceOperationLease::applicationShuttingDown() || DeviceOperationLease::owner()) return nullptr;
    auto *process = ProcessManager::createProcess(QCoreApplication::instance(), newConsole, nonBlockingTool);
    process->setWorkingDirectory(workingDirectory);
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     process, &QObject::deleteLater);
    process->start(program, arguments);
    if (!process->waitForStarted(3000)) { delete process; return nullptr; }
    return process;
}

inline void stopAllProcesses()
{
    if (DeviceOperationLease::owner()) return;
    const auto processes = ProcessManager::managedProcesses();
    QVector<bool> blocked;
    for (const auto &process : processes)
        blocked.append(process ? process->blockSignals(true) : false);
    for (const auto &process : processes) {
        if (!process) continue;
        if (process->state() == QProcess::Starting) process->waitForStarted(1000);
        if (process->state() != QProcess::NotRunning) process->kill();
    }
    for (int i = 0; i < processes.size(); ++i) {
        const auto &process = processes[i];
        if (!process) continue;
        if (process->state() != QProcess::NotRunning) process->waitForFinished(1000);
        process->blockSignals(blocked[i]);
    }
}
}

#endif
