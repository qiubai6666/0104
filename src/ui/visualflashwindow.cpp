#include "visualflashwindow.h"

#include "devicemanager.h"
#include "elidedlabel.h"
#include "partitiontablemodel.h"
#include "visualflashservice.h"
#include "windowbackdrop.h"
#include "contrastprogressbar.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableView>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QString modeText(DeviceManager::DeviceMode mode)
{
    switch (mode) {
    case DeviceManager::ADB:      return QStringLiteral("ADB");
    case DeviceManager::Fastboot: return QStringLiteral("Fastboot");
    case DeviceManager::None:     break;
    }
    return QStringLiteral("未连接");
}

QString modeBadgeStyle(DeviceManager::DeviceMode mode)
{
    const QString color = mode == DeviceManager::ADB       ? QStringLiteral("#2F80ED")
                          : mode == DeviceManager::Fastboot ? QStringLiteral("#8B5CF6")
                                                            : QStringLiteral("#94A3B8");
    return QStringLiteral("QLabel { color:%1; border:1px solid %1; border-radius:9px;"
                          " padding:1px 8px; font-size:11px; font-weight:600; }")
        .arg(color);
}

QColor logColor(const QString &text)
{
    if (text.contains(QStringLiteral("失败")) || text.contains(QStringLiteral("错误")) ||
        text.contains(QStringLiteral("Error")) || text.contains(QStringLiteral("超时")))
        return QColor(QStringLiteral("#D64545"));
    if (text.contains(QStringLiteral("完成")) || text.contains(QStringLiteral("成功")) ||
        text.contains(QStringLiteral("已获得")))
        return QColor(QStringLiteral("#1C9D5B"));
    if (text.startsWith(QStringLiteral("提示")) || text.startsWith(QStringLiteral("警告")) ||
        text.contains(QStringLiteral("请")))
        return QColor(QStringLiteral("#B45309"));
    return QColor(QStringLiteral("#475569"));
}

QString shortList(const QVector<VisualFlash::PartitionEntry> &items, int limit = 12)
{
    QStringList parts;
    for (int i = 0; i < items.size() && i < limit; ++i) {
        const VisualFlash::PartitionEntry &item = items.at(i);
        const QString image = item.imagePath.isEmpty()
                                  ? QString()
                                  : QStringLiteral(" ← %1").arg(QFileInfo(item.imagePath).fileName());
        parts << QStringLiteral("· %1（%2）%3")
                     .arg(item.name, VisualFlash::formatBytes(item.bytes), image);
    }
    if (items.size() > limit)
        parts << QStringLiteral("… 另有 %1 个分区").arg(items.size() - limit);
    return parts.join(QLatin1Char('\n'));
}

}  // namespace

VisualFlashWindow::VisualFlashWindow(QWidget *launcher)
    : QWidget(nullptr), m_launcher(launcher)
{
    // 独立任务栏入口：不挂到常驻置顶菜单的原生父链上。
    setWindowFlags(Qt::Window);
    if (launcher) connect(launcher, &QObject::destroyed, this, &QObject::deleteLater);
    setWindowTitle(QStringLiteral("秋白工作室 · 可视刷写"));
    setObjectName(QStringLiteral("VisualFlashView"));
    const QSize initialSize(qRound(866 * 0.9), qRound(729 * 0.9));
    setMinimumSize(initialSize);
    resize(initialSize);
    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(12);
    setFont(font);

    m_service = new VisualFlashService(this);
    m_model = new PartitionTableModel(this);
    m_proxy = new PartitionFilterProxy(this);
    m_proxy->setSourceModel(m_model);

    setupUi();
    // RepairWindow 只监控 ADB；本窗口需要看到 Fastboot 与 FastbootD。
    DeviceManager::instance()->ensureMonitoring();
    updateDeviceCard();
    updateSummary();
    updateActions();

    connect(m_service, &VisualFlashService::log, this, &VisualFlashWindow::appendLog);
    connect(m_service, &VisualFlashService::tableReady, this, &VisualFlashWindow::applyTable);
    connect(m_service, &VisualFlashService::itemStarted, this, &VisualFlashWindow::beginStep);
    connect(m_service, &VisualFlashService::itemFinished, this,
            [this](const QString &partition, bool success, const QString &detail) {
        const bool skipped = detail == QStringLiteral("已跳过");
        endStep(partition, success, detail);
        m_model->setStatus(partition,
                           skipped ? VisualFlash::RowStatus::Skipped
                                   : success ? VisualFlash::RowStatus::Ok
                                             : VisualFlash::RowStatus::Failed,
                           detail);
        updateActions();
    });
    connect(m_service, &VisualFlashService::progressChanged, this, [this](int percent) {
        if (percent < 0) {
            m_progress->setRange(0, 0);
            m_progress->setFormat(QStringLiteral("处理中（无法估算进度）"));
            return;
        }
        m_progress->setRange(0, 100);
        m_progress->setValue(percent);
        m_progress->setFormat(QStringLiteral("%p%"));
    });
    connect(m_service, &VisualFlashService::progressInfoChanged, m_progressInfo,
            &QLabel::setText);
    connect(m_service, &VisualFlashService::finished, this,
            &VisualFlashWindow::onServiceFinished);

    connect(DeviceManager::instance(), &DeviceManager::deviceModeChanged, this,
            [this](DeviceManager::DeviceMode mode) {
        updateDeviceCard();
        if (m_service->isBusy()) return;
        const bool wasAdb = m_snapshot.mode == QStringLiteral("ADB");
        if (!m_snapshot.partitions.isEmpty() && wasAdb != (mode == DeviceManager::ADB))
            resetTable(QStringLiteral("设备模式已变化，分区表已清空，请重新读取。"));
        updateActions();
    });
    connect(DeviceManager::instance(), &DeviceManager::deviceListChanged, this,
            [this] { updateDeviceCard(); });
    connect(DeviceManager::instance(), &DeviceManager::deviceSelectionChanged, this,
            [this](const QString &serial) {
        updateDeviceCard();
        if (!m_service->isBusy() && !m_snapshot.serial.isEmpty() &&
            serial != m_snapshot.serial)
            resetTable(QStringLiteral("目标设备已切换，分区表已清空，请重新读取。"));
    });
}

VisualFlashWindow::~VisualFlashWindow()
{
    DeviceManager::instance()->releaseFullModeMonitoring();
}

bool VisualFlashWindow::isBusy() const
{
    return m_service && m_service->isBusy();
}

void VisualFlashWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(8);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("DeviceCard"));
    auto *cardLayout = new QHBoxLayout(card);
    cardLayout->setContentsMargins(14, 10, 14, 10);
    cardLayout->setSpacing(10);
    m_modeBadge = new QLabel(QStringLiteral("未连接"), card);
    m_deviceName = new ElidedLabel(card);
    m_deviceName->setStyleSheet(QStringLiteral("font-size:13px; font-weight:600; color:#263142;"));
    m_slotLabel = new QLabel(card);
    m_unlockLabel = new QLabel(card);
    m_refresh = new QPushButton(QStringLiteral("刷新设备"), card);
    m_refresh->setObjectName(QStringLiteral("VisualFlashRefreshButton"));
    m_reload = new QPushButton(QStringLiteral("读取分区表"), card);
    m_reload->setObjectName(QStringLiteral("VisualFlashReadTableButton"));
    m_reload->setProperty("tone", QStringLiteral("primary"));
    cardLayout->addWidget(m_modeBadge);
    cardLayout->addWidget(m_deviceName, 1);
    cardLayout->addWidget(m_slotLabel);
    cardLayout->addWidget(m_unlockLabel);
    cardLayout->addWidget(m_refresh);
    cardLayout->addWidget(m_reload);
    root->addWidget(card);

    auto *toolRow = new QHBoxLayout;
    toolRow->setSpacing(8);
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("VisualFlashSearchEdit"));
    m_search->setPlaceholderText(QStringLiteral("搜索分区名称或镜像"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(150);
    m_summary = new ElidedLabel(this);
    m_summary->setObjectName(QStringLiteral("VisualFlashSummaryLabel"));
    m_summary->setStyleSheet(QStringLiteral("color:#526579;"));
    m_summary->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_summary->setFixedHeight(24);
    m_summary->setProperty("chipBackground", QColor(255, 255, 255, 184));
    m_protect = new QCheckBox(QStringLiteral("保护分区"), this);
    m_protect->setObjectName(QStringLiteral("VisualFlashProtectCheckBox"));
    m_protect->setChecked(true);
    m_selectAll = new QPushButton(QStringLiteral("全选"), this);
    m_selectAll->setObjectName(QStringLiteral("VisualFlashSelectAllButton"));
    m_clearSelection = new QPushButton(QStringLiteral("清空选择"), this);
    m_clearSelection->setObjectName(QStringLiteral("VisualFlashClearSelectionButton"));
    toolRow->addWidget(m_search);
    toolRow->addWidget(m_summary, 0, Qt::AlignVCenter);
    toolRow->addStretch();
    toolRow->addWidget(m_protect);
    toolRow->addWidget(m_selectAll);
    toolRow->addWidget(m_clearSelection);
    root->addLayout(toolRow);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    // 表格外观由外层卡片承担：给 QTableView 写 background 的样式表会覆盖
    // 勾选态 indicator，导致勾选后只显示一块空白。
    auto *tableCard = new QFrame(splitter);
    tableCard->setObjectName(QStringLiteral("TableCard"));
    auto *tableLayout = new QVBoxLayout(tableCard);
    tableLayout->setContentsMargins(1, 1, 1, 1);
    tableLayout->setSpacing(0);
    m_table = new QTableView(tableCard);
    m_table->setFrameShape(QFrame::NoFrame);
    tableLayout->addWidget(m_table);
    m_table->setObjectName(QStringLiteral("VisualFlashPartitionTable"));
    m_table->setModel(m_proxy);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    QPalette tablePalette = m_table->palette();
    tablePalette.setColor(QPalette::Base, QColor(255, 255, 255, 242));
    tablePalette.setColor(QPalette::AlternateBase, QColor(250, 251, 253, 235));
    tablePalette.setColor(QPalette::Highlight, QColor(232, 241, 253, 220));
    tablePalette.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#22364a")));
    // 表格底色被固定为白色，文字色必须一起固定，否则深色主题下会白底白字。
    tablePalette.setColor(QPalette::Text, QColor(QStringLiteral("#334155")));
    tablePalette.setColor(QPalette::Disabled, QPalette::Text,
                          QColor(QStringLiteral("#9AA5B1")));
    m_table->setPalette(tablePalette);
    m_table->setSortingEnabled(true);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(28);
    m_table->horizontalHeader()->setHighlightSections(false);
    // 表头固定高度并允许尾部省略，列宽不足时显示「本地镜…」而不是半个字。
    m_table->horizontalHeader()->setFixedHeight(32);
    m_table->horizontalHeader()->setMinimumSectionSize(36);
    m_table->horizontalHeader()->setTextElideMode(Qt::ElideRight);
    // 排序仍可点击表头触发，但不画排序箭头：默认样式会把箭头挤到表头边框外。
    m_table->horizontalHeader()->setSortIndicatorShown(false);
    // 固定列合计约 392px，剩余宽度留给「本地镜像」，避免把最后两列挤出视口。
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::SelectColumn,
                                                      QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(PartitionTableModel::SelectColumn, 40);
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::NameColumn,
                                                      QHeaderView::Interactive);
    m_table->horizontalHeader()->resizeSection(PartitionTableModel::NameColumn, 116);
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::SizeColumn,
                                                      QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(PartitionTableModel::SizeColumn, 80);
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::TypeColumn,
                                                      QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(PartitionTableModel::TypeColumn, 54);
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::SlotColumn,
                                                      QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(PartitionTableModel::SlotColumn, 42);
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::ImageColumn,
                                                      QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(PartitionTableModel::StatusColumn,
                                                      QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(PartitionTableModel::StatusColumn, 64);
    m_table->sortByColumn(PartitionTableModel::NameColumn, Qt::AscendingOrder);

    auto *logPanel = new QFrame(splitter);
    logPanel->setObjectName(QStringLiteral("VisualFlashLogCard"));
    logPanel->setMinimumWidth(200);
    auto *logLayout = new QVBoxLayout(logPanel);
    logLayout->setContentsMargins(8, 8, 8, 8);
    logLayout->setSpacing(6);
    auto *logTitle = new QLabel(QStringLiteral("执行日志"), logPanel);
    logTitle->setStyleSheet(QStringLiteral("color:#647585; font-size:11px;"));
    m_log = new QPlainTextEdit(logPanel);
    m_log->setObjectName(QStringLiteral("VisualFlashLogTextBox"));
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(4000);
    QFont mono(QStringLiteral("Cascadia Mono"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPixelSize(11);
    m_log->setFont(mono);
    logLayout->addWidget(logTitle);
    logLayout->addWidget(m_log, 1);
    splitter->addWidget(tableCard);
    splitter->addWidget(logPanel);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({540, 240});
    root->addWidget(splitter, 1);

    m_warning = new QLabel(this);
    m_warning->setObjectName(QStringLiteral("VisualFlashWarningLabel"));
    m_warning->setWordWrap(true);
    m_warning->setStyleSheet(QStringLiteral(
        "color:#B45309; font-size:11px; background:#FEF6E7; border:1px solid #F5D9A8;"
        " border-radius:6px; padding:6px 9px;"));
    m_warning->hide();
    root->addWidget(m_warning);

    auto *progressRow = new QHBoxLayout;
    progressRow->setSpacing(8);
    m_progress = new ContrastProgressBar(this);
    m_progress->setObjectName(QStringLiteral("VisualFlashProgressBar"));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFormat(QStringLiteral("准备就绪"));
    m_progressInfo = new QLabel(QStringLiteral("Time:0s"), this);
    m_progressInfo->setMinimumWidth(120);
    m_progressInfo->setFixedHeight(20);
    m_progressInfo->setStyleSheet(QStringLiteral("color:#526579;background:rgba(255,255,255,0.72);border-radius:5px;padding:1px 7px;"));
    progressRow->addWidget(m_progress, 1);
    progressRow->addWidget(m_progressInfo);
    root->addLayout(progressRow);

    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(8);
    m_write = new QPushButton(QStringLiteral("写入所选"), this);
    m_write->setObjectName(QStringLiteral("VisualFlashWriteButton"));
    m_write->setProperty("tone", QStringLiteral("primary"));
    m_erase = new QPushButton(QStringLiteral("擦除所选"), this);
    m_erase->setObjectName(QStringLiteral("VisualFlashEraseButton"));
    m_erase->setProperty("tone", QStringLiteral("danger"));
    m_readback = new QPushButton(QStringLiteral("回读所选"), this);
    m_readback->setObjectName(QStringLiteral("VisualFlashReadbackButton"));
    m_backupAll = new QPushButton(QStringLiteral("备份字库"), this);
    m_backupAll->setObjectName(QStringLiteral("VisualFlashBackupAllButton"));
    m_stop = new QPushButton(QStringLiteral("停止"), this);
    m_stop->setObjectName(QStringLiteral("VisualFlashStopButton"));
    m_status = new ElidedLabel(this);
    m_status->setObjectName(QStringLiteral("VisualFlashStatusLabel"));
    m_status->setStyleSheet(QStringLiteral("color:#526579;"));
    m_status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_status->setFixedHeight(24);
    m_status->setProperty("chipBackground", QColor(255, 255, 255, 184));
    actionRow->addWidget(m_write);
    actionRow->addWidget(m_erase);
    actionRow->addWidget(m_readback);
    actionRow->addWidget(m_backupAll);
    actionRow->addWidget(m_stop);
    actionRow->addStretch();
    actionRow->addWidget(m_status, 0, Qt::AlignVCenter);
    root->addLayout(actionRow);

    setStyleSheet(QStringLiteral(R"(
        VisualFlashWindow { background:transparent; color:#334155; }
        QFrame#DeviceCard { background:rgba(255,255,255,0.8); border:1px solid rgba(226,230,237,0.85); border-radius:12px; }
        QLineEdit {
            background:rgba(255,255,255,0.9); color:#475569; border:1px solid rgba(221,226,234,0.92); border-radius:6px; padding:5px; }
        QPlainTextEdit {
            background:rgba(248,250,252,0.95); color:#475569; border:1px solid rgba(221,226,234,0.92); border-radius:6px; padding:5px; }
        QFrame#TableCard { background:rgba(255,255,255,0.93); border:1px solid rgba(217,226,236,0.85); border-radius:10px; }
        QFrame#VisualFlashLogCard { background:rgba(255,255,255,0.84); border:1px solid rgba(217,226,236,0.85); border-radius:10px; }
        QHeaderView::section {
            background:rgba(245,247,250,0.95); border:none; border-bottom:1px solid rgba(226,230,237,0.9);
            padding:2px 6px; color:#647585; font-size:11px; }
        QPushButton {
            border:1px solid #CBD7E2; border-radius:8px; padding:6px 14px;
            background:rgba(255,255,255,0.88); color:#526579; }
        QPushButton:hover { border-color:#2F80ED; color:#2F80ED; }
        QPushButton:disabled { background:rgba(231,235,241,0.75); color:#9AA9B8; border-color:rgba(226,230,237,0.85); }
        QPushButton[tone="primary"] {
            background:#2F80ED; color:white; border-color:#2F80ED; font-weight:600; }
        QPushButton[tone="primary"]:hover { background:#2A73D6; border-color:#2A73D6; }
        QPushButton[tone="primary"]:disabled { background:#B9D4F6; border-color:#B9D4F6; color:white; }
        QPushButton[tone="danger"] { color:#B42318; border-color:#F0C2BC; }
        QPushButton[tone="danger"]:hover { background:rgba(253,243,242,0.9); border-color:#D92D20; }
        QPushButton[tone="danger"]:disabled { background:rgba(231,235,241,0.75); color:#9AA9B8; border-color:rgba(226,230,237,0.85); }
        QCheckBox { spacing:6px; color:#475569; }
        QCheckBox#VisualFlashProtectCheckBox { background:rgba(255,255,255,0.72); border-radius:5px; padding:2px 6px; }
        QProgressBar {
            background:rgba(255,255,255,0.9); border:1px solid rgba(221,226,234,0.95); border-radius:6px;
            text-align:center; color:#475569; min-height:20px; }
        QProgressBar::chunk { background:#2F80ED; border-radius:5px; }
        QSplitter::handle { background:transparent; width:6px; }
    )"));

    connect(m_refresh, &QPushButton::clicked, this, [this] {
        DeviceManager::instance()->refreshDevices();
        updateDeviceCard();
        appendLog(QStringLiteral("已请求刷新设备列表。"));
    });
    connect(m_reload, &QPushButton::clicked, this, &VisualFlashWindow::readTable);
    connect(m_search, &QLineEdit::textChanged, this,
            [this](const QString &text) { m_proxy->setSearchText(text); updateActions(); });
    connect(m_protect, &QCheckBox::toggled, this, [this](bool checked) {
        if (!checked) {
            const auto reply = QMessageBox::warning(
                this, QStringLiteral("关闭保护分区"),
                QStringLiteral("关闭后 userdata、metadata、persist 与基带 NV 等分区将允许写入或擦除，"
                               "误操作可能导致无法开机或基带丢失。\n\n确定关闭保护吗？"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (reply != QMessageBox::Yes) {
                const QSignalBlocker block(m_protect);
                m_protect->setChecked(true);
                return;
            }
        }
        m_model->setProtectPartitions(checked);
        updateActions();
    });
    connect(m_selectAll, &QPushButton::clicked, this, [this] {
        setVisibleSelection(!allVisibleSelected());
        updateActions();
    });
    connect(m_clearSelection, &QPushButton::clicked, this, [this] {
        m_model->setAllSelected(false);
        updateActions();
    });
    connect(m_model, &PartitionTableModel::selectionChanged, this, [this] {
        updateSummary();
        updateActions();
    });
    connect(m_table, &QTableView::doubleClicked, this, [this](const QModelIndex &index) {
        if (m_service->isBusy() || !index.isValid()) return;
        // 双击行内任意单元格都进入镜像选择，避免用户只盯着「本地镜像」列。
        pickImage(m_proxy->mapToSource(index).row());
    });
    connect(m_write, &QPushButton::clicked, this, &VisualFlashWindow::writeSelected);
    connect(m_erase, &QPushButton::clicked, this, &VisualFlashWindow::eraseSelected);
    connect(m_readback, &QPushButton::clicked, this, &VisualFlashWindow::readbackSelected);
    connect(m_backupAll, &QPushButton::clicked, this,
            &VisualFlashWindow::backupAllPartitions);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        m_service->stop();
        m_status->setText(QStringLiteral("已请求停止…"));
    });
}

QVector<VisualFlash::PartitionEntry> VisualFlashWindow::selectedItems() const
{
    return m_model->selectedEntries();
}

bool VisualFlashWindow::allVisibleSelected() const
{
    const int rows = m_proxy->rowCount();
    if (rows <= 0) return false;
    for (int row = 0; row < rows; ++row) {
        const QVariant state =
            m_proxy->index(row, PartitionTableModel::SelectColumn).data(Qt::CheckStateRole);
        if (state.toInt() != Qt::Checked) return false;
    }
    return true;
}

void VisualFlashWindow::setVisibleSelection(bool selected)
{
    // 过滤生效时「全选」只覆盖当前可见行，避免把隐藏分区一起选中。
    for (int row = 0; row < m_proxy->rowCount(); ++row) {
        m_proxy->setData(m_proxy->index(row, PartitionTableModel::SelectColumn),
                         selected ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
    }
}

void VisualFlashWindow::updateDeviceCard()
{
    DeviceManager *manager = DeviceManager::instance();
    const DeviceManager::DeviceMode mode = manager->currentMode();
    m_modeBadge->setText(modeText(mode));
    m_modeBadge->setStyleSheet(modeBadgeStyle(mode));

    QString name = manager->deviceDisplayName();
    if (name.isEmpty()) name = m_snapshot.product;
    const QString serial = manager->deviceSerial();
    if (name.isEmpty() && serial.isEmpty())
        m_deviceName->setText(QStringLiteral("未检测到设备"));
    else
        m_deviceName->setText(serial.isEmpty() ? name
                                               : QStringLiteral("%1 · %2").arg(name, serial));
    m_deviceName->setToolTip(m_deviceName->text());
    m_slotLabel->setText(QStringLiteral("槽位 %1")
                             .arg(m_snapshot.currentSlot.isEmpty()
                                      ? QStringLiteral("-")
                                      : m_snapshot.currentSlot));
    m_unlockLabel->setText(m_snapshot.unlockKnown
                               ? (m_snapshot.unlocked ? QStringLiteral("已解锁")
                                                      : QStringLiteral("已上锁"))
                               : QStringLiteral("解锁未知"));
    m_unlockLabel->setStyleSheet(
        m_snapshot.unlockKnown && !m_snapshot.unlocked
            ? QStringLiteral("color:#B45309;")
            : QStringLiteral("color:#647585;"));
}

void VisualFlashWindow::updateSummary()
{
    m_summary->setText(QStringLiteral("已选 %1 / %2 · 已绑定镜像 %3 · %4")
                           .arg(m_model->selectedCount())
                           .arg(m_model->rowCount())
                           .arg(m_model->boundCount())
                           .arg(VisualFlash::formatBytes(m_model->selectedBytes())));
}

void VisualFlashWindow::updateActions()
{
    const bool busy = m_service->isBusy();
    const bool adb = DeviceManager::instance()->currentMode() == DeviceManager::ADB;
    const auto items = selectedItems();
    const bool hasSelection = !items.isEmpty();
    bool allBound = hasSelection;
    for (const auto &item : items)
        if (item.imagePath.isEmpty()) allBound = false;
    const bool tableAdb = m_snapshot.mode.isEmpty() ? adb : m_snapshot.mode == QStringLiteral("ADB");
    const VisualFlash::Transport transport =
        tableAdb ? VisualFlash::Transport::Adb : VisualFlash::Transport::Fastboot;
    const QString writeReason = VisualFlash::writeBlockedReason(
        items, m_protect->isChecked(), transport, VisualFlash::Operation::Write);
    const QString eraseReason = VisualFlash::writeBlockedReason(
        items, m_protect->isChecked(), transport, VisualFlash::Operation::Erase);

    m_search->setEnabled(!busy);
    m_protect->setEnabled(!busy);
    m_refresh->setEnabled(!busy);
    m_reload->setEnabled(!busy);
    m_selectAll->setEnabled(!busy && m_proxy->rowCount() > 0);
    m_clearSelection->setEnabled(!busy && m_model->selectedCount() > 0);

    // 只要勾选了分区就允许点击：缺少镜像、保护分区、模式不支持等原因
    // 都由点击后的对话框说明，避免按钮灰掉后"点了没反应"。
    m_write->setEnabled(!busy && hasSelection);
    m_erase->setEnabled(!busy && hasSelection);
    m_readback->setEnabled(!busy && hasSelection);
    m_backupAll->setEnabled(!busy && m_model->rowCount() > 0);
    m_stop->setEnabled(busy);

    m_write->setToolTip(!hasSelection ? QStringLiteral("请先勾选要写入的分区。")
                        : !allBound ? QStringLiteral("%1 个已选分区还没有镜像，点击后可直接选择。")
                                          .arg(m_model->selectedCount() - m_model->boundCount())
                        : !writeReason.isEmpty() ? writeReason
                                                 : QStringLiteral("把已绑定镜像写入所选分区。"));
    m_erase->setToolTip(
        !hasSelection ? QStringLiteral("请先勾选要擦除的分区。")
        : !eraseReason.isEmpty()
            ? eraseReason
            : VisualFlash::containsFrp(items)
                  ? QStringLiteral("擦除所选分区，不可恢复。frp 擦除会清除 FRP 锁定数据，"
                                   "需在确认框中再次确认。")
                  : QStringLiteral("擦除所选分区，不可恢复。"));
    m_readback->setToolTip(adb ? QStringLiteral("把所选分区回读为本地 .img/.bin 裸块镜像。")
                               : QStringLiteral("回读只支持开机 ADB 模式；Fastboot 没有读取分区的命令。"));
    m_backupAll->setToolTip(
        adb ? QStringLiteral("把除 userdata 外的所有分区备份到带时间戳的目录，需要 Root。")
            : QStringLiteral("备份字库需要开机 ADB 模式并已授予 Root。"));
    m_selectAll->setText(allVisibleSelected() ? QStringLiteral("取消全选")
                                              : QStringLiteral("全选"));
}

void VisualFlashWindow::readTable()
{
    if (m_service->isBusy()) return;
    QString error;
    if (!m_service->readTable(&error)) {
        appendLog(error);
        m_status->setText(error);
        m_progress->setRange(0, 100);
        m_progress->setValue(0);
        m_progress->setFormat(QStringLiteral("准备就绪"));
        return;
    }
    m_tableRead = true;
    m_status->setText(QStringLiteral("正在读取分区表…"));
    m_progress->setRange(0, 0);
    m_progress->setFormat(QStringLiteral("读取分区表中"));
    updateActions();
}

void VisualFlashWindow::autoReadTable()
{
    if (m_service->isBusy()) return;
    // 刚打开时全模式监控可能还在首次探测，多等两次再判断是否真的没有设备。
    if (DeviceManager::instance()->currentMode() != DeviceManager::None) {
        readTable();
        return;
    }
    if (++m_autoReadAttempts >= 3) {
        appendLog(QStringLiteral("提示：未检测到设备，连接后点击「读取分区表」。"));
        return;
    }
    QTimer::singleShot(600, this, &VisualFlashWindow::autoReadTable);
}

void VisualFlashWindow::applyTable(const VisualFlash::TableSnapshot &table)
{
    ++m_snapshotGeneration;
    m_snapshot = table;
    m_stepBlocks.clear();
    m_model->setEntries(table.partitions);
    m_model->setProtectPartitions(m_protect->isChecked());
    updateDeviceCard();
    updateSummary();
    updateActions();

    if (!table.warnings.isEmpty()) {
        QStringList text;
        for (const QString &warning : table.warnings) text << QStringLiteral("提示：") + warning;
        m_warning->setText(text.join(QLatin1Char('\n')));
        m_warning->setVisible(true);
        for (const QString &line : text) appendLog(line);
    } else {
        m_warning->hide();
    }
    m_status->setText(QStringLiteral("已读取 %1 个分区（%2）")
                          .arg(table.partitions.size())
                          .arg(table.mode));
}

void VisualFlashWindow::resetTable(const QString &reason)
{
    ++m_snapshotGeneration;
    m_model->clearEntries();
    m_snapshot = VisualFlash::TableSnapshot();
    m_stepBlocks.clear();
    updateSummary();
    updateActions();
    if (!reason.isEmpty()) appendLog(reason);
}

bool VisualFlashWindow::validateSnapshot(const VisualFlash::TableSnapshot &snapshot, quint64 generation)
{
    const auto manager = DeviceManager::instance();
    const bool adb = snapshot.mode == QStringLiteral("ADB");
    if (!snapshot.serial.isEmpty() && generation == m_snapshotGeneration &&
        manager->deviceSerial() == snapshot.serial &&
        manager->currentMode() == (adb ? DeviceManager::ADB : DeviceManager::Fastboot))
        return true;
    QMessageBox::warning(this, QStringLiteral("设备已变化"),
                         QStringLiteral("设备、模式或分区表已变化，已取消本次操作，请重新读取并确认。"));
    return false;
}

void VisualFlashWindow::pickImage(int sourceRow)
{
    const auto snapshot = m_snapshot;
    const auto generation = m_snapshotGeneration;
    const VisualFlash::PartitionEntry entry = m_model->entryAt(sourceRow);
    if (entry.name.isEmpty()) return;
    QString start = entry.imagePath.isEmpty() ? QString() : QFileInfo(entry.imagePath).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("为 %1 选择镜像").arg(entry.name), start,
        QStringLiteral("镜像文件 (*.img *.bin);;所有文件 (*)"));
    if (path.isEmpty()) return;
    if (!validateSnapshot(snapshot, generation)) return;
    m_model->setImage(sourceRow, path);
    updateSummary();
    updateActions();
}

bool VisualFlashWindow::confirmWrite(const QVector<VisualFlash::PartitionEntry> &items)
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("确认写入分区"));
    dialog.setMinimumWidth(460);
    auto *layout = new QVBoxLayout(&dialog);
    qint64 total = 0;
    for (const auto &item : items) total += QFileInfo(item.imagePath).size();
    auto *text = new QLabel(
        QStringLiteral("即将向 %1 个分区写入镜像，共 %2：\n\n%3\n\n目标：%4 · 槽位 %5\n"
                       "写入不可回滚；中途断开可能导致无法开机。")
            .arg(items.size())
            .arg(VisualFlash::formatBytes(total), shortList(items),
                 modeText(DeviceManager::instance()->currentMode()),
                 m_snapshot.currentSlot.isEmpty() ? QStringLiteral("-") : m_snapshot.currentSlot),
        &dialog);
    text->setWordWrap(true);
    layout->addWidget(text);

    bool hasLogical = false;
    for (const auto &item : items)
        if (item.logical) hasLogical = true;
    if (hasLogical && DeviceManager::instance()->currentMode() == DeviceManager::ADB) {
        auto *notice = new QLabel(
            QStringLiteral("注意：所选包含逻辑分区。开机系统下写入逻辑分区可能导致系统崩溃，"
                           "建议改用 FastbootD 模式。"),
            &dialog);
        notice->setWordWrap(true);
        notice->setStyleSheet(QStringLiteral("color:#B45309;"));
        layout->addWidget(notice);
    }

    auto *agree = new QCheckBox(
        QStringLiteral("我已核对分区名称与镜像来源，并已备份重要数据"), &dialog);
    agree->setFocus();
    layout->addWidget(agree);
    auto *hint = new QLabel(QStringLiteral("勾选上面的确认项后，「开始写入」才可用"), &dialog);
    hint->setStyleSheet(QStringLiteral("color:#94A3B8; font-size:11px;"));
    layout->addWidget(hint);
    connect(agree, &QCheckBox::toggled, hint,
            [hint](bool checked) { hint->setVisible(!checked); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("开始写入"));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);
    connect(agree, &QCheckBox::toggled, buttons->button(QDialogButtonBox::Ok),
            &QWidget::setEnabled);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return dialog.exec() == QDialog::Accepted;
}

bool VisualFlashWindow::confirmErase(const QVector<VisualFlash::PartitionEntry> &items)
{
    const bool hasFrp = VisualFlash::containsFrp(items);
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("VisualFlashEraseConfirmDialog"));
    dialog.setWindowTitle(QStringLiteral("确认擦除分区"));
    dialog.setMinimumWidth(hasFrp ? 480 : 440);
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QLabel(
        QStringLiteral("即将擦除 %1 个分区：\n\n%2\n\n擦除后原数据不可恢复，"
                       "请确认已备份或不再需要这些数据。")
            .arg(items.size()).arg(shortList(items)),
        &dialog);
    text->setWordWrap(true);
    layout->addWidget(text);
    if (hasFrp) {
        auto *warning = new QLabel(
            QStringLiteral("警告：所选分区包含 frp。擦除会清除 FRP 分区中的锁定数据且不可恢复；"
                           "这不会解锁 Bootloader，也不保证能绕过锁屏或账号验证。"
                           "请仅在已获得设备所有者授权时继续。"),
            &dialog);
        warning->setObjectName(QStringLiteral("VisualFlashEraseFrpWarning"));
        warning->setWordWrap(true);
        warning->setStyleSheet(QStringLiteral("color:#B42318; font-weight:600;"));
        layout->addWidget(warning);
    }
    auto *agree = new QCheckBox(QStringLiteral("我确认要擦除上述分区"), &dialog);
    agree->setObjectName(QStringLiteral("VisualFlashEraseConfirmCheckBox"));
    agree->setFocus();
    layout->addWidget(agree);
    QCheckBox *frpAgree = nullptr;
    if (hasFrp) {
        frpAgree = new QCheckBox(
            QStringLiteral("我确认擦除 frp，并已知晓会清除 FRP 锁定数据且无法恢复"), &dialog);
        frpAgree->setObjectName(QStringLiteral("VisualFlashEraseFrpConfirmCheckBox"));
        layout->addWidget(frpAgree);
    }
    auto *hint = new QLabel(
        hasFrp ? QStringLiteral("需要同时勾选两项确认后，「开始擦除」才可用")
               : QStringLiteral("勾选上面的确认项后，「开始擦除」才可用"),
        &dialog);
    hint->setStyleSheet(QStringLiteral("color:#94A3B8; font-size:11px;"));
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         &dialog);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setObjectName(QStringLiteral("VisualFlashEraseConfirmOkButton"));
    ok->setText(QStringLiteral("开始擦除"));
    ok->setEnabled(false);
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);
    const auto refresh = [=] {
        const bool ready = agree->isChecked() && (!frpAgree || frpAgree->isChecked());
        ok->setEnabled(ready);
        hint->setVisible(!ready);
    };
    connect(agree, &QCheckBox::toggled, &dialog, refresh);
    if (frpAgree) connect(frpAgree, &QCheckBox::toggled, &dialog, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const bool accepted = dialog.exec() == QDialog::Accepted;
    return accepted && agree->isChecked() && (!frpAgree || frpAgree->isChecked());
}

bool VisualFlashWindow::chooseBackupFormat(const QString &title, QString *extension)
{
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(
        QStringLiteral("回读结果是分区裸块快照，不含文件系统信息。\n"
                       "生成的文件与分区字节一一对应，可用于编程器或后续写回。"),
        &dialog));
    auto *img = new QRadioButton(QStringLiteral(".img（常用镜像扩展名）"), &dialog);
    auto *bin = new QRadioButton(QStringLiteral(".bin（编程器裸镜像扩展名）"), &dialog);
    img->setChecked(true);
    layout->addWidget(img);
    layout->addWidget(bin);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("继续"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return false;
    *extension = bin->isChecked() ? QStringLiteral(".bin") : QStringLiteral(".img");
    return true;
}

void VisualFlashWindow::writeSelected()
{
    if (m_service->isBusy()) return;
    const auto snapshot = m_snapshot;
    const auto generation = m_snapshotGeneration;
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, QStringLiteral("尚未读取分区表"),
                                 QStringLiteral("请先点击「读取分区表」，再勾选要写入的分区。"));
        return;
    }
    QVector<VisualFlash::PartitionEntry> items = selectedItems();
    if (items.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("未选择分区"),
                                 QStringLiteral("请先勾选要写入的分区（表格第一列的复选框）。"));
        return;
    }
    const QString reason = VisualFlash::writeBlockedReason(
        items, m_protect->isChecked(),
        snapshot.mode == QStringLiteral("ADB") ? VisualFlash::Transport::Adb
                                               : VisualFlash::Transport::Fastboot,
        VisualFlash::Operation::Write);
    if (!reason.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("无法写入"), reason);
        return;
    }

    QStringList missing;
    for (const auto &item : items)
        if (item.imagePath.isEmpty()) missing << item.name;
    if (!missing.isEmpty()) {
        const QString preview = missing.mid(0, 10).join(QStringLiteral("、")) +
                                (missing.size() > 10 ? QStringLiteral(" 等") : QString());
        const auto reply = QMessageBox::question(
            this, QStringLiteral("尚未选择镜像"),
            QStringLiteral("%1 个已选分区还没有本地镜像：\n%2\n\n现在逐个选择吗？")
                .arg(missing.size())
                .arg(preview),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (reply != QMessageBox::Yes) return;
        for (const QString &name : missing) {
            if (!validateSnapshot(snapshot, generation)) return;
            const int row = m_model->rowOf(name);
            if (row < 0) continue;
            pickImage(row);
            if (!validateSnapshot(snapshot, generation)) return;
            if (m_model->entryAt(row).imagePath.isEmpty()) break;  // 用户取消，停止继续追问
        }
        items = selectedItems();
        QStringList still;
        for (const auto &item : items)
            if (item.imagePath.isEmpty()) still << item.name;
        if (!still.isEmpty()) {
            QMessageBox::warning(
                this, QStringLiteral("仍缺少镜像"),
                QStringLiteral("以下分区还没有镜像，已取消写入：\n%1")
                    .arg(still.join(QStringLiteral("、"))));
            return;
        }
    }

    if (!validateSnapshot(snapshot, generation) || !confirmWrite(items) ||
        !validateSnapshot(snapshot, generation)) return;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Flash;
    request.serial = snapshot.serial;
    request.mode = snapshot.mode;
    request.items = items;
    request.protectPartitions = m_protect->isChecked();
    m_model->resetStatuses();
    m_stepBlocks.clear();
    m_warning->hide();

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法开始写入"), error);
        appendLog(error);
        return;
    }
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    updateActions();
}

void VisualFlashWindow::eraseSelected()
{
    if (m_service->isBusy()) return;
    const auto snapshot = m_snapshot;
    const auto generation = m_snapshotGeneration;
    const auto items = selectedItems();
    const QString reason = VisualFlash::writeBlockedReason(
        items, m_protect->isChecked(),
        snapshot.mode == QStringLiteral("ADB") ? VisualFlash::Transport::Adb
                                               : VisualFlash::Transport::Fastboot,
        VisualFlash::Operation::Erase);
    if (!reason.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("无法擦除"), reason);
        return;
    }
    if (!validateSnapshot(snapshot, generation) || !confirmErase(items) ||
        !validateSnapshot(snapshot, generation)) return;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Erase;
    request.serial = snapshot.serial;
    request.mode = snapshot.mode;
    request.items = items;
    request.protectPartitions = m_protect->isChecked();
    m_model->resetStatuses();
    m_stepBlocks.clear();
    m_warning->hide();

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法开始擦除"), error);
        appendLog(error);
        return;
    }
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    updateActions();
}

void VisualFlashWindow::readbackSelected()
{
    if (m_service->isBusy()) return;
    const auto snapshot = m_snapshot;
    const auto generation = m_snapshotGeneration;
    if (DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        QMessageBox::warning(this, QStringLiteral("无法回读"),
                             QStringLiteral("回读只能在开机 ADB 模式下进行，"
                                            "且需要设备已 Root。"));
        return;
    }
    const auto items = selectedItems();
    if (items.isEmpty()) return;

    QString extension;
    if (!chooseBackupFormat(QStringLiteral("回读格式"), &extension)) return;
    const QString directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择回读镜像的保存位置"),
        m_readbackDirectory.isEmpty() ? QString() : m_readbackDirectory);
    if (directory.isEmpty()) return;
    m_readbackDirectory = directory;
    if (!validateSnapshot(snapshot, generation)) return;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Readback;
    request.serial = snapshot.serial;
    request.mode = snapshot.mode;
    request.items = items;
    request.outputDirectory = directory;
    request.extension = extension;
    m_model->resetStatuses();
    m_stepBlocks.clear();
    m_warning->hide();

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法开始回读"), error);
        appendLog(error);
        return;
    }
    appendLog(QStringLiteral("回读目录：%1").arg(directory));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    updateActions();
}

void VisualFlashWindow::backupAllPartitions()
{
    if (m_service->isBusy()) return;
    const auto snapshot = m_snapshot;
    const auto generation = m_snapshotGeneration;
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, QStringLiteral("尚未读取分区表"),
                                 QStringLiteral("请先读取分区表，再备份字库。"));
        return;
    }
    if (DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        QMessageBox::warning(this, QStringLiteral("无法备份字库"),
                             QStringLiteral("备份字库需要开机 ADB 模式并已授予 Root。"));
        return;
    }

    // 分区表已在解析阶段按参考规则过滤（slot/整盘节点），这里只跳过 userdata。
    QStringList skipped;
    const QVector<VisualFlash::PartitionEntry> items =
        VisualFlash::backupItems(m_model->entries(), &skipped);
    qint64 total = 0;
    for (const VisualFlash::PartitionEntry &entry : items) total += entry.bytes;
    if (items.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("无法备份字库"),
                             QStringLiteral("除 userdata 外没有可备份的分区。"));
        return;
    }

    QString extension;
    if (!chooseBackupFormat(QStringLiteral("备份字库"), &extension)) return;

    const QString base = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择字库备份的保存位置"),
        m_readbackDirectory.isEmpty() ? QString() : m_readbackDirectory);
    if (base.isEmpty()) return;
    m_readbackDirectory = base;
    const QString directory = QDir(base).filePath(
        QStringLiteral("OrangeTools_Backup_%1")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    if (!QDir().mkpath(directory)) {
        QMessageBox::warning(this, QStringLiteral("无法备份字库"),
                             QStringLiteral("无法创建备份目录：%1").arg(directory));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("确认备份字库"));
    dialog.setMinimumWidth(480);
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QLabel(
        QStringLiteral("将备份 %1 个分区（共 %2）到：\n%3\n\n"
                       "· 已跳过 userdata（slot/整盘节点不计入分区表）\n"
                       "· super 等大分区耗时较长，请确保电脑剩余空间足够\n"
                       "· 备份期间请保持数据线连接")
            .arg(items.size())
            .arg(total > 0 ? VisualFlash::formatBytes(total) : QStringLiteral("大小未知"))
            .arg(QDir::toNativeSeparators(directory)),
        &dialog);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *agree = new QCheckBox(
        QStringLiteral("我已确认设备已 Root，且目标磁盘空间足够"), &dialog);
    agree->setFocus();
    layout->addWidget(agree);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("开始备份"));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);
    connect(agree, &QCheckBox::toggled, buttons->button(QDialogButtonBox::Ok),
            &QWidget::setEnabled);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || !validateSnapshot(snapshot, generation)) return;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Readback;
    request.serial = snapshot.serial;
    request.mode = snapshot.mode;
    request.items = items;
    request.outputDirectory = directory;
    request.extension = extension;
    m_model->resetStatuses();
    m_stepBlocks.clear();
    m_warning->hide();

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法备份字库"), error);
        appendLog(error);
        return;
    }
    m_backupDirectory = directory;
    appendLog(QStringLiteral("备份字库目录：%1").arg(QDir::toNativeSeparators(directory)));
    appendLog(QStringLiteral("备份分区：%1 个（已跳过 userdata）").arg(items.size()));
    if (!skipped.isEmpty())
        appendLog(QStringLiteral("已跳过：%1").arg(skipped.join(QStringLiteral("、"))));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    updateActions();
}

void VisualFlashWindow::onServiceFinished(bool success, const QString &summary)
{
    m_stepBlocks.clear();
    m_progress->setRange(0, 100);
    if (m_tableRead) {
        // 读表不是刷写任务，进度条留在 100% 会误导。
        m_progress->setValue(0);
        m_progress->setFormat(QStringLiteral("准备就绪"));
        m_tableRead = false;
    } else {
        m_progress->setValue(success ? 100 : 0);
        m_progress->setFormat(success ? QStringLiteral("已完成") : QStringLiteral("未完成"));
    }
    m_status->setText(summary);
    appendLog(summary);
    if (!m_backupDirectory.isEmpty()) {
        if (success)
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_backupDirectory));
        m_backupDirectory.clear();
    }
    updateActions();
    updateSummary();
}

void VisualFlashWindow::appendLog(const QString &text)
{
    const QString line = text.trimmed();
    if (line.isEmpty()) return;
    QTextCursor cursor(m_log->document());
    cursor.movePosition(QTextCursor::End);
    if (!m_log->document()->isEmpty()) cursor.insertBlock();
    QTextCharFormat stamp;
    stamp.setForeground(QColor(QStringLiteral("#94A3B8")));
    cursor.insertText(QDateTime::currentDateTime().toString(QStringLiteral("[HH:mm:ss] ")),
                      stamp);
    QTextCharFormat content;
    content.setForeground(logColor(line));
    cursor.insertText(line, content);
    m_log->setTextCursor(cursor);
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
}

void VisualFlashWindow::beginStep(const QString &partition, const QString &action)
{
    QTextCursor cursor(m_log->document());
    cursor.movePosition(QTextCursor::End);
    if (!m_log->document()->isEmpty()) cursor.insertBlock();
    QTextCharFormat stamp;
    stamp.setForeground(QColor(QStringLiteral("#94A3B8")));
    cursor.insertText(QDateTime::currentDateTime().toString(QStringLiteral("[HH:mm:ss] ")),
                      stamp);
    QTextCharFormat tag;
    tag.setForeground(QColor(QStringLiteral("#7C3AED")));
    tag.setFontWeight(QFont::Bold);
    cursor.insertText(QStringLiteral("[%1] ").arg(action), tag);
    QTextCharFormat body;
    body.setForeground(QColor(QStringLiteral("#334155")));
    cursor.insertText(partition + QStringLiteral(" ..."), body);
    m_stepBlocks.insert(partition, m_log->document()->lastBlock());
    m_log->setTextCursor(cursor);
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    m_model->setStatus(partition, VisualFlash::RowStatus::Running);
    m_status->setText(QStringLiteral("%1 %2 …").arg(action, partition));
    updateActions();
}

void VisualFlashWindow::endStep(const QString &partition, bool success,
                                const QString &detail)
{
    const QTextBlock block = m_stepBlocks.take(partition);
    if (block.isValid()) {
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::EndOfBlock);
        QTextCharFormat format;
        format.setForeground(QColor(success ? QStringLiteral("#1C9D5B")
                                            : QStringLiteral("#D64545")));
        format.setFontWeight(QFont::Bold);
        cursor.insertText(success ? QStringLiteral(" OK") : QStringLiteral(" Error"), format);
        m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    }
    if (!success && !detail.isEmpty() && detail != QStringLiteral("已跳过"))
        appendLog(QStringLiteral("%1：%2").arg(partition, detail));
}

void VisualFlashWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (event->spontaneous()) return;
    QTimer::singleShot(0, this, [this] {
        if (!isVisible() || isMinimized() || isMaximized()) return;
        QScreen *targetScreen = m_launcher ? m_launcher->screen() : screen();
        if (!targetScreen) return;
        QRect frame = frameGeometry();
        frame.moveCenter(targetScreen->availableGeometry().center());
        move(frame.topLeft());
    });
    if (!m_autoReadDone) {
        m_autoReadDone = true;
        QTimer::singleShot(120, this, &VisualFlashWindow::autoReadTable);
    }
}

void VisualFlashWindow::closeEvent(QCloseEvent *event)
{
    if (isBusy()) {
        event->ignore();
        QMessageBox::warning(
            this, QStringLiteral("任务进行中"),
            QStringLiteral("当前刷写任务尚未结束，不能关闭窗口；可以最小化。\n"
                           "点击「停止」会在当前分区处理完成后结束后续分区，"
                           "不会回滚已写入内容。"));
        return;
    }
    QWidget::closeEvent(event);
}

void VisualFlashWindow::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter(this);
    WindowBackdrop::paint(this, painter);
}
