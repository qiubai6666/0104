#include "config-io-service.h"
#include "downloadfilewriter.h"
#include <QCache>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFileInfo>
#include <QMap>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QPointer>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <memory>

namespace {
using Service = ConfigIoService;
struct Subscriber {
    QPointer<QObject> owner;
    QObject *identity = nullptr; // Compared only; never dereferenced after destruction.
    Service::Completed completed;
    Service::Progress progress;
    Service::Status status;
    QMetaObject::Connection destroyed;
};
struct Job {
    QString key;
    QString identity;
    Service::Cancel cancel{false};
    Service::Result result;
    QVector<Subscriber> subscribers;
    QThread *thread = nullptr;
};
class Coordinator : public QObject
{
public:
    explicit Coordinator(QObject *parent) : QObject(parent) {}
    ~Coordinator() override
    {
        // Normal exit uses shutdown while the event loop runs. This fallback
        // also prevents a running QThread being destroyed by test/app teardown.
        for (const auto &job : jobs) job->cancel = true;
        for (const auto &job : jobs) { job->thread->wait(); delete job->thread; }
    }
    void finish(const std::shared_ptr<Job> &job)
    {
        // finished can precede thread-local destruction; joining is required
        // before reporting that no worker can touch a resource directory.
        job->thread->wait();
        delete job->thread;
        job->thread = nullptr;
        jobs.remove(job->key);
        const auto subscribers = job->subscribers;
        for (const auto &subscriber : subscribers) {
            QObject::disconnect(subscriber.destroyed);
            if (open && !job->cancel && subscriber.owner && subscriber.completed)
                subscriber.completed(job->result);
        }
        if (!open && jobs.isEmpty()) {
            const auto pending = waiters;
            waiters.clear();
            for (const auto &waiter : pending)
                if (waiter.first) QTimer::singleShot(0, waiter.first, waiter.second);
        }
    }
    bool open = true;
    QMap<QString, std::shared_ptr<Job>> jobs;
    QVector<QPair<QPointer<QObject>, std::function<void()>>> waiters;
};
Coordinator *coordinator()
{
    static QPointer<Coordinator> instance;
    if (!instance) instance = new Coordinator(QCoreApplication::instance());
    Q_ASSERT(QThread::currentThread() == instance->thread());
    return instance;
}
Service::Result cancelledResult()
{
    Service::Result result;
    result.cancelled = true;
    result.error = QStringLiteral("操作已取消");
    return result;
}
struct CachedExecutable {
    QString directory;
    QString path;
};
struct ExecutableCache {
    QMutex mutex;
    QCache<QString, CachedExecutable> entries{64};
    quint64 revision = 0;
};
ExecutableCache &executableCache()
{
    static ExecutableCache cache;
    return cache;
}
QString normalizedDirectory(const QString &directory)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(directory).absoluteFilePath()));
}
QString executableCacheKey(const QString &directory, const QString &name)
{
    return directory.toCaseFolded() + '\n' + name.toCaseFolded();
}
bool safeCachedExecutable(const QString &directory, const QString &path, const QString &name)
{
    const QFileInfo file(path);
    if (!file.isFile() || file.isSymLink() || file.isJunction()
        || file.fileName().compare(name, Qt::CaseInsensitive)) return false;
    QString parent = normalizedDirectory(file.absolutePath());
    const QString prefix = directory.endsWith('/') ? directory : directory + '/';
    if (parent.compare(directory, Qt::CaseInsensitive)
        && !parent.startsWith(prefix, Qt::CaseInsensitive)) return false;
    while (true) {
        const QFileInfo info(parent);
        if (!info.isDir() || info.isSymLink() || info.isJunction()) return false;
        if (!parent.compare(directory, Qt::CaseInsensitive)) return true;
        parent = QFileInfo(parent).absolutePath();
    }
}
QString cachedExecutable(const QString &directory, const QString &name)
{
    auto &cache = executableCache();
    const QString key = executableCacheKey(directory, name);
    QString path;
    {
        QMutexLocker lock(&cache.mutex);
        if (const auto *entry = cache.entries.object(key)) path = entry->path;
    }
    if (path.isEmpty() || safeCachedExecutable(directory, path, name)) return path;
    QMutexLocker lock(&cache.mutex);
    cache.entries.remove(key);
    return {};
}
quint64 executableCacheRevision()
{
    auto &cache = executableCache();
    QMutexLocker lock(&cache.mutex);
    return cache.revision;
}
void rememberExecutable(const QString &directory, const QString &name, const QString &path, quint64 revision)
{
    auto &cache = executableCache();
    QMutexLocker lock(&cache.mutex);
    if (cache.revision != revision) return;
    cache.entries.insert(executableCacheKey(directory, name), new CachedExecutable{directory, path});
}
void forgetExecutables(const QString &directory)
{
    auto &cache = executableCache();
    QMutexLocker lock(&cache.mutex);
    ++cache.revision;
    const auto keys = cache.entries.keys();
    for (const auto &key : keys)
        if (!cache.entries.object(key)->directory.compare(directory, Qt::CaseInsensitive))
            cache.entries.remove(key);
}
bool removeTree(const QString &path, const Service::Cancel &cancel)
{
    if (cancel) return false;
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) return true;
    // Never traverse directory links/junctions to another tool or user data.
    if (info.isSymLink() || info.isJunction()) return QFile::remove(path);
    if (!info.isDir()) return QFile::remove(path);
    QDirIterator entries(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    while (entries.hasNext())
        if (cancel || !removeTree(entries.next(), cancel)) return false;
    return !cancel && QDir().rmdir(path);
}
QString completionMarker(const QString &directory)
{
    return QDir(directory).filePath(QStringLiteral(".orange-tool-complete"));
}
bool completedExtraction(const QString &directory, const QString &name)
{
    const QFileInfo root(directory);
    if (!root.isDir() || root.isSymLink() || root.isJunction()) return false;
    QFile marker(completionMarker(directory));
    const QFileInfo info(marker);
    return info.isFile() && !info.isSymLink() && marker.open(QIODevice::ReadOnly)
        && marker.read(1024) == QByteArray("orange-tool-v1\n") + name.toUtf8() && marker.atEnd();
}
QString recoverExtraction(const QString &directory, const Service::Cancel &cancel)
{
    // The caller holds the publication lock. Only the journal authorizes handling the backup.
    QFile journal(directory + ".switch");
    const QFileInfo record(journal);
    if (!record.exists() && !record.isSymLink()) return {};
    const QByteArray prefix("orange-tool-switch-v1\n");
    if (record.isSymLink() || !record.isFile() || record.size() > 1024 || !journal.open(QIODevice::ReadOnly))
        return QStringLiteral("无法读取工具恢复记录：") + journal.fileName();
    const QByteArray bytes = journal.readAll();
    journal.close();
    if (!bytes.startsWith(prefix) || bytes.size() == prefix.size()) return QStringLiteral("工具恢复记录无效：") + journal.fileName();
    const QString backup = directory + ".previous";
    const QFileInfo previous(backup);
    const QFileInfo active(directory);
    if (previous.isSymLink() || previous.isJunction() || (previous.exists() && !previous.isDir())
        || active.isSymLink() || active.isJunction() || (active.exists() && !active.isDir()))
        return QStringLiteral("工具恢复路径异常：") + directory;
    if (previous.exists()) {
        if (!active.exists()) {
            if (!QDir().rename(backup, directory)) return QStringLiteral("无法恢复旧工具，请关闭占用程序：") + backup;
            forgetExecutables(normalizedDirectory(directory));
        } else if (completedExtraction(directory, QString::fromUtf8(bytes.mid(prefix.size())))) {
            // A locked old file may outlive publication. Leave the journal and retry cleanup later.
            if (!removeTree(backup, cancel)) {
                qWarning() << "Tool backup cleanup deferred:" << backup;
                return {};
            }
        } else {
            return QStringLiteral("工具目录已变更，旧工具仍保存在：") + backup;
        }
    }
    if (!journal.remove()) return QStringLiteral("无法移除工具恢复记录：") + journal.fileName();
    return {};
}
}

bool ConfigIoService::start(const QString &key, QObject *owner, Work work,
                            Completed completed, Progress progress, const QString &identity, Status status)
{
    return start(key, owner,
        StatusWork([work = std::move(work)](const Cancel &cancel, const Progress &report, const Status &) {
            return work(cancel, report);
        }), std::move(completed), std::move(progress), identity, std::move(status));
}
bool ConfigIoService::start(const QString &key, QObject *owner, StatusWork work,
                            Completed completed, Progress progress, const QString &identity, Status status)
{
    auto *state = coordinator();
    if (!state->open || !owner || key.isEmpty()) return false;
    auto job = state->jobs.value(key);
    if (job && (job->cancel || job->identity != identity)) return false;
    const bool fresh = !job;
    if (fresh) {
        job = std::make_shared<Job>();
        job->key = key;
        job->identity = identity;
        state->jobs.insert(key, job);
    }
    Subscriber subscriber;
    subscriber.owner = owner;
    subscriber.identity = owner;
    subscriber.completed = std::move(completed);
    subscriber.progress = std::move(progress);
    subscriber.status = std::move(status);
    const std::weak_ptr<Job> weak = job;
    subscriber.destroyed = QObject::connect(owner, &QObject::destroyed, state, [weak, owner] {
        if (const auto pending = weak.lock()) {
            // QWidget can emit destroyed before every QPointer observation has
            // cleared. Explicitly drop all subscriptions for this identity.
            for (auto &listener : pending->subscribers)
                if (listener.identity == owner) listener.owner.clear();
            bool subscribed = false;
            for (const auto &listener : pending->subscribers) subscribed |= !listener.owner.isNull();
            if (!subscribed) pending->cancel = true;
        }
    });
    job->subscribers.append(std::move(subscriber));
    if (!fresh) return true;
    job->thread = QThread::create([state, job, work] {
        const Progress report = [state, job](qint64 done, qint64 total) {
            QMetaObject::invokeMethod(state, [state, job, done, total] {
                if (!state->open || job->cancel) return;
                const auto subscribers = job->subscribers;
                for (const auto &listener : subscribers)
                    if (state->open && !job->cancel && listener.owner && listener.progress) listener.progress(done, total);
            }, Qt::QueuedConnection);
        };
        const Status reportStatus = [state, job](Phase phase) {
            QMetaObject::invokeMethod(state, [state, job, phase] {
                if (!state->open || job->cancel) return;
                const auto subscribers = job->subscribers;
                for (const auto &listener : subscribers)
                    if (state->open && !job->cancel && listener.owner && listener.status) listener.status(phase);
            }, Qt::QueuedConnection);
        };
        job->result = job->cancel ? cancelledResult() : work(job->cancel, report, reportStatus);
        if (job->cancel) job->result = cancelledResult();
    });
    QObject::connect(job->thread, &QThread::finished, state, [state, job] { state->finish(job); });
    job->thread->start();
    return true;
}
bool ConfigIoService::accepting() { return coordinator()->open; }
bool ConfigIoService::hasPendingTasks() { return !coordinator()->jobs.isEmpty(); }
void ConfigIoService::shutdown(QObject *context, std::function<void()> completed)
{
    auto *state = coordinator();
    state->open = false;
    for (const auto &job : state->jobs) job->cancel = true;
    if (state->jobs.isEmpty()) QTimer::singleShot(0, context, std::move(completed));
    else state->waiters.append(qMakePair(QPointer<QObject>(context), std::move(completed)));
}

ConfigIoService::Result ConfigIoService::download(const QUrl &url, const QString &path,
    const QString &type, const Cancel &cancel, const Progress &progress, const Status &status)
{
    if (cancel) return cancelledResult();
    Result result;
    result.path = path;
    if (!url.isValid() || url.host().isEmpty() || url.scheme().compare("https", Qt::CaseInsensitive)) {
        result.error = QStringLiteral("下载地址必须是有效的 HTTPS 地址");
        return result;
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        result.error = QStringLiteral("无法创建下载目录");
        return result;
    }
    QNetworkAccessManager manager;
    DownloadFileWriter writer(path);
    if (!writer.isOpen()) { result.error = writer.errorString(); return result; }
    writer.setCancellationCheck([&cancel] { return cancel.load(); });
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferNetwork);
    if (status) status(Phase::Connecting);
    if (cancel) return cancelledResult();
    QNetworkReply *reply = manager.get(request);
    writer.attach(reply);
    // Stack ownership keeps destruction on this worker, before its thread ends.
    writer.setParent(nullptr);
    QEventLoop loop;
    QTimer cancellation;
    cancellation.setInterval(20);
    QObject::connect(&cancellation, &QTimer::timeout, &loop, [&] { if (cancel) reply->abort(); });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (progress) QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, progress);
    cancellation.start();
    if (!reply->isFinished()) loop.exec();
    if (status && !cancel) status(Phase::CheckingFile);
    result.error = writer.finish(type);
    result.bytes = writer.bytesWritten();
    result.timedOut = writer.timedOut();
    if (cancel) return cancelledResult();
    return result;
}

bool ConfigIoService::hasExpectedSignature(const QString &path, const QString &type)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    return DownloadFileWriter::matchesSignature(file.read(8), type);
}
ConfigIoService::Result ConfigIoService::findExecutable(const QString &directory,
    const QString &name, const Cancel &cancel)
{
    Result result;
    if (cancel) return cancelledResult();
    const QString rootPath = normalizedDirectory(directory);
    const QFileInfo root(rootPath);
    if (!root.isDir() || root.isSymLink() || root.isJunction()) return result;
    const QFileInfo direct(QDir(rootPath).filePath(name));
    if (!direct.absolutePath().compare(rootPath, Qt::CaseInsensitive)
        && direct.isFile() && !direct.isSymLink() && !direct.isJunction()) {
        QDirIterator matches(rootPath, {name}, QDir::Files | QDir::NoDotAndDotDot);
        while (matches.hasNext()) {
            if (cancel) return cancelledResult();
            const QString path = matches.next();
            const QFileInfo info = matches.fileInfo();
            if (!info.isSymLink() && !info.isJunction()
                && !info.fileName().compare(name, Qt::CaseInsensitive)) {
                result.path = path;
                return result;
            }
        }
    }
    result.path = cachedExecutable(rootPath, name);
    if (!result.path.isEmpty()) return cancel ? cancelledResult() : result;
    const quint64 revision = executableCacheRevision();
    // Explicit traversal checks junctions too; QFileInfo::isSymLink alone does
    // not cover every Windows directory reparse point.
    QStringList pending{rootPath};
    while (!pending.isEmpty()) {
        if (cancel) return cancelledResult();
        const QString current = pending.takeLast();
        // A target below this directory cannot improve the shortest path.
        if (!result.path.isEmpty() && current.size() + 1 + name.size() >= result.path.size()) continue;
        QDirIterator entries(current, QDir::AllEntries | QDir::NoDotAndDotDot);
        while (entries.hasNext()) {
            if (cancel) return cancelledResult();
            const QString path = entries.next();
            const QFileInfo info = entries.fileInfo();
            if (info.isSymLink() || info.isJunction()) continue;
            if (info.isDir()) {
                if (result.path.isEmpty() || path.size() + 1 + name.size() < result.path.size()) pending.append(path);
                continue;
            }
            if (!info.isFile()) continue;
            if (result.programs.size() < 5 && info.suffix().compare("exe", Qt::CaseInsensitive) == 0)
                result.programs.append(info.fileName());
            if (info.fileName().compare(name, Qt::CaseInsensitive) == 0 &&
                (result.path.isEmpty() || path.size() < result.path.size())) result.path = path;
        }
    }
    if (cancel) return cancelledResult();
    if (!result.path.isEmpty()) rememberExecutable(rootPath, name, result.path, revision);
    return result;
}
ConfigIoService::Result ConfigIoService::prepareDirectory(const QString &directory, const Cancel &cancel)
{
    Result result;
    if (cancel) return cancelledResult();
    forgetExecutables(normalizedDirectory(directory));
    if (!removeTree(directory, cancel) || cancel) {
        if (cancel) return cancelledResult();
        result.error = QStringLiteral("无法清理旧文件，请先关闭正在运行的工具后重试。\n") + directory;
    } else if (!QDir().mkpath(directory)) result.error = QStringLiteral("无法创建解压目录：") + directory;
    return result;
}
ConfigIoService::Result ConfigIoService::publishExtraction(const QString &staging, const QString &directory,
    const QString &name, const Cancel &cancel)
{
    Result result = findExecutable(staging, name, cancel);
    if (result.cancelled) return result;
    if (result.path.isEmpty()) { result.error = QStringLiteral("压缩包内找不到配置的程序：") + name; return result; }
    const QString relative = QDir(staging).relativeFilePath(result.path);
    result.path.clear();
    QSaveFile marker(completionMarker(staging));
    const auto contents = QByteArray("orange-tool-v1\n") + name.toUtf8();
    const QFileInfo markerInfo(marker.fileName());
    if (markerInfo.exists() || markerInfo.isSymLink() || !marker.open(QIODevice::WriteOnly)
        || marker.write(contents) != contents.size() || !marker.commit()) {
        result.error = QStringLiteral("无法写入工具包的完成标记。"); return result;
    }
    if (cancel) return cancelledResult();
    QLockFile lock(directory + ".lock");
    if (!lock.tryLock()) { result.error = QStringLiteral("工具正在由另一个任务更新，请稍后重试。"); return result; }
    result.error = recoverExtraction(directory, cancel);
    if (!result.error.isEmpty()) return result;
    if (cancel) return cancelledResult();
    QDir parent(QFileInfo(directory).absolutePath());
    const QFileInfo old(directory);
    const bool hadOldDirectory = old.exists();
    if (old.isSymLink() || old.isJunction() || (hadOldDirectory && !old.isDir())) {
        result.error = QStringLiteral("工具安装目录不可替换：") + directory; return result;
    }
    const QString backup = directory + ".previous";
    const QString journalPath = directory + ".switch";
    if (QFileInfo::exists(backup) || QFileInfo(backup).isSymLink() || QFileInfo::exists(journalPath)) {
        result.error = QStringLiteral("工具备份目录仍在使用：") + backup; return result;
    }
    if (hadOldDirectory) {
        QSaveFile journal(journalPath);
        const auto record = QByteArray("orange-tool-switch-v1\n") + name.toUtf8();
        if (!journal.open(QIODevice::WriteOnly) || journal.write(record) != record.size() || !journal.commit()) {
            result.error = QStringLiteral("无法记录工具目录切换：") + journalPath; return result;
        }
    }
    if (hadOldDirectory && !parent.rename(directory, backup)) {
        QFile::remove(journalPath);
        result.error = QStringLiteral("无法替换旧工具，请关闭后重试：") + directory; return result;
    }
    // Finish or roll back the switch even if cancellation arrives during the renames.
    if (!parent.rename(staging, directory)) {
        result.error = QStringLiteral("无法启用解压后的工具：") + directory;
        if (hadOldDirectory) {
            if (parent.rename(backup, directory)) QFile::remove(journalPath);
            else result.error += QStringLiteral("\n旧工具保存在：") + backup;
        }
        return result;
    }
    forgetExecutables(normalizedDirectory(directory));
    forgetExecutables(normalizedDirectory(staging));
    if (hadOldDirectory) {
        if (removeTree(backup, cancel)) QFile::remove(journalPath);
        else qWarning() << "Tool backup cleanup deferred:" << backup;
    }
    result.path = QDir::cleanPath(directory + '/' + relative);
    return result;
}
ConfigIoService::Result ConfigIoService::resolveTool(const QUrl &url, const QString &path,
    const QString &type, const QString &directory, const QString &name,
    const Cancel &cancel, const Progress &progress, const Status &status)
{
    if (cancel) return cancelledResult();
    Result result;
    if (type == "zip") {
        if (status) status(Phase::FindingExecutable);
        const QFileInfo journal(directory + ".switch");
        if (journal.exists() || journal.isSymLink()) {
            QLockFile lock(directory + ".lock");
            if (!lock.tryLock()) { result.error = QStringLiteral("工具正在切换版本，请稍后重试。"); return result; }
            result.error = recoverExtraction(directory, cancel);
            if (!result.error.isEmpty()) return result;
        }
        if (completedExtraction(directory, name)) {
            result = findExecutable(directory, name, cancel);
            if (result.cancelled || !result.path.isEmpty()) return result;
        }
    }
    if (QFile::exists(path)) {
        if (status) status(Phase::CheckingFile);
        if (cancel) return cancelledResult();
        if (hasExpectedSignature(path, type)) {
            result.path = path;
            result.needsExtraction = type == "zip";
            return result;
        }
    }
    if (type == "zip" && !QFileInfo::exists(completionMarker(directory))) {
        result = findExecutable(directory, name, cancel);
        if (result.cancelled) return result;
        if (!result.path.isEmpty() && hasExpectedSignature(result.path, QStringLiteral("exe"))) {
            result.legacyConfirmation = true;
            return result;
        }
    }
    // Keep any old file until the complete replacement passes validation.
    result = download(url, path, type, cancel, progress, status);
    result.needsExtraction = type == "zip";
    return result;
}
