#ifndef STARTUPPREPARATION_H
#define STARTUPPREPARATION_H

#include <QFutureWatcher>
#include <QStringList>
#include <QtConcurrentRun>
#include <functional>

namespace StartupPreparation {
struct Result {
    bool success = false;
    QStringList failedFiles;
};

inline void start(bool authorized, QObject *context, std::function<Result()> prepare,
                  std::function<void(const Result &)> completed)
{
    if (!authorized) return;
    auto *watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, context, [watcher, completed] {
        const Result result = watcher->result();
        watcher->deleteLater();
        completed(result);
    });
    watcher->setFuture(QtConcurrent::run(std::move(prepare)));
}
}

#endif
