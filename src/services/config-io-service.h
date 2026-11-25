#ifndef CONFIG_IO_SERVICE_H
#define CONFIG_IO_SERVICE_H

#include <QObject>
#include <QStringList>
#include <QUrl>
#include <atomic>
#include <functional>

// Scheduling and callbacks belong to the application thread. Work owns all of
// its files/network objects and runs on a worker thread until it has closed them.
class ConfigIoService
{
public:
    struct Result {
        QString path;
        QString error;
        QStringList programs;
        qint64 bytes = 0;
        bool timedOut = false;
        bool cancelled = false;
        bool needsExtraction = false;
        bool legacyConfirmation = false;
    };
    enum class Phase { FindingExecutable, Connecting, CheckingFile };
    using Cancel = std::atomic_bool;
    using Progress = std::function<void(qint64, qint64)>;
    using Status = std::function<void(Phase)>;
    using Work = std::function<Result(const Cancel &, const Progress &)>;
    using StatusWork = std::function<Result(const Cancel &, const Progress &, const Status &)>;
    using Completed = std::function<void(const Result &)>;

    // Matching keys share one operation. Destroying an owner removes only its
    // subscription; an operation with no remaining subscribers is cancelled.
    static bool start(const QString &key, QObject *owner, Work work,
                      Completed completed, Progress progress = {}, const QString &identity = {}, Status status = {});
    static bool start(const QString &key, QObject *owner, StatusWork work,
                      Completed completed, Progress progress = {}, const QString &identity = {}, Status status = {});
    static bool accepting();
    static bool hasPendingTasks();
    // Idempotent, also covers preload. Completion means all threads were joined.
    static void shutdown(QObject *context, std::function<void()> completed);

    static Result download(const QUrl &url, const QString &path, const QString &type,
                           const Cancel &cancel, const Progress &progress, const Status &status = {});
    static Result resolveTool(const QUrl &url, const QString &path, const QString &type,
                              const QString &directory, const QString &name,
                              const Cancel &cancel, const Progress &progress, const Status &status = {});
    // Root targets take precedence. Successful nested lookups are reused until
    // the path becomes invalid or prepareDirectory resets the extraction root.
    static Result findExecutable(const QString &directory, const QString &name,
                                 const Cancel &cancel);
    static Result prepareDirectory(const QString &directory, const Cancel &cancel);
    static Result publishExtraction(const QString &staging, const QString &directory,
                                    const QString &name, const Cancel &cancel);
    static bool hasExpectedSignature(const QString &path, const QString &type);
};

#endif
