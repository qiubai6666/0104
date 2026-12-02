#include "openlistwindow.h"
#include "openlistinstaller.h"
#include "../app/apptheme.h"
#include "openlist-files-model.h"
#include "uihelper.h"
#include <QResizeEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QShortcut>
#include <QStyle>
#include <QFrame>
#include <QGroupBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <memory>

namespace {
constexpr int SelectionRowHeight = 26;
constexpr int SelectionRowSpacing = 4;
constexpr int SelectionTopMargin = 5;
constexpr int MaxVisibleSelectionRows = 3;
constexpr int LogBatchSize = 64;

class QueueDelegate final : public QStyledItemDelegate {
public:
    QueueDelegate(QPixmap done, QPixmap failed, QObject *parent)
        : QStyledItemDelegate(parent), m_done(std::move(done)), m_failed(std::move(failed)) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {1, 23}; }
    void paint(QPainter *painter, const QStyleOptionViewItem &options, const QModelIndex &index) const override {
        using Status = OpenListQueueModel::Status;
        const auto status = Status(index.data(OpenListQueueModel::StatusRole).toInt());
        const bool active = status == Status::Active || status == Status::Installing || status == Status::Transferring;
        const auto rect = options.rect;
        const QRect icon(rect.left(), rect.center().y() - 7, 14, 14);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (status == Status::Done || status == Status::Failed) {
            painter->drawPixmap(icon, status == Status::Done ? m_done : m_failed);
        } else {
            painter->setPen(active ? QColor("#9CCAFB") : QColor("#DDE8F2"));
            painter->setBrush(active || status == Status::Downloaded ? QColor("#EEF7FF") : QColor("#F8FBFD"));
            painter->drawEllipse(icon.adjusted(0, 0, -1, -1));
        }
        QFont font = options.font;
        font.setPixelSize(9);
        painter->setFont(font);
        painter->setPen(QColor("#B0BECB"));
        const QString size = index.data(OpenListQueueModel::SizeRole).toString();
        painter->drawText(rect, Qt::AlignVCenter | Qt::AlignRight, size);
        const int sizeWidth = QFontMetrics(font).horizontalAdvance(size);
        const auto nameRect = rect.adjusted(20, 0, -sizeWidth - 6, 0);
        font.setPixelSize(10);
        font.setWeight(active ? QFont::DemiBold : QFont::Normal);
        painter->setFont(font);
        painter->setPen(active ? QColor("#5D738A") : QColor("#8FA0B1"));
        const QString title = QFontMetrics(font).elidedText(index.data().toString(), Qt::ElideMiddle, nameRect.width());
        painter->drawText(nameRect, Qt::AlignVCenter | Qt::AlignLeft, title);
        painter->restore();
    }
private:
    QPixmap m_done, m_failed;
};

// 点击语义：普通单击只保留当前资源；只有按住 Ctrl 才切换多选。
// Shift 不参与范围选择，避免出现未按 Ctrl 的多选。
class OpenListFilesTable final : public QTableView {
public:
    explicit OpenListFilesTable(QWidget *parent = nullptr) : QTableView(parent) {}
    std::function<void()> selectionWillBeReplaced;
    std::function<void()> folderPressed, folderDoubleClicked;
protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() != Qt::LeftButton) { QTableView::mousePressEvent(event); return; }
        const bool extend = event->modifiers().testFlag(Qt::ControlModifier);
        const QModelIndex index = indexAt(event->position().toPoint());
        const auto nameItem = index.isValid() ? model()->index(index.row(), 0) : QModelIndex();
        if (nameItem.data(OpenListFilesModel::DirectoryRole).toBool() && folderPressed) folderPressed();
        if (nameItem.isValid() && !nameItem.flags().testFlag(Qt::ItemIsSelectable)) {
            event->accept();
            return;
        }
        if (!extend && nameItem.flags().testFlag(Qt::ItemIsSelectable)) {
            if (selectionWillBeReplaced) selectionWillBeReplaced();
            clearSelection();
        }
        if (event->modifiers() != (extend ? Qt::ControlModifier : Qt::NoModifier)) {
            QMouseEvent normalized(event->type(), event->position(), event->globalPosition(),
                                   event->button(), event->buttons(),
                                   extend ? Qt::ControlModifier : Qt::NoModifier, event->pointingDevice());
            QTableView::mousePressEvent(&normalized);
            return;
        }
        QTableView::mousePressEvent(event);
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        const auto index = indexAt(event->position().toPoint());
        const auto name = index.isValid() ? model()->index(index.row(), 0) : QModelIndex();
        if (event->button() == Qt::LeftButton && name.data(OpenListFilesModel::DirectoryRole).toBool()) {
            if (folderDoubleClicked) folderDoubleClicked();
            emit doubleClicked(index);
            event->accept();
            return;
        }
        QTableView::mouseDoubleClickEvent(event);
    }
    void keyPressEvent(QKeyEvent *event) override {
        const bool control = event->modifiers().testFlag(Qt::ControlModifier);
        // 空格在没有 Ctrl 时只切换当前文件，不允许累积多选；Ctrl+空格保留切换语义。
        if (event->key() == Qt::Key_Space && !control) {
            const int row = currentIndex().row();
            const auto nameItem = model()->index(row, 0);
            if (nameItem.flags().testFlag(Qt::ItemIsSelectable)) {
                const bool wasSelected = selectionModel()->isSelected(nameItem);
                if (selectionWillBeReplaced) selectionWillBeReplaced();
                clearSelection();
                if (!wasSelected) selectRow(row);
                event->accept();
                return;
            }
        }
        // Shift+方向键不扩展范围；只有 Ctrl 参与多选。
        if (!control && event->modifiers().testFlag(Qt::ShiftModifier)) {
            QKeyEvent normalized(event->type(), event->key(), event->modifiers() & ~Qt::ShiftModifier,
                                 event->text(), event->isAutoRepeat(), event->count());
            QTableView::keyPressEvent(&normalized);
            return;
        }
        QTableView::keyPressEvent(event);
    }
};
}

void OpenListWindow::stylePill(QLabel *pill, const QString &text, const QString &fg, const QString &bg, const QString &border) {
    pill->setText(text);
    pill->setStyleSheet(QStringLiteral("color:%1;background:%2;border:1px solid %3;border-radius:11px;padding:0 9px;")
                            .arg(fg, bg, border));
}

void OpenListWindow::setupUi() {
    setObjectName("openListWindow");
    // 与欧加线刷 / 小米线刷窗口保持一致的打开尺寸。
    const QSize initialSize(qRound(866 * 0.9), qRound(729 * 0.9));
    setMinimumSize(initialSize); resize(initialSize);
    QFont font(QStringLiteral("Microsoft YaHei UI")); font.setPixelSize(12); setFont(font);

    auto *rootLayout = new QVBoxLayout(this); rootLayout->setContentsMargins(0,0,0,0); rootLayout->setSpacing(0);

    // ---------- 顶栏 ----------
    auto *header = new QFrame(this); header->setObjectName("openListHeader"); header->setFixedHeight(76);
    auto *headerLayout = new QHBoxLayout(header); headerLayout->setContentsMargins(24,0,22,0); headerLayout->setSpacing(14);
    auto *brandMark = new QLabel(header); brandMark->setObjectName("openListBrandMark");
    brandMark->setFixedSize(42,42); brandMark->setAlignment(Qt::AlignCenter);
    brandMark->setPixmap(glyphPixmap("cloud", QColor("#FFFFFF"), 22));
    auto *brandCopy = new QVBoxLayout; brandCopy->setContentsMargins(0,0,0,0); brandCopy->setSpacing(3);
    auto *brandLine = new QHBoxLayout; brandLine->setContentsMargins(0,0,0,0); brandLine->setSpacing(7);
    auto *brandTitle = new QLabel(QStringLiteral("Openlist"), header);
    brandTitle->setStyleSheet("font-size:19px;font-weight:700;color:#192B40;");
    auto *brandTag = new QLabel(QStringLiteral("CLOUD"), header); brandTag->setObjectName("openListBrandTag");
    auto *brandSub = new QLabel(QStringLiteral("秋白工作室 · 云端资源"), header);
    brandSub->setStyleSheet("font-size:11px;color:#8A9AAC;");
    brandLine->addWidget(brandTitle); brandLine->addWidget(brandTag); brandLine->addStretch();
    brandCopy->addLayout(brandLine); brandCopy->addWidget(brandSub);
    auto *devicePill = new QFrame(header); devicePill->setObjectName("openListDevicePill"); devicePill->setFixedHeight(44);
    auto *deviceLayout = new QHBoxLayout(devicePill); deviceLayout->setContentsMargins(6,5,12,5); deviceLayout->setSpacing(9);
    auto *avatar = new QLabel(devicePill); avatar->setObjectName("openListDeviceAvatar");
    avatar->setFixedSize(32,32); avatar->setAlignment(Qt::AlignCenter);
    avatar->setPixmap(glyphPixmap("smartphone", QColor("#3F84DC"), 16));
    m_deviceDot = new QLabel(avatar); m_deviceDot->setObjectName("openListDeviceDot"); m_deviceDot->setGeometry(23,23,8,8);
    auto *deviceCopy = new QVBoxLayout; deviceCopy->setContentsMargins(0,0,0,0); deviceCopy->setSpacing(2);
    m_deviceName = new QLabel(devicePill); m_deviceName->setStyleSheet("font-size:11.5px;font-weight:600;color:#40556C;");
    m_deviceState = new QLabel(devicePill);
    deviceCopy->addWidget(m_deviceName); deviceCopy->addWidget(m_deviceState);
    deviceLayout->addWidget(avatar); deviceLayout->addLayout(deviceCopy);
    m_refresh = new QPushButton(QStringLiteral("刷新"), header); m_refresh->setObjectName("openListRefresh");
    m_refresh->setIcon(QIcon(glyphPixmap("refresh", QColor("#556A80"), 14)));
    m_refresh->setIconSize(QSize(14,14)); m_refresh->setCursor(Qt::PointingHandCursor);
    m_refresh->setToolTip(QStringLiteral("重新读取云端资源"));
    headerLayout->addWidget(brandMark); headerLayout->addLayout(brandCopy);
    headerLayout->addStretch(); headerLayout->addWidget(devicePill); headerLayout->addWidget(m_refresh);
    rootLayout->addWidget(header);

    // ---------- 主体 ----------
    auto *body = new QWidget(this);
    auto *bodyLayout = new QHBoxLayout(body); bodyLayout->setContentsMargins(18,14,18,14); bodyLayout->setSpacing(14);

    auto *card = new QGroupBox(QStringLiteral("秋白工作室 · 资源列表"), this);
    card->setObjectName("openListFilesCard");
    auto *cardLayout = new QVBoxLayout(card); cardLayout->setContentsMargins(1,1,1,1); cardLayout->setSpacing(0);
    auto *head = new QFrame(card); head->setObjectName("openListBrowserHead");
    auto *headLayout = new QVBoxLayout(head); headLayout->setContentsMargins(13,12,13,10); headLayout->setSpacing(10);
    auto *crumbRow = new QHBoxLayout; crumbRow->setContentsMargins(0,0,0,0); crumbRow->setSpacing(10);
    m_up = new QPushButton(head); m_up->setObjectName("openListUp");
    m_up->setFixedSize(28,28); m_up->setIconSize(QSize(14,14));
    m_up->setIcon(QIcon(glyphPixmap("chevron-left", QColor("#6E8297"), 14)));
    m_up->setToolTip(QStringLiteral("返回上级目录")); m_up->setCursor(Qt::PointingHandCursor);
    m_directory = new QLabel(QStringLiteral("秋白工作室"), head);
    m_directory->setObjectName("openListDirectory");
    m_directory->setStyleSheet("font-size:12.5px;font-weight:600;color:#2A3C51;");
    m_pill = new QLabel(QStringLiteral("—"), head); m_pill->setObjectName("openListCountPill");
    crumbRow->addWidget(m_up); crumbRow->addWidget(m_directory); crumbRow->addStretch(); crumbRow->addWidget(m_pill);
    auto *searchBox = new QFrame(head); searchBox->setObjectName("openListSearchBox"); searchBox->setFixedHeight(38);
    auto *searchLayout = new QHBoxLayout(searchBox); searchLayout->setContentsMargins(12,0,9,0); searchLayout->setSpacing(8);
    auto *searchIcon = new QLabel(searchBox); searchIcon->setFixedSize(15,15);
    searchIcon->setPixmap(glyphPixmap("search", QColor("#9AABBE"), 15));
    searchIcon->setStyleSheet("background:transparent;border:0;");
    m_search = new QLineEdit(searchBox); m_search->setObjectName("openListSearch");
    m_search->setPlaceholderText(QStringLiteral("搜索名称或子目录…")); m_search->setFrame(false);
    auto *searchKbd = new QLabel(QStringLiteral("/"), searchBox); searchKbd->setObjectName("openListSearchKbd");
    searchKbd->setFixedSize(18,18); searchKbd->setAlignment(Qt::AlignCenter);
    searchLayout->addWidget(searchIcon); searchLayout->addWidget(m_search,1); searchLayout->addWidget(searchKbd);
    headLayout->addLayout(crumbRow); headLayout->addWidget(searchBox);
    cardLayout->addWidget(head);

    auto *caption = new QWidget(card);
    auto *captionLayout = new QHBoxLayout(caption); captionLayout->setContentsMargins(50,7,16,3); captionLayout->setSpacing(8);
    auto *captionName = new QLabel(QStringLiteral("资源名称"), caption);
    captionName->setStyleSheet("font-size:9.5px;font-weight:600;color:#9BABBD;");
    auto *captionMeta = new QLabel(QStringLiteral("大小 / 更新"), caption);
    captionMeta->setStyleSheet("font-size:9.5px;font-weight:600;color:#9BABBD;");
    m_selectAll = new QPushButton(QStringLiteral("全选本页"), caption); m_selectAll->setObjectName("openListSelectAll");
    m_selectAll->setCheckable(true); m_selectAll->setCursor(Qt::PointingHandCursor);
    captionLayout->addWidget(captionName); captionLayout->addStretch();
    captionLayout->addWidget(captionMeta); captionLayout->addWidget(m_selectAll);
    cardLayout->addWidget(caption);

    auto *table = new OpenListFilesTable(card); m_table = table;
    m_filesModel = new OpenListFilesModel(table);
    table->setModel(m_filesModel);
    table->setItemDelegate(new QStyledItemDelegate(table));
    m_filesModel->iconForEntry = [this](bool directory, const QString &name) {
        static const QColor green(0x16, 0xA3, 0x4A), amber(0xD9, 0x77, 0x06);
        if (directory) return glyphPixmap(QStringLiteral("folder"), AppTheme::Accent, 20);
        const QString lower = name.toLower();
        const QColor tone = lower.endsWith(QStringLiteral(".apk")) ? green
            : lower.endsWith(QStringLiteral(".zip")) ? AppTheme::Accent
            : lower.endsWith(QStringLiteral(".sh")) ? amber : AppTheme::Subtle;
        return glyphPixmap(QStringLiteral("file"), tone, 20);
    };
    // 未按 Ctrl 的普通单击只保留当前文件；勾选顺序在选中状态变化时记录。
    table->selectionWillBeReplaced = [this] {
        resetSelectionState();
    };
    // 双击进入目录时恢复第一次按下前的选择，避免导航替换跨目录已选资源。
    auto navigationSelection = std::make_shared<QList<QString>>();
    table->folderPressed = [this, navigationSelection] { *navigationSelection = m_selectionOrder; };
    table->folderDoubleClicked = [this, navigationSelection] {
        m_selectionOrder = *navigationSelection;
        m_selectionOrder.removeIf([this](const QString &path) { return m_queuedPaths.contains(path); });
        m_selectedPaths = QSet<QString>(m_selectionOrder.begin(), m_selectionOrder.end());
        rebuildSelectionSummary();
    };
    table->setObjectName("openListFiles");
    // 与旧版一致的 4 列：名称（类型图标 + 原生复选框）/ 目录 / 大小 / 更新。
    table->horizontalHeader()->hide(); table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(44);
    table->setSelectionBehavior(QAbstractItemView::SelectRows); table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers); table->setWordWrap(false);
    table->setShowGrid(false); table->setFrameShape(QFrame::NoFrame);
    table->setIconSize(QSize(20,20));
    table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
    table->setColumnWidth(1,96); table->setColumnWidth(2,64); table->setColumnWidth(3,88);
    cardLayout->addWidget(table,1);

    auto *cardFooter = new QFrame(card); cardFooter->setObjectName("openListCardFooter"); cardFooter->setFixedHeight(38);
    auto *cardFooterLayout = new QHBoxLayout(cardFooter); cardFooterLayout->setContentsMargins(16,0,16,0); cardFooterLayout->setSpacing(8);
    m_count = new QLabel(QStringLiteral("正在读取…"), cardFooter); m_count->setStyleSheet("font-size:10px;color:#93A4B6;");
    cardFooterLayout->addWidget(m_count); cardFooterLayout->addStretch();
    cardLayout->addWidget(cardFooter);

    connect(m_search,&QLineEdit::textChanged,this,[this,searchKbd] {
        searchKbd->setVisible(m_search->text().isEmpty());
        m_renderTimer->stop();
        m_searchTimer->start();
        updateFilesEnabled();
    });
    connect(table,&QTableView::doubleClicked,this,[this](const QModelIndex &index) { activate(index.row()); });
    // 选中状态以 remotePath 集合为准：切换目录 / 搜索后重新渲染时回显，跨目录保留。
    connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this](const QItemSelection &selected, const QItemSelection &deselected) {
        if (m_searchTimer->isActive()) return;
        const bool duplicatePaths = m_entryIndex.size() != m_entries.size();
        QSet<QString> removedPaths;
        const auto apply = [this, duplicatePaths, &removedPaths](const QItemSelection &changes, bool checked) {
            for (const auto &range : changes) {
                if (range.left() > 0) continue;
                m_filesModel->setCheckedRange(range.top(), range.bottom(), checked);
                for (int row = range.top(); row <= range.bottom(); ++row) {
                    const auto item = m_filesModel->index(row, 0);
                    if (duplicatePaths || !item.flags().testFlag(Qt::ItemIsSelectable)) continue;
                    const int index = item.data(OpenListFilesModel::EntryIndexRole).toInt();
                    if (index < 0 || index >= m_entries.size()) continue;
                    const auto &path = m_entries.at(index).remotePath;
                    if (checked) markSelected(path);
                    else if (removeSelectedPath(path)) removedPaths.insert(path);
                }
            }
        };
        apply(deselected, false);
        if (!removedPaths.isEmpty()) {
            m_selectionOrder.erase(std::remove_if(m_selectionOrder.begin(), m_selectionOrder.end(),
                [&removedPaths](const QString &path) { return removedPaths.contains(path); }), m_selectionOrder.end());
            m_pickedPaths.erase(std::remove_if(m_pickedPaths.begin(), m_pickedPaths.end(),
                [&removedPaths](const QString &path) { return removedPaths.contains(path); }), m_pickedPaths.end());
        }
        // Bulk selection keeps the existing table-row order, even when callers
        // supply disjoint selection ranges in a different order.
        auto ordered = selected;
        std::sort(ordered.begin(), ordered.end(), [](const QItemSelectionRange &a, const QItemSelectionRange &b) {
            return a.top() < b.top();
        });
        apply(ordered, true);
        // Legacy snapshots can contain duplicate paths. Retain their row-order
        // resolution while normal listings only visit the changed rows.
        if (duplicatePaths) {
            for (int row = 0; row < m_filesModel->rowCount(); ++row) {
                const auto item = m_filesModel->index(row, 0);
                if (!item.flags().testFlag(Qt::ItemIsSelectable)) continue;
                const int index = item.data(OpenListFilesModel::EntryIndexRole).toInt();
                if (index < 0 || index >= m_entries.size()) continue;
                const auto &path = m_entries.at(index).remotePath;
                if (m_table->selectionModel()->isSelected(item)) markSelected(path);
                else markDeselected(path);
            }
        }
        scheduleSelectionUpdate();
    });
    // 点击原生复选框：把勾选状态同步为该行的选中状态（选中集合仍是唯一真源）。
    m_filesModel->checkStateChanged = [this](int row, bool checked) {
        if (m_searchTimer->isActive()) return;
        const auto item = m_filesModel->index(row, 0);
        const int index = item.data(OpenListFilesModel::EntryIndexRole).toInt();
        if (index < 0 || index >= m_entries.size()) return;
        if (checked != m_table->selectionModel()->isSelected(item)) {
            // selectionChanged updates the business state synchronously.
            m_table->selectionModel()->select(item, (checked ? QItemSelectionModel::Select : QItemSelectionModel::Deselect)
                                               | QItemSelectionModel::Rows);
            // A checkbox directly chooses its path, including legacy duplicate
            // rows whose normal selection changes use row-order resolution.
            if (checked) markSelected(m_entries.at(index).remotePath);
            else markDeselected(m_entries.at(index).remotePath);
            scheduleSelectionUpdate();
        }
    };
    connect(m_up, &QPushButton::clicked, this, [this] {
        if (!canBrowseFiles()) return;
        const int slash = m_currentDirectory.lastIndexOf('/');
        m_currentDirectory = slash > 0 ? m_currentDirectory.left(slash) : QString();
        m_search->clear(); render();
    });
    connect(m_selectAll,&QPushButton::clicked,this,[this] {
        if (m_filesModel->checkedRowCount() == m_filesModel->selectableRowCount()) m_table->clearSelection();
        else m_table->selectAll();
    });
    bodyLayout->addWidget(card,1);

    // ---------- 右侧任务面板 ----------
    auto *panel = new QFrame(this); panel->setObjectName("openListTaskPanel"); panel->setFixedWidth(280);
    auto *panelLayout = new QVBoxLayout(panel); panelLayout->setContentsMargins(15,14,15,12); panelLayout->setSpacing(0);
    auto *taskHead = new QHBoxLayout; taskHead->setContentsMargins(0,0,0,0); taskHead->setSpacing(8);
    auto *taskTitleBox = new QVBoxLayout; taskTitleBox->setContentsMargins(0,0,0,0); taskTitleBox->setSpacing(3);
    auto *taskOverline = new QLabel(QStringLiteral("当前任务"), panel);
    taskOverline->setStyleSheet("font-size:9px;font-weight:700;color:#95A7BA;");
    auto *taskTitle = new QLabel(QStringLiteral("安装任务"), panel);
    taskTitle->setStyleSheet("font-size:13px;font-weight:600;color:#26394F;");
    taskTitleBox->addWidget(taskOverline); taskTitleBox->addWidget(taskTitle);
    m_statusPill = new QLabel(panel); m_statusPill->setObjectName("openListStatusPill"); m_statusPill->setFixedHeight(23);
    m_statusPill->setAlignment(Qt::AlignCenter);
    stylePill(m_statusPill, QStringLiteral("● 就绪"), "#3D9666", "#EFFAF4", "#DCF3E6");
    taskHead->addLayout(taskTitleBox); taskHead->addStretch(); taskHead->addWidget(m_statusPill,0,Qt::AlignTop);
    panelLayout->addLayout(taskHead);

    // 空闲视图：已选资源 + 目标设备 + 主按钮。
    m_idleView = new QWidget(panel);
    auto *idleLayout = new QVBoxLayout(m_idleView); idleLayout->setContentsMargins(0,0,0,0); idleLayout->setSpacing(0);
    auto *selectionHead = new QHBoxLayout; selectionHead->setContentsMargins(0,6,0,0); selectionHead->setSpacing(7);
    auto *selectionLabel = new QLabel(QStringLiteral("已选资源"), m_idleView);
    selectionLabel->setStyleSheet("font-size:9.5px;font-weight:700;color:#8295A9;");
    m_selectionMeta = new QLabel(m_idleView); m_selectionMeta->setStyleSheet("font-size:9.5px;color:#A0AFBE;");
    m_clearSelection = new QPushButton(QStringLiteral("清空"), m_idleView); m_clearSelection->setObjectName("openListClearSelection");
    m_clearSelection->setCursor(Qt::PointingHandCursor);
    selectionHead->addWidget(selectionLabel); selectionHead->addWidget(m_selectionMeta,1); selectionHead->addWidget(m_clearSelection);
    idleLayout->addLayout(selectionHead);
    m_selectionList = new QWidget;
    // Keep the full scroll range, with widgets only for the visible rows.
    m_selectionScroll = new QScrollArea(m_idleView);
    m_selectionScroll->setObjectName("openListSelectionScroll");
    m_selectionScroll->setWidgetResizable(true);
    m_selectionScroll->setFrameShape(QFrame::NoFrame);
    m_selectionScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_selectionScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_selectionScroll->setFocusPolicy(Qt::NoFocus);
    m_selectionScroll->setMinimumHeight(1); // 抵消 QScrollArea 默认 minimumSizeHint，避免抬高窗口最小高度。
    m_selectionScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_selectionScroll->setMaximumHeight(0);
    m_selectionScroll->setWidget(m_selectionList);
    m_selectionList->installEventFilter(this);
    m_selectionScroll->viewport()->installEventFilter(this);
    connect(m_selectionScroll->verticalScrollBar(), &QScrollBar::valueChanged,
            this, &OpenListWindow::updateSelectionRows);
    idleLayout->addWidget(m_selectionScroll, 1);
    m_selectionEmpty = new QFrame(m_idleView); m_selectionEmpty->setObjectName("openListSelectionEmpty");
    auto *selectionEmptyLayout = new QHBoxLayout(m_selectionEmpty); selectionEmptyLayout->setContentsMargins(9,6,9,6); selectionEmptyLayout->setSpacing(9);
    auto *emptyOrb = new QLabel(m_selectionEmpty); emptyOrb->setFixedSize(26,26); emptyOrb->setAlignment(Qt::AlignCenter);
    emptyOrb->setStyleSheet("background:#F0F8FF;border:1px dashed #CFE4FA;border-radius:8px;");
    emptyOrb->setPixmap(glyphPixmap("folder", QColor("#77A9DF"), 14));
    auto *emptyCopy = new QVBoxLayout; emptyCopy->setContentsMargins(0,0,0,0); emptyCopy->setSpacing(2);
    auto *emptyTitle = new QLabel(QStringLiteral("尚未选择文件"), m_selectionEmpty);
    emptyTitle->setStyleSheet("font-size:10px;font-weight:600;color:#71869B;");
    auto *emptyHint = new QLabel(QStringLiteral("单击文件或文件夹勾选，Ctrl 点击可多选"), m_selectionEmpty);
    emptyHint->setStyleSheet("font-size:9px;color:#A0AFBE;"); emptyHint->setWordWrap(true);
    emptyCopy->addWidget(emptyTitle); emptyCopy->addWidget(emptyHint);
    selectionEmptyLayout->addWidget(emptyOrb); selectionEmptyLayout->addLayout(emptyCopy,1);
    auto *emptyHolder = new QVBoxLayout; emptyHolder->setContentsMargins(0,7,0,0); emptyHolder->addWidget(m_selectionEmpty);
    idleLayout->addLayout(emptyHolder);

    auto *targetStrip = new QFrame(m_idleView); targetStrip->setObjectName("openListTargetStrip");
    targetStrip->setFixedHeight(40);
    auto *targetLayout = new QHBoxLayout(targetStrip); targetLayout->setContentsMargins(8,5,8,5); targetLayout->setSpacing(8);
    auto *targetIcon = new QLabel(targetStrip); targetIcon->setFixedSize(28,28); targetIcon->setAlignment(Qt::AlignCenter);
    targetIcon->setPixmap(tilePixmap("smartphone", QColor("#4C8EDC"), QColor("#FFFFFF"), QColor("#E2EEFB"), 28, 8));
    auto *targetCopy = new QVBoxLayout; targetCopy->setContentsMargins(0,0,0,0); targetCopy->setSpacing(1);
    auto *targetLabel = new QLabel(QStringLiteral("目标设备"), targetStrip);
    targetLabel->setStyleSheet("font-size:9px;color:#99A9B9;");
    m_targetName = new QLabel(targetStrip); m_targetName->setStyleSheet("font-size:10.5px;font-weight:600;color:#50667C;");
    targetCopy->addWidget(targetLabel); targetCopy->addWidget(m_targetName);
    m_targetState = new QLabel(targetStrip);
    targetLayout->addWidget(targetIcon); targetLayout->addLayout(targetCopy);
    targetLayout->addStretch(); targetLayout->addWidget(m_targetState);
    auto *targetHolder = new QVBoxLayout; targetHolder->setContentsMargins(0,7,0,0); targetHolder->addWidget(targetStrip);
    idleLayout->addLayout(targetHolder);

    m_installSelected = new QPushButton(QStringLiteral("安装选中"), m_idleView);
    m_installSelected->setObjectName("openListInstallSelected"); m_installSelected->setCursor(Qt::PointingHandCursor);
    m_installSelected->setToolTip(QStringLiteral("按勾选顺序安装 APK、模块 ZIP；SH 以 Root 执行，请仅运行信任的脚本。"));
    m_transferSelected = new QPushButton(QStringLiteral("传输到手机"), m_idleView);
    m_transferSelected->setObjectName("openListTransferSelected"); m_transferSelected->setCursor(Qt::PointingHandCursor);
    m_transferSelected->setToolTip(QStringLiteral("传输选中文件或整个文件夹到手机内部存储；文件夹保留目录结构。"));
    m_transferDesktop = new QPushButton(QStringLiteral("传输到桌面"), m_idleView);
    m_transferDesktop->setObjectName("openListTransferDesktop"); m_transferDesktop->setCursor(Qt::PointingHandCursor);
    m_transferDesktop->setToolTip(QStringLiteral("传输选中文件或整个文件夹到桌面 Tools Folder，保留文件夹结构，无需连接手机。"));
    idleLayout->addSpacing(8); idleLayout->addWidget(m_installSelected);
    auto *transferRow = new QHBoxLayout; transferRow->setContentsMargins(0,0,0,0); transferRow->setSpacing(6);
    transferRow->addWidget(m_transferSelected); transferRow->addWidget(m_transferDesktop);
    idleLayout->addSpacing(6); idleLayout->addLayout(transferRow);
    auto *actionHint = new QLabel(QStringLiteral("APK / ZIP 直接安装；SH 以 Root 执行，仅运行信任的脚本"), m_idleView);
    actionHint->setStyleSheet("font-size:9px;color:#9EACBB;");
    auto *hintHolder = new QVBoxLayout; hintHolder->setContentsMargins(0,5,0,0); hintHolder->addWidget(actionHint);
    idleLayout->addLayout(hintHolder);
    panelLayout->addWidget(m_idleView, 1);

    // 执行视图：当前文件 + 进度 + 队列 + 取消。
    m_runView = new QWidget(panel); m_runView->setVisible(false);
    auto *runLayout = new QVBoxLayout(m_runView); runLayout->setContentsMargins(0,14,0,0); runLayout->setSpacing(0);
    auto *runEyebrow = new QHBoxLayout; runEyebrow->setContentsMargins(0,0,0,0); runEyebrow->setSpacing(8);
    auto *runLabel = new QLabel(QStringLiteral("当前文件"), m_runView);
    runLabel->setStyleSheet("font-size:9.5px;color:#95A6B8;");
    auto *runLive = new QLabel(QStringLiteral("● 执行中"), m_runView);
    runLive->setStyleSheet("font-size:9.5px;font-weight:600;color:#C48626;");
    runEyebrow->addWidget(runLabel); runEyebrow->addStretch(); runEyebrow->addWidget(runLive);
    runLayout->addLayout(runEyebrow);
    auto *runCurrent = new QHBoxLayout; runCurrent->setContentsMargins(0,11,0,0); runCurrent->setSpacing(9);
    m_runTile = new QLabel(m_runView); m_runTile->setFixedSize(35,35); m_runTile->setAlignment(Qt::AlignCenter);
    auto *runFileBox = new QVBoxLayout; runFileBox->setContentsMargins(0,0,0,0); runFileBox->setSpacing(3);
    m_runFileName = new QLabel(m_runView); m_runFileName->setStyleSheet("font-size:11px;font-weight:600;color:#455B71;");
    m_runFileSub = new QLabel(m_runView); m_runFileSub->setStyleSheet("font-size:9px;color:#9AAABB;");
    runFileBox->addWidget(m_runFileName); runFileBox->addWidget(m_runFileSub);
    m_runPercent = new QLabel(m_runView); m_runPercent->setStyleSheet(AppTheme::style(QStringLiteral("font-size:22px;font-weight:600;color:${accent};")));
    runCurrent->addWidget(m_runTile); runCurrent->addLayout(runFileBox,1); runCurrent->addWidget(m_runPercent,0,Qt::AlignTop);
    runLayout->addLayout(runCurrent);
    m_progress = new QProgressBar(m_runView); m_progress->setObjectName("openListProgress");
    m_progress->setFixedHeight(6); m_progress->setTextVisible(false); m_progress->setRange(0,100); m_progress->setValue(0);
    runLayout->addSpacing(12); runLayout->addWidget(m_progress);
    auto *runStats = new QHBoxLayout; runStats->setContentsMargins(0,6,0,0); runStats->setSpacing(8);
    m_runStatsLeft = new QLabel(m_runView); m_runStatsLeft->setStyleSheet("font-size:9px;color:#9BABBC;");
    m_runStatsRight = new QLabel(m_runView); m_runStatsRight->setStyleSheet("font-size:9px;color:#9BABBC;");
    runStats->addWidget(m_runStatsLeft); runStats->addStretch(); runStats->addWidget(m_runStatsRight);
    runLayout->addLayout(runStats);
    m_queueScroll = new QListView(m_runView);
    m_queueScroll->setObjectName("openListQueueScroll");
    m_queueScroll->setFrameShape(QFrame::NoFrame);
    m_queueScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_queueScroll->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_queueScroll->setSelectionMode(QAbstractItemView::NoSelection);
    m_queueScroll->setFocusPolicy(Qt::NoFocus);
    m_queueScroll->setUniformItemSizes(true);
    m_queueScroll->setMinimumHeight(1);
    m_queueScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_queueModel = new OpenListQueueModel(m_queueScroll);
    m_queueScroll->setModel(m_queueModel);
    m_queueScroll->setItemDelegate(new QueueDelegate(
        tilePixmap("check", QColor("#FFFFFF"), QColor("#25B970"), QColor(), 14, 7),
        tilePixmap("x", QColor("#FFFFFF"), QColor("#DA4B4B"), QColor(), 14, 7), m_queueScroll));
    m_queueScroll->hide();
    runLayout->addWidget(m_queueScroll, 1);
    m_cancel = new QPushButton(QStringLiteral("取消下载"), m_runView); m_cancel->setObjectName("openListCancel");
    m_cancel->setEnabled(false); m_cancel->setCursor(Qt::PointingHandCursor);
    m_addToQueue = new QPushButton(QStringLiteral("添加到安装队列"), m_runView);
    m_addToQueue->setObjectName("openListAddToInstallQueue");
    m_addToQueue->setCursor(Qt::PointingHandCursor);
    m_addToQueue->hide();
    auto *runActions = new QHBoxLayout;
    runActions->setSpacing(6);
    runActions->addWidget(m_addToQueue, 1);
    runActions->addWidget(m_cancel, 1);
    runLayout->addSpacing(13); runLayout->addLayout(runActions);
    m_cancelNote = new QLabel(QStringLiteral("取消后，已下载完成的文件会保留在本地「软件」目录"), m_runView);
    m_cancelNote->setStyleSheet("font-size:9px;color:#93A5B8;"); m_cancelNote->setWordWrap(true);
    auto *noteHolder = new QVBoxLayout; noteHolder->setContentsMargins(0,9,0,0); noteHolder->addWidget(m_cancelNote);
    runLayout->addLayout(noteHolder);
    panelLayout->addWidget(m_runView, 1);

    // 结束视图：成功 / 失败徽章 + 结果。
    m_successView = new QWidget(panel); m_successView->setVisible(false);
    auto *successLayout = new QVBoxLayout(m_successView); successLayout->setContentsMargins(4,10,4,0); successLayout->setSpacing(0);
    m_successOrb = new QLabel(m_successView); m_successOrb->setFixedSize(52,52); m_successOrb->setAlignment(Qt::AlignCenter);
    m_successTitle = new QLabel(m_successView); m_successTitle->setAlignment(Qt::AlignCenter);
    m_successTitle->setStyleSheet("font-size:14px;font-weight:600;color:#354B61;");
    m_successMessage = new QLabel(m_successView); m_successMessage->setAlignment(Qt::AlignCenter);
    m_successMessage->setStyleSheet("font-size:9.5px;color:#9BAABB;"); m_successMessage->setWordWrap(true);
    m_successStats = new QLabel(m_successView); m_successStats->setAlignment(Qt::AlignCenter);
    m_successStats->setStyleSheet("font-size:9.5px;color:#9AAABB;");
    m_backToSelection = new QPushButton(QStringLiteral("返回继续选择"), m_successView);
    m_backToSelection->setObjectName("openListBackToSelection"); m_backToSelection->setCursor(Qt::PointingHandCursor);
    successLayout->addWidget(m_successOrb,0,Qt::AlignHCenter);
    successLayout->addSpacing(10); successLayout->addWidget(m_successTitle);
    successLayout->addSpacing(4); successLayout->addWidget(m_successMessage);
    successLayout->addSpacing(9); successLayout->addWidget(m_successStats);
    successLayout->addSpacing(12); successLayout->addWidget(m_backToSelection);
    panelLayout->addWidget(m_successView, 1);

    // 分隔线 + MT 行 + 最近动态；当前视图占满剩余高度，避免固定高度列表与下方控件重叠。
    auto *divider = new QFrame(panel); divider->setFixedHeight(1); divider->setStyleSheet("background:#EEF4FA;");
    panelLayout->addSpacing(10); panelLayout->addWidget(divider);
    m_installMt = new QPushButton(panel); m_installMt->setObjectName("openListInstallMt");
    m_installMt->setFixedHeight(40); m_installMt->setCursor(Qt::PointingHandCursor); m_installMt->setFlat(true);
    auto *mtLayout = new QHBoxLayout(m_installMt); mtLayout->setContentsMargins(7,6,10,6); mtLayout->setSpacing(9);
    auto *mtIcon = new QLabel(m_installMt); mtIcon->setFixedSize(28,28); mtIcon->setAlignment(Qt::AlignCenter);
    mtIcon->setPixmap(tilePixmap("zap", QColor("#D08115"), QColor("#FFFAF0"), QColor("#F7E7C7"), 28, 8));
    auto *mtCopy = new QVBoxLayout; mtCopy->setContentsMargins(0,0,0,0); mtCopy->setSpacing(2);
    auto *mtTitle = new QLabel(QStringLiteral("安装 MT 管理器"), m_installMt);
    mtTitle->setStyleSheet("font-size:10.5px;font-weight:600;color:#566B80;");
    auto *mtSub = new QLabel(QStringLiteral("自动获取最新版本并安装"), m_installMt);
    mtSub->setStyleSheet("font-size:9px;color:#9EACBB;");
    mtCopy->addWidget(mtTitle); mtCopy->addWidget(mtSub);
    auto *mtArrow = new QLabel(m_installMt); mtArrow->setFixedSize(13,13);
    mtArrow->setPixmap(glyphPixmap("chevron-right", QColor("#B8C6D4"), 13));
    mtArrow->setStyleSheet("background:transparent;");
    mtLayout->addWidget(mtIcon); mtLayout->addLayout(mtCopy,1); mtLayout->addWidget(mtArrow);
    panelLayout->addSpacing(6); panelLayout->addWidget(m_installMt);

    auto *recent = new QFrame(panel); recent->setObjectName("openListRecent");
    m_recentPanel = recent;
    auto *recentLayout = new QVBoxLayout(recent); recentLayout->setContentsMargins(8,6,8,6); recentLayout->setSpacing(4);
    auto *recentHead = new QHBoxLayout; recentHead->setContentsMargins(0,0,0,0); recentHead->setSpacing(6);
    auto *recentLabel = new QLabel(QStringLiteral("最近动态"), recent);
    recentLabel->setStyleSheet("font-size:9px;font-weight:700;color:#8FA2B5;");
    m_openLogInline = new QPushButton(QStringLiteral("运行日志 ›"), recent); m_openLogInline->setObjectName("openListOpenLog");
    m_openLogInline->setCursor(Qt::PointingHandCursor);
    recentHead->addWidget(recentLabel); recentHead->addStretch(); recentHead->addWidget(m_openLogInline);
    recentLayout->addLayout(recentHead);
    for (int i = 0; i < 3; ++i) {
        m_recentRow[i] = new QLabel(recent); m_recentRow[i]->setStyleSheet("font-size:9px;color:#8B9DAE;");
        recentLayout->addWidget(m_recentRow[i]);
    }
    auto *recentFootLine = new QFrame(recent); recentFootLine->setFixedHeight(1); recentFootLine->setStyleSheet("background:#EDF4FA;");
    recentLayout->addSpacing(3); recentLayout->addWidget(recentFootLine);
    auto *recentFoot = new QHBoxLayout; recentFoot->setContentsMargins(0,4,0,0); recentFoot->setSpacing(5);
    auto *recentLive = new QLabel(QStringLiteral("● 云端连接正常"), recent);
    recentLive->setStyleSheet("font-size:9px;color:#A0AFBE;");
    m_logTotal = new QLabel(QStringLiteral("共 0 条"), recent); m_logTotal->setStyleSheet("font-size:9px;color:#B3C0CD;");
    recentFoot->addWidget(recentLive); recentFoot->addStretch(); recentFoot->addWidget(m_logTotal);
    recentLayout->addLayout(recentFoot);
    panelLayout->addSpacing(7); panelLayout->addWidget(recent);
    bodyLayout->addWidget(panel);
    rootLayout->addWidget(body,1);

    // ---------- 底部状态条 ----------
    auto *footer = new QFrame(this); footer->setObjectName("openListFooter"); footer->setFixedHeight(44);
    auto *footerLayout = new QHBoxLayout(footer); footerLayout->setContentsMargins(20,0,20,0); footerLayout->setSpacing(12);
    m_footerDot = new QLabel(footer); m_footerDot->setFixedSize(6,6);
    m_footerDot->setStyleSheet("background:#28B770;border-radius:3px;");
    m_status = new QLabel(QStringLiteral("正在读取资源…"), footer); m_status->setStyleSheet("font-size:10px;color:#7F92A6;");
    m_updatedAt = new QLabel(QStringLiteral("更新于 —"), footer); m_updatedAt->setStyleSheet("font-size:9px;color:#A3B1BF;");
    m_logButton = new QPushButton(QStringLiteral("运行日志"), footer); m_logButton->setObjectName("openListLogTrigger");
    m_logButton->setCursor(Qt::PointingHandCursor);
    m_logCount = new QLabel(QStringLiteral("0"), footer); m_logCount->setObjectName("openListLogCount");
    m_logCount->setFixedHeight(15); m_logCount->setMinimumWidth(15); m_logCount->setAlignment(Qt::AlignCenter);
    footerLayout->addWidget(m_footerDot); footerLayout->addWidget(m_status,1);
    footerLayout->addWidget(m_updatedAt); footerLayout->addWidget(m_logButton); footerLayout->addWidget(m_logCount);
    rootLayout->addWidget(footer);

    // ---------- 日志抽屉（覆盖层，不参与布局） ----------
    m_scrim = new QFrame(this); m_scrim->setObjectName("openListScrim");
    m_scrim->hide(); m_scrim->installEventFilter(this);
    m_logSheet = new QFrame(this); m_logSheet->setObjectName("openListLogSheet"); m_logSheet->hide();
    auto *sheetLayout = new QVBoxLayout(m_logSheet); sheetLayout->setContentsMargins(0,0,0,0); sheetLayout->setSpacing(0);
    auto *logHead = new QFrame(m_logSheet); logHead->setObjectName("openListLogHead"); logHead->setFixedHeight(52);
    auto *logHeadLayout = new QHBoxLayout(logHead); logHeadLayout->setContentsMargins(15,0,14,0); logHeadLayout->setSpacing(8);
    auto *logMark = new QLabel(logHead); logMark->setFixedSize(27,27); logMark->setAlignment(Qt::AlignCenter);
    logMark->setPixmap(tilePixmap("terminal", QColor("#89C2FF"), QColor("#33506E"), QColor(), 27, 8));
    auto *logCopy = new QVBoxLayout; logCopy->setContentsMargins(0,0,0,0); logCopy->setSpacing(2);
    auto *logTitle = new QLabel(QStringLiteral("运行日志"), logHead);
    logTitle->setStyleSheet("font-size:11px;font-weight:600;color:#ECF5FD;");
    auto *logSub = new QLabel(QStringLiteral("实时记录 · 最近 %1 条").arg(LogHistoryLimit), logHead);
    logSub->setStyleSheet("font-size:9px;color:#7F97AD;");
    logCopy->addWidget(logTitle); logCopy->addWidget(logSub);
    auto *liveBadge = new QLabel(QStringLiteral("LIVE"), logHead);
    liveBadge->setStyleSheet("font-size:9px;font-weight:700;color:#7FDCB0;");
    m_logFilters.clear();
    const QStringList filterNames = {QStringLiteral("全部"), QStringLiteral("INFO"), QStringLiteral("OK"), QStringLiteral("WARN")};
    for (int i = 0; i < filterNames.size(); ++i) {
        auto *filterButton = new QPushButton(filterNames[i], logHead);
        filterButton->setObjectName(QString("openListLogFilter%1").arg(i));
        filterButton->setCheckable(true); filterButton->setChecked(i == 0);
        filterButton->setCursor(Qt::PointingHandCursor);
        connect(filterButton,&QPushButton::clicked,this,[this,i] { setLogFilter(static_cast<LogFilter>(i)); });
        m_logFilters.append(filterButton);
        logHeadLayout->addWidget(filterButton);
    }
    auto *logClear = new QPushButton(QStringLiteral("清空"), logHead); logClear->setObjectName("openListLogClear");
    logClear->setCursor(Qt::PointingHandCursor);
    auto *logClose = new QPushButton(logHead); logClose->setObjectName("openListLogClose");
    logClose->setIcon(QIcon(glyphPixmap("x", QColor("#8EA4B9"), 13)));
    logClose->setIconSize(QSize(13,13)); logClose->setFixedSize(24,24); logClose->setCursor(Qt::PointingHandCursor);
    logHeadLayout->addWidget(logMark); logHeadLayout->addLayout(logCopy);
    logHeadLayout->addStretch(); logHeadLayout->addWidget(liveBadge);
    logHeadLayout->addWidget(logClear); logHeadLayout->addWidget(logClose);
    sheetLayout->addWidget(logHead);
    m_log = new QPlainTextEdit(m_logSheet); m_log->setObjectName("openListLog");
    m_log->setReadOnly(true); m_log->setMaximumBlockCount(LogHistoryLimit); m_log->setFrameShape(QFrame::NoFrame);
    sheetLayout->addWidget(m_log,1);
    connect(logClear,&QPushButton::clicked,this,[this] {
        m_logTimer->stop();
        m_logEntries.clear();
        m_logSummaryDirty = true;
        rebuildLog();
        updateLogPresentation();
    });
    connect(logClose,&QPushButton::clicked,this,[this] { toggleLogSheet(false); });
    connect(m_logButton,&QPushButton::clicked,this,[this] { toggleLogSheet(!m_logOpen); });
    connect(m_openLogInline,&QPushButton::clicked,this,[this] { toggleLogSheet(true); });
    connect(m_clearSelection,&QPushButton::clicked,this,&OpenListWindow::clearSelectionState);
    connect(m_backToSelection,&QPushButton::clicked,this,[this] { showTaskView(TaskView::Selection); });
    auto *escapeShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escapeShortcut,&QShortcut::activated,this,[this] { if (m_logOpen) toggleLogSheet(false); });
    auto *slashShortcut = new QShortcut(QKeySequence(QStringLiteral("/")), this);
    connect(slashShortcut,&QShortcut::activated,this,[this] {
        if (!m_search->isEnabled()) return;
        m_search->setFocus(Qt::ShortcutFocusReason);
    });

    setStyleSheet(AppTheme::style(QStringLiteral(R"(
        QWidget#openListWindow { background:#F4F8FC; }
        QFrame#openListHeader { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #EAFFFFFF,stop:1 #ADFCFEFF); border-bottom:1px solid #E2ECF6; }
        QLabel#openListBrandMark { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #62A8FF,stop:0.48 #3383F3,stop:1 #1F68DA); border-radius:13px; }
        QLabel#openListBrandTag { color:#4D8BD8; background:#EFF7FF; border:1px solid #D9EAFF; border-radius:5px; padding:2px 5px; font-size:9px; font-weight:700; }
        QFrame#openListDevicePill { background:#D9FFFFFF; border:1px solid #E5EDF6; border-radius:13px; }
        QLabel#openListDeviceAvatar { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #F0F8FF,stop:1 #E4F1FF); border:1px solid #D9EAFF; border-radius:9px; }
        QPushButton#openListRefresh { background:#FFFFFF; color:#556A80; border:1px solid #E2EBF4; border-radius:11px; padding:0 14px; min-height:36px; font-size:11.5px; font-weight:500; }
        QPushButton#openListRefresh:hover { color:${accent}; border-color:#B9D8FA; background:#F7FBFF; }
        QPushButton#openListRefresh:disabled { color:#A9B5C1; border-color:#EDF2F7; background:#F8FAFC; }
        QGroupBox#openListFilesCard { background:#FFFFFF; border:1px solid #E0EBF5; border-radius:20px; margin-top:0px; padding:0px; font-weight:normal; }
        QGroupBox#openListFilesCard::title { color:transparent; subcontrol-origin:margin; }
        QFrame#openListTaskPanel { background:#FFFFFF; border:1px solid #E0EBF5; border-radius:20px; }
        QFrame#openListBrowserHead { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #FFFFFF,stop:1 #FDFEFE); border-bottom:1px solid #F0F5FA; }
        QFrame#openListSearchBox { background:#F6F9FD; border:1px solid #E6EEF7; border-radius:12px; }
        QLineEdit#openListSearch { background:transparent; border:0; color:#31455B; font-size:12.5px; padding:0; }
        QLineEdit#openListSearch:disabled { color:#A4B3C2; }
        QLabel#openListSearchKbd { background:#FFFFFF; border:1px solid #E1EAF3; border-radius:5px; color:#9AABBB; font-size:9px; font-family:"Consolas"; }
        QPushButton#openListUp { background:#F7FAFD; border:1px solid #E7EEF6; border-radius:9px; }
        QPushButton#openListUp:hover { background:#F3F9FF; border-color:#CFE5FD; }
        QPushButton#openListUp:disabled { color:#C2CEDA; border-color:#EEF3F8; background:#FAFCFE; }
        QLabel#openListCountPill { color:#7990A7; background:#F4F8FC; border:1px solid #E9F0F7; border-radius:9px; padding:3px 8px; font-size:10px; font-weight:600; }
        QPushButton#openListSelectAll { color:#7C90A5; border:1px solid #E4EDF6; background:#F8FBFE; border-radius:9px; padding:2px 8px; font-size:9px; font-weight:600; }
        QPushButton#openListSelectAll:hover { color:${accent}; border-color:#CFE4FB; background:#F1F8FF; }
        QPushButton#openListSelectAll:checked { color:${accent}; border-color:#BCD9F9; background:#ECF5FF; }
        QTableView#openListFiles { background:#FFFFFF; color:#293C52; border:0; gridline-color:transparent; font-size:12.5px; }
        QTableView#openListFiles::item { padding:4px 6px; }
        QTableView#openListFiles::item:hover { background:#F8FBFF; }
        QTableView#openListFiles::item:selected { background:#F2F8FF; color:#293C52; }
        QTableView#openListFiles::item:disabled { color:#B7C6D5; }
        QFrame#openListCardFooter { background:#FDFEFE; border-top:1px solid #EFF5FA; }
        QLabel#openListStatusPill { font-size:9.5px; font-weight:600; padding:0 9px; }
        QFrame#openListSelectionEmpty { border:1px dashed #DCE8F5; border-radius:10px; background:#FAFDFF; }
        QScrollArea#openListSelectionScroll, QScrollArea#openListSelectionScroll > QWidget > QWidget { background:transparent; }
        QScrollArea#openListSelectionScroll QScrollBar:vertical { background:transparent; width:5px; margin:1px 0; }
        QScrollArea#openListSelectionScroll QScrollBar::handle:vertical { background:#D9E6F3; border-radius:2px; min-height:24px; }
        QScrollArea#openListSelectionScroll QScrollBar::handle:vertical:hover { background:#BFD5EA; }
        QScrollArea#openListSelectionScroll QScrollBar::add-line:vertical, QScrollArea#openListSelectionScroll QScrollBar::sub-line:vertical { height:0; }
        QScrollArea#openListSelectionScroll QScrollBar::add-page:vertical, QScrollArea#openListSelectionScroll QScrollBar::sub-page:vertical { background:transparent; }
        QListView#openListQueueScroll { background:transparent; border:0; }
        QListView#openListQueueScroll QScrollBar:vertical { background:transparent; width:5px; margin:1px 0; }
        QListView#openListQueueScroll QScrollBar::handle:vertical { background:#D9E6F3; border-radius:2px; min-height:24px; }
        QListView#openListQueueScroll QScrollBar::handle:vertical:hover { background:#BFD5EA; }
        QListView#openListQueueScroll QScrollBar::add-line:vertical, QListView#openListQueueScroll QScrollBar::sub-line:vertical { height:0; }
        QListView#openListQueueScroll QScrollBar::add-page:vertical, QListView#openListQueueScroll QScrollBar::sub-page:vertical { background:transparent; }
        QFrame#openListTargetStrip { background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #F7FBFF,stop:1 #F4F9FF); border:1px solid #E9F2FB; border-radius:10px; }
        QPushButton#openListInstallSelected, QPushButton#openListAddToInstallQueue { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #4B97FA,stop:0.54 ${accent},stop:1 #226EDB); color:#FFFFFF; border:1px solid #2C7CE9; border-radius:10px; min-height:36px; font-size:11.5px; font-weight:600; }
        QPushButton#openListInstallSelected:hover, QPushButton#openListAddToInstallQueue:hover { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #5AA3FF,stop:0.54 #3B8BF2,stop:1 #2A77E3); }
        QPushButton#openListInstallSelected:disabled, QPushButton#openListAddToInstallQueue:disabled { background:#EFF4F9; color:#A6B5C4; border-color:#E7EEF6; }
        QPushButton#openListAddToInstallQueue { min-height:31px; font-size:10px; }
        QPushButton#openListTransferSelected, QPushButton#openListTransferDesktop, QPushButton#openListBackToSelection { background:#FFFFFF; color:#536A81; border:1px solid #E1EBF5; border-radius:9px; min-height:30px; font-size:10.5px; }
        QPushButton#openListTransferSelected:hover, QPushButton#openListTransferDesktop:hover, QPushButton#openListBackToSelection:hover { color:${accent}; border-color:#C2DCFA; background:#F8FBFF; }
        QPushButton#openListTransferSelected:disabled, QPushButton#openListTransferDesktop:disabled { color:#B3C0CD; background:#FAFCFE; border-color:#EDF2F7; }
        QPushButton#openListClearSelection { background:transparent; border:0; color:#92A3B5; font-size:9.5px; padding:2px 5px; border-radius:5px; }
        QPushButton#openListClearSelection:hover { color:#D05B5B; background:#FFF4F4; }
        QPushButton#openListCancel { background:#FFFAFA; color:#BC5C5C; border:1px solid #F5DEDE; border-radius:9px; min-height:31px; font-size:10px; }
        QPushButton#openListCancel:hover { color:#D24A4A; background:#FFF3F3; border-color:#EFC9C9; }
        QPushButton#openListCancel:disabled { color:#C9A9A9; background:#FBF7F7; border-color:#F3E7E7; }
        QPushButton#openListInstallMt { background:transparent; border:0; border-radius:10px; }
        QPushButton#openListInstallMt:hover { background:#F8FBFF; }
        QPushButton#openListInstallMt:disabled { background:transparent; }
        QFrame#openListRecent { border:1px solid #EDF4FB; border-radius:12px; background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #FBFDFF,stop:1 #F7FBFF); }
        QPushButton#openListOpenLog { background:transparent; border:0; color:#7FA8D9; font-size:9px; padding:2px; }
        QPushButton#openListOpenLog:hover { color:${accent}; }
        QFrame#openListFooter { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #A3FFFFFF,stop:1 #D1FBFDFF); border-top:1px solid #E3EDF6; }
        QPushButton#openListLogTrigger { background:#FFFFFF; color:#6A7E93; border:1px solid #E5EDF5; border-radius:8px; padding:4px 9px; font-size:9.5px; }
        QPushButton#openListLogTrigger:hover { color:${accent}; border-color:#CBE0F8; background:#F9FCFF; }
        QLabel#openListLogCount { background:#EDF5FF; color:#5D98D9; border-radius:4px; font-size:8.5px; font-weight:700; padding:0 3px; }
        QFrame#openListScrim { background:#730D1F33; }
        QFrame#openListLogSheet { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #112137,stop:0.68 #0D1A2B,stop:1 #0B1726); border:1px solid #3D5A78; border-radius:17px; }
        QFrame#openListLogHead { background:transparent; border-bottom:1px solid #22384F; }
        QPushButton#openListLogFilter { color:#7F97AD; background:transparent; border:1px solid #2C4257; border-radius:10px; padding:3px 9px; font-size:9px; font-weight:600; }
        QPushButton#openListLogFilter:hover { color:#C6DCF0; border-color:#3D5A78; }
        QPushButton#openListLogFilter:checked { color:#0D1A2B; background:#8FC1F2; border-color:#8FC1F2; }
        QPushButton#openListLogClear { color:#93A8BD; background:transparent; border:1px solid #2C4257; border-radius:6px; padding:3px 8px; font-size:9px; }
        QPushButton#openListLogClear:hover { color:#DCEBF8; border-color:#3D5A78; background:#1A3049; }
        QPushButton#openListLogClose { background:transparent; border:0; border-radius:6px; }
        QPlainTextEdit#openListLog { background:transparent; color:#BED0E1; border:0; font-family:"Cascadia Code","Consolas","Microsoft YaHei UI"; font-size:10px; selection-background-color:#2A4057; }
        QScrollBar:vertical { background:transparent; width:6px; margin:2px 2px 2px 0; }
        QScrollBar::handle:vertical { background:#D3E0EC; border-radius:3px; min-height:30px; }
        QScrollBar::handle:vertical:hover { background:#B9CDE0; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
        QPlainTextEdit#openListLog QScrollBar::handle:vertical { background:#2A4057; }
        QProgressBar#openListProgress { border:0; background:#EAF2FA; border-radius:3px; min-height:6px; max-height:6px; }
        QProgressBar#openListProgress::chunk { background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #4D9CFF,stop:0.6 ${accent},stop:1 #2476E7); border-radius:3px; }
    )")));
    updateDrawerGeometry();
    updateRecent();
}

void OpenListWindow::render(bool preserveScroll) {
    m_renderTimer->stop();
    m_searchTimer->stop();
    const int scrollValue = preserveScroll ? m_table->verticalScrollBar()->value() : 0;
    const auto filter = m_search->text().trimmed();
    QList<int> visibleEntries;
    if (filter.isEmpty()) {
        visibleEntries = m_childrenByParent.value(m_currentDirectory);
    } else {
        visibleEntries.reserve(m_entries.size());
        for (int index = 0; index < m_entries.size(); ++index)
            if (m_entries.at(index).relativePath.contains(filter, Qt::CaseInsensitive)) visibleEntries.append(index);
    }
    {
        // Reset and restore view selection without changing the cross-directory business state.
        const QSignalBlocker blocker(m_table->selectionModel());
        m_filesModel->setRows(m_entries, visibleEntries, m_childrenByParent, m_selectedPaths,
                              m_listingComplete, m_listingRevision);
        QItemSelection selection;
        int first = -1;
        for (int row = 0; row <= visibleEntries.size(); ++row) {
            const bool checked = row < visibleEntries.size() && m_filesModel->isChecked(row);
            if (checked && first < 0) first = row;
            if (!checked && first >= 0) {
                selection.select(m_filesModel->index(first, 0), m_filesModel->index(row - 1, 3));
                first = -1;
            }
        }
        m_table->selectionModel()->select(selection, QItemSelectionModel::Select);
    }
    m_table->verticalScrollBar()->setValue(scrollValue);
    m_directory->setText(m_currentDirectory.isEmpty() ? QStringLiteral("秋白工作室")
                                                     : QStringLiteral("秋白工作室 / %1").arg(m_currentDirectory));
    updateFilesEnabled();
    updateCount();
}

void OpenListWindow::updateFilesEnabled() {
    const bool browse = canBrowseFiles();
    const bool enabled = browse && !m_searchTimer->isActive();
    m_table->setEnabled(enabled);
    m_search->setEnabled(browse);
    m_up->setEnabled(browse && !m_currentDirectory.isEmpty());
    m_selectAll->setEnabled(enabled && m_filesModel->selectableRowCount() > 0);
    m_installSelected->setEnabled(enabled && !m_busy);
    m_transferSelected->setEnabled(enabled && !m_busy);
    m_transferDesktop->setEnabled(enabled && !m_busy);
    m_addToQueue->setEnabled(enabled && canAppendQueue() && !m_pickedPaths.isEmpty());
}

void OpenListWindow::updateCount() {
    m_selectionTimer->stop();
    const qint64 total = m_selectedBytes;
    const bool unknown = m_selectedUnknownSizes > 0;
    const auto filter = m_search->text().trimmed();
    const int rows = m_filesModel->rowCount();
    m_pill->setText(rows > 0 ? QStringLiteral("%1 项").arg(rows) : QStringLiteral("—"));
    if (rows == 0) m_count->setText(filter.isEmpty() ? QStringLiteral("暂无资源") : QStringLiteral("没有匹配的资源"));
    else if (m_selectedPaths.isEmpty()) m_count->setText(QStringLiteral("共 %1 项资源").arg(rows));
    else {
        m_count->setText(QStringLiteral("共 %1 项资源 · 已选 %2 项 · 合计 %3")
                             .arg(rows).arg(m_selectedPaths.size())
                             .arg(unknown ? QStringLiteral("大小未知") : QLocale().formattedDataSize(total)));
    }
    updateSelectionPanel(total, unknown);
    m_addToQueue->setEnabled(canAppendQueue() && !m_searchTimer->isActive() && !m_pickedPaths.isEmpty());
}

void OpenListWindow::updateDevice() {
    auto *devices = DeviceManager::instance();
    const bool targeting = m_busy && !m_serial.isEmpty();
    const bool adb = devices->currentMode() == DeviceManager::ADB;
    const QString serial = targeting ? m_serial : adb ? devices->deviceSerial() : QString();
    const QString name = serial.isEmpty() ? QStringLiteral("未检测设备") : serial;
    m_deviceName->setText(name);
    m_targetName->setText(name);
    const QString stateColor = targeting ? QStringLiteral("#F0A42A") : adb ? QStringLiteral("#25C06F") : QStringLiteral("#9AA8B5");
    const QString stateText = targeting ? QStringLiteral("任务执行中") : adb ? QStringLiteral("ADB 已授权") : QStringLiteral("未连接");
    m_deviceState->setText(stateText);
    m_deviceState->setStyleSheet(QStringLiteral("color:%1;").arg(stateColor));
    m_deviceDot->setStyleSheet(QStringLiteral("background:%1;border:2px solid #FFFFFF;border-radius:4px;").arg(stateColor));
    m_targetState->setText(targeting ? QStringLiteral("执行中") : adb ? QStringLiteral("已授权") : QStringLiteral("未连接"));
    m_targetState->setStyleSheet(QStringLiteral("color:%1;").arg(stateColor));
}

void OpenListWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateDrawerGeometry();
}

bool OpenListWindow::eventFilter(QObject *watched, QEvent *event) {
    if (m_selectionScroll && (watched == m_selectionScroll->viewport() || watched == m_selectionList)
        && event->type() == QEvent::Resize) {
        updateSelectionRows();
    }
    if (watched == m_scrim && event->type() == QEvent::MouseButtonPress) {
        toggleLogSheet(false);
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

QPixmap OpenListWindow::glyphPixmap(const QString &name, const QColor &color, int size) const {
    const qreal dpr = devicePixelRatioF();
    const QString key = QStringLiteral("%1|%2|%3|%4")
        .arg(name, color.name(QColor::HexArgb)).arg(size).arg(dpr, 0, 'f', 3);
    const auto cached = m_glyphCache.constFind(key);
    if (cached != m_glyphCache.constEnd()) return cached.value();
    const QPixmap pixmap = UIHelper::menuIcon(name, color, dpr).pixmap(QSize(size, size));
    if (m_glyphCache.size() >= 256) m_glyphCache.clear();
    m_glyphCache.insert(key, pixmap);
    return pixmap;
}

QPixmap OpenListWindow::tilePixmap(const QString &name, const QColor &glyph, const QColor &bg, const QColor &border, int size, int radius) const {
    const qreal dpr = devicePixelRatioF();
    const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
        .arg(name, glyph.name(QColor::HexArgb), bg.name(QColor::HexArgb),
             border.name(QColor::HexArgb)).arg(size).arg(radius).arg(dpr, 0, 'f', 3);
    const auto cached = m_tileCache.constFind(key);
    if (cached != m_tileCache.constEnd()) return cached.value();
    QPixmap canvas(qRound(size * dpr), qRound(size * dpr));
    canvas.setDevicePixelRatio(dpr); canvas.fill(Qt::transparent);
    QPainter painter(&canvas); painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen); painter.setBrush(bg);
    painter.drawRoundedRect(QRectF(0.5, 0.5, size - 1, size - 1), radius, radius);
    if (border.isValid()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(border, 1));
        painter.drawRoundedRect(QRectF(1, 1, size - 2, size - 2), radius, radius);
    }
    const QPixmap icon = glyphPixmap(name, glyph, qRound(size * 0.48));
    if (!icon.isNull()) {
        const qreal glyphRatio = icon.devicePixelRatio() > 0 ? icon.devicePixelRatio() : 1;
        const int logicalWidth = qRound(icon.width() / glyphRatio);
        const int logicalHeight = qRound(icon.height() / glyphRatio);
        painter.drawPixmap(QPoint((size - logicalWidth) / 2, (size - logicalHeight) / 2), icon);
    }
    painter.end();
    if (m_tileCache.size() >= 256) m_tileCache.clear();
    m_tileCache.insert(key, canvas);
    return canvas;
}

QPixmap OpenListWindow::typeTilePixmap(const OpenList::Entry &entry, int size) const {
    const int radius = qRound(size * 0.3);
    if (entry.directory)
        return tilePixmap("folder", AppTheme::Accent, QColor("#EDF6FF"), QColor("#D8E9FF"), size, radius);
    const QString lower = entry.name.toLower();
    if (lower.endsWith(QStringLiteral(".apk")))
        return tilePixmap("package", QColor("#139A56"), QColor("#EDFAF3"), QColor("#D7F1E2"), size, radius);
    if (lower.endsWith(QStringLiteral(".zip")))
        return tilePixmap("archive", QColor("#6E5AE6"), QColor("#F5F2FF"), QColor("#E5DDFF"), size, radius);
    if (lower.endsWith(QStringLiteral(".sh")))
        return tilePixmap("terminal", QColor("#D07A12"), QColor("#FFF8EB"), QColor("#FBE9C9"), size, radius);
    return tilePixmap("file", QColor("#64778D"), QColor("#F6F9FC"), QColor("#E6EDF4"), size, radius);
}

void OpenListWindow::updateSelectionPanel(qint64 total, bool unknown) {
    const int count = m_pickedPaths.size();
    m_selectionMeta->setText(count == 0 ? QString()
        : QStringLiteral("%1 项 · %2").arg(count)
              .arg(unknown ? QStringLiteral("大小未知") : QLocale().formattedDataSize(total)));
    m_clearSelection->setVisible(count > 0);
    m_selectionEmpty->setVisible(count == 0);
    // 已选列表高度由布局分配：空间充足时最多显示三行完整条目，
    // 空间不足时缩小滚动；不能固定高度，否则会与下方控件重叠。
    const int stride = SelectionRowHeight + SelectionRowSpacing;
    m_selectionList->setMinimumHeight(count > 0 ? SelectionTopMargin + count * stride - SelectionRowSpacing : 0);
    m_selectionScroll->setVisible(count > 0);
    if (count > 0) {
        const int visibleRows = qMin(count, MaxVisibleSelectionRows);
        const int naturalHeight = SelectionTopMargin + visibleRows * stride - SelectionRowSpacing;
        m_selectionScroll->setMaximumHeight(naturalHeight);
        m_selectionScroll->setMinimumHeight(1);
    } else {
        m_selectionScroll->setMaximumHeight(0);
    }
    updateSelectionRows();
    const int selectable = m_filesModel->selectableRowCount();
    m_selectAll->setChecked(selectable > 0 && m_filesModel->checkedRowCount() == selectable);
}

void OpenListWindow::updateSelectionRows() {
    const int count = m_pickedPaths.size();
    const int stride = SelectionRowHeight + SelectionRowSpacing;
    const int top = m_selectionScroll->verticalScrollBar()->value();
    const int first = qMax(0, (top - SelectionTopMargin) / stride);
    const int viewportHeight = qMin(m_selectionScroll->viewport()->height(), m_selectionScroll->maximumHeight());
    const int needed = qMin(qMax(0, count - first), qMax(1, (viewportHeight + stride - 1) / stride + 1));
    for (int i = 0; i < needed; ++i) {
        if (i >= m_selectionRows.size()) {
            auto *widget = new QWidget(m_selectionList);
            widget->setObjectName(QStringLiteral("openListSelectionRow"));
            auto *layout = new QHBoxLayout(widget);
            layout->setContentsMargins(6, 3, 6, 3); layout->setSpacing(7);
            auto *tile = new QLabel(widget); tile->setFixedSize(20, 20); tile->setAlignment(Qt::AlignCenter);
            auto *name = new QLabel(widget);
            name->setObjectName(QStringLiteral("openListSelectionName"));
            name->setStyleSheet("font-size:10px;font-weight:500;color:#52677D;");
            auto *size = new QLabel(widget);
            size->setObjectName(QStringLiteral("openListSelectionSize"));
            size->setStyleSheet("font-size:9px;color:#9BAABA;");
            layout->addWidget(tile); layout->addWidget(name, 1); layout->addWidget(size);
            m_selectionRows.append({widget, tile, name, size});
        }
        auto &row = m_selectionRows[i];
        // Resolve by path: a newer listing may reorder entries before feedback runs.
        const int index = m_entryIndex.value(m_pickedPaths[first + i], -1);
        if (index < 0 || index >= m_entries.size()) { row.widget->hide(); continue; }
        const auto &entry = m_entries.at(index);
        row.widget->setGeometry(0, SelectionTopMargin + (first + i) * stride,
                                m_selectionList->width(), SelectionRowHeight);
        row.tile->setPixmap(typeTilePixmap(entry, 20));
        row.name->setText(QFontMetrics(row.name->font()).elidedText(entry.name, Qt::ElideMiddle, 132));
        row.size->setText(entry.directory ? QStringLiteral("文件夹") : entry.size >= 0
            ? QLocale().formattedDataSize(entry.size) : QStringLiteral("—"));
        row.widget->show();
    }
    for (int i = needed; i < m_selectionRows.size(); ++i) m_selectionRows[i].widget->hide();
}

void OpenListWindow::showTaskView(TaskView view) {
    m_idleView->setVisible(view == TaskView::Selection);
    m_runView->setVisible(view == TaskView::Running);
    m_successView->setVisible(view == TaskView::Result);
    // 执行中把底部最近动态让给任务队列；日志仍可从底部状态条打开。
    if (m_recentPanel) m_recentPanel->setVisible(view != TaskView::Running);
}

void OpenListWindow::showRunProgress() {
    if (!m_busy || (!m_activeDownloads && !m_mtTask) || (!m_mtTask && m_cancelled)) return;
    if (m_installingBatch && m_installer->busy()) return;
    if (!m_mtTask && m_queue.size() > 1) {
        updateBatchProgress();
        return;
    }
    if (!m_hasPendingProgress) return;
    m_hasPendingProgress = false;
    const auto progress = m_pendingProgress;
    const qint64 received = progress.received, total = progress.total;
    const double speed = progress.speed;
    m_progress->setRange(0, total > 0 ? 100 : 0);
    if (total > 0) {
        const int percent = received >= total ? 100 : qMin(99, int(received * 100 / total));
        m_progress->setValue(percent);
        m_runPercent->setText(QStringLiteral("%1%").arg(percent));
    } else {
        m_runPercent->setText(QStringLiteral("…"));
    }
    m_runStatsLeft->setText(QStringLiteral("%1 / %2").arg(QLocale().formattedDataSize(received),
        total >= 0 ? QLocale().formattedDataSize(total) : QStringLiteral("未知")));
    QString right = QStringLiteral("%1/s").arg(QLocale().formattedDataSize(qint64(speed)));
    if (speed > 1 && total > received)
        right += QStringLiteral(" · 剩余 %1s").arg(qMax<qint64>(1, qint64((total - received) / speed)));
    m_runStatsRight->setText(right);
    m_status->setText(progress.footer);
}

void OpenListWindow::updateBatchProgress() {
    double progress = m_processedDownloads, speed = 0;
    for (const auto &slot : m_downloadSlots) {
        if (slot.index < 0) continue;
        progress += slot.fraction;
        speed += slot.speed;
    }
    const int percent = qMin(99, int(progress * 100 / m_queue.size()));
    const QString activity = QStringLiteral("%1 项下载中").arg(m_activeDownloads);
    m_runFileName->setText(m_batchMode == BatchMode::DesktopTransfer ? QStringLiteral("下载到电脑桌面")
                                                                  : QStringLiteral("批量下载"));
    m_runFileSub->setText(activity);
    m_progress->setRange(0, 100);
    m_progress->setValue(percent);
    m_runPercent->setText(QStringLiteral("%1%").arg(percent));
    m_runStatsLeft->setText(QStringLiteral("已处理 %1/%2 项").arg(m_processedDownloads).arg(m_queue.size()));
    m_runStatsRight->setText(QStringLiteral("%1/s").arg(QLocale().formattedDataSize(qint64(speed))));
    m_status->setText(QStringLiteral("%1 · 已处理 %2/%3 项").arg(activity).arg(m_processedDownloads).arg(m_queue.size()));
}

void OpenListWindow::rebuildQueue(bool reset) {
    if (reset) {
        m_changedQueueRows.clear();
        m_queueModel->setEntries(m_queue);
        updateQueueVisibility();
        return;
    }
    if (m_changedQueueRows.isEmpty()) return;
#ifdef ORANGE_OPENLIST_TESTS
    m_queueScroll->setProperty("queueRowsInspected",
        m_queueScroll->property("queueRowsInspected").toLongLong() + m_changedQueueRows.size());
#endif
    for (int row : std::as_const(m_changedQueueRows)) {
        m_queueModel->setStatus(row, m_downloadResults.at(row).status);
        m_filesModel->setQueueStatus(m_queue.at(row).remotePath, m_downloadResults.at(row).status);
    }
    m_changedQueueRows.clear();

    int firstActive = m_queue.size();
    for (const auto &slot : m_downloadSlots)
        if (slot.index >= 0) firstActive = qMin(firstActive, slot.index);
    if (firstActive < m_queue.size())
        m_queueScroll->scrollTo(m_queueModel->index(firstActive), QAbstractItemView::EnsureVisible);
}

void OpenListWindow::updateQueueVisibility() {
    m_queueScroll->setMaximumHeight(13 + m_queue.size() * 23);
    m_queueScroll->setVisible(!m_queue.isEmpty());
}

bool OpenListWindow::acceptsLog(const LogEntry &entry) const {
    if (m_logFilter == LogFilter::All) return true;
    switch (entry.level) {
    case LogLevel::Info: return m_logFilter == LogFilter::Info;
    case LogLevel::Ok: return m_logFilter == LogFilter::Ok;
    case LogLevel::Warning: return m_logFilter == LogFilter::Warning;
    }
    return false;
}

QString OpenListWindow::logEntryHtml(const LogEntry &entry) {
    static const char *tags[] = {"INFO", "OK", "WARN"};
    static const char *tagColors[] = {"#80B8F6", "#6FD8A6", "#E8BD6C"};
    static const char *textColors[] = {"#BED0E1", "#B7DCCB", "#E8D0A6"};
    const int level = static_cast<int>(entry.level);
    QString text = entry.text.toHtmlEscaped();
    text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    return QStringLiteral(
        "<p style=\"margin:0;\"><span style=\"color:#637B92;\">%1</span>&nbsp;&nbsp;"
        "<span style=\"color:%2;font-weight:700;\">%3</span>&nbsp;&nbsp;"
        "<span style=\"color:%4;\">%5</span></p>")
        .arg(entry.time, tagColors[level], tags[level], textColors[level], text);
}

void OpenListWindow::updateLogPresentation() {
    if (m_logSummaryDirty) {
        m_logSummaryDirty = false;
        m_logCount->setText(m_logEntries.size() > 99 ? QStringLiteral("99+") : QString::number(m_logEntries.size()));
        m_logTotal->setText(QStringLiteral("共 %1 条").arg(m_logEntries.size()));
        updateRecent();
    }
    if (m_logOpen) flushLogEntries();
}

void OpenListWindow::flushLogEntries() {
    const int start = m_logEntries.size() - m_pendingLogEntries;
    const int count = qMin(LogBatchSize, m_pendingLogEntries);
    QString html;
    for (int i = start; i < start + count; ++i) {
        const auto &entry = m_logEntries.at(i);
        if (acceptsLog(entry)) html += logEntryHtml(entry);
    }
    m_pendingLogEntries -= count;
    if (m_pendingLogEntries > 0 && !m_logTimer->isActive()) m_logTimer->start();
    if (html.isEmpty() && m_evictedLogBlocks == 0) return;

    auto *scrollBar = m_log->verticalScrollBar();
    const bool atEnd = scrollBar->value() == scrollBar->maximum();
    QTextCursor cursor(m_log->document());
    cursor.beginEditBlock();
    if (m_evictedLogBlocks > 0) {
        // Each formatted entry is a single paragraph, including multi-line messages.
        const QTextBlock firstRetained = m_log->document()->findBlockByNumber(m_evictedLogBlocks);
        if (firstRetained.isValid()) cursor.setPosition(firstRetained.position(), QTextCursor::KeepAnchor);
        else cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
        m_evictedLogBlocks = 0;
    }
    if (!html.isEmpty()) {
        cursor.movePosition(QTextCursor::End);
        if (!m_log->document()->isEmpty()) cursor.insertBlock();
        cursor.insertHtml(html);
    }
    cursor.endEditBlock();
    if (atEnd) scrollBar->setValue(scrollBar->maximum());
}

void OpenListWindow::rebuildLog() {
    m_log->clear();
    m_pendingLogEntries = m_logEntries.size();
    m_evictedLogBlocks = 0;
    flushLogEntries();
}

void OpenListWindow::setLogFilter(LogFilter filter) {
    m_logFilter = filter;
    for (int i = 0; i < m_logFilters.size(); ++i)
        if (m_logFilters[i]) m_logFilters[i]->setChecked(i == static_cast<int>(filter));
    rebuildLog();
}

void OpenListWindow::toggleLogSheet(bool open) {
    if (m_logOpen == open) return;
    m_logOpen = open;
    m_scrim->setVisible(open);
    m_logSheet->setVisible(open);
    if (open) {
        m_scrim->raise();
        m_logSheet->raise();
        rebuildLog();
    }
}

void OpenListWindow::updateDrawerGeometry() {
    if (!m_scrim || !m_logSheet) return;
    const QSize size = this->size();
    m_scrim->setGeometry(0, 0, size.width(), size.height());
    m_logSheet->setGeometry(18, qMax(0, size.height() - 56 - 306), qMax(0, size.width() - 36), 306);
}

void OpenListWindow::updateRecent() {
    for (int i = 0; i < 3; ++i) {
        const int index = m_logEntries.size() - 3 + i;
        if (index < 0) {
            m_recentRow[i]->setText(i == 0 ? QStringLiteral("暂无动态") : QString());
            continue;
        }
        const auto &entry = m_logEntries[index];
        const QString text = entry.text.length() > 26 ? entry.text.left(26) + QStringLiteral("…") : entry.text;
        m_recentRow[i]->setText(QStringLiteral("• %1   %2").arg(text, entry.time.left(5)));
    }
}
