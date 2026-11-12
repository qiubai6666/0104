#ifndef ASYNCPROCESS_H
#define ASYNCPROCESS_H

#include <QCoreApplication>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QVector>
#include <QVariant>
#include <functional>
#include <memory>
#include "processmanager.h"

namespace AsyncProcess {
// Each state transition wakes the predicate. The only timer is the deadline;
// destroying the context cancels both the subscriptions and continuation.
inline void waitUntil(QObject *context, std::function<bool()> ready, int timeoutMs,
                      std::function<void(bool)> completed,
                      std::function<void(QObject *, const std::function<void()> &)> subscribe)
{
    auto *waiter = new QObject(context);
    const QPointer<QObject> guard(waiter);
    auto *timer = new QTimer(waiter);
    timer->setSingleShot(true);
    auto finished = std::make_shared<bool>(false);
    const auto finish = [guard, timer, completed, finished](bool success) {
        if (!guard || *finished) return;
        *finished = true;
        timer->stop();
        guard->deleteLater();
        completed(success);
    };
    const auto check = [guard, ready, finished, finish] {
        if (guard && !*finished && ready()) finish(true);
    };
    auto queued = std::make_shared<bool>(false);
    const auto requestCheck = [guard, finished, queued, check] {
        if (!guard || *finished || *queued) return;
        *queued = true;
        QTimer::singleShot(0, guard, [queued, check] { *queued = false; check(); });
    };
    subscribe(waiter, requestCheck);
    QObject::connect(timer, &QTimer::timeout, waiter, [ready, finish] { finish(ready()); });
    if (timeoutMs >= 0) timer->start(timeoutMs);
    requestCheck();
}

inline void waitForStopped(const QVector<QPointer<QProcess>> &processes, QObject *context,
                           int timeoutMs, std::function<void(bool)> completed)
{
    waitUntil(context, [processes] {
        for (const auto &process : processes)
            if (process && process->state() != QProcess::NotRunning) return false;
        return true;
    }, timeoutMs, completed, [processes](QObject *waiter, const std::function<void()> &check) {
        for (const auto &process : processes) {
            if (!process) continue;
            QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                             waiter, check);
            QObject::connect(process, &QProcess::errorOccurred, waiter, [check](QProcess::ProcessError) { check(); });
            QObject::connect(process, &QObject::destroyed, waiter, check);
        }
    });
}

// Detach a process from a closing widget, but retain its QProcess until the OS
// has reported exit. Deleting a running QProcess would itself block the UI.
inline void dispose(QProcess *process)
{
    if (!process) return;
    ProcessManager::disconnectBusiness(process);
    auto &record = ProcessManager::registration(process);
    if (record.disposalStarted) return;
    record.disposalStarted = true;
    ProcessManager::setReleasePending(process);
    process->setParent(QCoreApplication::instance());
    QObject::connect(process, &QProcess::started, process, [process] { process->kill(); });
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     process, &QObject::deleteLater);
    QObject::connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) process->deleteLater();
    });
    if (process->state() == QProcess::NotRunning) process->deleteLater();
    else process->kill();
}
}

#endif
