#ifndef OPENLISTWINDOW_H
#define OPENLISTWINDOW_H
#include <QWidget>
#include <QHash>
#include <QPixmap>
#include <array>
#include "openlistservice.h"
#include "openlist-queue-model.h"
#include "devicemanager.h"
#include "../services/mtmanagerservice.h"
class OpenListInstaller;
class QTableView; class OpenListFilesModel; class QLineEdit; class QLabel; class QProgressBar;
class QPushButton; class QPlainTextEdit; class QFrame; class QResizeEvent; class QTimer;

class OpenListWindow final : public QWidget {
    Q_OBJECT
public:
    explicit OpenListWindow(QWidget *launcher = nullptr, OpenListService *service = nullptr,
                            OpenListInstaller *installer = nullptr, const QString &desktopRoot = QString(),
                            MtManagerService *mtService = nullptr, QWidget *pageParent = nullptr);
    bool isBusy() const { return m_busy; }
    void prefetchMtVersion();
protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    QPointer<QWidget> m_launcher;
    DeviceManager::MonitoringLease m_monitoring;
    OpenListService *m_service = nullptr;
    OpenListInstaller *m_installer = nullptr;
    MtManagerService *m_mtService = nullptr;
    QTableView *m_table = nullptr;
    OpenListFilesModel *m_filesModel = nullptr;
    QLineEdit *m_search = nullptr;
    QPushButton *m_up = nullptr;
    QLabel *m_directory = nullptr;
    QString m_currentDirectory;
    QLabel *m_count = nullptr, *m_status = nullptr;
    QPushButton *m_refresh = nullptr, *m_cancel = nullptr, *m_installSelected = nullptr, *m_transferSelected = nullptr, *m_transferDesktop = nullptr, *m_installMt = nullptr;
    QProgressBar *m_progress = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QList<OpenList::Entry> m_entries;
    QSet<QString> m_entryPaths; // 已加载条目，缓存快照与分块结果按 remotePath 去重。
    QHash<QString, int> m_entryIndex; // remotePath -> m_entries 下标。
    QHash<QString, QList<int>> m_childrenByParent; // 父相对路径 -> 直接子条目下标。
    QSet<QString> m_selectedPaths; // 跨目录保留的选中项（remotePath）。
    QList<QString> m_selectionOrder; // 勾选顺序决定队列和安装顺序，不受下载完成顺序影响。
    qint64 m_selectedBytes = 0;
    int m_selectedUnknownSizes = 0;
    QSet<QString> m_usedLocalFiles; // 本次批量已占用的本地路径，避免同名云端文件互相复用。
    QSet<QString> m_queuedPaths;
    QHash<QString, QString> m_transferPaths; // 文件夹展开后的目标相对路径（包含所选文件夹本身）。
    QHash<QString, bool> m_transferRootNames; // 目标根目录下的名称（忽略大小写），值表示是否为文件夹。
    using QueueStatus = OpenListQueueModel::Status;
    struct DownloadResult { QueueStatus status = QueueStatus::Pending; QString file; };
    static constexpr int MaxBatchDownloads = 8;
    struct DownloadSlot {
        OpenListService *service = nullptr;
        int index = -1;
        double fraction = 0, speed = 0;
    };
    QList<OpenList::Entry> m_queue;
    QList<DownloadResult> m_downloadResults;
    std::array<DownloadSlot, MaxBatchDownloads> m_downloadSlots{};
    int m_activeDownloads = 0, m_processedDownloads = 0;
    int m_initialQueueSize = 0, m_initialDownloadsRemaining = 0;
    QTimer *m_batchTimer = nullptr;
    QString m_serial;
    QString m_desktopDirectory;
    bool m_busy = false, m_mtTask = false;
    bool m_listingComplete = false, m_hasCachedSnapshot = false;
    QString m_mtFile;
    int m_queueIndex = 0, m_installIndex = 0, m_pending = 0, m_succeeded = 0, m_failed = 0;
    enum class BatchMode { Install, PhoneTransfer, DesktopTransfer };
    BatchMode m_batchMode = BatchMode::Install;
    bool m_installingBatch = false, m_cancelled = false;
    // 预览稿（TEMP/openlist-ui-preview-20261017）新增 UI 成员。
    QLabel *m_pill = nullptr;                       // 面包屑右侧「N 项」计数胶囊。
    QLabel *m_deviceName = nullptr, *m_deviceState = nullptr; // 顶栏设备卡片两行文案。
    QLabel *m_deviceDot = nullptr;                  // 设备头像右下角状态点（子控件）。
    QLabel *m_statusPill = nullptr;                 // 任务面板状态 pill。
    QLabel *m_selectionMeta = nullptr;              // 已选资源统计。
    QPushButton *m_selectAll = nullptr, *m_clearSelection = nullptr, *m_backToSelection = nullptr;
    QPushButton *m_addToQueue = nullptr;
    QWidget *m_idleView = nullptr, *m_selectionList = nullptr, *m_selectionEmpty = nullptr;
    class QScrollArea *m_selectionScroll = nullptr;
    class QListView *m_queueScroll = nullptr;
    OpenListQueueModel *m_queueModel = nullptr;
    QWidget *m_runView = nullptr, *m_successView = nullptr;
    QLabel *m_runTile = nullptr, *m_runFileName = nullptr, *m_runFileSub = nullptr, *m_runPercent = nullptr, *m_runStatsLeft = nullptr, *m_runStatsRight = nullptr;
    QLabel *m_successOrb = nullptr, *m_successTitle = nullptr, *m_successMessage = nullptr, *m_successStats = nullptr;
    QLabel *m_targetName = nullptr, *m_targetState = nullptr;
    QLabel *m_footerDot = nullptr, *m_updatedAt = nullptr, *m_logCount = nullptr, *m_logTotal = nullptr, *m_cancelNote = nullptr;
    QPushButton *m_logButton = nullptr, *m_openLogInline = nullptr;
    QLabel *m_recentRow[3] = {};
    QWidget *m_recentPanel = nullptr;
    QFrame *m_scrim = nullptr, *m_logSheet = nullptr;
    bool m_logOpen = false;
    enum class TaskView { Selection, Running, Result };
    enum class LogLevel { Info, Ok, Warning };
    enum class LogFilter { All, Info, Ok, Warning };
    struct LogEntry { QString time; QString text; LogLevel level; };
    static constexpr int LogHistoryLimit = 500;
    static LogLevel classifyLog(const QString &text);
    bool acceptsLog(const LogEntry &entry) const;
    QList<LogEntry> m_logEntries;
    LogFilter m_logFilter = LogFilter::All;
    QList<QPushButton*> m_logFilters;
    QTimer *m_logTimer = nullptr;
    bool m_logSummaryDirty = false;
    int m_pendingLogEntries = 0;
    int m_evictedLogBlocks = 0;
    void setupUi();
    static void stylePill(QLabel *pill, const QString &text, const QString &fg,
                          const QString &bg, const QString &border);
    void beginListing();
    void refresh();
    void render(bool preserveScroll = false);
    void updateFilesEnabled();
    void setListingEntries(const QList<OpenList::Entry> &entries);
    bool appendListingEntries(const QList<OpenList::Entry> &entries);
    void rebuildEntryIndexes();
    void pruneSelection();
    void activate(int row);
    bool canAppendQueue() const;
    bool canBrowseFiles() const;
    void startSelection(BatchMode mode);
    bool startBatch(const QList<OpenList::Entry> &entries, BatchMode mode = BatchMode::Install);
    void resetBatchProgress(BatchMode mode);
    void finishMtTask(const QString &message, bool ok);
    bool appendInstallEntries(const QList<OpenList::Entry> &entries);
    bool appendTransferEntries(const QList<OpenList::Entry> &entries, BatchMode mode);
    void markSelected(const QString &path);
    void markDeselected(const QString &path);
    bool removeSelectedPath(const QString &path);
    void resetSelectionState();
    void rebuildSelectionSummary();
    void clearSelectionState();
    void scheduleBatch();
    void advanceBatch();
    void pumpDownloads();
    void startDownload(int index, DownloadSlot &slot);
    void connectDownloadSlot(DownloadSlot &slot);
    void settleDownload(int index, const QString &file, const QString &error = QString());
    void finishDownload(DownloadSlot &slot, const QString &file, const QString &error = QString());
    void updateBatchProgress();
    void advanceInstall();
    void setBusy(bool busy);
    void finish(const QString &message, bool ok = false);
    void log(const QString &text);
    void updateCount();
    void updateDevice();
    // 新增 UI 辅助。
    QPixmap glyphPixmap(const QString &name, const QColor &color, int size) const;
    QPixmap tilePixmap(const QString &name, const QColor &glyph, const QColor &bg, const QColor &border, int size, int radius) const;
    QPixmap typeTilePixmap(const OpenList::Entry &entry, int size) const;
    mutable QHash<QString, QPixmap> m_glyphCache;
    mutable QHash<QString, QPixmap> m_tileCache;
    QTimer *m_renderTimer = nullptr;
    QTimer *m_searchTimer = nullptr;
    QTimer *m_selectionTimer = nullptr;
    quint64 m_listingRevision = 0;
    struct SelectionRow {
        QWidget *widget = nullptr;
        QLabel *tile = nullptr, *name = nullptr, *size = nullptr;
    };
    QList<SelectionRow> m_selectionRows;
    QList<QString> m_pickedPaths;
    void scheduleSelectionUpdate();
    void updateSelectionPanel(qint64 total, bool unknown);
    void updateSelectionRows();
    void showTaskView(TaskView view);
    void updateRunProgress(qint64 received, qint64 total, double speed, const QString &footer);
    void showRunProgress();
    void clearRunProgress();
    QTimer *m_progressTimer = nullptr;
    struct RunProgress { qint64 received = 0, total = 0; double speed = 0; QString footer; };
    RunProgress m_pendingProgress;
    bool m_hasPendingProgress = false;
    void rebuildQueue(bool reset = false);
    void updateQueueVisibility();
    QSet<int> m_changedQueueRows;
    static QString logEntryHtml(const LogEntry &entry);
    void updateLogPresentation();
    void flushLogEntries();
    void rebuildLog();
    void setLogFilter(LogFilter filter);
    void toggleLogSheet(bool open);
    void updateDrawerGeometry();
    void updateRecent();
};
#endif
