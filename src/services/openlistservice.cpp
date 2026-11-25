#include "openlistservice.h"
#include <QCryptographicHash>
#include <QFile>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonParseError>
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>
#include <QStandardPaths>
#include <QUuid>
#include <QStorageInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QDateTime>
#include <QTimeZone>
#include <QThread>
#include <QTimer>
#include <cmath>
#include <utility>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

struct OpenListWriteJob {
    QPointer<OpenListService> owner;
    QString path;
    QThread *thread = nullptr;
    QFile *file = nullptr;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    std::atomic_bool cancelled{false};
    QString finalError;
    std::function<void(const QString &)> finished;

    void cancel() {
        cancelled = true;
        thread->quit();
    }
};

namespace {
const QString base = QStringLiteral("http://62.234.117.45:5244");
QString remoteRoot() { return QStringLiteral("/A秋白工作室"); }
constexpr qint64 maxJson = 4 * 1024 * 1024;
// A single HTTP connection can be the bottleneck on some OpenList/CDN setups.
// Use a few ranged requests for larger files, while retaining a single-stream
// fallback for servers or signed URLs that do not support byte ranges.
constexpr qint64 parallelThreshold = 2 * 1024 * 1024;
constexpr qint64 parallelChunk = 1 * 1024 * 1024;
constexpr int maxParallelRequests = 6;
constexpr int maxSegmentRetries = 2;
constexpr qint64 writeBlockSize = 512 * 1024;
constexpr qint64 replyBufferSize = 1024 * 1024;
bool strongEtag(const QByteArray &value) {
    if (value.size() < 2 || value.front() != '"' || value.back() != '"') return false;
    for (qsizetype index = 1; index < value.size() - 1; ++index) {
        const auto byte = static_cast<unsigned char>(value[index]);
        if (byte < 0x21 || byte == '"' || byte == 0x7f) return false;
    }
    return true;
}
QString destinationKey(const QString &path) {
    const QString clean = QDir::cleanPath(path);
#ifdef Q_OS_WIN
    return clean.toCaseFolded();
#else
    return clean;
#endif
}
bool removePartialFile(const QString &path) {
    if (path.isEmpty()) return true;
    return OpenList::safeDirectory(QFileInfo(path).absolutePath(), false)
        && (!QFileInfo::exists(path) || QFile::remove(path));
}
struct ValidationJob {
    QPointer<OpenListService> owner;
    QString path;
    qint64 size = 0;
    QByteArray expectedHash;
    std::shared_ptr<std::atomic_bool> cancel = std::make_shared<std::atomic_bool>(false);
    QString error;
    std::function<void(const QString &)> completed;
    QThread *thread = nullptr;
};
struct CacheJob {
    QPointer<OpenListService> owner;
    QString writePath;
    std::shared_ptr<std::atomic_bool> cancel = std::make_shared<std::atomic_bool>(false);
    std::function<void()> work;
    std::function<void()> completed;
    QThread *thread = nullptr;
};
class DownloadCoordinator final : public QObject {
public:
    explicit DownloadCoordinator(QObject *parent) : QObject(parent) {}
    ~DownloadCoordinator() override {
        // Normal exit drains asynchronously. Application teardown still must not
        // destroy running threads or leave their partial files behind.
        for (const auto &job : jobs) *job->cancel = true;
        for (const auto &job : cacheJobs) *job->cancel = true;
        for (const auto &job : writers) job->cancel();
        for (const auto &job : writers) {
            job->thread->wait();
            delete job->thread;
            removePartialFile(job->path);
        }
        for (const auto &job : jobs) {
            job->thread->wait();
            delete job->thread;
            removePartialFile(job->path);
        }
        for (const auto &job : cacheJobs) {
            if (!job->thread) continue;
            job->thread->wait();
            delete job->thread;
        }
    }
    void notifyDrained() {
        if (open || !jobs.isEmpty() || !cacheJobs.isEmpty() || !writers.isEmpty()) return;
        const auto pending = std::exchange(waiters, {});
        for (const auto &waiter : pending)
            if (waiter.first && waiter.second) QTimer::singleShot(0, waiter.first, waiter.second);
    }
    void finishWriter(const std::shared_ptr<OpenListWriteJob> &job) {
        job->thread->wait();
        delete job->thread;
        job->thread = nullptr;
        writers.removeOne(job);
        if (!open || job->cancelled || !job->owner) {
            if (!removePartialFile(job->path) && job->owner)
                emit job->owner->log(QStringLiteral("未完成文件清理失败。"));
        } else {
            job->finished(job->finalError);
        }
        notifyDrained();
    }
    void finish(const std::shared_ptr<ValidationJob> &job) {
        // finished may precede thread-local cleanup. Join before removing the
        // file, invoking ready, or allowing the application's exit barrier on.
        job->thread->wait();
        delete job->thread;
        job->thread = nullptr;
        jobs.removeOne(job);
        if (!open || *job->cancel || !job->owner) {
            if (!removePartialFile(job->path) && job->owner)
                emit job->owner->log(QStringLiteral("未完成文件清理失败。"));
        } else {
            job->completed(job->error);
        }
        notifyDrained();
    }
    void enqueueCache(const std::shared_ptr<CacheJob> &job) {
        // Cache commits are serialized, including different service instances.
        // A newer snapshot can never be overwritten by an older queued writer.
        if (!job->writePath.isEmpty()) {
            for (const auto &pending : std::as_const(cacheJobs))
                if (pending->writePath == job->writePath) *pending->cancel = true;
        }
        cacheJobs.append(job);
        startCache();
    }
    void cancelCache(OpenListService *owner) {
        for (const auto &job : std::as_const(cacheJobs))
            if (job->owner == owner && job->writePath.isEmpty()) *job->cancel = true;
    }
    void startCache() {
        if (cacheJobs.isEmpty() || cacheJobs.first()->thread) return;
        const auto job = cacheJobs.first();
        job->thread = QThread::create([job] {
            // Release immutable snapshot captures on the worker as well.
            auto work = std::move(job->work);
            if (!*job->cancel) work();
        });
        connect(job->thread, &QThread::finished, this, [this, job] {
            job->thread->wait();
            delete job->thread;
            job->thread = nullptr;
            cacheJobs.removeOne(job);
            if (open && !*job->cancel && job->owner && job->completed) job->completed();
            startCache();
            notifyDrained();
        });
        job->thread->start();
    }
    bool open = true;
    QSet<OpenListService *> services;
    QSet<QString> reservedDestinations;
    QList<std::shared_ptr<ValidationJob>> jobs;
    QList<std::shared_ptr<OpenListWriteJob>> writers;
    QList<std::shared_ptr<CacheJob>> cacheJobs;
    QList<QPair<QPointer<QObject>, std::function<void()>>> waiters;
};
DownloadCoordinator *downloadCoordinator(bool create = true) {
    static QPointer<DownloadCoordinator> instance;
    if (!instance && create) instance = new DownloadCoordinator(QCoreApplication::instance());
    Q_ASSERT(!instance || QThread::currentThread() == instance->thread());
    return instance;
}
bool apiObject(QNetworkReply *r, QJsonObject *result) {
    if (r->error() != QNetworkReply::NoError || r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
        return false;
    const QByteArray bytes = r->readAll();
    if (bytes.size() > maxJson) return false;
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject() || doc.object().value("code").toInt() != 200 || !doc.object().value("data").isObject())
        return false;
    *result = doc.object().value("data").toObject();
    return true;
}
constexpr int listingPageSize = 100;
// OpenList 的目录读取主要是请求往返耗时；并发几路即可明显缩短整树时间，
// 同时给下载连接留出余量。
constexpr int maxConcurrentListRequests = 6;
constexpr int maxListRequests = 2048;
constexpr int maxListingEntries = 50000;
constexpr int maxListingDepth = 32;
constexpr qint64 maxListingCacheBytes = 8 * 1024 * 1024;
constexpr int listingCacheVersion = 1;
constexpr int maxListingCacheEntries = 50000;
QString listingCacheFileName() { return QStringLiteral("openlist-listing-v1.json"); }
QJsonObject cachedEntryJson(const OpenList::Entry &entry) {
    return QJsonObject{
        {"name", entry.name},
        {"relativePath", entry.relativePath},
        {"remotePath", entry.remotePath},
        {"modified", entry.modified},
        {"size", double(entry.size)},
        {"directory", entry.directory}
    };
}
bool parseCachedEntry(const QJsonObject &object, OpenList::Entry *entry) {
    if (!object.value("name").isString() || !object.value("relativePath").isString()
        || !object.value("remotePath").isString() || !object.value("directory").isBool()
        || !object.value("size").isDouble()) return false;
    OpenList::Entry parsed;
    parsed.name = object.value("name").toString();
    parsed.relativePath = object.value("relativePath").toString();
    parsed.remotePath = object.value("remotePath").toString();
    parsed.modified = object.value("modified").toString();
    parsed.directory = object.value("directory").toBool();
    if (parsed.name.size() > 200 || !OpenList::safeComponent(parsed.name)) return false;
    if (parsed.relativePath.isEmpty() || parsed.relativePath.startsWith('/')
        || parsed.relativePath.contains('\\') || parsed.relativePath.contains(QStringLiteral("//"))) return false;
    const auto parts = parsed.relativePath.split('/');
    for (const auto &part : parts) if (!OpenList::safeComponent(part)) return false;
    if (parsed.remotePath != remoteRoot() + '/' + parsed.relativePath) return false;
    if (parsed.modified.size() > 128) return false;
    const double size = object.value("size").toDouble();
    if (!std::isfinite(size) || size < -1 || size > 9.0e18) return false;
    parsed.size = static_cast<qint64>(size);
    *entry = parsed;
    return true;
}
struct CachedListing {
    QList<OpenList::Entry> entries;
    QDateTime savedAt;
    bool valid = false;
};
CachedListing readListingCache(const QString &path, const std::atomic_bool &cancel) {
    CachedListing result;
    const QFileInfo info(path);
    if (cancel || info.isSymLink() || !info.isFile() || info.size() <= 0 || info.size() > maxListingCacheBytes) return result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return result;
    const QByteArray bytes = file.read(maxListingCacheBytes + 1);
    if (cancel || bytes.size() > maxListingCacheBytes) return result;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (cancel || parseError.error != QJsonParseError::NoError || !document.isObject()) return result;
    const auto object = document.object();
    if (object.value("version").toInt(-1) != listingCacheVersion || object.value("root").toString() != remoteRoot()) return result;
    const auto values = object.value("entries");
    if (!values.isArray() || values.toArray().size() > maxListingCacheEntries) return result;
    QSet<QString> paths;
    for (const auto &value : values.toArray()) {
        if (cancel) return {};
        if (!value.isObject()) continue;
        OpenList::Entry entry;
        if (!parseCachedEntry(value.toObject(), &entry) || paths.contains(entry.remotePath)) continue;
        paths.insert(entry.remotePath); result.entries.append(entry);
    }
    if (!values.toArray().isEmpty() && result.entries.isEmpty()) return {};
    const auto savedValue = object.value("savedAt");
    if (savedValue.isDouble() && std::isfinite(savedValue.toDouble())
        && savedValue.toDouble() > 0 && savedValue.toDouble() <= 9.0e18)
        result.savedAt = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(savedValue.toDouble()),
                                                      QTimeZone(QTimeZone::UTC));
    if (!result.savedAt.isValid()) result.savedAt = info.lastModified().toUTC();
    if (!result.savedAt.isValid()) result.savedAt = QDateTime::currentDateTimeUtc();
    result.valid = true;
    return result;
}
void writeListingCache(const QString &path, const QList<OpenList::Entry> &entries,
                       const QDateTime &savedAt, const std::atomic_bool &cancel) {
    QJsonArray values;
    for (const auto &entry : entries) {
        if (cancel) return;
        values.append(cachedEntryJson(entry));
    }
    const QJsonObject object{
        {"version", listingCacheVersion}, {"root", remoteRoot()},
        {"savedAt", double(savedAt.toMSecsSinceEpoch())}, {"entries", values}
    };
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (cancel || bytes.size() > maxListingCacheBytes) return;
    const QString directory = QFileInfo(path).absolutePath();
    if (directory.isEmpty() || !QDir().mkpath(directory) || cancel) return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return;
    if (file.write(bytes) != bytes.size() || cancel) { file.cancelWriting(); return; }
    file.commit();
}
} // namespace

namespace {
// redact/safeComponent 会被大目录的成千上万个条目逐个调用，正则必须复用实例。
const QRegularExpression &urlPattern()
{
    static const QRegularExpression re(QStringLiteral("(?:https?://|www\\.)[^\\s<>]+"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re;
}
const QRegularExpression &pathPattern()
{
    static const QRegularExpression re(QStringLiteral("/(?:www|data|storage|sdcard|mnt|home|tmp|var)/[^\\s<>]+"));
    return re;
}
const QRegularExpression &secretParamPattern()
{
    static const QRegularExpression re(QStringLiteral("(?:raw_url|sign|token)\\s*[:=]\\s*[^\\s]+"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re;
}
const QRegularExpression &reservedNamePattern()
{
    static const QRegularExpression re(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    return re;
}
const QRegularExpression &hashFormatPattern()
{
    static const QRegularExpression re(QStringLiteral("^[a-f0-9]{64}$"));
    return re;
}
} // namespace

QString OpenList::redact(QString text) {
    text.replace(urlPattern(), QStringLiteral("[地址已隐藏]"));
    text.replace(pathPattern(), QStringLiteral("[路径已隐藏]"));
    text.replace(secretParamPattern(), QStringLiteral("[参数已隐藏]"));
    return text.left(4000);
}
bool OpenList::safeComponent(const QString &name) {
    if (name.isEmpty() || name == "." || name == ".." || name.endsWith(' ') || name.endsWith('.') || name.size() > 200) return false;
    for (const QChar ch : name) {
        if (ch.unicode() < 0x20 || QStringLiteral("<>:\"/\\|?*").contains(ch)) return false;
    }
    return !reservedNamePattern().match(name).hasMatch();
}
bool OpenList::safeRelativePath(const QString &path) {
    const auto parts = path.split('/');
    for (const auto &part : parts) if (!safeComponent(part)) return false;
    return true;
}
bool OpenList::safeDirectory(const QString &path, bool create) {
    if (path.isEmpty() || !QDir::isAbsolutePath(path)) return false;
    QString p = QDir::cleanPath(path);
    QStringList missing;
    const auto *state = create ? downloadCoordinator(false) : nullptr;
    for (;;) {
        QFileInfo info(p);
        if (info.isSymLink()) return false;
#ifdef Q_OS_WIN
        DWORD attr = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(p).utf16()));
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
        if (info.exists() && !info.isDir()) return false;
        if (!info.exists()) {
            if (state && state->reservedDestinations.contains(destinationKey(p))) return false;
            missing.prepend(p);
        }
        QString parent = info.absolutePath();
        if (parent == p) break;
        p = parent;
    }
    if (!create && !missing.isEmpty()) return false;
    for (const QString &dir : missing) {
        if (!QDir().mkdir(dir)) return false;
    }
    return true;
}
QString OpenList::resolveDownloadRoot(const QString &applicationDirectory, const QString &localDataDirectory) {
    if (!QDir::isAbsolutePath(applicationDirectory)) return {};
    QDir dir(QDir::cleanPath(applicationDirectory));
    if (dir.dirName().compare("OrangeToolsApp", Qt::CaseInsensitive) == 0) return dir.filePath("download");
    do {
        if (QFileInfo::exists(dir.filePath("OrangeTools.pro"))) return dir.filePath("OrangeToolsApp/download");
    } while (dir.cdUp());
    // SFX extraction directories are temporary; failed installs must survive SFX cleanup.
    // Resolve the location only. Creation and link/write checks still use safeDirectory.
    if (!QDir::isAbsolutePath(localDataDirectory)) return {};
    return QDir(QDir::cleanPath(localDataDirectory)).filePath("download");
}
QString OpenList::defaultDownloadRoot() {
    return resolveDownloadRoot(QCoreApplication::applicationDirPath(),
                               QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
}
QString OpenList::desktopTransferDirectory(const QString &desktopRoot) {
    QString root = desktopRoot;
    if (root.isEmpty()) root = qEnvironmentVariable("ORANGE_TOOLS_DESKTOP_ROOT");
    if (root.isEmpty()) root = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (root.isEmpty()) return {};
    return QDir(QDir::cleanPath(root)).filePath(QStringLiteral("Tools Folder"));
}
QString OpenList::defaultListingCacheFile() {
    if (qEnvironmentVariableIsSet("OPENLIST_DISABLE_LISTING_CACHE")) return {};
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory)) return {};
    return QDir(directory).filePath(listingCacheFileName());
}
OpenListService::OpenListService(QObject *parent, QNetworkAccessManager *network, const QString &root,
                                 const QString &cacheFile)
    : QObject(parent), m_root(root.isEmpty() ? OpenList::defaultDownloadRoot() : root),
      m_network(network ? network : new QNetworkAccessManager(this)), m_injectedNetwork(network), m_cacheFile(cacheFile) {
    qRegisterMetaType<OpenList::Entry>(); qRegisterMetaType<QList<OpenList::Entry>>();
    downloadCoordinator()->services.insert(this);
}
OpenListService *OpenListService::createDownloadWorker(QObject *parent) const {
    // Each real worker gets its own connection pool; an injected network is shared for tests.
    return new OpenListService(parent, m_injectedNetwork, m_root);
}
OpenListService::~OpenListService() {
    disconnect(this, nullptr, nullptr, nullptr);
    if (auto *state = downloadCoordinator(false)) {
        state->cancelCache(this);
        state->services.remove(this);
    }
    stopListing();
    cancel();
}
void OpenListService::stopListing() {
    ++m_listGeneration;
    const auto replies = m_lists; m_lists.clear();
    m_listing.pending.clear(); m_listing.active = 0; m_listing.finished = true;
    for (auto r : replies) if (r) { r->abort(); r->deleteLater(); }
}
bool OpenListService::hasPendingTasks() {
    const auto *state = downloadCoordinator();
    return !state->jobs.isEmpty() || !state->cacheJobs.isEmpty() || !state->writers.isEmpty();
}
void OpenListService::shutdown(QObject *context, std::function<void()> completed) {
    auto *state = downloadCoordinator();
    state->open = false;
    QList<QPointer<OpenListService>> services;
    for (auto *service : std::as_const(state->services)) services.append(service);
    for (const auto &service : services) {
        if (!service) continue;
        service->stopListing();
        service->cancel();
        service->m_cacheWaiters.clear();
    }
    for (const auto &job : std::as_const(state->jobs)) *job->cancel = true;
    // Persist already-successful listings even when their window has closed;
    // only reads need cancellation. The exit barrier waits for both kinds.
    for (const auto &job : std::as_const(state->cacheJobs))
        if (job->writePath.isEmpty()) *job->cancel = true;
    state->waiters.append(qMakePair(QPointer<QObject>(context), std::move(completed)));
    state->notifyDrained();
}
bool OpenListService::https(const QUrl &url) {
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()) return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QStringLiteral("https")) return true;
    // 域名备案期间 API 走 IP 直连，OpenList 返回的下载地址同为 HTTP；仅放行该主机。
    const QUrl api(base);
    return scheme == QStringLiteral("http") && url.host().compare(api.host(), Qt::CaseInsensitive) == 0
        && url.port() == api.port();
}
QNetworkRequest OpenListService::request(const QUrl &url) const {
    QNetworkRequest r(url);
    // 蓝奏云等 CDN 会拒绝没有浏览器 UA 的下载请求（返回 405）。
    r.setHeader(QNetworkRequest::UserAgentHeader,
                QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                               "AppleWebKit/537.36 (KHTML, like Gecko) "
                               "Chrome/124.0.0.0 Safari/537.36"));
    r.setRawHeader("Accept", "*/*");
    r.setRawHeader("Accept-Encoding", "identity");
    r.setTransferTimeout(30000);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    r.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    return r;
}
QString OpenListService::sha256(const QJsonObject &o) {
    QJsonObject hashes = o.value("hash_info").toObject();
    if (hashes.isEmpty()) hashes = QJsonDocument::fromJson(o.value("hashinfo").toString().toUtf8()).object();
    for (auto it = hashes.begin(); it != hashes.end(); ++it) {
        QString key = it.key().toLower(); key.remove('-'); key.remove('_');
        QString value = it.value().toString().toLower();
        if (key == "sha256" && hashFormatPattern().match(value).hasMatch()) return value;
    }
    return {};
}
void OpenListService::refresh() {
    if (!downloadCoordinator()->open || m_active) return;
    const quint64 generation = ++m_listGeneration;
    const auto replies = m_lists; m_lists.clear();
    for (auto r : replies) if (r) { r->abort(); r->deleteLater(); }
    m_listing = Listing();
    m_listing.started = true;
    m_lastResultOk = false;
    loadCacheOnce([this, generation] {
        if (generation != m_listGeneration || !downloadCoordinator()->open) return;
        m_listing.pending.enqueue({remoteRoot(), 1, 0});
        m_listing.visited.insert(remoteRoot());
        pump(generation);
    });
}
void OpenListService::preload() {
    if (!downloadCoordinator()->open || m_active || m_listing.started) return;
    const quint64 generation = ++m_listGeneration;
    m_listing.started = true;
    loadCacheOnce([this, generation] {
        if (generation != m_listGeneration || !downloadCoordinator()->open) return;
        if (snapshotFresh()) {
            m_listing.finished = true;
            m_lastResult = m_cachedEntries;
            m_lastResultTime = m_cacheTime;
            m_lastResultOk = true;
            // A window may have opened while the cache was being read. Complete
            // its loading state just as a finished network listing would.
            emit listingReady(m_lastResult, {});
            return;
        }
        refresh();
    });
}
QList<OpenList::Entry> OpenListService::snapshotEntries() const {
    if (listingInProgress()) return mergedWithCache(m_listing.entries);
    if (m_lastResultOk || !m_lastResult.isEmpty()) return m_lastResult;
    return m_cachedEntries;
}
QDateTime OpenListService::snapshotTime() const {
    if (m_lastResultOk && m_lastResultTime.isValid()) return m_lastResultTime;
    if (m_cacheTime.isValid()) return m_cacheTime;
    return m_lastResultTime;
}
bool OpenListService::snapshotFresh(int seconds) const {
    const QDateTime time = snapshotTime();
    if (!time.isValid()) return false;
    const qint64 age = time.secsTo(QDateTime::currentDateTimeUtc());
    return age >= 0 && age <= qMax(0, seconds);
}
void OpenListService::loadCacheOnce(std::function<void()> completed) {
    if (m_cacheLoaded || m_cacheFile.isEmpty()) {
        m_cacheLoaded = true;
        completed();
        return;
    }
    m_cacheWaiters.append(std::move(completed));
    if (m_cacheLoading) return;
    m_cacheLoading = true;
    const auto result = std::make_shared<CachedListing>();
    auto job = std::make_shared<CacheJob>();
    job->owner = this;
    job->work = [path = m_cacheFile, result, cancel = job->cancel] {
        *result = readListingCache(path, *cancel);
    };
    job->completed = [this, result] {
        m_cacheLoading = false;
        m_cacheLoaded = true;
        const auto waiters = std::exchange(m_cacheWaiters, {});
        QPointer<OpenListService> guard(this);
        if (result->valid) {
            m_cachedEntries = result->entries;
            m_cacheTime = result->savedAt;
            if (!m_cacheEmitted) {
                m_cacheEmitted = true;
                emit listingCached(m_cachedEntries, m_cacheTime);
            }
        }
        for (const auto &waiter : waiters) {
            if (!guard) return;
            waiter();
        }
    };
    downloadCoordinator()->enqueueCache(job);
}
QList<OpenList::Entry> OpenListService::mergedWithCache(const QList<OpenList::Entry> &entries) const {
    QList<OpenList::Entry> merged;
    QSet<QString> paths;
    for (const auto &entry : m_cachedEntries) {
        if (paths.contains(entry.remotePath)) continue;
        paths.insert(entry.remotePath); merged.append(entry);
    }
    for (const auto &entry : entries) {
        if (paths.contains(entry.remotePath)) continue;
        paths.insert(entry.remotePath); merged.append(entry);
    }
    return merged;
}
void OpenListService::saveCache(const QList<OpenList::Entry> &entries, const QDateTime &savedAt) {
    if (m_cacheFile.isEmpty()) return;
    auto job = std::make_shared<CacheJob>();
    job->owner = this;
    job->writePath = QFileInfo(m_cacheFile).absoluteFilePath();
    job->work = [path = m_cacheFile, entries, savedAt, cancel = job->cancel] {
        writeListingCache(path, entries, savedAt, *cancel);
    };
    downloadCoordinator()->enqueueCache(job);
}
void OpenListService::finishListing(quint64 generation) {
    if (generation != m_listGeneration) return;
    auto &listing = m_listing;
    if (listing.finished) return;
    listing.finished = true;
    QList<OpenList::Entry> result = listing.entries;
    if (!listing.error.isEmpty() && !m_cachedEntries.isEmpty()) result = mergedWithCache(listing.entries);
    if (listing.error.isEmpty()) {
        m_cachedEntries = result;
        m_cacheTime = QDateTime::currentDateTimeUtc();
        m_cacheLoaded = true;
        saveCache(result, m_cacheTime);
        m_lastResultOk = true;
    } else {
        m_lastResultOk = false;
    }
    m_lastResult = result;
    m_lastResultTime = m_cacheTime.isValid() ? m_cacheTime : QDateTime();
    emit listingReady(result, listing.error);
}
void OpenListService::pump(quint64 generation) {
    if (generation != m_listGeneration) return;
    auto &listing = m_listing;
    if (listing.finished) return;
    while (listing.active < maxConcurrentListRequests && !listing.pending.isEmpty()) {
        if (++listing.requests > maxListRequests) {
            listing.pending.clear();
            listing.error = QStringLiteral("目录过多，列表不完整");
            break;
        }
        Page page = listing.pending.dequeue();
        ++listing.active;
        auto req = request(QUrl(base + "/api/fs/list")); req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        QJsonObject body{{"path", page.path}, {"password", ""}, {"page", page.page},
                         {"per_page", listingPageSize}, {"refresh", false}};
        auto *r = m_network->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        r->setReadBufferSize(maxJson + 1); m_lists.append(r);
        connect(r, &QNetworkReply::readyRead, this, [r]{ if (r->bytesAvailable() > maxJson) r->abort(); });
        connect(r, &QNetworkReply::finished, this, [this, r, page, generation] {
            r->deleteLater(); m_lists.removeAll(r);
            if (generation != m_listGeneration) return;
            auto &list = m_listing;
            --list.active;
            QList<OpenList::Entry> added;
            QJsonObject data;
            if (!apiObject(r, &data)) list.error = QStringLiteral("部分目录读取失败，列表不完整");
            else {
                const auto value = data.value("content");
                if (!value.isArray() && !value.isNull()) list.error = QStringLiteral("资源列表格式无效");
                const auto content = value.toArray();
                for (const auto &v : content) {
                    const auto o = v.toObject(); const QString name = o.value("name").toString();
                    if (!OpenList::safeComponent(name)) { list.error = QStringLiteral("部分文件名不安全，已跳过"); continue; }
                    const QString full = page.path + '/' + name;
                    if (o.value("is_dir").toBool()) {
                        if (page.depth >= maxListingDepth) { list.error = QStringLiteral("目录层级过深，列表不完整"); continue; }
                        if (!list.visited.contains(full)) {
                            list.visited.insert(full); list.pending.enqueue({full, 1, page.depth + 1});
                            OpenList::Entry folder; folder.name = name; folder.remotePath = full;
                            folder.relativePath = full.mid(remoteRoot().size() + 1);
                            folder.modified = o.value("modified").toString(); folder.directory = true;
                            if (list.entries.size() < maxListingEntries) { list.entries.append(folder); added.append(folder); }
                            else list.error = QStringLiteral("资源过多，列表不完整");
                        }
                    } else {
                        OpenList::Entry entry;
                        entry.name = name; entry.remotePath = full;
                        entry.relativePath = full.mid(remoteRoot().size() + 1);
                        entry.size = static_cast<qint64>(o.value("size").toDouble(-1));
                        entry.modified = o.value("modified").toString();
                        if (list.entries.size() < maxListingEntries) { list.entries.append(entry); added.append(entry); }
                        else list.error = QStringLiteral("文件过多，列表不完整");
                    }
                }
                const int total = data.value("total").toInt();
                // 只有第一页负责展开剩余页，避免后续页再次链式入队造成重复；
                // 页数同时受请求预算与条目上限约束，不能依赖服务端 total 无界扩张。
                if (page.page == 1 && !content.isEmpty() && total > listingPageSize) {
                    const int totalPages = (total + listingPageSize - 1) / listingPageSize;
                    const int budget = qMax(0, maxListRequests - list.requests);
                    const int entryPages = qMax(1, maxListingEntries / listingPageSize);
                    const int lastPage = qMin(totalPages, qMin(budget, entryPages));
                    for (int next = 2; next <= lastPage; ++next)
                        list.pending.enqueue({page.path, next, page.depth});
                    if (lastPage < totalPages) list.error = QStringLiteral("目录过多，列表不完整");
                }
            }
            if (!added.isEmpty()) emit listingUpdated(added);
            if (generation != m_listGeneration) return;
            pump(generation);
        });
    }
    if (listing.active == 0 && listing.pending.isEmpty()) finishListing(generation);
}
QString OpenListService::destinationDirectory(const OpenList::Entry &entry, const QString &directory) const {
    const QStringList parts = entry.relativePath.split('/');
    if (parts.isEmpty()) return {};
    for (const auto &part : parts) if (!OpenList::safeComponent(part)) return {};
    if (!directory.isEmpty()) return QDir::cleanPath(directory);
    QString dir = QDir(m_root).filePath(QStringLiteral("软件"));
    for (int i = 0; i + 1 < parts.size(); ++i) dir += '/' + parts[i];
    return dir;
}
QString OpenListService::existingLocalFile(const OpenList::Entry &entry, const QString &directory) const {
    if (entry.directory || entry.relativePath.isEmpty()) return {};
    if (!entry.remotePath.startsWith(remoteRoot() + '/') ||
        entry.remotePath != remoteRoot() + '/' + entry.relativePath) return {};
    const QString dir = destinationDirectory(entry, directory);
    if (dir.isEmpty()) return {};
    const QString path = QDir(dir).filePath(entry.relativePath.section('/', -1));
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || !OpenList::safeDirectory(dir, false)) return {};
    return info.absoluteFilePath();
}
bool OpenListService::prepareFile() {
    const QStringList parts = m_entry.relativePath.split('/');
    if (parts.isEmpty()) return false;
    for (const auto &part : parts) if (!OpenList::safeComponent(part)) return false;
    const QString dir = destinationDirectory(m_entry, m_targetDirectory);
    if (dir.isEmpty() || !OpenList::safeDirectory(dir, true)) return false;
    const QString name = parts.last();
    m_path = QDir(dir).absoluteFilePath(name);
    auto &reserved = downloadCoordinator()->reservedDestinations;
    int suffix = 1;
    while (reserved.contains(destinationKey(m_path)) || QFileInfo::exists(m_path) || QFileInfo(m_path).isSymLink()) {
        if (suffix > 10000) return false;
        const QString extension = QFileInfo(name).suffix();
        m_path = QDir(dir).absoluteFilePath(QFileInfo(name).completeBaseName() + QString(" (%1)").arg(suffix++) +
            (extension.isEmpty() ? QString() : '.' + extension));
    }
    m_part = m_path + '.' + QUuid::createUuid().toString(QUuid::Id128) + ".part";
    auto file = std::make_unique<QFile>(m_part);
    if (!file->open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        m_part.clear(); // We do not own a file that could not be exclusively created.
        return false;
    }
    m_unclaimedFile = std::move(file);
    m_reservedPath = destinationKey(m_path);
    reserved.insert(m_reservedPath);
    return true;
}
void OpenListService::releaseDestination() {
    if (m_reservedPath.isEmpty()) return;
    if (auto *state = downloadCoordinator(false)) state->reservedDestinations.remove(m_reservedPath);
    m_reservedPath.clear();
}
bool OpenListService::download(const OpenList::Entry &entry, const QString &directory, bool allowRanges) {
    if (!downloadCoordinator()->open || m_active || entry.directory) return false;
    m_targetDirectory = directory;
    m_active = true; const auto generation = ++m_downloadGeneration;
    m_parallel = false;
    m_entry = entry; m_path.clear(); m_part.clear(); m_expectedHash.clear(); m_responseSize = -1;
    m_streamReceived = 0;
    if (!entry.remotePath.startsWith(remoteRoot() + '/') || entry.remotePath != remoteRoot() + '/' + entry.relativePath || !prepareFile()) {
        fail(QStringLiteral("下载目录不可用或文件路径不安全。")); return false;
    }
    auto req = request(QUrl(base + "/api/fs/get")); req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto *r = m_network->post(req, QJsonDocument(QJsonObject{{"path",entry.remotePath},{"password",""}}).toJson(QJsonDocument::Compact));
    m_reply = r; r->setReadBufferSize(maxJson + 1);
    connect(r, &QNetworkReply::readyRead, this, [r]{ if (r->bytesAvailable() > maxJson) r->abort(); });
    connect(r, &QNetworkReply::finished, this, [this,r,generation,allowRanges] {
        r->deleteLater(); if (!m_active || generation != m_downloadGeneration) return;
        m_reply = nullptr; QJsonObject data;
        if (!apiObject(r,&data) || data.value("is_dir").toBool()) { fail(QStringLiteral("无法读取下载信息。")); return; }
        const QUrl url(data.value("raw_url").toString());
        if (!https(url)) { fail(QStringLiteral("下载地址不是安全的 HTTPS 地址，已拒绝。")); return; }
        m_entry.size = static_cast<qint64>(data.value("size").toDouble(-1));
        if (m_entry.size < 0) { fail(QStringLiteral("服务器未提供有效文件大小。")); return; }
        const QStorageInfo storage(QFileInfo(m_path).absolutePath());
        if (storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 && storage.bytesAvailable() < m_entry.size) {
            fail(QStringLiteral("下载目录所在磁盘空间不足。")); return;
        }
        m_expectedHash = sha256(data).toLatin1();
        if (!m_expectedHash.isEmpty()) emit log(QStringLiteral("下载后将校验发布方 SHA-256。"));
        m_clock.start(); getFile(url,0,generation,allowRanges);
    });
    return true;
}
bool OpenListService::downloadDirect(const OpenList::Entry &entry, const QUrl &url) {
    if (!downloadCoordinator()->open || m_active || entry.directory || entry.size < 0 || !https(url)) return false;
    m_targetDirectory.clear();
    m_active = true;
    const auto generation = ++m_downloadGeneration;
    m_parallel = false;
    m_entry = entry; m_path.clear(); m_part.clear(); m_expectedHash.clear(); m_responseSize = -1;
    m_streamReceived = 0;
    if (!prepareFile()) { fail(QStringLiteral("下载目录不可用或文件路径不安全。")); return false; }
    const QStorageInfo storage(QFileInfo(m_path).absolutePath());
    if (storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 && storage.bytesAvailable() < entry.size) {
        fail(QStringLiteral("下载目录所在磁盘空间不足。")); return false;
    }
    m_clock.start(); getFile(url, 0, generation);
    return true;
}
void OpenListService::adoptDownloadSize(qint64 total) {
    if (total <= 0) return;
    m_responseSize = total;
    if (m_entry.size == total) return;
    m_entry.size = total;
    emit log(QStringLiteral("服务器文件大小与目录信息不一致，已按实际大小下载。"));
}
void OpenListService::probeRange(const QUrl &url, int redirects, quint64 generation) {
    if (!m_active || generation != m_downloadGeneration) return;
    if (!https(url) || redirects > 5) { fail(QStringLiteral("下载重定向不安全或次数过多。")); return; }
    QNetworkRequest req = request(url);
    req.setRawHeader("Range", "bytes=0-0");
    auto *reply = m_network->get(req);
    m_reply = reply;
    reply->setReadBufferSize(1024);
    // 蓝奏云等 CDN 会按 UA/防盗链返回 405，且目录中的文件大小可能与实际
    // Content-Length 不一致。先用 1 字节 Range 探测真实大小和分段能力。
    const auto handle = [this, reply, url, redirects, generation] {
        if (m_reply != reply || !m_active || generation != m_downloadGeneration) return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!status && !reply->isFinished()) return;
        m_reply = nullptr;
        if (status >= 300 && status < 400) {
            const QUrl next = url.resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
            reply->abort(); reply->deleteLater();
            if (!https(next)) { fail(QStringLiteral("下载重定向不是安全的 HTTPS 地址。")); return; }
            probeRange(next, redirects + 1, generation);
            return;
        }
        qint64 total = 0;
        if (status == 206) {
            static const QRegularExpression contentRange(QStringLiteral("^bytes 0-0/([0-9]+)$"),
                                                         QRegularExpression::CaseInsensitiveOption);
            const auto match = contentRange.match(QString::fromLatin1(reply->rawHeader("Content-Range")).trimmed());
            if (match.hasMatch()) total = match.captured(1).toLongLong();
        }
        const auto etag = reply->rawHeader("ETag").trimmed();
        m_rangeEtag = strongEtag(etag) ? etag : QByteArray();
        reply->abort(); reply->deleteLater();
        if (total >= 2) {
            QPointer<OpenListService> owner(this);
            adoptDownloadSize(total);
            if (owner && m_active && generation == m_downloadGeneration) startParallel(url, generation);
        } else {
            getFile(url, 0, generation, false);
        }
    };
    connect(reply, &QNetworkReply::metaDataChanged, this, handle);
    connect(reply, &QNetworkReply::readyRead, this, handle);
    connect(reply, &QNetworkReply::finished, this, handle);
}
void OpenListService::startParallel(const QUrl &url, quint64 generation) {
    m_parallel = true;
    m_parallelReceived = 0;
    m_nextSegment = 0;
    m_responseSize = m_entry.size;
    submitWrite([size = m_entry.size](OpenListWriteJob &job) {
        return job.file->resize(size) ? QString() : QStringLiteral("下载文件预分配失败，请检查磁盘空间。");
    }, [this, url, generation] { requestRanges(url, generation); });
}
void OpenListService::requestRanges(const QUrl &url, quint64 generation) {
    const int count = int(qBound(qint64(2), (m_entry.size - 1) / parallelChunk + 1, qint64(maxParallelRequests)));
    m_segments.resize(count);
    const qint64 baseSize = m_entry.size / count;
    const qint64 remainder = m_entry.size % count;
    for (int i = 0; i < count; ++i) {
        auto &segment = m_segments[i];
        segment.start = i * baseSize + qMin<qint64>(i, remainder);
        segment.end = segment.start + baseSize - 1 + (i < remainder ? 1 : 0);
        requestSegment(url, generation, i);
    }
}
void OpenListService::requestSegment(const QUrl &url, quint64 generation, int index) {
    auto &segment = m_segments[index];
    segment.retryPending = false;
    segment.requestStart = segment.start + segment.received;
    QNetworkRequest req = request(url);
    req.setRawHeader("Range", "bytes=" + QByteArray::number(segment.requestStart) + '-' + QByteArray::number(segment.end));
    if (!m_rangeEtag.isEmpty()) req.setRawHeader("If-Range", m_rangeEtag);
    auto *reply = m_network->get(req);
    segment.reply = reply;
    reply->setReadBufferSize(replyBufferSize);
    const auto pump = [this, url, generation] { pumpRanges(url, generation); };
    connect(reply, &QNetworkReply::readyRead, this, pump);
    connect(reply, &QNetworkReply::finished, this, pump);
}
void OpenListService::retrySegment(const QUrl &url, quint64 generation, int index) {
    auto &segment = m_segments[index];
    if (m_rangeEtag.isEmpty()) { fallbackToSingleStream(url, generation); return; }
    if (segment.retries == maxSegmentRetries) { fail(QStringLiteral("下载分段多次中断，请重新下载。")); return; }
    segment.reply->deleteLater();
    segment.reply = nullptr;
    segment.retryPending = true;
    ++segment.retries;
    QTimer::singleShot(250 * segment.retries, this, [this, url, generation, index] {
        if (m_active && m_parallel && generation == m_downloadGeneration && m_segments[index].retryPending)
            requestSegment(url, generation, index);
    });
    emit log(QStringLiteral("下载分段中断，将重试剩余字节（%1/%2）。").arg(segment.retries).arg(maxSegmentRetries));
}
void OpenListService::pumpRanges(const QUrl &url, quint64 generation) {
    if (!m_active || generation != m_downloadGeneration || !m_parallel || m_writeBusy) return;
    const int count = int(m_segments.size());
    bool waiting = false;
    for (int n = 0; n < count; ++n) {
        const int i = (m_nextSegment + n) % count;
        auto &segment = m_segments[i];
        auto *reply = segment.reply.data();
        if (!reply) { waiting |= segment.retryPending; continue; }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool finished = reply->isFinished();
        const auto error = reply->error();
        const bool transient = error == QNetworkReply::RemoteHostClosedError || error == QNetworkReply::TimeoutError
            || error == QNetworkReply::TemporaryNetworkFailureError || status == 408 || status == 429
            || status == 502 || status == 503 || status == 504;
        if (transient && status != 206) {
            if (!finished) { waiting = true; continue; }
            retrySegment(url, generation, i);
            return;
        }
        if (status >= 400 && !transient && status != 416) { fail(QStringLiteral("下载请求失败（HTTP %1）。").arg(status)); return; }
        if ((status && status != 206) || (finished && status != 206)) {
            fallbackToSingleStream(url, generation); return;
        }
        if (status == 206) {
            const auto expected = QByteArray("bytes ") + QByteArray::number(segment.requestStart) + '-'
                + QByteArray::number(segment.end) + '/' + QByteArray::number(m_entry.size);
            if (reply->rawHeader("Content-Range") != expected ||
                (!m_rangeEtag.isEmpty() && reply->hasRawHeader("ETag") && reply->rawHeader("ETag") != m_rangeEtag)) {
                fallbackToSingleStream(url, generation); return;
            }
            if (reply->bytesAvailable() > 0) {
                const auto bytes = reply->read(writeBlockSize);
                if (bytes.isEmpty() || bytes.size() > segment.end - segment.start + 1 - segment.received) {
                    fail(QStringLiteral("下载大小异常或磁盘写入失败。")); return;
                }
                const qint64 offset = segment.start + segment.received;
                const qint64 size = bytes.size();
                m_nextSegment = (i + 1) % count;
                queueWrite(bytes, offset, false, [this, url, generation, i, size] {
                    m_segments[i].received += size;
                    m_parallelReceived += size;
                    QPointer<OpenListService> owner(this);
                    emit progress(m_parallelReceived, m_entry.size,
                                  m_parallelReceived * 1000.0 / qMax<qint64>(1, m_clock.elapsed()));
                    if (owner) pumpRanges(url, generation);
                });
                return;
            }
        }
        if (!finished) { waiting = true; continue; }
        if (segment.received != segment.end - segment.start + 1 && (transient || error == QNetworkReply::NoError)) {
            retrySegment(url, generation, i);
            return;
        }
        if (error != QNetworkReply::NoError) { fail(reply->errorString()); return; }
        segment.reply = nullptr;
        reply->deleteLater();
    }
    if (waiting) return;
    m_parallel = false;
    m_segments.clear();
    finishWriting(generation, true);
}
void OpenListService::verifyDownload(quint64 generation) {
    auto *state = downloadCoordinator();
    auto job = std::make_shared<ValidationJob>();
    job->owner = this; job->path = m_part; job->size = m_entry.size;
    job->expectedHash = m_expectedHash;
    m_validationCancel = job->cancel;
    job->completed = [this, generation](const QString &error) {
        if (!m_active || generation != m_downloadGeneration) return;
        m_validationCancel.reset();
        if (!error.isEmpty()) { fail(error); return; }
        completeDownload();
    };
    state->jobs.append(job);
    // The writable QFile is already flushed and closed. The validator owns a
    // separate handle and never reads service state from its worker thread.
    job->thread = QThread::create([state, job] {
        if (*job->cancel) return;
        QFile file(job->path);
        if (!file.open(QIODevice::ReadOnly)) {
            job->error = QStringLiteral("无法校验下载文件。"); return;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QElapsedTimer progressClock;
        progressClock.start();
        qint64 checked = 0;
        while (!*job->cancel && !file.atEnd()) {
            const auto bytes = file.read(1024 * 1024);
            if (bytes.isEmpty()) {
                job->error = QStringLiteral("读取下载文件失败，无法完成校验。"); return;
            }
            hash.addData(bytes);
            checked += bytes.size();
            if (checked == bytes.size() || progressClock.elapsed() >= 100) {
                progressClock.restart();
                QMetaObject::invokeMethod(state, [state, job, checked] {
                    if (state->open && !*job->cancel && job->owner)
                        emit job->owner->verificationProgress(checked, job->size);
                }, Qt::QueuedConnection);
            }
        }
        if (*job->cancel) return;
        if (file.error() != QFileDevice::NoError || checked != job->size || file.size() != job->size) {
            job->error = QStringLiteral("下载文件大小不匹配或读取失败。"); return;
        }
        if (!job->expectedHash.isEmpty() && hash.result().toHex() != job->expectedHash)
            job->error = QStringLiteral("SHA-256 校验失败，禁止安装。");
    });
    connect(job->thread, &QThread::finished, state, [state, job] { state->finish(job); });
    job->thread->start();
    emit log(QStringLiteral("下载完成，正在校验 SHA-256。"));
}
void OpenListService::completeDownload() {
    if (!OpenList::safeDirectory(QFileInfo(m_path).absolutePath(), false)
        || QFileInfo::exists(m_path) || QFileInfo(m_path).isSymLink() || !QFile::rename(m_part, m_path)) {
        fail(QStringLiteral("下载文件保存失败，未覆盖既有文件。")); return;
    }
    releaseDestination();
    m_part.clear(); m_targetDirectory.clear(); m_active = false;
    emit ready(m_entry, m_path);
}
void OpenListService::fallbackToSingleStream(const QUrl &url, quint64 generation) {
    m_parallel = false;
    abortRanges();
    m_responseSize = -1;
    QPointer<OpenListService> owner(this);
    emit log(QStringLiteral("服务器未按分段返回数据，已切换为单线程下载。"));
    if (!owner || !m_active || generation != m_downloadGeneration) return;
    submitWrite([](OpenListWriteJob &job) {
        return job.file->resize(0) && job.file->seek(0)
            ? QString() : QStringLiteral("无法切换下载模式。");
    }, [this, url, generation] { getFile(url, 0, generation, false); });
}
void OpenListService::abortRanges() {
    const auto segments = std::exchange(m_segments, {});
    for (const auto &segment : segments) if (segment.reply) {
        segment.reply->abort();
        segment.reply->deleteLater();
    }
}
void OpenListService::getFile(const QUrl &url, int redirects, quint64 generation, bool allowParallel) {
    if (!https(url) || redirects > 5) { fail(QStringLiteral("下载重定向不安全或次数过多。")); return; }
    if (allowParallel && m_entry.size >= parallelThreshold && redirects == 0) {
        probeRange(url, 0, generation);
        return;
    }
    auto *r = m_network->get(request(url)); m_reply = r; r->setReadBufferSize(replyBufferSize);
    const auto pump = [this, r, redirects, generation] { pumpStream(r, redirects, generation); };
    connect(r, &QNetworkReply::readyRead, this, pump);
    connect(r, &QNetworkReply::finished, this, pump);
    connect(r, &QNetworkReply::downloadProgress, this, [this, r, generation](qint64 received, qint64 total) {
        if (!m_active || generation != m_downloadGeneration || m_reply != r ||
            r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) return;
        QPointer<OpenListService> owner(this);
        if (total > 0) adoptDownloadSize(total);
        if (owner && m_active && generation == m_downloadGeneration)
            emit progress(received, total, received * 1000.0 / qMax<qint64>(1, m_clock.elapsed()));
    });
}
void OpenListService::pumpStream(QNetworkReply *reply, int redirects, quint64 generation) {
    if (!m_active || generation != m_downloadGeneration || m_reply != reply || m_writeBusy) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool finished = reply->isFinished();
    if ((finished || status >= 300) && reply->error() != QNetworkReply::NoError) {
        fail(QStringLiteral("下载失败：网络连接或服务器响应异常。")); return;
    }
    if (status >= 300 && status < 400) {
        const QUrl next = reply->url().resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
        m_reply = nullptr;
        reply->abort();
        reply->deleteLater();
        getFile(next, redirects + 1, generation, false);
        return;
    }
    if (status >= 400) {
        fail(QStringLiteral("下载失败：网络连接或服务器响应异常。")); return;
    }
    if (status == 200) {
        const auto total = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (total > 0 && total != m_responseSize) {
            QPointer<OpenListService> owner(this);
            adoptDownloadSize(total);
            if (!owner || !m_active || generation != m_downloadGeneration) return;
        }
        if (reply->bytesAvailable() > 0) {
            const auto bytes = reply->read(writeBlockSize);
            const auto expected = m_responseSize > 0 ? m_responseSize : m_entry.size;
            if (bytes.isEmpty() || (expected > 0 && bytes.size() > expected - m_streamReceived)) {
                fail(QStringLiteral("下载大小异常或磁盘写入失败。")); return;
            }
            queueWrite(bytes, m_streamReceived, !m_expectedHash.isEmpty(),
                       [this, reply, redirects, generation, size = bytes.size()] {
                m_streamReceived += size;
                pumpStream(reply, redirects, generation);
            });
            return;
        }
    }
    if (!finished) return;
    m_reply = nullptr;
    reply->deleteLater();
    if (status != 200) {
        fail(QStringLiteral("下载失败：网络连接或服务器响应异常。"));
    } else {
        const auto expected = m_responseSize > 0 ? m_responseSize : m_entry.size;
        if (expected > 0 && m_streamReceived != expected) { fail(QStringLiteral("下载文件大小不匹配。")); return; }
        if (m_entry.size <= 0) m_entry.size = m_streamReceived;
        finishWriting(generation, false);
    }
}
void OpenListService::submitWrite(std::function<QString(OpenListWriteJob &)> work,
                                  std::function<void()> done, bool final) {
    Q_ASSERT(!m_writeBusy);
    auto *state = downloadCoordinator();
    if (!m_writer) {
        Q_ASSERT(m_unclaimedFile);
        m_writer = std::make_shared<OpenListWriteJob>();
        const auto job = m_writer;
        job->owner = this;
        job->path = m_part;
        job->thread = new QThread;
        job->file = m_unclaimedFile.release();
        job->file->moveToThread(job->thread);
        connect(job->thread, &QThread::finished, job->file, &QObject::deleteLater);
        connect(job->thread, &QThread::finished, state, [state, job] { state->finishWriter(job); });
        state->writers.append(job);
        job->thread->start();
    }
    m_writeBusy = true;
    const auto job = m_writer;
    if (final) {
        job->finished = [this, done = std::move(done)](const QString &error) {
            m_writeBusy = false;
            m_writer.reset();
            if (!error.isEmpty()) fail(error);
            else done();
        };
    }
    QMetaObject::invokeMethod(job->file, [state, job, work = std::move(work), done = std::move(done), final] {
        if (job->cancelled) return;
        const QString error = work(*job);
        if (final) {
            job->finalError = error;
            job->thread->quit();
        } else {
            QMetaObject::invokeMethod(state, [job, done, error] {
                if (job->cancelled || !job->owner) return;
                auto *owner = job->owner.data();
                owner->m_writeBusy = false;
                if (!error.isEmpty()) owner->fail(error);
                else done();
            }, Qt::QueuedConnection);
        }
    }, Qt::QueuedConnection);
}
void OpenListService::queueWrite(QByteArray bytes, qint64 offset, bool hash, std::function<void()> done) {
    // Acknowledge one block before draining replies again. The bounded reply
    // buffers then apply backpressure to faster connections.
    submitWrite([bytes = std::move(bytes), offset, hash
#ifdef ORANGE_OPENLIST_TESTS
                 , beforeWrite = m_beforeWrite
#endif
    ](OpenListWriteJob &job) {
#ifdef ORANGE_OPENLIST_TESTS
        if (beforeWrite) beforeWrite();
        if (job.cancelled) return QString();
#endif
        if ((job.file->pos() != offset && !job.file->seek(offset)) || job.file->write(bytes) != bytes.size())
            return QStringLiteral("下载大小异常或磁盘写入失败。");
        if (hash) job.hash.addData(bytes);
        return QString();
    }, std::move(done));
}
void OpenListService::finishWriting(quint64 generation, bool ranged) {
    submitWrite([size = m_entry.size, expected = ranged ? QByteArray() : m_expectedHash](OpenListWriteJob &job) {
        if (!job.file->flush()) return QStringLiteral("文件写入失败，请检查磁盘空间。");
        if (job.file->size() != size) return QStringLiteral("下载文件大小不匹配。");
        if (!expected.isEmpty() && job.hash.result().toHex() != expected)
            return QStringLiteral("SHA-256 校验失败，禁止安装。");
        job.file->close();
        return QString();
    }, [this, generation, ranged] {
        if (ranged) verifyDownload(generation);
        else completeDownload();
    }, true);
}
void OpenListService::fail(const QString &reason) {
    if (!m_active) return;
    m_active = false; ++m_downloadGeneration;
    m_parallel = false;
    abortRanges();
    if (m_reply) { auto r = m_reply; m_reply = nullptr; r->abort(); r->deleteLater(); }
    m_unclaimedFile.reset();
    m_writeBusy = false;
    QString message = reason;
    if (m_writer) {
        m_writer->cancel();
        m_writer.reset(); // The coordinator removes the partial file after the handle closes.
    } else if (m_validationCancel) {
        *m_validationCancel = true;
        m_validationCancel.reset(); // The coordinator cleans up after the worker closes its handle.
    } else if (!removePartialFile(m_part)) {
        message += QStringLiteral(" 未完成文件清理失败。");
    }
    releaseDestination();
    m_part.clear(); m_targetDirectory.clear();
    emit failed(message);
}
void OpenListService::cancel() { fail(QStringLiteral("下载已取消，未执行安装。")); }

