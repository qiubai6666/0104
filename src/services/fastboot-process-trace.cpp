#include "fastboot-process-trace.h"
#include "fastbootdiagnostics.h"
#include "processmanager.h"
#include <QElapsedTimer>

namespace {
qint64 monotonicMilliseconds()
{
    QElapsedTimer clock;
    clock.start();
    return clock.msecsSinceReference();
}
}

bool FastbootProcessTrace::isOpen(QProcess *process)
{
    return process && ProcessManager::registration(process).fastbootTrace.open;
}

void FastbootProcessTrace::begin(QProcess *process, const QString &source, const QString &serial,
                                 const QStringList &arguments)
{
    auto &record = ProcessManager::registration(process).fastbootTrace;
    record.open = true;
    record.source = source;
    record.serial = serial;
    record.arguments = arguments;
    record.startedAt = monotonicMilliseconds();
    record.pid = 0;
    record.pendingOutput.clear();
    record.pendingReason.clear();
    record.waitingForExit = false;
    ++record.generation;
    if (!record.observer) record.observer = new QObject(process);
    QObject *observer = record.observer;
    QObject::disconnect(process, nullptr, observer, nullptr);
    // Diagnostics and exit waiters are internal subscriptions, so shutdown
    // disconnects only business callbacks and leaves these intact.
    QObject::connect(process, &QProcess::started, observer, [process] {
        auto &record = ProcessManager::registration(process).fastbootTrace;
        if (!record.open) return;
        record.pid = process->processId();
        FastbootDiagnostics::CommandTrace trace;
        trace.source = record.source;
        trace.serial = record.serial;
        trace.arguments = record.arguments;
        trace.pid = record.pid;
        trace.reason = QStringLiteral("started");
        FastbootDiagnostics::record(trace);
    });
    QObject::connect(process, &QProcess::errorOccurred, observer, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(process, process->errorString(), QStringLiteral("start-failed"));
    });
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     observer, [process] {
        const auto &record = ProcessManager::registration(process).fastbootTrace;
        if (!record.open || !record.waitingForExit) return;
        finish(process, QString::fromLocal8Bit(
            process->readAllStandardError() + process->readAllStandardOutput()));
    });
}

void FastbootProcessTrace::finish(QProcess *process, const QString &output, const QString &reason)
{
    auto &record = ProcessManager::registration(process).fastbootTrace;
    if (!record.open) return;
    const QString bufferedOutput = record.pendingOutput + output;
    QString pendingReason = record.pendingReason;
    if (pendingReason.isEmpty()) pendingReason = reason;
    if (process->state() != QProcess::NotRunning) {
        record.pendingOutput = bufferedOutput;
        record.pendingReason = pendingReason;
        // The internal finished observer runs before disposal's deleteLater,
        // so diagnostics cannot be lost with the process's queued callbacks.
        record.waitingForExit = true;
        return;
    }
    record.open = false;
    FastbootDiagnostics::CommandTrace trace;
    trace.source = record.source;
    trace.serial = record.serial;
    trace.arguments = record.arguments;
    trace.pid = record.pid;
    trace.elapsedMs = monotonicMilliseconds() - record.startedAt;
    trace.exitCode = process->exitCode();
    trace.reason = pendingReason.isEmpty()
        ? FastbootDiagnostics::failureName(FastbootDiagnostics::classify(bufferedOutput, false, false,
              trace.exitCode, process->exitStatus() == QProcess::NormalExit))
        : pendingReason;
    trace.output = bufferedOutput;
    FastbootDiagnostics::record(trace);
}
