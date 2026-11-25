#ifndef OPENLISTSERVICE_H
#define OPENLISTSERVICE_H
#include <QObject>
#include <QNetworkRequest>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QElapsedTimer>
#include <QQueue>
#include <QSet>
#include <QVector>
#include <QJsonObject>
#include <QDateTime>
#include <atomic>
#include <functional>
#include <memory>

class QFile;
struct OpenListWriteJob;

namespace OpenList {
struct Entry {
    QString name, relativePath, remotePath, modified;
    qint64 size = -1;
    bool directory = false;
};
QString redact(QString text);
bool safeComponent(const QString &name);
bool safeRelativePath(const QString &path);
bool safeDirectory(const QString &path, bool create);
QString resolveDownloadRoot(const QString &applicationDirectory, const QString &localDataDirectory);
QString defaultDownloadRoot();
// 桌面传输固定写入 <桌面>/Tools Folder；空参数使用系统桌面，可用环境变量覆盖桌面根目录（测试/便携场景）。
QString desktopTransferDirectory(const QString &desktopRoot = QString());
// Empty when the cache is disabled or the user cache directory is unavailable.
QString defaultListingCacheFile();
}
Q_DECLARE_METATYPE(OpenList::Entry)
Q_DECLARE_METATYPE(QList<OpenList::Entry>)

// Read-only visitor API. No credentials or administrator tokens are stored.
class OpenListService : public QObject {
    Q_OBJECT
public:
    explicit OpenListService(QObject *parent = nullptr, QNetworkAccessManager *network = nullptr,
                             const QString &downloadRoot = QString(), const QString &cacheFile = QString());
    ~OpenListService() override;
    static constexpr int SnapshotFreshSeconds = 120;
    void refresh();
    // 启动预热：异步读取缓存，新鲜时不联网，否则开始一次刷新。
    void preload();
    bool listingStarted() const { return m_listing.started; }
    bool listingInProgress() const { return m_listing.started && !m_listing.finished; }
    // 仅在最近一次加载成功且已结束时为 true，调用方可据此安全复用快照。
    bool listingComplete() const { return m_listing.started && m_listing.finished && m_lastResultOk; }
    QList<OpenList::Entry> snapshotEntries() const;
    QDateTime snapshotTime() const;
    bool snapshotFresh(int seconds = SnapshotFreshSeconds) const;
    // directory 非空时直接保存到该目录（文件名扁平化，不保留云端子目录）；
    // 为空时沿用默认下载根的“软件”目录并保留相对路径。
    bool download(const OpenList::Entry &entry, const QString &directory = QString(), bool allowRanges = true);
    OpenListService *createDownloadWorker(QObject *parent) const;
    // 返回本地已存在的目标文件；不存在时为空，调用方应继续下载。
    QString existingLocalFile(const OpenList::Entry &entry, const QString &directory = QString()) const;
    // Direct HTTPS downloads share the same range, validation and cleanup engine.
    bool downloadDirect(const OpenList::Entry &entry, const QUrl &url);
    void cancel();
    bool downloading() const { return m_active; }
    bool verifying() const { return bool(m_validationCancel); }
    static bool hasPendingTasks();
    // Main-thread exit barrier: permanently stop requests and join background
    // cache, writer and validation jobs, including destroyed services' jobs.
    static void shutdown(QObject *context, std::function<void()> completed);
    static bool https(const QUrl &url);
    static QString sha256(const QJsonObject &metadata);
signals:
    void listingReady(const QList<OpenList::Entry> &entries, const QString &error);
    // 首次刷新时先给出上次成功快照；随后 listingUpdated 分块补全。
    void listingCached(const QList<OpenList::Entry> &entries, const QDateTime &savedAt);
    void listingUpdated(const QList<OpenList::Entry> &added);
    void progress(qint64 received, qint64 total, double bytesPerSecond);
    void verificationProgress(qint64 checked, qint64 total);
    void ready(const OpenList::Entry &entry, const QString &file);
    void failed(const QString &message);
    void log(const QString &message);
private:
#ifdef ORANGE_OPENLIST_TESTS
    friend class OpenListTests;
    std::function<void()> m_beforeWrite;
#endif
    struct Page { QString path; int page = 1; int depth = 0; };
    struct Listing {
        QQueue<Page> pending;
        QSet<QString> visited;
        QList<OpenList::Entry> entries;
        QString error;
        int requests = 0;
        int active = 0;
        bool started = false;
        bool finished = false;
    };
    void pump(quint64 generation);
    void finishListing(quint64 generation);
    void loadCacheOnce(std::function<void()> completed);
    QList<OpenList::Entry> mergedWithCache(const QList<OpenList::Entry> &entries) const;
    void saveCache(const QList<OpenList::Entry> &entries, const QDateTime &savedAt);
    QNetworkRequest request(const QUrl &url) const;
    struct Segment {
        QPointer<QNetworkReply> reply;
        qint64 start = 0;
        qint64 end = -1;
        qint64 received = 0;
        qint64 requestStart = 0;
        int retries = 0;
        bool retryPending = false;
    };
    void getFile(const QUrl &url, int redirects, quint64 generation, bool allowParallel = true);
    void probeRange(const QUrl &url, int redirects, quint64 generation);
    void startParallel(const QUrl &url, quint64 generation);
    void requestRanges(const QUrl &url, quint64 generation);
    void requestSegment(const QUrl &url, quint64 generation, int index);
    void retrySegment(const QUrl &url, quint64 generation, int index);
    void fallbackToSingleStream(const QUrl &url, quint64 generation);
    void adoptDownloadSize(qint64 total);
    void verifyDownload(quint64 generation);
    void completeDownload();
    void stopListing();
    void pumpRanges(const QUrl &url, quint64 generation);
    void pumpStream(QNetworkReply *reply, int redirects, quint64 generation);
    void queueWrite(QByteArray bytes, qint64 offset, bool hash, std::function<void()> done);
    void submitWrite(std::function<QString(OpenListWriteJob &)> work,
                     std::function<void()> done, bool final = false);
    void finishWriting(quint64 generation, bool ranged);
    void abortRanges();
    void fail(const QString &reason);
    bool prepareFile();
    QString destinationDirectory(const OpenList::Entry &entry, const QString &directory) const;
    void releaseDestination();
    QString m_root, m_path, m_part, m_reservedPath;
    QString m_targetDirectory;
    QNetworkAccessManager *m_network;
    QNetworkAccessManager *m_injectedNetwork;
    QPointer<QNetworkReply> m_reply;
    QList<QPointer<QNetworkReply>> m_lists;
    QVector<Segment> m_segments;
    QByteArray m_rangeEtag;
    qint64 m_parallelReceived = 0;
    qint64 m_streamReceived = 0;
    qint64 m_responseSize = -1;
    int m_nextSegment = 0;
    bool m_writeBusy = false;
    bool m_parallel = false;
    Listing m_listing;
    QList<OpenList::Entry> m_lastResult;
    QDateTime m_lastResultTime;
    bool m_lastResultOk = false;
    QString m_cacheFile;
    QList<OpenList::Entry> m_cachedEntries;
    QDateTime m_cacheTime;
    bool m_cacheLoaded = false;
    bool m_cacheLoading = false;
    bool m_cacheEmitted = false;
    QList<std::function<void()>> m_cacheWaiters;
    quint64 m_listGeneration = 0, m_downloadGeneration = 0;
    bool m_active = false;
    OpenList::Entry m_entry;
    std::unique_ptr<QFile> m_unclaimedFile;
    std::shared_ptr<OpenListWriteJob> m_writer;
    QByteArray m_expectedHash;
    std::shared_ptr<std::atomic_bool> m_validationCancel;
    QElapsedTimer m_clock;
};
#endif


