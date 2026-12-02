#include "visualflashwindow.h"
#include "../app/apptheme.h"
#include "log-update-buffer.h"

#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "elidedlabel.h"
#include "partitiontablemodel.h"
#include "processmanager.h"
#include "uihelper.h"
#include "visualflashpartitiondelegate.h"
#include "visualflashservice.h"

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
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableView>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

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
    const QStringList palette = mode == DeviceManager::ADB
        ? QStringList{QStringLiteral("#127645"), QStringLiteral("#E5F5ED")}
        : mode == DeviceManager::Fastboot
            ? QStringList{QStringLiteral("#6238A5"), QStringLiteral("#F0EAFC")}
            : QStringList{QStringLiteral("#566B82"), QStringLiteral("#EAF0F7")};
    return QStringLiteral("color:%1; background:%2; border-radius:4px;"
                          " padding:3px 7px; font-size:11px; font-weight:600;")
        .arg(palette.first(), palette.last());
}

QColor logColor(const QString &text)
{
    if (text.contains(QStringLiteral("失败")) || text.contains(QStringLiteral("错误")) ||
        text.contains(QStringLiteral("Error")) || text.contains(QStringLiteral("超时")))
        return QColor(QStringLiteral("#FFA8A2"));
    if (text.contains(QStringLiteral("完成")) || text.contains(QStringLiteral("成功")) ||
        text.contains(QStringLiteral("已获得")))
        return QColor(QStringLiteral("#9CE9BF"));
    if (text.startsWith(QStringLiteral("提示")) || text.startsWith(QStringLiteral("警告")) ||
        text.contains(QStringLiteral("请")))
        return QColor(QStringLiteral("#FFE09F"));
    return QColor(QStringLiteral("#E3EDF9"));
}

class FullAreaCheckBox : public QCheckBox
{
public:
    using QCheckBox::QCheckBox;

protected:
    bool hitButton(const QPoint &point) const override { return rect().contains(point); }
};

class ProtectionSwitch final : public FullAreaCheckBox
{
public:
    using FullAreaCheckBox::FullAreaCheckBox;

    QSize sizeHint() const override
    {
        return QSize(39 + fontMetrics().horizontalAdvance(text()), 31);
    }

    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF track(2, (height() - 16) / 2.0, 28, 16);
        if (hasFocus()) {
            painter.setPen(QPen(AppTheme::Accent, 1, Qt::DotLine));
            painter.drawRoundedRect(rect().adjusted(0, 2, -1, -3), 4, 4);
        }
        painter.setPen(Qt::NoPen);
        const QColor trackColor = !isEnabled() ? AppTheme::DisabledText
                                  : isChecked() ? AppTheme::AccentStrong : AppTheme::Subtle;
        painter.setBrush(trackColor);
        painter.drawRoundedRect(track, 8, 8);
        painter.setBrush(Qt::white);
        painter.drawEllipse(QRectF(isChecked() ? track.right() - 13 : track.x() + 3,
                                   track.y() + 3, 10, 10));
        painter.setPen(isEnabled() ? AppTheme::OutlineInk : AppTheme::Subtle);
        painter.drawText(rect().adjusted(36, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text());
    }
};

class PartitionHeaderCheckBox final : public FullAreaCheckBox
{
public:
    explicit PartitionHeaderCheckBox(QWidget *parent) : FullAreaCheckBox(parent)
    {
        setTristate(true);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void nextCheckState() override
    {
        setCheckState(checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const bool hovered = isDown() || (isEnabled() && underMouse());
        painter.fillRect(rect().adjusted(0, 1, 0, -1),
                         hovered ? AppTheme::BlueBackground : QColor(244, 247, 251));
        VisualFlashPartitionDelegate::paintCheckBox(&painter, rect(), checkState(), isEnabled());
        if (hasFocus()) {
            painter.setPen(QPen(AppTheme::Accent, 1, Qt::DotLine));
            painter.drawRect(rect().adjusted(3, 3, -4, -4));
        }
    }
};

void setMenuIcon(QPushButton *button, const QString &name, const QColor &color)
{
    button->setIcon(UIHelper::menuIcon(name, color, button->devicePixelRatioF()));
    button->setIconSize(QSize(16, 16));
}

QLabel *iconTile(const QString &name, const QColor &color, int size, QWidget *parent)
{
    auto *tile = new QLabel(parent);
    tile->setProperty("role", QStringLiteral("iconTile"));
    tile->setAlignment(Qt::AlignCenter);
    tile->setFixedSize(size, size);
    const QSize iconSize = size > 32 ? QSize(22, 22) : QSize(16, 16);
    const qreal ratio = parent->devicePixelRatioF();
    tile->setPixmap(UIHelper::menuIcon(name, color, ratio).pixmap(iconSize, ratio));
    return tile;
}

QString visualFlashStyle()
{
    return AppTheme::style(QStringLiteral(R"(
        VisualFlashWindow { background:#EDF2F8; color:#182D44; }
        QFrame#DeviceCard, QFrame#TableCard, QFrame#VisualFlashFooter {
            background:#FFFFFF; border:1px solid #DCE5F0; border-radius:10px;
        }
        QFrame#DeviceCard {
            background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #F3F8FF,stop:0.56 #FFFFFF);
        }
        QLabel[role="iconTile"] { background:#E8F1FF; border-radius:7px; }
        QLabel[role="heading"] { color:#182D44; font-size:14px; font-weight:700; }
        QLabel[role="deviceName"] { color:#182D44; font-size:15px; font-weight:700; }
        QLabel[role="deviceValue"] { color:#294560; font-weight:600; }
        QLabel[role="subtle"], QLabel[role="mono"] { color:#566B82; }
        QLabel[role="mono"], QLabel[role="progressPercent"] {
            font-family:"Cascadia Mono","Consolas"; font-size:11px;
        }
        QLabel[role="progressPercent"] { color:${accentStrong}; font-weight:700; }
        QLabel[role="selection"] {
            color:${accentStrong}; background:#EBF3FF; padding:3px 8px;
            border-radius:5px; font-weight:700;
        }
        QLineEdit#VisualFlashSearchEdit {
            min-height:19px; padding:5px 5px 5px 3px; color:#294560;
            border:1px solid #D9E4F0; border-radius:6px; background:#F5F8FC;
        }
        QLineEdit#VisualFlashSearchEdit:focus { border-color:${accent}; }
        QFrame#TableFoot, QFrame#VisualFlashProgressStrip { background:#F8FAFD; }
        QFrame#TableFoot { border-top:1px solid #E7EDF5; }
        QFrame#VisualFlashProgressStrip { border-bottom:1px solid #E7EDF5; }
        QHeaderView::section {
            background:#F4F7FB; color:#49617B; border:none;
            border-top:1px solid #E2E9F2; border-bottom:1px solid #E2E9F2;
            padding:2px 7px; font-size:11px; font-weight:600;
        }
        QPushButton {
            min-height:19px; padding:5px 10px; border:1px solid #D4DEEB; border-radius:6px;
            background:#FFFFFF; color:#314B63; font-weight:600;
        }
        QPushButton:hover:enabled { background:#F1F7FF; border-color:#9EBCE3; color:${accentStrong}; }
        QPushButton:focus:enabled { border-color:${accent}; }
        QPushButton[tone="quiet"] { background:transparent; border-color:transparent; color:#526B85; }
        QPushButton[tone="quiet"]:hover:enabled, QPushButton[tone="quiet"]:focus:enabled {
            background:#EAF2FC; border-color:#BCD3F1; color:${accentStrong};
        }
        QPushButton[tone="primary"] { color:#FFFFFF; background:${accentStrong}; border-color:${accentStrong}; }
        QPushButton[tone="primary"]:hover:enabled { color:#FFFFFF; background:#1955AD; border-color:#1955AD; }
        QPushButton[tone="primary"]:focus:enabled { border-color:#8FB8FC; }
        QPushButton[tone="danger"] { color:#B42318; border-color:#EAD1CF; }
        QPushButton[tone="danger"]:hover:enabled { color:#B42318; background:#FFF2F0; border-color:#E6AAA3; }
        QPushButton:disabled, QPushButton[tone]:disabled {
            color:#75889D; background:#F5F7FA; border-color:#E7EDF4;
        }
        QProgressBar { background:#E5EDF8; border:none; border-radius:3px; }
        QProgressBar::chunk { background:${accent}; border-radius:3px; }
        QFrame#VisualFlashLogPanel { background:#F8FAFD; border:1px solid #DCE5F0; border-radius:9px; }
        QFrame#VisualFlashLogPanel[expanded="true"] { background:#172A40; border-color:#22384F; }
        QFrame#VisualFlashLogPanel[expanded="true"] QLabel#VisualFlashLogTitle { color:#EDF4FD; }
        QFrame#VisualFlashLogPanel[expanded="true"] QPushButton[tone="quiet"] {
            background:transparent; border-color:transparent; color:#D1DFEC;
        }
        QFrame#VisualFlashLogPanel[expanded="true"] QPushButton[tone="quiet"]:hover,
        QFrame#VisualFlashLogPanel[expanded="true"] QPushButton[tone="quiet"]:focus {
            background:#263F5A; border-color:#557290;
        }
        QPlainTextEdit#VisualFlashLogTextBox {
            background:#172A40; color:#E3EDF9; border:none; border-top:1px solid #314A66;
            border-bottom-left-radius:8px; border-bottom-right-radius:8px;
        }
    )"));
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

VisualFlashWindow::VisualFlashWindow(QWidget *launcher, QWidget *pageParent)
    : QWidget(pageParent, pageParent ? Qt::Widget : Qt::Window), m_launcher(launcher)
{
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
    m_tableReadTimer = new QTimer(this);
    m_tableReadTimer->setSingleShot(true);
    connect(m_tableReadTimer, &QTimer::timeout, this, &VisualFlashWindow::autoReadTable);

    setupUi();
    updateDeviceCard();
    updateSummary();
    updateActions();

    connect(m_service, &VisualFlashService::log, this, &VisualFlashWindow::appendLog);
    connect(m_service, &VisualFlashService::tableReady, this,
            [this](const VisualFlash::TableSnapshot &table) {
        const auto mode = table.mode == QStringLiteral("ADB") ? DeviceManager::ADB
                                                               : DeviceManager::Fastboot;
        if (!m_readTargetChanged && table.serial == m_detectedSerial && mode == m_detectedMode)
            applyTable(table);
    });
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
            m_percent->setText(QStringLiteral("—"));
            return;
        }
        m_progress->setRange(0, 100);
        m_progress->setValue(percent);
        m_progress->setFormat(QStringLiteral("%p%"));
        m_percent->setText(QStringLiteral("%1%").arg(percent));
    });
    connect(m_service, &VisualFlashService::progressInfoChanged, this, [this](QString info) {
        info.replace(QStringLiteral("Time:"), QStringLiteral("用时 "));
        if (info.endsWith(QLatin1Char('s'))) info.chop(1);
        m_progressInfo->setText(info + QStringLiteral(" 秒"));
    });
    connect(m_service, &VisualFlashService::finished, this,
            &VisualFlashWindow::onServiceFinished);

    auto *manager = DeviceManager::instance();
    connect(manager, &DeviceManager::deviceModeChanged, this, &VisualFlashWindow::onDeviceChanged);
    connect(manager, &DeviceManager::deviceListChanged, this, &VisualFlashWindow::onDeviceChanged);
    connect(manager, &DeviceManager::deviceSelectionChanged, this, &VisualFlashWindow::onDeviceChanged);
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, [this](bool held) {
        if (!held) scheduleTableRead();
    });
    connect(ProcessManager::events(), &ProcessManager::deviceProcessesChanged,
            this, &VisualFlashWindow::scheduleTableRead);
}

VisualFlashWindow::~VisualFlashWindow()
{
    m_monitoring.reset();
}

void VisualFlashWindow::updateMonitoringReference()
{
    const bool needed = isVisible() || isBusy();
    if (needed == bool(m_monitoring)) return;
    if (needed) m_monitoring = DeviceManager::instance()->acquireMonitoring(
        DeviceManager::MonitoringMode::Full, DeviceManager::AdbDetails::OnDemand);
    else m_monitoring.reset();
}

bool VisualFlashWindow::isBusy() const
{
    return m_service && m_service->isBusy();
}

void VisualFlashWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);
    const QColor accent = AppTheme::AccentStrong;
    const QColor secondary(QStringLiteral("#526B85"));
    const auto label = [](const QString &text, const char *role, QWidget *parent) {
        auto *widget = new QLabel(text, parent);
        widget->setProperty("role", QString::fromLatin1(role));
        return widget;
    };
    const auto button = [this](const QString &text, const char *name, const char *tone) {
        auto *widget = new QPushButton(text, this);
        widget->setObjectName(QString::fromLatin1(name));
        widget->setProperty("tone", QString::fromLatin1(tone));
        widget->setCursor(Qt::PointingHandCursor);
        return widget;
    };

    auto *device = new QFrame(this);
    device->setObjectName(QStringLiteral("DeviceCard"));
    auto *deviceLayout = new QHBoxLayout(device);
    deviceLayout->setContentsMargins(13, 9, 13, 9);
    deviceLayout->setSpacing(10);
    deviceLayout->addWidget(iconTile(QStringLiteral("smartphone"), accent, 40, device));
    auto *identity = new QVBoxLayout;
    identity->setSpacing(2);
    m_deviceName = new ElidedLabel(device);
    m_deviceName->setProperty("role", QStringLiteral("deviceName"));
    m_deviceSerial = new ElidedLabel(device);
    m_deviceSerial->setProperty("role", QStringLiteral("mono"));
    identity->addWidget(m_deviceName);
    identity->addWidget(m_deviceSerial);
    deviceLayout->addLayout(identity, 1);
    m_modeBadge = new QLabel(device);
    deviceLayout->addWidget(m_modeBadge);
    const auto addDeviceField = [&](const QString &title) {
        auto *field = new QVBoxLayout;
        field->setSpacing(2);
        field->addWidget(label(title, "subtle", device));
        auto *value = label(QString(), "deviceValue", device);
        field->addWidget(value);
        deviceLayout->addLayout(field);
        return value;
    };
    m_slotLabel = addDeviceField(QStringLiteral("当前槽位"));
    m_unlockLabel = addDeviceField(QStringLiteral("引导加载程序"));
    deviceLayout->addSpacing(6);
    m_refresh = button(QStringLiteral("刷新设备"), "VisualFlashRefreshButton", "quiet");
    setMenuIcon(m_refresh, QStringLiteral("refresh"), secondary);
    m_refresh->setToolTip(QStringLiteral("刷新设备状态并重新读取分区表。"));
    deviceLayout->addWidget(m_refresh);
    root->addWidget(device);

    m_workspaceLayout = new QBoxLayout(QBoxLayout::TopToBottom);
    m_workspaceLayout->setSpacing(9);
    auto *tableCard = new QFrame(this);
    tableCard->setObjectName(QStringLiteral("TableCard"));
    auto *tableLayout = new QVBoxLayout(tableCard);
    tableLayout->setContentsMargins(1, 1, 1, 1);
    tableLayout->setSpacing(0);
    auto *tools = new QHBoxLayout;
    tools->setContentsMargins(11, 7, 11, 7);
    tools->setSpacing(8);
    tools->addWidget(iconTile(QStringLiteral("hard-drive"), accent, 28, tableCard));
    tools->addWidget(label(QStringLiteral("分区表"), "heading", tableCard));
    m_partitionCount = label(QString(), "subtle", tableCard);
    tools->addWidget(m_partitionCount);
    m_search = new QLineEdit(tableCard);
    m_search->setObjectName(QStringLiteral("VisualFlashSearchEdit"));
    m_search->setPlaceholderText(QStringLiteral("搜索分区或镜像"));
    m_search->setAccessibleName(m_search->placeholderText());
    m_search->addAction(UIHelper::menuIcon(QStringLiteral("search"), secondary, devicePixelRatioF()),
                        QLineEdit::LeadingPosition);
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(124);
    m_search->setMaximumWidth(272);
    tools->addWidget(m_search, 1);
    tools->addStretch();
    m_protect = new ProtectionSwitch(QStringLiteral("保护分区"), tableCard);
    m_protect->setObjectName(QStringLiteral("VisualFlashProtectCheckBox"));
    m_protect->setChecked(true);
    m_protect->setCursor(Qt::PointingHandCursor);
    m_protect->setToolTip(QStringLiteral("限制对受保护分区的写入和擦除"));
    tools->addWidget(m_protect);
    m_selectAll = button(QStringLiteral("全选当前结果"), "VisualFlashSelectAllButton", "neutral");
    m_selectAll->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("取消全选当前结果")) + 26);
    m_clearSelection = button(QStringLiteral("清空"), "VisualFlashClearSelectionButton", "quiet");
    m_clearSelection->setToolTip(QStringLiteral("清空全部选择，包括当前筛选结果外的分区"));
    m_clearSelection->setAccessibleName(QStringLiteral("清空全部选择"));
    tools->addWidget(m_selectAll);
    tools->addWidget(m_clearSelection);
    tableLayout->addLayout(tools);

    setupPartitionTable(tableCard);
    tableLayout->addWidget(m_table, 1);
    auto *tableFoot = new QFrame(tableCard);
    tableFoot->setObjectName(QStringLiteral("TableFoot"));
    auto *tableFootLayout = new QHBoxLayout(tableFoot);
    tableFootLayout->setContentsMargins(11, 4, 11, 4);
    m_tableHint = new ElidedLabel(tableFoot);
    m_tableHint->setProperty("role", QStringLiteral("subtle"));
    m_boundCount = label(QString(), "deviceValue", tableFoot);
    tableFootLayout->addWidget(m_tableHint, 1);
    tableFootLayout->addWidget(m_boundCount);
    tableLayout->addWidget(tableFoot);
    m_workspaceLayout->addWidget(tableCard, 1);

    m_logPanel = new QFrame(this);
    m_logPanel->setObjectName(QStringLiteral("VisualFlashLogPanel"));
    auto *logLayout = new QVBoxLayout(m_logPanel);
    logLayout->setContentsMargins(1, 1, 1, 1);
    logLayout->setSpacing(0);
    auto *logHead = new QHBoxLayout;
    logHead->setContentsMargins(10, 4, 8, 4);
    logHead->setSpacing(8);
    logHead->addWidget(iconTile(QStringLiteral("terminal"), accent, 26, m_logPanel));
    auto *logTitle = label(QStringLiteral("执行日志"), "heading", m_logPanel);
    logTitle->setObjectName(QStringLiteral("VisualFlashLogTitle"));
    logHead->addWidget(logTitle);
    logHead->addStretch();
    m_clearLog = button(QStringLiteral("清空"), "VisualFlashClearLogButton", "quiet");
    m_clearLog->setAccessibleName(QStringLiteral("清空执行日志"));
    logHead->addWidget(m_clearLog);
    m_logToggle = button(QStringLiteral("展开"), "VisualFlashLogToggleButton", "quiet");
    logHead->addWidget(m_logToggle);
    logLayout->addLayout(logHead);
    m_log = new QPlainTextEdit(m_logPanel);
    m_log->setObjectName(QStringLiteral("VisualFlashLogTextBox"));
    m_log->setAccessibleName(QStringLiteral("执行日志内容"));
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(4000);
    m_log->document()->setDocumentMargin(9);
    m_logUpdates = new LogUpdateBuffer(m_log);
    QFont mono(QStringLiteral("Cascadia Mono"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPixelSize(12);
    m_log->setFont(mono);
    logLayout->addWidget(m_log, 1);
    m_workspaceLayout->addWidget(m_logPanel);
    root->addLayout(m_workspaceLayout, 1);

    auto *footer = new QFrame(this);
    footer->setObjectName(QStringLiteral("VisualFlashFooter"));
    auto *footerLayout = new QVBoxLayout(footer);
    footerLayout->setContentsMargins(1, 1, 1, 1);
    footerLayout->setSpacing(0);
    auto *progressStrip = new QFrame(footer);
    progressStrip->setObjectName(QStringLiteral("VisualFlashProgressStrip"));
    auto *progressRow = new QHBoxLayout(progressStrip);
    progressRow->setContentsMargins(11, 5, 11, 5);
    progressRow->setSpacing(8);
    m_status = new ElidedLabel(progressStrip);
    m_status->setObjectName(QStringLiteral("VisualFlashStatusLabel"));
    m_status->setProperty("role", QStringLiteral("deviceValue"));
    setProgressStatus(QStringLiteral("等待单台已授权设备"));
    m_status->setMinimumWidth(102);
    progressRow->addWidget(m_status, 1);

    m_progress = new QProgressBar(progressStrip);
    m_progress->setObjectName(QStringLiteral("VisualFlashProgressBar"));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFormat(QStringLiteral("准备就绪"));
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(7);
    progressRow->addWidget(m_progress, 3);
    m_percent = label(QStringLiteral("0%"), "progressPercent", progressStrip);
    m_percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_percent->setMinimumWidth(32);
    progressRow->addWidget(m_percent);
    m_progressInfo = label(QStringLiteral("用时 0 秒"), "mono", progressStrip);
    m_progressInfo->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    progressRow->addWidget(m_progressInfo);
    footerLayout->addWidget(progressStrip);

    m_footerActions = new QBoxLayout(QBoxLayout::TopToBottom);
    m_footerActions->setContentsMargins(11, 7, 11, 8);
    m_footerActions->setSpacing(6);
    auto *selectionRow = new QHBoxLayout;
    selectionRow->setSpacing(9);
    m_summary = label(QString(), "selection", footer);
    m_summary->setObjectName(QStringLiteral("VisualFlashSummaryLabel"));
    m_selectedDetails = new ElidedLabel(footer);
    m_selectedDetails->setProperty("role", QStringLiteral("subtle"));
    selectionRow->addWidget(m_summary);
    selectionRow->addWidget(m_selectedDetails, 1);
    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(7);
    m_stop = button(QStringLiteral("停止"), "VisualFlashStopButton", "neutral");
    setMenuIcon(m_stop, QStringLiteral("square"), secondary);
    m_erase = button(QStringLiteral("擦除所选"), "VisualFlashEraseButton", "danger");
    m_backupAll = button(QStringLiteral("备份字库"), "VisualFlashBackupAllButton", "neutral");
    setMenuIcon(m_backupAll, QStringLiteral("archive"), secondary);
    m_readback = button(QStringLiteral("回读所选"), "VisualFlashReadbackButton", "neutral");
    setMenuIcon(m_readback, QStringLiteral("file-down"), secondary);
    m_write = button(QStringLiteral("写入所选"), "VisualFlashWriteButton", "primary");
    setMenuIcon(m_write, QStringLiteral("zap"), Qt::white);
    actionRow->addStretch();
    for (auto *action : {m_stop, m_erase, m_backupAll, m_readback, m_write})
        actionRow->addWidget(action);
    m_footerActions->addLayout(selectionRow, 1);
    m_footerActions->addLayout(actionRow);
    footerLayout->addLayout(m_footerActions);
    root->addWidget(footer);

    setStyleSheet(visualFlashStyle());
    connect(m_clearLog, &QPushButton::clicked, this, [this] {
        m_stepBlocks.clear();
        m_logUpdates->discard();
        m_log->clear();
    });
    connect(m_logToggle, &QPushButton::clicked, this, [this] {
        m_compactLogExpanded = !m_compactLogExpanded;
        updateLogLayout();
    });
    updateLogLayout();

    connect(m_refresh, &QPushButton::clicked, this, [this] {
        DeviceManager::instance()->refreshDevices();
        appendLog(QStringLiteral("已请求刷新设备列表。"));
        if (!m_detectedSerial.isEmpty()) {
            m_tableReadPending = true;
            scheduleTableRead();
        }
    });
    connect(m_search, &QLineEdit::textChanged, this,
            [this](const QString &text) {
                m_proxy->setSearchText(text);
                m_table->scrollToTop();
                updateSummary();
                updateActions();
            });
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
        setVisibleSelection(visibleCheckState() != Qt::Checked);
    });
    connect(m_selectHeader, &QCheckBox::clicked, this, [this](bool checked) {
        setVisibleSelection(checked);
    });
    connect(m_clearSelection, &QPushButton::clicked, this, [this] {
        m_model->setAllSelected(false);
    });
    connect(m_model, &PartitionTableModel::selectionChanged, this, [this] {
        updateSummary();
        updateActions();
    });
    connect(m_write, &QPushButton::clicked, this, &VisualFlashWindow::writeSelected);
    connect(m_erase, &QPushButton::clicked, this, &VisualFlashWindow::eraseSelected);
    connect(m_readback, &QPushButton::clicked, this, &VisualFlashWindow::readbackSelected);
    connect(m_backupAll, &QPushButton::clicked, this,
            &VisualFlashWindow::backupAllPartitions);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        m_service->stop();
        setProgressStatus(QStringLiteral("已请求停止…"));
    });
}

void VisualFlashWindow::setupPartitionTable(QWidget *parent)
{
    m_table = new QTableView(parent);
    m_table->setObjectName(QStringLiteral("VisualFlashPartitionTable"));
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->setModel(m_proxy);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setMouseTracking(true);
    m_table->setSortingEnabled(true);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    QPalette tablePalette = m_table->palette();
    tablePalette.setColor(QPalette::Base, Qt::white);
    tablePalette.setColor(QPalette::Text, AppTheme::Ink);
    tablePalette.setColor(QPalette::Disabled, QPalette::Text, AppTheme::DisabledText);
    m_table->setPalette(tablePalette);
    m_table->setItemDelegate(new VisualFlashPartitionDelegate(
        [this](const QModelIndex &index) {
            if (!isBusy()) pickImage(m_proxy->mapToSource(index).row());
        }, m_table));
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(44);

    auto *header = m_table->horizontalHeader();
    header->setHighlightSections(false);
    header->setFixedHeight(35);
    header->setMinimumSectionSize(36);
    header->setTextElideMode(Qt::ElideRight);
    header->setSortIndicatorShown(true);
    header->setSectionsClickable(true);
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setSectionResizeMode(PartitionTableModel::NameColumn, QHeaderView::Interactive);
    header->resizeSection(PartitionTableModel::SelectColumn, 54);
    header->resizeSection(PartitionTableModel::NameColumn, 160);
    header->resizeSection(PartitionTableModel::SizeColumn, 98);
    header->resizeSection(PartitionTableModel::TypeColumn, 59);
    header->resizeSection(PartitionTableModel::SlotColumn, 48);
    header->setSectionResizeMode(PartitionTableModel::ImageColumn, QHeaderView::Stretch);
    header->resizeSection(PartitionTableModel::StatusColumn, 88);
    m_table->sortByColumn(PartitionTableModel::NameColumn, Qt::AscendingOrder);

    m_selectHeader = new PartitionHeaderCheckBox(header->viewport());
    m_selectHeader->setObjectName(QStringLiteral("VisualFlashSelectVisibleHeader"));
    const auto placeHeaderCheck = [this, header] {
        const int column = PartitionTableModel::SelectColumn;
        m_selectHeader->setGeometry(header->sectionViewportPosition(column), 0,
                                    header->sectionSize(column), header->viewport()->height());
    };
    connect(header, &QHeaderView::geometriesChanged, this, placeHeaderCheck);
    connect(header, &QHeaderView::sectionResized, this, placeHeaderCheck);
    connect(m_table->horizontalScrollBar(), &QScrollBar::valueChanged, this, placeHeaderCheck);
    placeHeaderCheck();
    m_selectHeader->show();
}

void VisualFlashWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_workspaceLayout) updateLogLayout();
}

void VisualFlashWindow::updateLogLayout()
{
    const bool wide = width() >= 920;
    const bool expanded = wide || m_compactLogExpanded;
    m_workspaceLayout->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    m_footerActions->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    if (wide) {
        m_logPanel->setFixedWidth(qBound(222, width() / 4, 320));
    } else {
        m_logPanel->setMinimumWidth(0);
        m_logPanel->setMaximumWidth(QWIDGETSIZE_MAX);
    }
    m_log->setMaximumHeight(wide ? QWIDGETSIZE_MAX : 146);
    m_log->setVisible(expanded);
    m_clearLog->setVisible(expanded);
    m_logToggle->setVisible(!wide);
    m_logToggle->setText(expanded ? QStringLiteral("收起") : QStringLiteral("展开"));
    m_logToggle->setAccessibleName(expanded ? QStringLiteral("收起执行日志")
                                            : QStringLiteral("展开执行日志"));
    if (m_logPanel->property("expanded").toBool() == expanded) return;
    m_logPanel->setProperty("expanded", expanded);
    QStyle *style = m_logPanel->style();
    style->unpolish(m_logPanel);
    style->polish(m_logPanel);
    for (auto *widget : m_logPanel->findChildren<QWidget *>()) {
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
    }
    m_logPanel->update();
}

QVector<VisualFlash::PartitionEntry> VisualFlashWindow::selectedItems() const
{
    return m_model->selectedEntries();
}

Qt::CheckState VisualFlashWindow::visibleCheckState() const
{
    const int rows = m_proxy->rowCount();
    int checked = 0;
    for (int row = 0; row < rows; ++row) {
        const QVariant state =
            m_proxy->index(row, PartitionTableModel::SelectColumn).data(Qt::CheckStateRole);
        if (state.toInt() == Qt::Checked) ++checked;
    }
    if (checked == 0) return Qt::Unchecked;
    return checked == rows ? Qt::Checked : Qt::PartiallyChecked;
}

void VisualFlashWindow::setVisibleSelection(bool selected)
{
    QVector<int> sourceRows;
    sourceRows.reserve(m_proxy->rowCount());
    for (int row = 0; row < m_proxy->rowCount(); ++row)
        sourceRows.append(m_proxy->mapToSource(m_proxy->index(row, PartitionTableModel::SelectColumn)).row());
    m_model->setRowsSelected(sourceRows, selected);
}

void VisualFlashWindow::onDeviceChanged()
{
    auto *manager = DeviceManager::instance();
    const QString serial = manager->uniqueDeviceSerial();
    const auto mode = manager->currentMode();
    if (serial != m_detectedSerial || mode != m_detectedMode) {
        m_detectedSerial = serial;
        m_detectedMode = mode;
        m_tableReadPending = !serial.isEmpty();
        if (m_tableRead) m_readTargetChanged = true;
        if (!m_snapshot.serial.isEmpty())
            resetTable(QStringLiteral("目标设备或连接状态已变化，已清空分区表。"));
        if (!isBusy()) {
            resetProgress();
            setProgressStatus(m_tableReadPending ? QStringLiteral("等待自动读取分区表…")
                                                 : QStringLiteral("等待单台已授权设备"));
        }
        scheduleTableRead();
    }
    updateDeviceCard();
    updateActions();
}

void VisualFlashWindow::updateDeviceCard()
{
    DeviceManager *manager = DeviceManager::instance();
    const DeviceManager::DeviceMode mode = manager->currentMode();
    m_modeBadge->setText(modeText(mode));
    UIHelper::setStyleSheetIfChanged(m_modeBadge, modeBadgeStyle(mode));

    QString name = manager->deviceDisplayName();
    if (name.isEmpty()) name = m_snapshot.product;
    const QString serial = manager->deviceSerial();
    if (name.isEmpty()) name = serial.isEmpty() ? QStringLiteral("未检测到设备")
                                                : QStringLiteral("Android 设备");
    m_deviceName->setText(name);
    m_deviceName->setToolTip(m_deviceName->text());
    m_deviceSerial->setText(serial);
    m_deviceSerial->setToolTip(serial);
    m_deviceSerial->setVisible(!serial.isEmpty());
    m_slotLabel->setText(m_snapshot.currentSlot.isEmpty() ? QStringLiteral("—")
                                                         : m_snapshot.currentSlot.toUpper());
    m_unlockLabel->setText(m_snapshot.unlockKnown
                               ? (m_snapshot.unlocked ? QStringLiteral("已解锁")
                                                      : QStringLiteral("已上锁"))
                               : QStringLiteral("解锁未知"));
    UIHelper::setStyleSheetIfChanged(m_unlockLabel,
        m_snapshot.unlockKnown && !m_snapshot.unlocked
            ? QStringLiteral("color:#B45309;")
            : AppTheme::style(QStringLiteral("color:${subtle};")));
}

void VisualFlashWindow::updateSummary()
{
    const auto items = selectedItems();
    const auto count = items.size();
    const auto missing = std::count_if(items.cbegin(), items.cend(), [](const auto &item) {
        return item.imagePath.isEmpty();
    });
    const int total = m_model->rowCount();
    const int visible = m_proxy->rowCount();
    const bool filtering = !m_search->text().trimmed().isEmpty();
    m_summary->setText(QStringLiteral("已选 %1 项").arg(count));
    const QString details = count == 0 ? QStringLiteral("点击分区名称或选择框勾选")
        : QStringLiteral("%1  ·  %2")
              .arg(VisualFlash::formatBytes(m_model->selectedBytes()),
                   missing > 0 ? QStringLiteral("%1 项待选镜像").arg(missing)
                               : QStringLiteral("所选镜像已齐"));
    m_selectedDetails->setText(details);
    m_selectedDetails->setToolTip(details);
    m_partitionCount->setText(QStringLiteral("%1 个分区").arg(total));
    const auto &entries = m_model->entries();
    const auto bound = std::count_if(entries.cbegin(), entries.cend(), [](const auto &item) {
        return !item.imagePath.isEmpty();
    });
    m_boundCount->setText(QStringLiteral("已绑定镜像 %1").arg(bound));

    QString hint;
    if (filtering) {
        qsizetype visibleSelected = 0;
        for (int row = 0; row < visible; ++row) {
            if (m_proxy->index(row, PartitionTableModel::SelectColumn).data(Qt::CheckStateRole).toInt()
                == Qt::Checked) ++visibleSelected;
        }
        hint = visible == 0 ? QStringLiteral("没有匹配的分区")
                            : QStringLiteral("显示 %1 / %2 个分区").arg(visible).arg(total);
        if (visibleSelected < count)
            hint += QStringLiteral(" · %1 个已选项在筛选结果外").arg(count - visibleSelected);
    } else {
        hint = total == 0 ? QStringLiteral("检测到单台已授权设备后自动读取分区表")
                          : QStringLiteral("空格勾选 · 在镜像列按 Enter 选择文件");
    }
    m_tableHint->setText(hint);
    m_tableHint->setToolTip(hint);
}

void VisualFlashWindow::updateActions()
{
    updateMonitoringReference();
    const bool busy = m_service->isBusy();
    const bool adb = DeviceManager::instance()->currentMode() == DeviceManager::ADB;
    const auto items = selectedItems();
    const bool hasSelection = !items.isEmpty();
    const auto missing = std::count_if(items.cbegin(), items.cend(), [](const auto &item) {
        return item.imagePath.isEmpty();
    });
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
    m_table->setEnabled(!busy);
    const bool canSelect = !busy && m_proxy->rowCount() > 0;
    m_selectAll->setEnabled(canSelect);
    m_selectHeader->setEnabled(canSelect);
    m_clearSelection->setEnabled(!busy && hasSelection);
    m_clearLog->setEnabled(!busy);

    // 只要勾选了分区就允许点击：缺少镜像、保护分区、模式不支持等原因
    // 都由点击后的对话框说明，避免按钮灰掉后"点了没反应"。
    m_write->setEnabled(!busy && hasSelection);
    m_erase->setEnabled(!busy && hasSelection);
    m_readback->setEnabled(!busy && hasSelection);
    m_backupAll->setEnabled(!busy && m_model->rowCount() > 0);
    m_stop->setEnabled(busy);

    m_write->setToolTip(!hasSelection ? QStringLiteral("请先勾选要写入的分区。")
                        : !writeReason.isEmpty() ? writeReason
                        : missing > 0 ? QStringLiteral("%1 个已选分区还没有镜像，点击后可直接选择。")
                                            .arg(missing)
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
    const Qt::CheckState checkState = visibleCheckState();
    const QString selectText = checkState == Qt::Checked ? QStringLiteral("取消全选当前结果")
                                                         : QStringLiteral("全选当前结果");
    m_selectAll->setText(selectText);
    m_selectHeader->setCheckState(checkState);
    m_selectHeader->setAccessibleName(selectText);
    m_selectHeader->setToolTip(selectText);
}

void VisualFlashWindow::scheduleTableRead()
{
    if (isVisible() && m_tableReadPending && !m_tableReadTimer->isActive())
        m_tableReadTimer->start(0);
}

void VisualFlashWindow::autoReadTable()
{
    if (!isVisible() || !m_tableReadPending || isBusy() || DeviceOperationLease::busyFor(m_service)
        || ProcessManager::hasActiveDeviceProcesses() || DeviceOperationLease::applicationShuttingDown())
        return;

    m_tableReadPending = false;
    m_tableRead = true;
    m_readTargetChanged = false;
    if (!m_snapshot.serial.isEmpty()) resetTable(QString());
    setProgressStatus(QStringLiteral("正在读取分区表…"));
    m_progress->setRange(0, 0);
    m_progress->setFormat(QStringLiteral("读取分区表中"));
    m_percent->setText(QStringLiteral("—"));
    m_progressInfo->setText(QStringLiteral("用时 0 秒"));
    QString error;
    if (!m_service->readTable(&error)) {
        m_tableRead = false;
        appendLog(error);
        setProgressStatus(error);
        resetProgress();
    }
    updateActions();
}

void VisualFlashWindow::setProgressStatus(const QString &status)
{
    m_status->setText(status);
    m_status->setToolTip(status);
}

void VisualFlashWindow::resetProgress()
{
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_percent->setText(QStringLiteral("0%"));
    m_progressInfo->setText(QStringLiteral("用时 0 秒"));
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

    for (const QString &warning : table.warnings)
        appendLog(QStringLiteral("提示：") + warning);
    setProgressStatus(QStringLiteral("已读取 %1 个分区（%2）")
                          .arg(table.partitions.size())
                          .arg(table.mode));
}

void VisualFlashWindow::resetTable(const QString &reason)
{
    ++m_snapshotGeneration;
    m_snapshot = VisualFlash::TableSnapshot();
    m_model->clearEntries();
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
                         QStringLiteral("设备、模式或分区表已变化，已取消本次操作。请确认当前分区表后重试。"));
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

    auto *agree = new FullAreaCheckBox(
        QStringLiteral("我已核对分区名称与镜像来源，并已备份重要数据"), &dialog);
    agree->setMinimumHeight(38);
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
    auto *agree = new FullAreaCheckBox(QStringLiteral("我确认要擦除上述分区"), &dialog);
    agree->setMinimumHeight(38);
    agree->setObjectName(QStringLiteral("VisualFlashEraseConfirmCheckBox"));
    agree->setFocus();
    layout->addWidget(agree);
    QCheckBox *frpAgree = nullptr;
    if (hasFrp) {
        frpAgree = new FullAreaCheckBox(
            QStringLiteral("我确认擦除 frp，并已知晓会清除 FRP 锁定数据且无法恢复"), &dialog);
        frpAgree->setMinimumHeight(38);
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
                                 QStringLiteral("请连接单台已授权设备，等待读取完成后勾选要写入的分区。"));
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

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法开始写入"), error);
        appendLog(error);
        return;
    }
    resetProgress();
    setProgressStatus(QStringLiteral("正在准备写入…"));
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

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法开始擦除"), error);
        appendLog(error);
        return;
    }
    resetProgress();
    setProgressStatus(QStringLiteral("正在准备擦除…"));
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

    QString error;
    if (!m_service->start(request, &error)) {
        QMessageBox::warning(this, QStringLiteral("无法开始回读"), error);
        appendLog(error);
        return;
    }
    appendLog(QStringLiteral("回读目录：%1").arg(directory));
    resetProgress();
    setProgressStatus(QStringLiteral("正在准备回读…"));
    updateActions();
}

void VisualFlashWindow::backupAllPartitions()
{
    if (m_service->isBusy()) return;
    const auto snapshot = m_snapshot;
    const auto generation = m_snapshotGeneration;
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, QStringLiteral("尚未读取分区表"),
                                 QStringLiteral("请连接单台已授权设备，等待读取完成后备份字库。"));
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
    resetProgress();
    setProgressStatus(QStringLiteral("正在准备备份…"));
    updateActions();
}

void VisualFlashWindow::onServiceFinished(bool success, const QString &summary)
{
    m_stepBlocks.clear();
    const bool staleTableRead = m_tableRead && m_readTargetChanged;
    m_progress->setRange(0, 100);
    if (m_tableRead) {
        // 读表不是刷写任务，进度条留在 100% 会误导。
        m_progress->setValue(0);
        m_progress->setFormat(QStringLiteral("准备就绪"));
        m_percent->setText(QStringLiteral("0%"));
        m_tableRead = false;
    } else {
        m_progress->setValue(success ? 100 : 0);
        m_progress->setFormat(success ? QStringLiteral("已完成") : QStringLiteral("未完成"));
        m_percent->setText(success ? QStringLiteral("100%") : QStringLiteral("0%"));
    }
    if (staleTableRead) {
        setProgressStatus(m_tableReadPending ? QStringLiteral("等待自动读取分区表…")
                                             : QStringLiteral("等待单台已授权设备"));
        appendLog(QStringLiteral("读取期间目标设备已变化，已忽略该次读取结果。"));
    } else {
        setProgressStatus(summary);
        appendLog(summary);
    }
    m_logUpdates->flush();
    if (!m_backupDirectory.isEmpty()) {
        if (success)
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_backupDirectory));
        m_backupDirectory.clear();
    }
    updateActions();
    updateSummary();
    scheduleTableRead();
}

void VisualFlashWindow::appendLog(const QString &text)
{
    const QString line = text.trimmed();
    if (line.isEmpty()) return;
    QTextCursor cursor(m_log->document());
    cursor.movePosition(QTextCursor::End);
    if (!m_log->document()->isEmpty()) cursor.insertBlock();
    QTextCharFormat stamp;
    stamp.setForeground(QColor(QStringLiteral("#B0C4D9")));
    cursor.insertText(QDateTime::currentDateTime().toString(QStringLiteral("[HH:mm:ss] ")),
                      stamp);
    QTextCharFormat content;
    content.setForeground(logColor(line));
    cursor.insertText(line, content);
    m_logUpdates->requestScroll();
}

void VisualFlashWindow::beginStep(const QString &partition, const QString &action)
{
    QTextCursor cursor(m_log->document());
    cursor.movePosition(QTextCursor::End);
    if (!m_log->document()->isEmpty()) cursor.insertBlock();
    QTextCharFormat stamp;
    stamp.setForeground(QColor(QStringLiteral("#B0C4D9")));
    cursor.insertText(QDateTime::currentDateTime().toString(QStringLiteral("[HH:mm:ss] ")),
                      stamp);
    QTextCharFormat tag;
    tag.setForeground(QColor(QStringLiteral("#C6DDFF")));
    tag.setFontWeight(QFont::Bold);
    cursor.insertText(QStringLiteral("[%1] ").arg(action), tag);
    QTextCharFormat body;
    body.setForeground(QColor(QStringLiteral("#E3EDF9")));
    cursor.insertText(partition + QStringLiteral(" ..."), body);
    m_stepBlocks.insert(partition, m_log->document()->lastBlock());
    m_logUpdates->requestScroll();
    m_model->setStatus(partition, VisualFlash::RowStatus::Running);
    setProgressStatus(QStringLiteral("%1 %2 …").arg(action, partition));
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
        format.setForeground(QColor(success ? QStringLiteral("#9CE9BF")
                                            : QStringLiteral("#FFA8A2")));
        format.setFontWeight(QFont::Bold);
        cursor.insertText(success ? QStringLiteral(" OK") : QStringLiteral(" Error"), format);
        m_logUpdates->requestScroll();
    }
    if (!success && !detail.isEmpty() && detail != QStringLiteral("已跳过"))
        appendLog(QStringLiteral("%1：%2").arg(partition, detail));
}

void VisualFlashWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateMonitoringReference();
    if (event->spontaneous()) return;
    if (isWindow()) {
        QTimer::singleShot(0, this, [this] {
            if (!isWindow() || !isVisible() || isMinimized() || isMaximized()) return;
            QScreen *targetScreen = m_launcher ? m_launcher->screen() : screen();
            if (!targetScreen) return;
            QRect frame = frameGeometry();
            frame.moveCenter(targetScreen->availableGeometry().center());
            move(frame.topLeft());
        });
    }
    onDeviceChanged();
    scheduleTableRead();
}

void VisualFlashWindow::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    updateMonitoringReference();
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
