#ifndef ROOTSERVICE_H
#define ROOTSERVICE_H
#include "devicemanager.h"
#include "rootworker.h"
#include "rootcatalogclient.h"
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTimer>

class RootService : public QObject {
    Q_OBJECT
public:
    explicit RootService(QObject *parent = nullptr);
    ~RootService() override;
    bool busy() const { return m_busy; }
    bool critical() const { return m_critical; }
    Root::Device device() const;
    QString outputDirectory() const { return m_result.directory; }
    void refreshCatalog();
    QString catalogHint() const { return m_catalogHint; }
    void inspect();
    void start(const QUrl &source, const Root::Manager &manager);
    void cancel();
signals:
    void catalogReady(const QList<Root::Manager> &managers, const QString &error);
    void progress(int percent, const QString &text);
    void log(const QString &text);
    void stateChanged();
    void deviceChanged();
    void finished(bool success, const QString &detail);
private:
    friend class RootTests;
    using Done = std::function<void(bool, const QString &)>;
    void requestCatalogPage(const QString &folder, int page, bool forceRefresh);
    void nextCatalogDirectory();
    void finishCatalog(const QString &error = QString());
    void finishCombinedCatalog();
    bool begin(bool inspection);
    void identify(std::function<void()> next);
    void prepare();
    void enterFastboot();
    void checkFastboot();
    void queryVariables(const QStringList &keys, int index, std::function<void()> next);
    void flash();
    void waitFor(DeviceManager::DeviceMode mode, int remaining, std::function<void()> next);
    void waitForBoot(int remaining);
    void run(DeviceManager::DeviceMode mode, const QStringList &args, int timeout, Done done);
    void finish(const QString &error = QString());
    void update(int value, const QString &text);
    void flushWorkerMessages();
    QNetworkAccessManager m_network;
    RootCatalogClient m_autoCatalog;
    QJsonObject m_verifiedCatalog, m_taskCatalog;
    QList<Root::Manager> m_lastManualCatalog;
    QString m_manualCatalogError;
    bool m_manualCatalogDone = true, m_autoCatalogDone = true;
    QPointer<QNetworkReply> m_listing;
    QUrl m_catalogUrl = QUrl("http://62.234.117.45:5244/api/fs/list");
    QList<Root::Manager> m_catalogItems;
    QString m_catalogHint;
    QStringList m_catalogFolders;
    int m_catalogFolderIndex = -1, m_catalogEntryCount = 0, m_catalogDirectoryTotal = -1;
    bool m_catalogCanRefresh = true;
    QFutureWatcher<Root::Prepared> m_watcher;
    std::shared_ptr<Root::TaskState> m_task;
    QTimer m_progressTimer;
    QPointer<QProcess> m_process;
    QHash<QString, Root::Device> m_cache;
    Root::PrepareOptions m_options;
    Root::Prepared m_result;
    QMap<QString, QString> m_variables;
    QString m_flashTarget;
    QString m_rootDirectory;
    int m_fastbootTransitions = 0;
    DeviceManager::DeviceMode m_initialMode = DeviceManager::None;
    bool m_busy = false, m_critical = false, m_inspection = false, m_flashed = false, m_verifying = false, m_preparing = false;
    quint64 m_generation = 0, m_catalogGeneration = 0;
};
#endif
