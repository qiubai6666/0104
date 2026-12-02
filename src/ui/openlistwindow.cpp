#include "openlistwindow.h"
#include "openlist-files-model.h"
#include "openlistinstaller.h"
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include <QCloseEvent>
#include <QScreen>
#include <QShowEvent>
#include <QDateTime>
#include <QDir>
#include <QTime>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTableView>
#include <QTimer>
#include <algorithm>
#include <utility>

namespace {
QString relativeParent(const QString &path) {
    const int slash = path.lastIndexOf('/');
    return slash < 0 ? QString() : path.left(slash);
}
// 本地路径键：Windows 不区分大小写，避免同一文件因大小写不同被重复下载。
QString localPathKey(const QString &path) {
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
#ifdef Q_OS_WIN
    return clean.toCaseFolded();
#else
    return clean;
#endif
}
}

// 日志分级：WARN 命中失败/取消类关键词，OK 命中成功/完成，其余 INFO。
OpenListWindow::LogLevel OpenListWindow::classifyLog(const QString &text) {
    if (text.contains(QStringLiteral("失败")) || text.contains(QStringLiteral("错误")) || text.contains(QStringLiteral("取消"))
        || text.contains(QStringLiteral("跳过")) || text.contains(QStringLiteral("无法")) || text.contains(QStringLiteral("不支持"))
        || text.contains(QStringLiteral("未选择")) || text.contains(QStringLiteral("未开始")) || text.contains(QStringLiteral("未检测")))
        return LogLevel::Warning;
    if (text.contains(QStringLiteral("成功")) || text.contains(QStringLiteral("完成"))) return LogLevel::Ok;
    return LogLevel::Info;
}

OpenListWindow::OpenListWindow(QWidget *launcher, OpenListService *service, OpenListInstaller *installer,
                               const QString &desktopRoot, MtManagerService *mtService, QWidget *pageParent)
    : QWidget(pageParent), m_launcher(launcher),
      m_service(service ? service : new OpenListService(this, nullptr, QString(), OpenList::defaultListingCacheFile())),
      m_installer(installer ? installer : new OpenListInstaller(this)),
      m_mtService(mtService ? mtService : new MtManagerService(this)),
      m_desktopDirectory(OpenList::desktopTransferDirectory(desktopRoot)) {
    if (launcher) connect(launcher, &QObject::destroyed, this, &QObject::deleteLater);
    setWindowTitle(QStringLiteral("Openlist"));
    setAttribute(Qt::WA_DeleteOnClose,false); setAttribute(Qt::WA_QuitOnClose,false);
    m_renderTimer = new QTimer(this);
    m_renderTimer->setSingleShot(true);
    m_renderTimer->setInterval(80);
    connect(m_renderTimer, &QTimer::timeout, this, [this] { render(true); });
    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(150);
    connect(m_searchTimer, &QTimer::timeout, this, [this] { render(); });
    m_selectionTimer = new QTimer(this);
    m_selectionTimer->setSingleShot(true);
    connect(m_selectionTimer, &QTimer::timeout, this, &OpenListWindow::updateCount);
    m_progressTimer = new QTimer(this);
    m_progressTimer->setSingleShot(true);
    m_progressTimer->setInterval(50);
    m_progressTimer->setTimerType(Qt::PreciseTimer);
    connect(m_progressTimer, &QTimer::timeout, this, &OpenListWindow::showRunProgress);
    m_logTimer = new QTimer(this);
    m_logTimer->setSingleShot(true);
    m_logTimer->setInterval(16);
    m_logTimer->setTimerType(Qt::PreciseTimer);
    connect(m_logTimer, &QTimer::timeout, this, &OpenListWindow::updateLogPresentation);
    m_batchTimer = new QTimer(this);
    m_batchTimer->setSingleShot(true);
    connect(m_batchTimer, &QTimer::timeout, this, &OpenListWindow::advanceBatch);
    setupUi();
    connect(m_refresh,&QPushButton::clicked,this,&OpenListWindow::refresh);
    connect(m_cancel,&QPushButton::clicked,this,[this] {
        if (!m_busy || m_installingBatch) return;
        clearRunProgress();
        if (m_mtTask) { m_mtService->cancel(); return; }
        m_cancelled = true;
        m_cancel->setEnabled(false);
        updateFilesEnabled();
        for (auto &slot : m_downloadSlots)
            if (slot.index >= 0) slot.service->cancel();
        scheduleBatch();
    });
    connect(m_installSelected,&QPushButton::clicked,this,[this] { startSelection(BatchMode::Install); });
    connect(m_addToQueue,&QPushButton::clicked,this,[this] { startSelection(m_batchMode); });
    connect(m_transferSelected,&QPushButton::clicked,this,[this] { startSelection(BatchMode::PhoneTransfer); });
    connect(m_transferDesktop,&QPushButton::clicked,this,[this] { startSelection(BatchMode::DesktopTransfer); });
    connect(m_installMt,&QPushButton::clicked,this,[this] {
        if (m_busy || DeviceOperationLease::applicationShuttingDown()) return;
        resetBatchProgress(BatchMode::Install);
        m_mtTask = true; m_mtFile.clear(); setBusy(true);
        m_progress->setRange(0, 0);
        m_runTile->setPixmap(tilePixmap("zap", QColor("#D08115"), QColor("#FFFAF0"), QColor("#F7E7C7"), 35, 11));
        m_runFileName->setText(QStringLiteral("MT 管理器"));
        m_runFileSub->setText(QStringLiteral("正在获取最新版本…"));
        m_status->setText(QStringLiteral("正在获取 MT 管理器最新版本…"));
        m_mtService->start();
    });
    connect(m_mtService,&MtManagerService::progress,this,[this](qint64 received,qint64 total,double speed) {
        if (!m_mtTask) return;
        if (m_runFileSub->text() != QStringLiteral("正在下载安装包…"))
            m_runFileSub->setText(QStringLiteral("正在下载安装包…"));
        updateRunProgress(received, total, speed, QStringLiteral("正在下载 MT 管理器 · %1 / %2 · %3/s")
            .arg(QLocale().formattedDataSize(received), total>0?QLocale().formattedDataSize(total):QStringLiteral("未知"),
                 QLocale().formattedDataSize(qint64(speed))));
    });
    connect(m_mtService,&MtManagerService::versionReady,this,[this](const QString &version) {
        if (!m_mtTask) return;
        clearRunProgress();
        m_runFileSub->setText(QStringLiteral("正在连接下载服务器…"));
        m_status->setText(QStringLiteral("已获取 MT 管理器版本 %1，正在准备下载…").arg(version));
    });
    connect(m_mtService,&MtManagerService::log,this,&OpenListWindow::log);
    connect(m_mtService,&MtManagerService::failed,this,[this](const QString &message) {
        if (m_mtTask) finishMtTask(message, false);
    });
    connect(m_mtService,&MtManagerService::ready,this,[this](const QString &version,const QString &file) {
        if (!m_mtTask) return;
        clearRunProgress();
        m_progress->setRange(0,100); m_progress->setValue(100); m_mtFile=file;
        m_usedLocalFiles.insert(localPathKey(file));
        m_runPercent->setText(QStringLiteral("100%"));
        m_runFileSub->setText(QStringLiteral("下载完成，正在检测手机…"));
        log(QStringLiteral("MT 管理器下载完成（版本 %1），正在检测手机…").arg(version));
        m_installer->inspectDevices();
    });
    connect(m_service,&OpenListService::listingCached,this,[this](const QList<OpenList::Entry> &entries,const QDateTime &savedAt) {
        m_renderTimer->stop();
        setListingEntries(entries); m_listingComplete = true; m_hasCachedSnapshot = true; render();
        m_updatedAt->setText(QStringLiteral("缓存于 %1").arg(savedAt.toLocalTime().toString("MM-dd HH:mm")));
        if (!m_busy) m_status->setText(QStringLiteral("已显示缓存 · 正在更新…"));
    });
    connect(m_service,&OpenListService::listingUpdated,this,[this](const QList<OpenList::Entry> &entries) {
        if (appendListingEntries(entries) && !m_searchTimer->isActive()) m_renderTimer->start();
        if (!m_busy && !m_listingComplete) m_status->setText(QStringLiteral("正在加载资源…"));
    });
    connect(m_service,&OpenListService::listingReady,this,[this](const QList<OpenList::Entry> &entries,const QString &error) {
        // 刷新失败时保留已有缓存行；服务层已尽量把缓存与本次结果合并。
        m_renderTimer->stop();
        if (error.isEmpty() || !entries.isEmpty() || m_entries.isEmpty()) setListingEntries(entries);
        m_listingComplete = error.isEmpty();
        if (m_listingComplete) {
            while (!m_currentDirectory.isEmpty()) {
                const QString parent = relativeParent(m_currentDirectory);
                const auto siblings = m_childrenByParent.value(parent);
                if (std::any_of(siblings.cbegin(), siblings.cend(), [this](int index) {
                        const auto &entry = m_entries.at(index);
                        return entry.directory && entry.relativePath == m_currentDirectory;
                    })) break;
                m_currentDirectory = parent;
            }
            pruneSelection();
        }
        render(true);
        if (!error.isEmpty()) { m_count->setText(error); log(error); }
        else m_updatedAt->setText(QStringLiteral("更新于 %1").arg(QTime::currentTime().toString("HH:mm")));
        if (m_pending > 0 && --m_pending == 0 && !m_busy) {
            if (!error.isEmpty()) {
                m_status->setText(m_hasCachedSnapshot ? QStringLiteral("已显示缓存 · 更新失败")
                                                      : QStringLiteral("资源读取失败，可稍后重试"));
            } else {
                m_status->setText(QStringLiteral("资源已就绪 · 单击单选，按住 Ctrl 多选，双击文件直接安装"));
            }
            m_refresh->setEnabled(true);
        }
    });
    m_downloadSlots[0].service = m_service;
    connectDownloadSlot(m_downloadSlots[0]);
    connect(m_installer,&OpenListInstaller::devicesReady,this,[this](const QStringList &serials) {
        if (!m_busy || serials.isEmpty()) return;
        if (m_cancelled) { scheduleBatch(); return; }
        bool accepted = true;
        m_serial = serials.size() == 1 ? serials.first() : QInputDialog::getItem(this,QStringLiteral("选择目标手机"),QStringLiteral("已连接多台设备，请选择目标手机："),serials,0,false,&accepted);
        if (!accepted || m_serial.isEmpty()) {
            m_serial.clear();
            const auto message = QStringLiteral("未选择手机，未开始任务。");
            if (m_mtTask) finishMtTask(message, false);
            else finish(message, false);
            return;
        }
        updateDevice();
        if (m_mtTask) {
            m_runFileSub->setText(QStringLiteral("目标手机 %1").arg(m_serial));
            m_runStatsLeft->setText(QStringLiteral("安装中"));
            m_progress->setRange(0, 0);
            m_runPercent->setText(QStringLiteral("…"));
            m_status->setText(QStringLiteral("正在安装 MT 管理器 · 目标手机 %1").arg(m_serial));
            QTimer::singleShot(0, this, [this] {
                if (!m_mtTask) return;
                m_installer->install(m_mtFile, m_serial);
                scheduleBatch();
            });
            return;
        }
        scheduleBatch();
    });
    connect(m_installer,&OpenListInstaller::rootChoiceRequired,this,[this](const QStringList &managers) {
        bool accepted = false;
        const auto manager = QInputDialog::getItem(this,QStringLiteral("选择 Root 管理器"),QStringLiteral("检测到多个管理器，请选择模块安装器："),managers,0,false,&accepted);
        m_installer->chooseRoot(accepted ? manager : QString());
    });
    connect(m_installer,&OpenListInstaller::completed,this,[this](bool ok,const QString &message) {
        if (!m_busy) return;
        if (m_mtTask) {
            finishMtTask(message, ok);
            return;
        }
        if (!m_installingBatch) {
            if (m_cancelled) scheduleBatch(); else finish(message,ok);
            return;
        }
        if (ok) ++m_succeeded; else ++m_failed;
        const int row = m_installIndex - 1;
        m_downloadResults[row].status = ok ? QueueStatus::Done : QueueStatus::Failed;
        m_changedQueueRows.insert(row);
        log(message);
        scheduleBatch();
    });
    connect(m_installer,&OpenListInstaller::log,this,&OpenListWindow::log);
    connect(DeviceManager::instance(),&DeviceManager::deviceModeChanged,this,[this] { updateDevice(); });
    connect(DeviceManager::instance(),&DeviceManager::deviceSnapshotUpdated,this,[this] { updateDevice(); });
    m_monitoring = DeviceManager::instance()->acquireMonitoring(
        DeviceManager::MonitoringMode::AdbOnly, DeviceManager::AdbDetails::OnDemand);
    updateDevice(); QTimer::singleShot(0,this,&OpenListWindow::beginListing);
}
void OpenListWindow::prefetchMtVersion() {
    m_mtService->prefetch();
}
void OpenListWindow::beginListing() {
    if (m_busy) return;
    m_renderTimer->stop();
    const QList<OpenList::Entry> snapshot = m_service->snapshotEntries();
    auto showSnapshot = [this, &snapshot] {
        if (!snapshot.isEmpty()) {
            setListingEntries(snapshot);
            m_hasCachedSnapshot = true;
            const QDateTime time = m_service->snapshotTime();
            if (time.isValid())
                m_updatedAt->setText(QStringLiteral("缓存于 %1").arg(time.toLocalTime().toString("MM-dd HH:mm")));
        }
    };
    if (m_service->listingInProgress()) {
        showSnapshot();
        m_pending = 1; m_refresh->setEnabled(false);
        m_currentDirectory.clear(); m_listingComplete = false;
        m_status->setText(QStringLiteral("正在加载资源…"));
        render();
        return;
    }
    // 启动预热刚完成且数据仍新鲜时直接复用，避免重复一次网络往返。
    if (m_service->listingComplete() && m_service->snapshotFresh()) {
        setListingEntries(snapshot);
        m_listingComplete = true; m_hasCachedSnapshot = true; m_pending = 0;
        m_currentDirectory.clear();
        m_refresh->setEnabled(true);
        const QDateTime time = m_service->snapshotTime();
        m_updatedAt->setText(QStringLiteral("更新于 %1")
            .arg((time.isValid() ? time : QDateTime::currentDateTime()).toLocalTime().toString("MM-dd HH:mm")));
        m_status->setText(QStringLiteral("资源已就绪 · 单击单选，按住 Ctrl 多选，双击文件直接安装"));
        render();
        return;
    }
    showSnapshot();
    m_pending = 1; m_refresh->setEnabled(false); m_status->setText(QStringLiteral("正在读取资源…"));
    m_currentDirectory.clear(); m_listingComplete = false;
    // 保留上一次结果与已选项；缓存异步到达后先呈现快照，网络失败时也不闪空。
    render(); m_count->setText(QStringLiteral("正在读取…"));
    m_service->refresh();
}
void OpenListWindow::refresh() {
    if (m_busy) return;
    m_renderTimer->stop();
    m_pending = 1; m_refresh->setEnabled(false); m_status->setText(QStringLiteral("正在读取资源…"));
    m_listingComplete = false;
    // 保留上一次结果与已选项：服务端缓存会在 refresh() 内同步先发，网络失败时也不闪空。
    render(); m_count->setText(QStringLiteral("正在读取…"));
    m_service->refresh();
}
void OpenListWindow::setListingEntries(const QList<OpenList::Entry> &entries) {
    ++m_listingRevision;
    m_entries = entries;
    m_entryPaths.clear();
    for (const auto &entry : std::as_const(m_entries)) m_entryPaths.insert(entry.remotePath);
    rebuildEntryIndexes();
    rebuildSelectionSummary();
}
void OpenListWindow::rebuildEntryIndexes() {
    m_entryIndex.clear();
    m_childrenByParent.clear();
    m_entryIndex.reserve(m_entries.size());
    for (int index = 0; index < m_entries.size(); ++index) {
        const auto &entry = m_entries.at(index);
        // 展示层保留重复路径的原始条目；索引只记录首个，用于选中项定位。
        if (!m_entryIndex.contains(entry.remotePath)) m_entryIndex.insert(entry.remotePath, index);
        m_childrenByParent[relativeParent(entry.relativePath)].append(index);
    }
}
bool OpenListWindow::appendListingEntries(const QList<OpenList::Entry> &entries) {
    bool changed = false;
    bool selectedPathArrived = false;
    for (const auto &entry : entries) {
        if (m_entryPaths.contains(entry.remotePath)) continue;
        m_entryPaths.insert(entry.remotePath);
        const int index = m_entries.size();
        m_entries.append(entry);
        m_entryIndex.insert(entry.remotePath, index);
        m_childrenByParent[relativeParent(entry.relativePath)].append(index);
        selectedPathArrived |= m_selectedPaths.contains(entry.remotePath);
        changed = true;
    }
    if (changed) ++m_listingRevision;
    // A partial refresh may temporarily omit selected paths. Restore their
    // original selection order only when one of those paths arrives again.
    if (selectedPathArrived) rebuildSelectionSummary();
    return changed;
}
void OpenListWindow::pruneSelection() {
    QSet<QString> kept;
    for (const auto &path : m_selectedPaths) {
        const int index = m_entryIndex.value(path, -1);
        if (index >= 0) kept.insert(path);
    }
    m_selectedPaths = kept;
    QList<QString> order;
    for (const auto &path : m_selectionOrder) if (kept.contains(path)) order.append(path);
    m_selectionOrder = order;
    // Pruning can remove entries that contributed to the cached byte/size totals.
    // Recalibrate here rather than relying on the caller having just replaced the listing.
    rebuildSelectionSummary();
    updateCount();
}

bool OpenListWindow::canAppendQueue() const {
    return m_busy && !m_cancelled;
}

bool OpenListWindow::canBrowseFiles() const {
    return !m_busy || canAppendQueue();
}

void OpenListWindow::activate(int row) {
    if (!canBrowseFiles() || m_searchTimer->isActive() || row < 0 || row >= m_filesModel->rowCount()) return;
    const int index = m_filesModel->index(row, 0).data(OpenListFilesModel::EntryIndexRole).toInt();
    if (index < 0 || index >= m_entries.size()) return;
    const auto entry = m_entries.at(index);
    if (entry.directory) {
        m_currentDirectory = entry.relativePath; m_search->clear(); render(); return;
    }
    if (m_queuedPaths.contains(entry.remotePath)) return;
    if (startBatch({entry}, m_busy ? m_batchMode : BatchMode::Install)) {
        markDeselected(entry.remotePath);
        render(true);
    }
}
void OpenListWindow::markSelected(const QString &path) {
    if (m_queuedPaths.contains(path) || m_selectedPaths.contains(path)) return;
    m_selectedPaths.insert(path);
    m_selectionOrder.append(path);
    const int index = m_entryIndex.value(path, -1);
    if (index < 0) return;
    m_pickedPaths.append(path);
    const qint64 size = m_entries.at(index).size;
    if (size >= 0) m_selectedBytes += size;
    else ++m_selectedUnknownSizes;
}
void OpenListWindow::markDeselected(const QString &path) {
    if (!removeSelectedPath(path)) return;
    m_selectionOrder.removeAll(path);
    m_pickedPaths.removeAll(path);
}
bool OpenListWindow::removeSelectedPath(const QString &path) {
    if (!m_selectedPaths.remove(path)) return false;
    const int index = m_entryIndex.value(path, -1);
    if (index >= 0) {
        const qint64 size = m_entries.at(index).size;
        if (size >= 0) m_selectedBytes -= size;
        else --m_selectedUnknownSizes;
    }
    return true;
}
void OpenListWindow::resetSelectionState() {
    m_selectedPaths.clear();
    m_selectionOrder.clear();
    m_pickedPaths.clear();
    m_selectedBytes = 0;
    m_selectedUnknownSizes = 0;
}
void OpenListWindow::rebuildSelectionSummary() {
    m_selectedBytes = 0;
    m_selectedUnknownSizes = 0;
    m_pickedPaths.clear();
    m_pickedPaths.reserve(m_selectionOrder.size());
    // Listing replacement can change sizes or the first duplicate-path entry.
    // Selection changes otherwise update these cached contributions directly.
    for (const auto &path : std::as_const(m_selectionOrder)) {
        const int index = m_entryIndex.value(path, -1);
        if (index < 0) continue;
        m_pickedPaths.append(path);
        const qint64 size = m_entries.at(index).size;
        if (size >= 0) m_selectedBytes += size;
        else ++m_selectedUnknownSizes;
    }
}
void OpenListWindow::clearSelectionState() {
    resetSelectionState();
    m_table->clearSelection();
    updateCount();
}
void OpenListWindow::startSelection(BatchMode mode) {
    if (m_searchTimer->isActive() || (m_busy && (!canAppendQueue() || mode != m_batchMode))) return;
    QList<OpenList::Entry> selected;
    // 按勾选顺序收集，而不是按服务器列表顺序；批量下载和安装都沿用该顺序。
    for (const auto &path : m_selectionOrder) {
        const int index = m_entryIndex.value(path, -1);
        if (index >= 0 && m_selectedPaths.contains(path)) selected.append(m_entries.at(index));
    }
    if (selected.isEmpty()) log(QStringLiteral("请先选择文件或文件夹；单击单选，按住 Ctrl 点击可多选。"));
    else if (startBatch(selected, mode)) {
        resetSelectionState();
        render(true);
    }
}
bool OpenListWindow::appendInstallEntries(const QList<OpenList::Entry> &entries) {
    const qsizetype first = m_queue.size();
    for (const auto &entry : entries) {
        if (entry.directory) {
            log(QStringLiteral("文件夹仅支持传输；安装请进入文件夹后选择文件：%1").arg(entry.name));
            continue;
        }
        const QString extension = QFileInfo(entry.name).suffix().toLower();
        if (extension != "apk" && extension != "zip" && extension != "sh") {
            log(QStringLiteral("已跳过不支持安装或执行的文件：%1；可使用“传输到手机”或“传输到桌面”。").arg(entry.name));
            continue;
        }
        if (m_queuedPaths.contains(entry.remotePath)) {
            log(QStringLiteral("本次安装队列已有该文件：%1").arg(entry.name));
            continue;
        }
        m_queuedPaths.insert(entry.remotePath);
        m_queue.append(entry);
    }
    return first != m_queue.size();
}

bool OpenListWindow::appendTransferEntries(const QList<OpenList::Entry> &entries, BatchMode mode) {
    const bool phone = mode == BatchMode::PhoneTransfer;
    const auto reject = [this](const QString &message) {
        log(message);
        m_status->setText(message);
        return false;
    };
    const bool folders = std::any_of(entries.cbegin(), entries.cend(), [](const OpenList::Entry &entry) { return entry.directory; });
    if (folders && (!m_listingComplete || m_service->listingInProgress()))
        return reject(QStringLiteral("目录列表尚未完整加载，请等待加载完成；读取失败时请刷新后再传输文件夹。"));
    QSet<QString> selectedFolders;
    for (const auto &entry : entries) if (entry.directory) selectedFolders.insert(entry.remotePath);
    const auto coveredByFolder = [&selectedFolders](const OpenList::Entry &entry) {
        QString parent = relativeParent(entry.remotePath);
        while (!parent.isEmpty()) {
            if (selectedFolders.contains(parent)) return true;
            parent = relativeParent(parent);
        }
        return false;
    };
    QList<OpenList::Entry> roots;
    QSet<QString> sourceFileNames;
    for (const auto &entry : entries) {
        if (m_queuedPaths.contains(entry.remotePath) || coveredByFolder(entry)) continue;
        roots.append(entry);
        if (entry.directory) continue;
        const auto key = entry.name.toCaseFolded();
        if (!phone && m_transferRootNames.value(key))
            return reject(QStringLiteral("文件名与队列中已有的目标文件夹冲突：%1").arg(entry.name));
        sourceFileNames.insert(key);
    }

    // Validate the entire addition before changing any active transfers.
    QList<OpenList::Entry> added;
    QSet<QString> paths;
    QHash<QString, QString> transferPaths;
    QSet<QString> targets;
    QHash<QString, bool> rootNames;
    const auto expand = [&](const auto &self, const OpenList::Entry &entry, const QString &target) -> bool {
        if (m_queuedPaths.contains(entry.remotePath))
            return reject(QStringLiteral("所选文件夹包含已入队的资源，无法追加完整目录：%1").arg(entry.name));
        if (paths.contains(entry.remotePath)) return true;
        if (!target.isEmpty()) {
            const QString key = target.toCaseFolded();
            if (!OpenList::safeRelativePath(target) || targets.contains(key))
                return reject(QStringLiteral("所选资源包含不安全或大小写冲突的目标路径：%1").arg(target));
            targets.insert(key);
            transferPaths.insert(entry.remotePath, target);
        }
        paths.insert(entry.remotePath);
        added.append(entry);
        if (entry.directory) {
            for (int index : m_childrenByParent.value(entry.relativePath)) {
                const auto &child = m_entries.at(index);
                if (!self(self, child, target + '/' + child.name)) return false;
            }
        }
        return true;
    };
    for (const auto &entry : roots) {
        if (paths.contains(entry.remotePath)) continue;
        QString target;
        if (entry.directory || phone) {
            target = entry.name;
            if (!OpenList::safeComponent(target))
                return reject(QStringLiteral("目标名称不安全，无法传输：%1").arg(target));
            const auto occupied = [&](const QString &name) {
                const auto key = name.toCaseFolded();
                return rootNames.contains(key) || m_transferRootNames.contains(key);
            };
            if (occupied(target) || (entry.directory && sourceFileNames.contains(target.toCaseFolded()))) {
                const QFileInfo fileName(entry.name);
                const QString suffix = fileName.suffix();
                const bool keepExtension = !entry.directory && !suffix.isEmpty() && suffix.size() < 180;
                const QString extension = keepExtension ? '.' + suffix : QString();
                const QString stem = keepExtension ? fileName.completeBaseName() : entry.name;
                for (int number = 2; ; ++number) {
                    const QString label = QStringLiteral(" (%1)").arg(number);
                    target = stem.left(200 - label.size() - extension.size()) + label + extension;
                    if (!occupied(target) && !sourceFileNames.contains(target.toCaseFolded())) break;
                }
            }
        }
        rootNames.insert((target.isEmpty() ? entry.name : target).toCaseFolded(), entry.directory);
        if (!expand(expand, entry, target)) return false;
    }
    if (added.isEmpty()) return false;
    if (!m_busy && !phone && !OpenList::safeDirectory(m_desktopDirectory, true))
        return reject(QStringLiteral("电脑桌面目录不可用，未开始传输。"));
    m_queue.append(std::move(added));
    m_queuedPaths.unite(paths);
    m_transferPaths.insert(transferPaths);
    m_transferRootNames.insert(rootNames);
    return true;
}
bool OpenListWindow::startBatch(const QList<OpenList::Entry> &entries, BatchMode mode) {
    if (entries.isEmpty() || DeviceOperationLease::applicationShuttingDown()) return false;
    if (m_busy && (!canAppendQueue() || mode != m_batchMode)) return false;
    const qsizetype first = m_queue.size();
    if (!(mode == BatchMode::Install ? appendInstallEntries(entries) : appendTransferEntries(entries, mode))) return false;
    m_filesModel->appendQueuedFiles(m_queue, first, mode != BatchMode::Install);
    if (m_busy) {
        m_downloadResults.resize(m_queue.size());
        m_queueModel->appendEntries(m_queue, first);
        updateQueueVisibility();
        if (m_installingBatch && m_installer->busy())
            m_runStatsRight->setText(QStringLiteral("第 %1/%2 个").arg(m_installIndex).arg(m_queue.size()));
        log((mode == BatchMode::Install ? QStringLiteral("已添加 %1 项到安装队列。")
                                        : QStringLiteral("已添加 %1 项到传输队列。")).arg(m_queue.size() - first));
        scheduleBatch();
        return true;
    }
    resetBatchProgress(mode);
    setBusy(true);
    m_cancel->setEnabled(true);
    m_progress->setRange(0,100); m_progress->setValue(0);
    m_runTile->setPixmap(typeTilePixmap(m_queue.first(),35));
    m_runFileName->setText(QStringLiteral("准备中"));
    if (mode == BatchMode::DesktopTransfer) {
        m_runFileSub->setText(QStringLiteral("正在下载到电脑桌面…"));
        m_status->setText(QStringLiteral("正在准备下载到电脑桌面…（共 %1 项）").arg(m_queue.size()));
        m_cancelNote->setText(QStringLiteral("取消后，已下载完成的文件会保留在电脑桌面"));
        scheduleBatch();
    } else {
        m_runFileSub->setText(QStringLiteral("正在检测已授权手机…"));
        m_status->setText(QStringLiteral("正在检测已授权手机…（共 %1 项）").arg(m_queue.size()));
        m_cancelNote->setText(QStringLiteral("取消后，已下载完成的文件会保留在本地「软件」目录"));
        m_installer->inspectDevices();
    }
    return true;
}

void OpenListWindow::resetBatchProgress(BatchMode mode) {
    m_batchMode = mode;
    m_downloadResults.resize(m_queue.size());
    m_initialQueueSize = m_initialDownloadsRemaining = m_queue.size();
    m_serial.clear(); m_queueIndex = 0; m_installIndex = 0;
    m_processedDownloads = 0;
    m_usedLocalFiles.clear();
    m_succeeded = 0; m_failed = 0; m_installingBatch = false; m_cancelled = false;
}

void OpenListWindow::finishMtTask(const QString &message, bool ok) {
    QString result = message;
    const qsizetype kept = result.indexOf(QStringLiteral(" 安装包已保留："));
    if (ok && kept >= 0) result.truncate(kept);
    if (!ok && !m_mtFile.isEmpty() && !result.contains(m_mtFile))
        result += QStringLiteral(" 安装包保留在：%1").arg(m_mtFile);
    const bool noDevice = !m_mtFile.isEmpty() && m_serial.isEmpty();
    m_mtTask = false;
    m_mtFile.clear();
    if (m_queue.isEmpty() || noDevice) {
        const auto queued = noDevice ? m_queue : QList<OpenList::Entry>();
        if (!queued.isEmpty())
            result += QStringLiteral(" 队列中的文件已保留在选中列表。");
        finish(result, ok);
        if (!queued.isEmpty()) {
            for (const auto &entry : queued) markSelected(entry.remotePath);
            render(true);
        }
        return;
    }

    log(result);
    if (ok) ++m_succeeded; else ++m_failed;
    clearRunProgress();
    if (m_serial.isEmpty()) {
        m_runFileName->setText(QStringLiteral("准备中"));
        m_runFileSub->setText(QStringLiteral("正在检测已授权手机…"));
        m_status->setText(QStringLiteral("正在检测手机，准备继续处理安装队列…"));
        m_installer->inspectDevices();
    } else {
        scheduleBatch();
    }
}

void OpenListWindow::scheduleBatch() {
    if (!m_batchTimer->isActive()) m_batchTimer->start(0);
}
void OpenListWindow::advanceBatch() {
    if (DeviceOperationLease::applicationShuttingDown()) return;
    if (!m_busy) return;
    if (m_cancelled) {
        if (m_installer->busy() || m_activeDownloads != 0) return;
        for (const auto &result : std::as_const(m_downloadResults))
            if (!result.file.isEmpty()) log(QStringLiteral("已取消，下载文件保留在：%1").arg(result.file));
        finish(QStringLiteral("批量任务已取消；已完成的下载保留。"),false); return;
    }
    if (m_batchMode != BatchMode::DesktopTransfer && m_serial.isEmpty()) return;
    pumpDownloads();
    rebuildQueue();
    // MT uses the same installer and keeps priority while the queue downloads in the background.
    if (m_mtTask) return;
    if (!m_installingBatch) {
        // Finish the initial downloads before installing. Later additions can download during installation.
        const bool pending = m_batchMode == BatchMode::DesktopTransfer ? m_processedDownloads < m_queue.size()
                                                                      : m_initialDownloadsRemaining > 0;
        if (pending) {
            if (m_queue.size() > 1) updateBatchProgress();
            return;
        }
        clearRunProgress();
        m_installingBatch = true;
        m_cancel->setEnabled(false);
    }
    if (m_batchMode == BatchMode::DesktopTransfer) {
        m_succeeded = m_processedDownloads - m_failed;
        const QString summary = m_failed == 0
            ? QStringLiteral("已传输 %1 项到电脑桌面。").arg(m_succeeded)
            : QStringLiteral("已传输 %1 项到电脑桌面，失败 %2 项。").arg(m_succeeded).arg(m_failed);
        finish(summary, m_failed == 0);
        return;
    }
    if (!m_installer->busy()) advanceInstall();
}
void OpenListWindow::pumpDownloads() {
    // Yield between chunks when a large batch contains mostly local files or directories.
    constexpr int maxStartsPerTick = 32;
    for (int n = 0; n < maxStartsPerTick && m_queueIndex < m_queue.size(); ++n) {
        auto slot = std::find_if(m_downloadSlots.begin(), m_downloadSlots.end(),
                                 [](const DownloadSlot &candidate) { return candidate.index < 0; });
        if (slot == m_downloadSlots.end()) return;
        startDownload(m_queueIndex++, *slot);
    }
    if (m_queueIndex < m_queue.size() && m_activeDownloads < MaxBatchDownloads) scheduleBatch();
}
void OpenListWindow::startDownload(int index, DownloadSlot &slot) {
    const auto &entry = m_queue[index];
    const bool desktop = m_batchMode == BatchMode::DesktopTransfer;
    const QString transferPath = m_transferPaths.value(entry.remotePath);
    if (!transferPath.isEmpty() && !OpenList::safeRelativePath(transferPath)) {
        settleDownload(index, {}, QStringLiteral("目标相对路径不安全，已跳过：%1").arg(transferPath));
        return;
    }
    if (entry.directory) {
        const bool ok = !desktop || OpenList::safeDirectory(QDir(m_desktopDirectory).filePath(transferPath), true);
        settleDownload(index, {}, ok ? QString() : QStringLiteral("桌面文件夹创建失败：%1").arg(transferPath));
        return;
    }
    const QString targetDirectory = !desktop ? QString() : transferPath.isEmpty() ? m_desktopDirectory
        : QDir(m_desktopDirectory).filePath(relativeParent(transferPath));
    const QString existing = m_service->existingLocalFile(entry, targetDirectory);
    if (!existing.isEmpty() && !m_usedLocalFiles.contains(localPathKey(existing))) {
        settleDownload(index, existing);
        log(QStringLiteral("本地已存在，直接使用：%1").arg(entry.name));
        return;
    }
    if (!slot.service) {
        slot.service = m_service->createDownloadWorker(this);
        connectDownloadSlot(slot);
    }
    slot.index = index;
    slot.fraction = slot.speed = 0;
    ++m_activeDownloads;
    m_downloadResults[index].status = QueueStatus::Active;
    m_changedQueueRows.insert(index);
    const bool single = !m_mtTask && m_queue.size() == 1;
    if (single) {
        m_runFileName->setText(entry.name);
        m_runFileSub->setText(desktop ? QStringLiteral("下载到电脑桌面") : QStringLiteral("云端下载"));
        m_status->setText(QStringLiteral("正在准备下载：%1").arg(entry.name));
    }
    // Multiple files already use parallel connections; only single-file tasks use ranged segments.
    if (!slot.service->download(entry, targetDirectory, single) && slot.index >= 0)
        finishDownload(slot, {}, QStringLiteral("无法开始下载。"));
}
void OpenListWindow::connectDownloadSlot(DownloadSlot &slot) {
    connect(slot.service, &OpenListService::progress, this, [this, &slot](qint64 received, qint64 total, double speed) {
        if (slot.index < 0 || m_cancelled) return;
        slot.fraction = total > 0 ? qBound(0.0, double(received) / double(total), 1.0) : 0.0;
        slot.speed = speed;
        if (m_mtTask || (m_installingBatch && m_installer->busy())) return;
        if (m_queue.size() == 1) {
            updateRunProgress(received, total, speed, QStringLiteral("正在下载：%1").arg(m_queue[slot.index].name));
        } else {
            if (!m_progressTimer->isActive()) m_progressTimer->start();
        }
    });
    connect(slot.service, &OpenListService::log, this, [this, &slot](const QString &message) {
        if (slot.index >= 0) log(QStringLiteral("%1：%2").arg(m_queue[slot.index].name, message));
    });
    connect(slot.service, &OpenListService::ready, this, [this, &slot](const OpenList::Entry &, const QString &file) {
        finishDownload(slot, file);
    });
    connect(slot.service, &OpenListService::failed, this, [this, &slot](const QString &error) {
        finishDownload(slot, {}, error);
    });
}
void OpenListWindow::settleDownload(int index, const QString &file, const QString &error) {
    m_changedQueueRows.insert(index);
    ++m_processedDownloads;
    if (index < m_initialQueueSize) --m_initialDownloadsRemaining;
    if (error.isEmpty()) {
        m_downloadResults[index] = {m_batchMode == BatchMode::DesktopTransfer ? QueueStatus::Done : QueueStatus::Downloaded, file};
        if (!file.isEmpty()) m_usedLocalFiles.insert(localPathKey(file));
    } else {
        m_downloadResults[index].status = QueueStatus::Failed;
        if (!m_cancelled) ++m_failed;
        log(QStringLiteral("%1：%2").arg(m_queue[index].name, error));
    }
}
void OpenListWindow::finishDownload(DownloadSlot &slot, const QString &file, const QString &error) {
    const int index = std::exchange(slot.index, -1);
    if (index < 0) return;
    --m_activeDownloads;
    settleDownload(index, file, error);
    if (error.isEmpty()) {
        if (m_batchMode == BatchMode::DesktopTransfer)
            log(QStringLiteral("已传输到电脑桌面：%1").arg(QFileInfo(file).fileName()));
        else
            log(QStringLiteral("下载完成（%1/%2）：%3").arg(index + 1).arg(m_queue.size()).arg(m_queue[index].name));
    }
    scheduleBatch();
}
void OpenListWindow::advanceInstall() {
    const bool phone = m_batchMode == BatchMode::PhoneTransfer;
    while (m_installIndex < m_queue.size()) {
        const auto status = m_downloadResults.at(m_installIndex).status;
        if (status == QueueStatus::Pending || status == QueueStatus::Active) {
            updateBatchProgress();
            return;
        }
        const int index = m_installIndex++;
        if (status == QueueStatus::Failed) continue;
        const auto &entry = m_queue[index];
        const QString file = m_downloadResults[index].file;
        const auto active = phone ? QueueStatus::Transferring : QueueStatus::Installing;
        m_downloadResults[index].status = active;
        m_queueModel->setStatus(index, active);
        m_filesModel->setQueueStatus(entry.remotePath, active);
        clearRunProgress();
        m_progress->setRange(0,0);
        m_runTile->setPixmap(typeTilePixmap(entry,35));
        m_runFileName->setText(entry.name);
        m_runFileSub->setText(QStringLiteral("目标手机 %1").arg(m_serial));
        m_runPercent->setText(QStringLiteral("…"));
        const bool script = QFileInfo(file).suffix().compare("sh",Qt::CaseInsensitive) == 0;
        m_runStatsLeft->setText(phone ? QStringLiteral("传输中") : script ? QStringLiteral("执行脚本中") : QStringLiteral("安装中"));
        m_runStatsRight->setText(QStringLiteral("第 %1/%2 个").arg(m_installIndex).arg(m_queue.size()));
        m_status->setText((phone ? QStringLiteral("正在传输（%1/%2）：%3；目标手机：%4") : (script ? QStringLiteral("正在执行脚本（%1/%2）：%3；目标手机：%4") : QStringLiteral("正在安装（%1/%2）：%3；目标手机：%4")))
            .arg(m_installIndex).arg(m_queue.size()).arg(entry.name,m_serial));
        if (phone && entry.directory) m_installer->transferDirectory(m_transferPaths.value(entry.remotePath),m_serial);
        else if (phone) m_installer->transfer(file,m_serial,m_transferPaths.value(entry.remotePath));
        else m_installer->install(file,m_serial);
        return;
    }
    QString summary = QStringLiteral("批量任务完成：成功 %1，失败 %2，共 %3 项。")
        .arg(m_succeeded).arg(m_failed).arg(m_succeeded + m_failed);
    finish(summary,m_failed == 0);
}
void OpenListWindow::setBusy(bool busy) {
    clearRunProgress();
    m_busy = busy;
    m_refresh->setEnabled(!busy && m_pending == 0);
    m_installMt->setEnabled(!busy);
    m_addToQueue->setText(m_batchMode == BatchMode::Install ? QStringLiteral("添加到安装队列")
                                                         : QStringLiteral("添加到传输队列"));
    m_addToQueue->setVisible(canAppendQueue());
    updateFilesEnabled();
    m_cancel->setEnabled(false);
    if (busy) {
        stylePill(m_statusPill, QStringLiteral("● 执行中"), "#B27317", "#FFF8EC", "#F8E9CE");
        m_footerDot->setStyleSheet("background:#EDA838;border-radius:3px;");
        showTaskView(TaskView::Running);
        m_runPercent->setText(QStringLiteral("…"));
        m_runStatsLeft->setText(QString()); m_runStatsRight->setText(QString());
        rebuildQueue(true);
    } else {
        stylePill(m_statusPill, QStringLiteral("● 就绪"), "#3D9666", "#EFFAF4", "#DCF3E6");
        m_footerDot->setStyleSheet("background:#28B770;border-radius:3px;");
        showTaskView(TaskView::Selection);
    }
}
void OpenListWindow::finish(const QString &message,bool ok) {
    const bool batch = m_installingBatch;
    const QString stats = batch ? QStringLiteral("成功 %1 · 失败 %2 · 共 %3 项").arg(m_succeeded).arg(m_failed).arg(m_succeeded + m_failed) : QString();
    m_batchTimer->stop();
    const bool hadQueuedFiles = !m_queuedPaths.isEmpty();
    m_queue.clear(); m_downloadResults.clear(); m_queuedPaths.clear(); m_transferPaths.clear();
    m_transferRootNames.clear();
    m_filesModel->clearQueueStatuses();
    m_installingBatch = false;
    setBusy(false); m_progress->setRange(0,100); m_progress->setValue(ok ? 100 : 0);
    m_batchMode = BatchMode::Install;
    if (hadQueuedFiles) render(true);
    const QString safe = OpenList::redact(message);
    m_status->setText(safe);
    m_successOrb->setPixmap(ok ? tilePixmap("check", QColor("#FFFFFF"), QColor("#22B96E"), QColor(), 52, 26)
                               : tilePixmap("x", QColor("#FFFFFF"), QColor("#DA4B4B"), QColor(), 52, 26));
    m_successTitle->setText(ok ? QStringLiteral("任务完成") : QStringLiteral("任务未完成"));
    m_successMessage->setText(safe);
    m_successStats->setText(stats);
    m_successStats->setVisible(!stats.isEmpty());
    stylePill(m_statusPill, ok ? QStringLiteral("● 已完成") : QStringLiteral("● 已停止"),
              ok ? "#2B7FCF" : "#C05555", ok ? "#F0F7FF" : "#FFF1F1", ok ? "#DCECFF" : "#F6D5D5");
    m_footerDot->setStyleSheet(QStringLiteral("background:%1;border-radius:3px;").arg(ok ? "#3D93EF" : "#DA4B4B"));
    showTaskView(TaskView::Result);
    updateDevice();
}
void OpenListWindow::log(const QString &text) {
    const LogEntry entry{ QDateTime::currentDateTime().toString("HH:mm:ss"), OpenList::redact(text), classifyLog(text) };
    if (m_logEntries.size() == LogHistoryLimit) {
        if (m_logOpen && m_pendingLogEntries < LogHistoryLimit && acceptsLog(m_logEntries.first()))
            ++m_evictedLogBlocks;
        m_logEntries.removeFirst();
    }
    m_logEntries.append(entry);
    m_logSummaryDirty = true;
    if (m_logOpen) m_pendingLogEntries = qMin(LogHistoryLimit, m_pendingLogEntries + 1);
    if (!m_logTimer->isActive()) m_logTimer->start();
}
void OpenListWindow::closeEvent(QCloseEvent *event) {
    // Openlist is a child tool window; closing it must not veto application shutdown.
    // Any active request keeps its own QObject alive until the application exits.
    QWidget::closeEvent(event);
}

void OpenListWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (event->spontaneous() || !isWindow()) return;
    QTimer::singleShot(0, this, [this] {
        if (!isWindow() || !isVisible() || isMinimized() || isMaximized()) return;
        QScreen *target = m_launcher ? m_launcher->screen() : screen();
        if (!target) return;
        QRect frame = frameGeometry(); frame.moveCenter(target->availableGeometry().center());
        move(frame.topLeft());
    });
}






void OpenListWindow::scheduleSelectionUpdate() {
    if (!m_selectionTimer->isActive()) m_selectionTimer->start(0);
}




void OpenListWindow::updateRunProgress(qint64 received, qint64 total, double speed, const QString &footer) {
    m_pendingProgress.received = received;
    m_pendingProgress.total = total;
    m_pendingProgress.speed = speed;
    m_pendingProgress.footer = footer;
    m_hasPendingProgress = true;
    if (!m_progressTimer->isActive()) m_progressTimer->start();
}

void OpenListWindow::clearRunProgress() {
    m_progressTimer->stop();
    m_hasPendingProgress = false;
}
