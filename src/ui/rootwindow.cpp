#include "rootwindow.h"
#include "rootservice.h"
#include "deviceoperationlease.h"
#include "uihelper.h"
#include <QAbstractItemView>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QVBoxLayout>

namespace {
QString catalogKey(const Root::Manager &manager) { return manager.path.isEmpty() ? manager.name : manager.path; }
const QString catalogLabel = QStringLiteral("root管理器 / 按文件夹识别类型");
}

RootWindow::RootWindow(QWidget *parent) : QWidget(parent), m_service(new RootService(this))
{
    setObjectName("rootPage");
    setupUI(); applyTheme();
    m_catalogTimer.setInterval(15000);
    connect(&m_catalogTimer, &QTimer::timeout, this, [this] { refreshCatalog(true); });
    connect(m_service, &RootService::deviceChanged, this, &RootWindow::updateDevice);
    connect(DeviceManager::instance(), &DeviceManager::deviceListChanged, this, &RootWindow::updateDevice);
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, &RootWindow::updateActions);
    connect(m_service, &RootService::stateChanged, this, &RootWindow::updateActions);
    connect(m_service, &RootService::progress, this, [this](int percent, const QString &text) {
        m_progress->setValue(percent); m_percent->setText(QString::number(percent) + '%');
        m_status->setText(text); m_status->setToolTip(text);
    });
    connect(m_service, &RootService::log, this, [this](const QString &text) { m_logs->appendPlainText(text); });
    connect(m_service, &RootService::finished, this, [this](bool ok, const QString &detail) {
        Q_UNUSED(ok);
        m_status->setText(detail); m_status->setToolTip(detail);
        m_output->setVisible(QDir(m_service->outputDirectory()).exists() && !m_service->outputDirectory().isEmpty());
        m_superKey.clear(); m_key->clear(); updateActions();
    });
    connect(m_service, &RootService::catalogReady, this, [this](const QList<Root::Manager> &items, const QString &error) {
        const bool silent = m_catalogSilent;
        m_catalogLoading = false;
        m_catalogSilent = false;
        if (!error.isEmpty()) {
            m_refresh->setToolTip(error + QStringLiteral("\n已保留当前列表，稍后自动重试或点击刷新。"));
            if (!silent && !m_service->busy()) { m_status->setText(error); m_status->setToolTip(error); }
            updateActions();
            return;
        }
        QString hint = QStringLiteral("页面显示时每 15 秒自动检查云端；点击立即刷新。");
        if (!m_service->catalogHint().isEmpty()) hint += '\n' + m_service->catalogHint();
        m_refresh->setToolTip(hint);
        m_pendingCatalog = items;
        m_catalogPending = true;
        updateActions();
    });
    updateDevice(); updateActions();
}
void RootWindow::setupUI()
{
    auto *root = new QVBoxLayout(this); root->setContentsMargins(0, 0, 0, 0);
    m_pages = new QStackedWidget(this); root->addWidget(m_pages);
    m_main = new QWidget(m_pages); m_main->setObjectName("rootMain"); m_pages->addWidget(m_main);
    auto *layout = new QVBoxLayout(m_main); layout->setContentsMargins(14, 3, 14, 10); layout->setSpacing(8);
    const auto small = [](QWidget *parent, const QString &text, int size = 11) {
        auto *label = new QLabel(text, parent); label->setFont(UIHelper::uiFont(size)); return label;
    };
    auto *card = new QWidget(m_main); card->setObjectName("rootDeviceCard"); card->setFixedHeight(67);
    auto *deviceLayout = new QVBoxLayout(card); deviceLayout->setContentsMargins(10, 8, 8, 8); deviceLayout->setSpacing(3);
    auto *deviceRow = new QHBoxLayout; deviceRow->setSpacing(4);
    m_device = small(card, QStringLiteral("等待连接设备"), 13); m_device->setFont(UIHelper::uiFont(13, QFont::DemiBold));
    m_device->setMinimumWidth(0); m_device->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); deviceRow->addWidget(m_device, 1);
    m_mode = small(card, "—"); m_mode->setObjectName("rootMode"); m_mode->setFixedWidth(54); deviceRow->addWidget(m_mode);
    m_detect = new QPushButton(card); m_detect->setObjectName("rootDetect"); m_detect->setText(QStringLiteral("识别"));
    m_detect->setFixedSize(34, 23); m_detect->setToolTip(QStringLiteral("读取当前 ADB 设备；Fastboot 使用同一设备的本次识别记录")); deviceRow->addWidget(m_detect);
    deviceLayout->addLayout(deviceRow);
    m_kernel = small(card, QStringLiteral("连接 ADB 后自动读取内核与 KMI")); m_kernel->setObjectName("rootMuted"); deviceLayout->addWidget(m_kernel);
    m_kernel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(card);

    auto *linkGroup = new QVBoxLayout; linkGroup->setSpacing(5);
    linkGroup->addWidget(small(m_main, QStringLiteral("ROM / OTA 链接")));
    m_url = new QLineEdit(m_main); m_url->setObjectName("rootUrl"); m_url->setFixedHeight(33);
    m_url->setMinimumWidth(0);
    m_url->setPlaceholderText(QStringLiteral("粘贴 ZIP / payload.bin 直链")); m_url->setClearButtonEnabled(true);
    m_url->setAccessibleName(QStringLiteral("ROM 或 OTA 下载链接")); linkGroup->addWidget(m_url); layout->addLayout(linkGroup);

    auto *managerGroup = new QVBoxLayout; managerGroup->setSpacing(4);
    auto *managerLabelRow = new QHBoxLayout; managerLabelRow->addWidget(small(m_main, QStringLiteral("Root 管理器"))); managerLabelRow->addStretch();
    m_refresh = new QPushButton(QStringLiteral("刷新云端"), m_main); m_refresh->setObjectName("rootTextButton"); m_refresh->setFixedHeight(20); m_refresh->setToolTip(QStringLiteral("页面显示时每 15 秒自动检查云端；点击立即刷新。")); managerLabelRow->addWidget(m_refresh); managerGroup->addLayout(managerLabelRow);
    auto *managerRow = new QHBoxLayout; managerRow->setSpacing(5);
    m_managers = new QComboBox(m_main); m_managers->setMinimumWidth(0); m_managers->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); m_managers->setFixedHeight(33);
    m_managers->view()->installEventFilter(this);
    m_managers->setAccessibleName(QStringLiteral("选择 Root 管理器")); managerRow->addWidget(m_managers, 1);
    m_keyButton = new QPushButton(m_main); m_keyButton->setText(QStringLiteral("密钥")); m_keyButton->setFixedSize(39, 33); m_keyButton->setToolTip("APatch SuperKey"); managerRow->addWidget(m_keyButton); managerGroup->addLayout(managerRow);
    m_filename = small(m_main, catalogLabel, 10); m_filename->setObjectName("rootMuted"); m_filename->setFixedHeight(15); managerGroup->addWidget(m_filename); layout->addLayout(managerGroup);
    m_filename->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    auto *flow = new QWidget(m_main); flow->setObjectName("rootFlow");
    auto *flowLayout = new QVBoxLayout(flow); flowLayout->setContentsMargins(9, 7, 9, 7); flowLayout->setSpacing(6);
    auto *flowTitle = new QHBoxLayout; flowTitle->addWidget(small(flow, QStringLiteral("自动流程"))); flowTitle->addStretch();
    auto *logsButton = new QPushButton(QStringLiteral("日志"), flow); logsButton->setObjectName("rootTextButton"); logsButton->setFixedHeight(18); flowTitle->addWidget(logsButton); flowLayout->addLayout(flowTitle);
    auto *stages = small(flow, QStringLiteral("识别   →   提取   →   修补   →   刷入")); stages->setAlignment(Qt::AlignCenter); stages->setFixedHeight(22); flowLayout->addWidget(stages);
    m_progress = new QProgressBar(flow); m_progress->setFixedHeight(4); m_progress->setRange(0, 100); m_progress->setTextVisible(false); flowLayout->addWidget(m_progress);
    auto *statusRow = new QHBoxLayout; statusRow->setSpacing(5);
    m_status = small(flow, QStringLiteral("粘贴当前系统完整包链接后开始"), 10); m_status->setObjectName("rootMuted"); m_status->setWordWrap(true); m_status->setFixedHeight(31); statusRow->addWidget(m_status, 1);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_percent = small(flow, "0%", 10); m_percent->setFixedWidth(27); m_percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter); statusRow->addWidget(m_percent); flowLayout->addLayout(statusRow); layout->addWidget(flow);
    layout->addStretch(1);
    auto *actions = new QHBoxLayout; actions->setSpacing(6);
    m_cancel = new QPushButton(QStringLiteral("取消"), m_main); m_cancel->setFixedSize(48, 33); actions->addWidget(m_cancel);
    m_start = new QPushButton(QStringLiteral("开始自动 Root"), m_main); m_start->setObjectName("rootStart"); m_start->setFixedHeight(33); actions->addWidget(m_start, 1); layout->addLayout(actions);
    auto *foot = new QHBoxLayout; foot->setSpacing(1);
    auto *note = small(m_main, QStringLiteral("自动切换模式 · 开机后安装 APK"), 10); note->setObjectName("rootMuted"); foot->addWidget(note, 1);
    note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_output = new QPushButton(QStringLiteral("备份 ↗"), m_main); m_output->setObjectName("rootTextButton"); m_output->setFixedSize(47, 17); m_output->hide(); foot->addWidget(m_output); layout->addLayout(foot);

    m_logsPage = new QWidget(m_pages); m_pages->addWidget(m_logsPage);
    auto *logLayout = new QVBoxLayout(m_logsPage); logLayout->setContentsMargins(14, 4, 14, 12); logLayout->setSpacing(8);
    auto *logBack = new QPushButton(QStringLiteral("返回 Root 工具"), m_logsPage); logBack->setFixedHeight(29); logLayout->addWidget(logBack);
    m_logs = new QPlainTextEdit(m_logsPage); m_logs->setMinimumWidth(0); m_logs->setReadOnly(true); m_logs->setMaximumBlockCount(500); m_logs->setFont(UIHelper::uiFont(11)); logLayout->addWidget(m_logs, 1);

    m_keyPage = new QWidget(m_pages); m_pages->addWidget(m_keyPage);
    auto *keyLayout = new QVBoxLayout(m_keyPage); keyLayout->setContentsMargins(18, 12, 18, 18); keyLayout->setSpacing(12);
    keyLayout->addWidget(small(m_keyPage, "APatch SuperKey", 14));
    auto *keyNote = small(m_keyPage, QStringLiteral("设置 8–63 位字母和数字组合。请自行记住密钥，任务结束后程序会清除输入。"), 12); keyNote->setWordWrap(true); keyLayout->addWidget(keyNote);
    keyNote->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_key = new QLineEdit(m_keyPage); m_key->setEchoMode(QLineEdit::Password); m_key->setMaxLength(63); m_key->setFixedHeight(34); m_key->setPlaceholderText(QStringLiteral("SuperKey")); keyLayout->addWidget(m_key);
    auto *keySave = new QPushButton(QStringLiteral("保存并返回"), m_keyPage); keySave->setFixedHeight(33); keyLayout->addWidget(keySave); keyLayout->addStretch();
    connect(keySave, &QPushButton::clicked, this, [this, keyNote] {
        if (!Root::validSuperKey(m_key->text())) { keyNote->setText(QStringLiteral("密钥需包含字母和数字，长度为 8–63 位。")); return; }
        m_superKey = m_key->text(); m_pages->setCurrentWidget(m_main); updateActions();
    });
    connect(m_detect, &QPushButton::clicked, m_service, &RootService::inspect);
    connect(m_refresh, &QPushButton::clicked, this, &RootWindow::loadCatalog);
    connect(m_cancel, &QPushButton::clicked, m_service, &RootService::cancel);
    connect(m_url, &QLineEdit::textChanged, this, &RootWindow::updateActions);
    connect(m_managers, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RootWindow::updateActions);
    connect(logsButton, &QPushButton::clicked, this, [this] { m_pages->setCurrentWidget(m_logsPage); });
    connect(logBack, &QPushButton::clicked, this, [this] { m_pages->setCurrentWidget(m_main); });
    connect(m_keyButton, &QPushButton::clicked, this, [this] { m_pages->setCurrentWidget(m_keyPage); m_key->setFocus(); });
    connect(m_output, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(m_service->outputDirectory())); });
    connect(m_start, &QPushButton::clicked, this, [this] {
        const int row = m_managers->currentIndex();
        if (row < 0 || row >= m_catalog.size()) return;
        if (m_catalog[row].family == Root::Family::APatch && !Root::validSuperKey(m_superKey)) {
            m_pages->setCurrentWidget(m_keyPage); m_key->setFocus(); return;
        }
        m_logs->clear();
        m_service->start(QUrl(m_url->text().trimmed()), m_catalog[row], m_superKey);
        if (m_service->busy()) { m_superKey.clear(); m_key->clear(); }
    });
}
void RootWindow::updateDevice()
{
    const auto d = m_service->device();
    auto *devices = DeviceManager::instance();
    const auto snapshot = devices->deviceSnapshot();
    const QString serial = devices->deviceSerial();
    const QString title = !d.codename.isEmpty() ? d.codename : snapshot.targetSerial == serial && !snapshot.model.isEmpty() ? snapshot.model : serial;
    m_device->setText(fontMetrics().elidedText(title.isEmpty() ? QStringLiteral("等待连接设备") : title, Qt::ElideRight, 152));
    m_device->setToolTip(serial);
    m_mode->setText(devices->currentMode() == DeviceManager::ADB ? "ADB" : devices->currentMode() == DeviceManager::Fastboot ? "Fastboot" : "—");
    const QString kernel = d.kernel.isEmpty() ? QStringLiteral("连接 ADB 后识别内核与 KMI") : d.kernel;
    m_kernel->setText(m_kernel->fontMetrics().elidedText(kernel, Qt::ElideRight, 241));
    m_kernel->setToolTip(d.kernel + '\n' + d.kmi);
    updateActions();
}
void RootWindow::updateActions()
{
    const bool busy = m_service->busy();
    if (isVisible() && !busy) {
        if (!m_catalogTimer.isActive()) m_catalogTimer.start();
        // Reapplying widget visibility/enabled state can close a native combo
        // popup. Defer all idle control updates until the user closes it.
        if (catalogPopupOpen()) return;
        if (m_catalogPending) {
            const auto items = m_pendingCatalog;
            m_catalogPending = false;
            m_pendingCatalog.clear();
            applyCatalog(items);
        }
    } else m_catalogTimer.stop();
    const int row = m_managers->currentIndex();
    const bool valid = row >= 0 && row < m_catalog.size() && m_catalog[row].supported();
    const bool apatch = valid && m_catalog[row].family == Root::Family::APatch;
    m_keyButton->setVisible(apatch); m_keyButton->setEnabled(!busy);
    const bool blockingCatalog = m_catalogLoading && !m_catalogSilent;
    m_managers->setEnabled(!busy && !blockingCatalog); m_url->setEnabled(!busy); m_refresh->setEnabled(!busy && !blockingCatalog);
    m_refresh->setText(blockingCatalog ? QStringLiteral("加载中…") : QStringLiteral("刷新云端"));
    m_detect->setEnabled(!busy && !DeviceOperationLease::busyFor(m_service) && DeviceManager::instance()->currentMode() == DeviceManager::ADB);
    const QUrl source(m_url->text().trimmed());
    const bool online = !DeviceManager::instance()->operableDeviceSerial().isEmpty();
    const bool identified = DeviceManager::instance()->currentMode() == DeviceManager::ADB || !m_service->device().kernel.isEmpty();
    m_start->setEnabled(!busy && !DeviceOperationLease::busyFor(m_service) && valid && online && identified && source.isValid() &&
        (source.scheme() == "http" || source.scheme() == "https") && !source.host().isEmpty());
    m_start->setText(busy ? QStringLiteral("正在自动处理…") : QStringLiteral("开始自动 Root"));
    m_cancel->setVisible(busy); m_cancel->setEnabled(!m_service->critical());
    if (valid) {
        const auto &manager = m_catalog[row];
        const QString label = manager.path.isEmpty() ? manager.name : manager.path.section('/', -2);
        m_filename->setText(m_filename->fontMetrics().elidedText(label, Qt::ElideMiddle, 260)); m_filename->setToolTip(catalogKey(manager));
    } else { m_filename->setText(catalogLabel); m_filename->setToolTip({}); }
}
bool RootWindow::dismissOverlay()
{
    if (m_pages->currentWidget() == m_main) return false;
    m_pages->setCurrentWidget(m_main); return true;
}
void RootWindow::loadCatalog() { refreshCatalog(false); }
bool RootWindow::catalogPopupOpen() const { return m_managers->view()->isVisible(); }
void RootWindow::refreshCatalog(bool silent)
{
    if (!isVisible() || m_service->busy() || catalogPopupOpen()) return;
    if (m_catalogLoading) {
        if (!silent && m_catalogSilent) { m_catalogSilent = false; updateActions(); }
        return;
    }
    m_catalogLoading = true;
    m_catalogSilent = silent;
    updateActions();
    m_service->refreshCatalog();
}
void RootWindow::applyCatalog(const QList<Root::Manager> &items)
{
    bool same = items.size() == m_catalog.size();
    for (int i = 0; same && i < items.size(); ++i) {
        const auto &a = items[i]; const auto &b = m_catalog[i];
        same = a.name == b.name && a.path == b.path && a.title == b.title && a.tag == b.tag &&
            a.releaseAsset == b.releaseAsset && a.reason == b.reason && a.family == b.family;
    }
    if (same) return;
    const QString selected = m_managers->currentData().toString();
    const QSignalBlocker blocker(m_managers);
    m_catalog = items;
    m_managers->clear();
    for (const auto &item : items) {
        m_managers->addItem(item.supported() ? item.title : item.title + QStringLiteral("（未适配）"), catalogKey(item));
        const int row = m_managers->count() - 1;
        const QString tip = catalogKey(item) + (item.reason.isEmpty() ? QString() : '\n' + item.reason);
        m_managers->setItemData(row, tip, Qt::ToolTipRole);
        if (!item.supported()) qobject_cast<QStandardItemModel *>(m_managers->model())->item(row)->setEnabled(false);
    }
    const int restore = m_managers->findData(selected);
    if (restore >= 0) m_managers->setCurrentIndex(restore);
    else for (int row = 0; row < items.size(); ++row) if (items[row].supported()) { m_managers->setCurrentIndex(row); break; }
}
void RootWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateActions();
    refreshCatalog(!m_catalog.isEmpty());
    if (!m_service->busy() && DeviceManager::instance()->currentMode() == DeviceManager::ADB && m_service->device().kernel.isEmpty()) m_service->inspect();
}
void RootWindow::hideEvent(QHideEvent *event) { m_catalogTimer.stop(); QWidget::hideEvent(event); }
bool RootWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Hide)
        QTimer::singleShot(0, this, &RootWindow::updateActions);
    return QWidget::eventFilter(watched, event);
}
void RootWindow::changeEvent(QEvent *event) { QWidget::changeEvent(event); if (event->type() == QEvent::PaletteChange) applyTheme(); }
void RootWindow::applyTheme()
{
    const bool dark = palette().color(QPalette::Window).lightness() < 128;
    const QString ink = dark ? "#e4edf6" : "#24394e", muted = dark ? "#a6b8c8" : "#788b9c";
    setFont(UIHelper::uiFont(12));
    setStyleSheet(QString(
        "QWidget#rootPage QLabel {background:transparent;color:%1;}"
        "QWidget#rootPage QLabel#rootMuted {color:%2;}"
        "QWidget#rootDeviceCard,QWidget#rootFlow {background:%3;border-radius:11px;}"
        "QWidget#rootPage QLineEdit,QWidget#rootPage QComboBox,QWidget#rootPage QPlainTextEdit {color:%1;background:%4;border:1px solid %5;border-radius:8px;padding:4px 7px;selection-background-color:#2f80ed;}"
        "QWidget#rootPage QComboBox::drop-down {border:0;width:19px;}"
        "QWidget#rootPage QComboBox QAbstractItemView {color:%1;background:%4;selection-background-color:#2f80ed;}"
        "QWidget#rootPage QPushButton {color:%1;background:%3;border:0;border-radius:8px;padding:0 3px;}"
        "QWidget#rootPage QPushButton:hover {background:rgba(47,128,237,35);}"
        "QWidget#rootPage QPushButton:disabled {color:%2;}"
        "QWidget#rootPage QPushButton#rootTextButton {color:#2f80ed;background:transparent;}"
        "QWidget#rootPage QPushButton#rootStart {background:#2f80ed;color:white;}"
        "QWidget#rootPage QPushButton#rootStart:disabled {background:%5;color:%2;}"
        "QWidget#rootPage QProgressBar {border:0;border-radius:2px;background:%5;}"
        "QWidget#rootPage QProgressBar::chunk {background:#2f80ed;border-radius:2px;}"
        "QWidget#rootPage QLabel#rootMode {color:#2f80ed;}")
        .arg(ink, muted, dark ? "rgba(99,137,174,24)" : "rgba(80,143,196,17)", dark ? "#253341" : "#f7fbff", dark ? "#3b4e60" : "#d9e6f0"));
}
