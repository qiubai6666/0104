#ifndef ASYNCPROCESS_H
#define ASYNCPROCESS_H

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QVector>
#include <QVariant>
#include <functional>
#include <memory>

namespace AsyncProcess {
// Poll only cached process state. The context owns the timer and cancels the
// continuation on destruction; no nested event loop or blocking wait is used.
inline void waitUntil(QObject *context, std::function<bool()> ready, int timeoutMs,
                      std::function<void(bool)> completed)
{
    auto *timer = new QTimer(context);
    timer->setInterval(10);
    QElapsedTimer elapsed;
    elapsed.start();
    auto finished = std::make_shared<bool>(false);
    const auto poll = [timer, ready, timeoutMs, completed, elapsed, finished] {
        if (*finished) return;
        const bool done = ready();
        if (!done && (timeoutMs < 0 || elapsed.elapsed() < timeoutMs)) return;
        *finished = true;
        timer->stop();
        timer->deleteLater();
        completed(done);
    };
    QObject::connect(timer, &QTimer::timeout, timer, poll);
    timer->start();
    QTimer::singleShot(0, timer, poll);
}

inline void waitForStopped(const QVector<QPointer<QProcess>> &processes, QObject *context,
                           int timeoutMs, std::function<void(bool)> completed)
{
    waitUntil(context, [processes] {
        for (const auto &process : processes)
            if (process && process->state() != QProcess::NotRunning) return false;
        return true;
    }, timeoutMs, completed);
}

// Detach a process from a closing widget, but retain its QProcess until the OS
// has reported exit. Deleting a running QProcess would itself block the UI.
inline void dispose(QProcess *process)
{
    if (!process) return;
    process->setProperty("orangeDeviceReleasePending", true);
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
