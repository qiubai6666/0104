#include "config-io-service.h"
#include "downloadfilewriter.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFileInfo>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QPointer>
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
}

bool ConfigIoService::start(const QString &key, QObject *owner, Work work,
                            Completed completed, Progress progress, const QString &identity)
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
        job->result = job->cancel ? cancelledResult() : work(job->cancel, report);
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
    const QString &type, const Cancel &cancel, const Progress &progress)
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
    const QFileInfo root(directory);
    if (!root.isDir() || root.isSymLink() || root.isJunction()) return result;
    // Explicit traversal checks junctions too; QFileInfo::isSymLink alone does
    // not cover every Windows directory reparse point.
    QStringList pending{directory};
    while (!pending.isEmpty()) {
        if (cancel) return cancelledResult();
        QDirIterator entries(pending.takeLast(), QDir::AllEntries | QDir::NoDotAndDotDot);
        while (entries.hasNext()) {
            if (cancel) return cancelledResult();
            const QString path = entries.next();
            const QFileInfo info = entries.fileInfo();
            if (info.isSymLink() || info.isJunction()) continue;
            if (info.isDir()) { pending.append(path); continue; }
            if (!info.isFile()) continue;
            if (result.programs.size() < 5 && info.suffix().compare("exe", Qt::CaseInsensitive) == 0)
                result.programs.append(info.fileName());
            if (info.fileName().compare(name, Qt::CaseInsensitive) == 0 &&
                (result.path.isEmpty() || path.size() < result.path.size())) result.path = path;
        }
    }
    return result;
}
ConfigIoService::Result ConfigIoService::prepareDirectory(const QString &directory, const Cancel &cancel)
{
    Result result;
    if (!removeTree(directory, cancel) || cancel) {
        if (cancel) return cancelledResult();
        result.error = QStringLiteral("无法清理旧文件，请先关闭正在运行的工具后重试。\n") + directory;
    } else if (!QDir().mkpath(directory)) result.error = QStringLiteral("无法创建解压目录：") + directory;
    return result;
}
ConfigIoService::Result ConfigIoService::resolveTool(const QUrl &url, const QString &path,
    const QString &type, const QString &directory, const QString &name,
    const Cancel &cancel, const Progress &progress)
{
    if (cancel) return cancelledResult();
    Result result;
    if (QFile::exists(path)) {
        if (type == "zip") {
            result = findExecutable(directory, name, cancel);
            if (result.cancelled || !result.path.isEmpty()) return result;
        }
        if (hasExpectedSignature(path, type)) {
            result.path = path;
            result.needsExtraction = type == "zip";
            return result;
        }
    }
    // Keep any old file until the complete replacement passes validation.
    result = download(url, path, type, cancel, progress);
    result.needsExtraction = type == "zip";
    return result;
}
