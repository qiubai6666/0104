#ifndef MTMANAGERSERVICE_H
#define MTMANAGERSERVICE_H
#include <QObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QFile>
#include <QElapsedTimer>
#include <QUrl>

class OpenListService;
class MtManagerService final : public QObject {
    Q_OBJECT
public:
    static constexpr int VersionCacheSeconds = 300;
    explicit MtManagerService(QObject *parent = nullptr, QNetworkAccessManager *network = nullptr,
                              const QString &downloadRoot = QString(),
                              int versionCacheSeconds = VersionCacheSeconds);
    ~MtManagerService() override;
    bool active() const { return m_active; }
    bool prefetching() const { return m_pagePurpose == PagePurpose::Prefetch; }
    void prefetch();
    void start();
    void cancel();
signals:
    void versionReady(const QString &version);
    void progress(qint64 received, qint64 total, double bytesPerSecond);
    void ready(const QString &version, const QString &file);
    void failed(const QString &message);
    void log(const QString &message);
private:
    enum class PagePurpose { None, Prefetch, Task };
    void fetchPage();
    void parsePage(QNetworkReply *reply);
    void startDownload(const QUrl &url, const QString &version);
    void finishFailure(const QString &message);
    bool useParallel(QNetworkReply *reply);
    bool cacheFresh() const;
    void storeCache(const QString &version, const QUrl &url);
    void clearCache();
    static bool validDownloadUrl(const QUrl &url);
    QString uniqueApkPath(const QString &version) const;
    QNetworkAccessManager *m_network;
    OpenListService *m_downloader;
    QString m_root;
    int m_cacheSeconds;
    QPointer<QNetworkReply> m_reply;
    QFile m_file;
    QString m_part, m_path, m_version;
    QString m_cachedVersion;
    QUrl m_cachedUrl;
    QElapsedTimer m_cacheClock;
    PagePurpose m_pagePurpose = PagePurpose::None;
    bool m_active = false;
    qint64 m_received = 0, m_total = -1;
    QElapsedTimer m_clock;
};
#endif
