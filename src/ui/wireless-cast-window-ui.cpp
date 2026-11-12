#include "wirelesscastwindow.h"
#include "../app/apptheme.h"
#include "screencastcontroller.h"
#include "devicemanager.h"
#include "wirelessdiscovery.h"
#include "elidedlabel.h"
#include "widgets/wireless-cast-widgets.h"
#include <QApplication>
#include <QClipboard>
#include <QProgressBar>
#include <QGraphicsDropShadowEffect>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyle>

using namespace WirelessCastUi;

void WirelessCastWindow::setupUI()
{
    setFont(UIHelper::uiFont(kFontEmphasis));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 7, 14, 10);
    root->setSpacing(0);

    root->addWidget(buildHero());
    root->addSpacing(8);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("wirelessStack"));
    m_stack->addWidget(buildDirectView());
    m_stack->addWidget(buildConnectingView());
    m_stack->addWidget(buildStreamingView());
    m_stack->addWidget(buildErrorView());
    root->addWidget(m_stack, 1);
    root->addSpacing(7);
    root->addWidget(buildFoot());

    buildPairSheet();
    buildHelpSheet();

    m_toast = new QLabel(this);
    m_toast->setObjectName(QStringLiteral("wirelessToast"));
    m_toast->setAlignment(Qt::AlignCenter);
    m_toast->setFont(UIHelper::uiFont(kFontBody, QFont::DemiBold));
    m_toast->setStyleSheet(QStringLiteral(
        "QLabel#wirelessToast { background:rgba(28,48,64,242); color:#ffffff;"
        " border-radius:10px; padding:0 12px; }"));
    m_toast->setFixedHeight(30);
    m_toast->hide();

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(2200);
    connect(&m_toastTimer, &QTimer::timeout, this, [this] { m_toast->hide(); });

    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(1500);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &WirelessCastWindow::beginReconnect);

    m_adbTimeout.setSingleShot(true);
    connect(&m_adbTimeout, &QTimer::timeout, this, [this] {
        const AdbAction action = m_adbAction;
        cancelAdb();
        if (action == AdbAction::Pair) {
            setPairBusy(false);
            setPairError(QStringLiteral("配对超时，请确认手机上的配对页面仍打开"));
        } else if (action == AdbAction::Connect) {
            m_reconnecting = false;
            m_awaitingStream = false;
            m_wantsSession = false;
            setErrorState(QStringLiteral("连接超时"),
                          QStringLiteral("未能连接到该地址，请确认无线调试仍开启"),
                          m_sessionSerial);
        }
    });

    if (m_castController) {
        connect(m_castController, &ScreenCastController::stateChanged,
                this, &WirelessCastWindow::handleCastStateChanged);
        connect(m_castController, &ScreenCastController::wirelessStartFailed,
                this, &WirelessCastWindow::handleCastStartFailed);
    }
    connect(DeviceManager::instance(), &DeviceManager::deviceListChanged,
            this, &WirelessCastWindow::updateSessionFromManager);

    // Discovery runs only when the page becomes visible and the field is untouched.
    loadSavedAddress();
    setView(View::Direct);
    setDirectHelper(QString::fromUtf8(kDefaultHelper));
    updateSessionFromManager();
}

QWidget *WirelessCastWindow::buildHero()
{
    auto *hero = new QFrame(this);
    hero->setObjectName(QStringLiteral("wirelessHero"));
    hero->setAttribute(Qt::WA_StyledBackground, true);
    hero->setFixedHeight(64);
    auto *layout = new QHBoxLayout(hero);
    layout->setContentsMargins(10, 0, 10, 0);
    layout->setSpacing(10);

    m_heroIcon = new QLabel(hero);
    m_heroIcon->setFixedSize(34, 34);
    m_heroIcon->setAlignment(Qt::AlignCenter);
    m_heroIcon->setAttribute(Qt::WA_StyledBackground, true);
    layout->addWidget(m_heroIcon, 0, Qt::AlignVCenter);

    auto *copy = new QWidget(hero);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    m_heroTitle = makeLabel(copy, QString(), kFontTitle, QFont::DemiBold, AppTheme::Ink,
                            QStringLiteral("wirelessHeroTitle"));
    m_heroTitle->setFixedHeight(19);
    m_heroSub = new ElidedLabel(copy);
    m_heroSub->setObjectName(QStringLiteral("wirelessHeroSub"));
    m_heroSub->setFont(UIHelper::uiFont(kFontBody));
    setTextColor(m_heroSub, AppTheme::Subtle);
    m_heroSub->setFixedHeight(15);
    copyLayout->addWidget(m_heroTitle);
    copyLayout->addWidget(m_heroSub);
    layout->addWidget(copy, 1);

    auto *pill = new StatusPill(hero, StatusPill::Variant::Wireless);
    pill->setObjectName(QStringLiteral("wirelessStatusPill"));
    m_heroPill = pill;
    layout->addWidget(pill, 0, Qt::AlignVCenter);

    m_hero = hero;
    updateHeroTone(QStringLiteral("blue"), QStringLiteral("wifi"), AppTheme::Accent,
                   QStringLiteral("无线调试投屏"),
                   QStringLiteral("IP 已带入 · 确认端口"),
                   QStringLiteral("待连接"), QStringLiteral("info"));
    return hero;
}

QWidget *WirelessCastWindow::buildAddressEditor(QLineEdit **ipEdit, QLineEdit **portEdit,
                                                QLabel **helperLabel, const QString &objectPrefix)
{
    auto *wrapper = new QWidget;
    auto *layout = new QVBoxLayout(wrapper);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(3);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(0, 1);
    grid->setColumnMinimumWidth(1, 8);
    grid->setColumnMinimumWidth(2, 74);

    auto *ipLabels = new QWidget(wrapper);
    ipLabels->setFixedHeight(17);
    auto *labelLayout = new QHBoxLayout(ipLabels);
    labelLayout->setContentsMargins(0, 0, 0, 0);
    labelLayout->setSpacing(4);
    auto *ipLabel = makeLabel(ipLabels, QStringLiteral("手机 IP"), kFontBody, QFont::DemiBold, AppTheme::Subtle);
    auto *autoTag = new QLabel(QStringLiteral("自动"), ipLabels);
    autoTag->setObjectName(objectPrefix + QStringLiteral("AutoTag"));
    autoTag->setFont(UIHelper::uiFont(kFontCaption, QFont::DemiBold));
    autoTag->setFixedHeight(15);
    autoTag->setStyleSheet(AppTheme::style(QStringLiteral(
        "QLabel { background:${accent:26}; color:${accentStrong}; border-radius:5px; padding:0 5px; }")));
    autoTag->setToolTip(QStringLiteral("自动使用无线调试发现或上次连接的地址"));
    labelLayout->addWidget(ipLabel);
    labelLayout->addWidget(autoTag);
    labelLayout->addStretch(1);
    grid->addWidget(ipLabels, 0, 0);
    auto *portLabel = makeLabel(wrapper, QStringLiteral("端口"), kFontBody, QFont::DemiBold, AppTheme::Subtle);
    portLabel->setFixedHeight(17);
    grid->addWidget(portLabel, 0, 2, Qt::AlignLeft | Qt::AlignVCenter);

    auto *ipField = new FieldBox(wrapper, QStringLiteral("wifi"));
    ipField->edit()->setObjectName(objectPrefix + QStringLiteral("Ip"));
    ipField->edit()->setAccessibleName(QStringLiteral("手机 IP"));
    ipField->edit()->setPlaceholderText(QStringLiteral("192.168.x.x"));
    grid->addWidget(ipField, 1, 0);

    auto *colon = new QLabel(QStringLiteral(":"), wrapper);
    colon->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    setTextColor(colon, AppTheme::Faint);
    colon->setAlignment(Qt::AlignCenter);
    grid->addWidget(colon, 1, 1);

    auto *port = new QLineEdit(wrapper);
    port->setObjectName(objectPrefix + QStringLiteral("Port"));
    port->setAccessibleName(QStringLiteral("端口"));
    port->setPlaceholderText(QStringLiteral("端口"));
    port->setFixedHeight(36);
    port->setAlignment(Qt::AlignCenter);
    port->setFont(UIHelper::uiFont(kFontEmphasis));
    port->setMaxLength(5);
    port->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("\\d{0,5}")), port));
    port->setStyleSheet(portEditStyle());
    QPalette palette = port->palette();
    palette.setColor(QPalette::PlaceholderText, AppTheme::Faint);
    port->setPalette(palette);
    grid->addWidget(port, 1, 2);

    layout->addLayout(grid);
    const QString defaultHelper = objectPrefix == QStringLiteral("wireless")
        ? QString::fromUtf8(kDefaultHelper) : QString::fromUtf8(kErrorHelper);
    auto *helper = makeLabel(wrapper, defaultHelper, kFontCaption, QFont::Normal, AppTheme::Faint);
    helper->setObjectName(objectPrefix + QStringLiteral("Helper"));
    helper->setFixedHeight(14);
    helper->setWordWrap(false);
    layout->addSpacing(4);
    layout->addWidget(helper);

    if (ipEdit) *ipEdit = ipField->edit();
    if (portEdit) *portEdit = port;
    if (helperLabel) *helperLabel = helper;

    QObject::connect(ipField->edit(), &QLineEdit::textEdited, this,
                     [this, helper, port, ipField, defaultHelper] {
        m_userEditedAddress = true;
        m_discovery->stop();
        ipField->setInvalid(false);
        if (port->property("invalid").toBool()) {
            port->setProperty("invalid", false);
            port->style()->unpolish(port);
            port->style()->polish(port);
        }
        helper->setText(defaultHelper);
        helper->setStyleSheet(QString());
        helper->setFont(UIHelper::uiFont(kFontCaption));
        setTextColor(helper, AppTheme::Faint);
    });
    QObject::connect(port, &QLineEdit::textEdited, this,
                     [this, helper, ipField, port, defaultHelper] {
        m_userEditedAddress = true;
        m_discovery->stop();
        ipField->setInvalid(false);
        if (port->property("invalid").toBool()) {
            port->setProperty("invalid", false);
            port->style()->unpolish(port);
            port->style()->polish(port);
        }
        helper->setText(defaultHelper);
        helper->setStyleSheet(QString());
        helper->setFont(UIHelper::uiFont(kFontCaption));
        setTextColor(helper, AppTheme::Faint);
    });
    return wrapper;
}

QWidget *WirelessCastWindow::buildDirectView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(makeSectionHead(page, QStringLiteral("连接设备"),
                                      QStringLiteral("已授权设备无需再次配对")));
    layout->addSpacing(5);
    layout->addWidget(buildAddressEditor(&m_ipEdit, &m_portEdit, &m_directHelper,
                                         QStringLiteral("wireless")));
    layout->addSpacing(6);

    m_connectButton = makePrimaryButton(page, QStringLiteral("连接并投屏"),
                                        QStringLiteral("wirelessConnectButton"));
    m_connectButton->setAccessibleName(QStringLiteral("连接并投屏"));
    connect(m_connectButton, &QPushButton::clicked, this, &WirelessCastWindow::startConnect);
    connect(m_ipEdit, &QLineEdit::returnPressed, this, &WirelessCastWindow::startConnect);
    connect(m_portEdit, &QLineEdit::returnPressed, this, &WirelessCastWindow::startConnect);
    layout->addWidget(m_connectButton);
    layout->addSpacing(9);

    m_pairEntryButton = makeCardButton(page, QStringLiteral("wirelessPairEntry"),
        QStringLiteral("key"), QStringLiteral("设备未授权或第一次连接？"),
        QStringLiteral("配对一次，授权后只需地址和端口"), false);
    connect(m_pairEntryButton, &QPushButton::clicked, this, &WirelessCastWindow::openPairSheet);
    layout->addWidget(m_pairEntryButton);

    layout->addStretch(1);
    m_helpEntryButton = makeCardButton(page, QStringLiteral("wirelessHelpEntry"),
        QStringLiteral("book-open"), QStringLiteral("连接不上？查看手机端步骤"),
        QStringLiteral("同一 Wi-Fi · 无线调试 · 配对说明"), true);
    connect(m_helpEntryButton, &QPushButton::clicked, this, &WirelessCastWindow::openHelpSheet);
    layout->addWidget(m_helpEntryButton);
    return page;
}

QWidget *WirelessCastWindow::buildConnectingView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *card = new QFrame(page);
    card->setObjectName(QStringLiteral("wirelessConnectingCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setFixedHeight(150);
    card->setStyleSheet(QStringLiteral(
        "QFrame#wirelessConnectingCard { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 rgba(255,255,255,247), stop:1 rgba(244,249,253,247));"
        " border:1px solid rgba(108,147,173,56); border-radius:14px; }"));
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(12, 14, 12, 12);
    cardLayout->setSpacing(0);
    auto *spinner = new Spinner(card);
    cardLayout->addWidget(spinner, 0, Qt::AlignHCenter);
    cardLayout->addSpacing(9);
    m_connectingTitle = makeLabel(card, QStringLiteral("正在连接手机"), kFontEmphasis,
                                  QFont::DemiBold, AppTheme::Ink);
    m_connectingTitle->setAlignment(Qt::AlignCenter);
    cardLayout->addWidget(m_connectingTitle);
    m_connectingSub = makeLabel(card, QString(), kFontBody, QFont::Normal, AppTheme::Subtle);
    m_connectingSub->setAlignment(Qt::AlignCenter);
    m_connectingSub->setWordWrap(true);
    cardLayout->addSpacing(3);
    cardLayout->addWidget(m_connectingSub);
    auto *progress = new QProgressBar(card);
    progress->setRange(0, 0);
    progress->setTextVisible(false);
    progress->setFixedHeight(3);
    progress->setStyleSheet(AppTheme::style(QStringLiteral(
        "QProgressBar { background:${accent:31}; border:0; border-radius:1px; }"
        "QProgressBar::chunk { background:${accent}; border-radius:1px; }")));
    cardLayout->addSpacing(11);
    cardLayout->addWidget(progress);
    layout->addWidget(card);
    layout->addSpacing(12);

    auto addStep = [page, layout](int number, const QString &text, const QString &meta,
                                  bool active) {
        auto *row = new QWidget(page);
        row->setFixedHeight(28);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(1, 0, 1, 0);
        rowLayout->setSpacing(8);
        auto *node = makeLabel(row, QString::number(number), kFontCaption, QFont::DemiBold,
                               active ? AppTheme::AccentStrong : AppTheme::Faint);
        node->setFixedSize(17, 17);
        node->setAlignment(Qt::AlignCenter);
        node->setStyleSheet(AppTheme::style(active
            ? QStringLiteral("QLabel { background:${accent:26}; border:1px solid ${accent:56};"
                             " border-radius:8px; color:${accentStrong}; }")
            : QStringLiteral("QLabel { background:rgba(255,255,255,184); border:1px solid rgba(120,150,170,66);"
                             " border-radius:8px; color:#8b9ba8; }")));
        auto *label = makeLabel(row, text, kFontBody, active ? QFont::DemiBold : QFont::Normal,
                                active ? AppTheme::Ink : AppTheme::Subtle);
        auto *metaLabel = makeLabel(row, meta, kFontCaption, QFont::Normal, AppTheme::Faint);
        rowLayout->addWidget(node);
        rowLayout->addWidget(label);
        rowLayout->addStretch(1);
        rowLayout->addWidget(metaLabel);
        layout->addWidget(row);
        layout->addSpacing(9);
    };
    addStep(1, QStringLiteral("连接无线调试"), QStringLiteral("无线"), true);
    addStep(2, QStringLiteral("启动投屏窗口"), QStringLiteral("等待中"), false);

    layout->addStretch(1);
    m_cancelButton = makeGhostButton(page, QStringLiteral("取消连接"),
                                     QStringLiteral("wirelessCancelButton"));
    m_cancelButton->setAccessibleName(QStringLiteral("取消连接"));
    connect(m_cancelButton, &QPushButton::clicked, this, &WirelessCastWindow::cancelConnection);
    layout->addWidget(m_cancelButton, 0, Qt::AlignHCenter);
    return page;
}

QWidget *WirelessCastWindow::buildStreamingView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(makeSectionHead(page, QStringLiteral("当前会话"),
                                      QStringLiteral("无线调试")));

    auto *card = new QFrame(page);
    card->setObjectName(QStringLiteral("wirelessSessionCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setFixedHeight(100);
    card->setStyleSheet(QStringLiteral(
        "QFrame#wirelessSessionCard { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        " stop:0 rgba(255,255,255,252), stop:1 rgba(246,251,254,242));"
        " border:1px solid rgba(108,147,173,56); border-radius:14px; }"));
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(11, 10, 11, 8);
    cardLayout->setSpacing(0);

    auto *top = new QWidget(card);
    top->setFixedHeight(32);
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(9);
    auto *avatar = makeIconLabel(top, QStringLiteral("smartphone"), AppTheme::Accent, 15, 32,
                                 AppTheme::qssRgba(AppTheme::Accent, 26),
                                 AppTheme::qssRgba(AppTheme::Accent, 36));
    avatar->setObjectName(QStringLiteral("wirelessSessionAvatar"));
    topLayout->addWidget(avatar);
    auto *copy = new QWidget(top);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    m_sessionName = new ElidedLabel(copy);
    m_sessionName->setObjectName(QStringLiteral("wirelessSessionName"));
    m_sessionName->setFont(UIHelper::uiFont(kFontTitle, QFont::DemiBold));
    setTextColor(m_sessionName, AppTheme::Ink);
    m_sessionName->setFixedHeight(18);
    m_sessionAddress = new ElidedLabel(copy);
    m_sessionAddress->setObjectName(QStringLiteral("wirelessSessionAddress"));
    m_sessionAddress->setFont(UIHelper::uiFont(kFontCaption));
    setTextColor(m_sessionAddress, AppTheme::Faint);
    m_sessionAddress->setFixedHeight(12);
    copyLayout->addWidget(m_sessionName);
    copyLayout->addWidget(m_sessionAddress);
    topLayout->addWidget(copy, 1);
    auto *tag = new QLabel(QStringLiteral("无线"), top);
    tag->setObjectName(QStringLiteral("wirelessSessionTag"));
    tag->setFont(UIHelper::uiFont(kFontCaption, QFont::DemiBold));
    tag->setFixedHeight(20);
    tag->setStyleSheet(QStringLiteral(
        "QLabel { background:#eaf7f0; color:#127645; border:1px solid rgba(28,157,91,36);"
        " border-radius:9px; padding:0 7px; }"));
    topLayout->addWidget(tag, 0, Qt::AlignVCenter);
    cardLayout->addWidget(top);

    cardLayout->addSpacing(9);
    auto *separator = new QFrame(card);
    separator->setFixedHeight(1);
    separator->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
    cardLayout->addWidget(separator);
    cardLayout->addSpacing(8);

    auto *stats = new QWidget(card);
    stats->setFixedHeight(32);
    auto *statsLayout = new QHBoxLayout(stats);
    statsLayout->setContentsMargins(0, 0, 0, 0);
    statsLayout->setSpacing(0);
    auto addStat = [stats, statsLayout](const QString &labelText, const QString &valueText) {
        auto *cell = new QWidget(stats);
        auto *cellLayout = new QVBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(2);
        auto *label = makeLabel(cell, labelText, kFontCaption, QFont::DemiBold, AppTheme::Faint);
        auto *value = makeLabel(cell, valueText, kFontBody, QFont::DemiBold, AppTheme::Ink);
        label->setFixedHeight(12);
        value->setFixedHeight(16);
        cellLayout->addWidget(label);
        cellLayout->addWidget(value);
        statsLayout->addWidget(cell, 1);
    };
    addStat(QStringLiteral("画面"), QStringLiteral("1024p"));
    auto *line1 = new QFrame(stats);
    line1->setFixedSize(1, 23);
    line1->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
    statsLayout->addWidget(line1);
    addStat(QStringLiteral("码率"), QStringLiteral("4 Mbps"));
    auto *line2 = new QFrame(stats);
    line2->setFixedSize(1, 23);
    line2->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
    statsLayout->addWidget(line2);
    addStat(QStringLiteral("方式"), QStringLiteral("无线"));
    cardLayout->addWidget(stats);
    layout->addWidget(card);
    layout->addSpacing(9);

    m_stopButton = makePrimaryButton(page, QStringLiteral("停止投屏"),
                                     QStringLiteral("wirelessStopButton"));
    m_stopButton->setAccessibleName(QStringLiteral("停止投屏"));
    m_stopButton->setIcon(toneIcon(QStringLiteral("square"), QColor(Qt::white), m_stopButton));
    m_stopButton->setIconSize(QSize(11, 11));
    connect(m_stopButton, &QPushButton::clicked, this,
            [this] { stopWirelessSession(false); });
    layout->addWidget(m_stopButton);
    layout->addSpacing(7);

    m_disconnectButton = makeOutlineButton(page, QStringLiteral("断开无线连接"),
                                           QStringLiteral("wirelessDisconnectButton"));
    m_disconnectButton->setAccessibleName(QStringLiteral("断开无线连接"));
    m_disconnectButton->setIcon(toneIcon(QStringLiteral("unplug"), AppTheme::Subtle, m_disconnectButton));
    m_disconnectButton->setIconSize(QSize(12, 12));
    connect(m_disconnectButton, &QPushButton::clicked, this,
            [this] { stopWirelessSession(true); });
    layout->addWidget(m_disconnectButton);
    layout->addStretch(1);

    auto *tip = new QFrame(page);
    tip->setFixedHeight(44);
    tip->setStyleSheet(QStringLiteral(
        "QFrame { background:rgba(255,255,255,143); border:1px solid rgba(120,150,170,41);"
        " border-radius:11px; }"));
    auto *tipLayout = new QHBoxLayout(tip);
    tipLayout->setContentsMargins(9, 0, 9, 0);
    tipLayout->setSpacing(6);
    auto *tipIcon = new QLabel(tip);
    tipIcon->setFixedSize(10, 10);
    tipIcon->setPixmap(toneIcon(QStringLiteral("info"), AppTheme::Faint, tipIcon).pixmap(10, 10));
    tipLayout->addWidget(tipIcon, 0, Qt::AlignVCenter);
    auto *tipText = makeLabel(tip,
        QStringLiteral("关闭画面窗口后会尝试恢复；停止投屏不会断开无线调试连接。"),
        kFontCaption, QFont::Normal, AppTheme::Subtle);
    tipText->setWordWrap(true);
    tipLayout->addWidget(tipText, 1);
    layout->addWidget(tip);
    return page;
}

QWidget *WirelessCastWindow::buildErrorView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *banner = new QFrame(page);
    banner->setObjectName(QStringLiteral("wirelessErrorBanner"));
    banner->setAttribute(Qt::WA_StyledBackground, true);
    banner->setFixedHeight(60);
    banner->setStyleSheet(QStringLiteral(
        "QFrame#wirelessErrorBanner { background:#fbf3e3; border:1px solid rgba(210,139,34,51);"
        " border-radius:11px; }"));
    auto *bannerLayout = new QHBoxLayout(banner);
    bannerLayout->setContentsMargins(9, 8, 9, 8);
    bannerLayout->setSpacing(8);
    auto *icon = makeIconLabel(banner, QStringLiteral("alert-triangle"), AppTheme::Amber, 11, 20,
                               QStringLiteral("rgba(255,255,255,153)"),
                               QStringLiteral("rgba(210,139,34,46)"));
    bannerLayout->addWidget(icon, 0, Qt::AlignTop);
    auto *copy = new QWidget(banner);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    m_errorTitle = makeLabel(copy, QStringLiteral("连接失败：地址或端口不可达"),
                             kFontBody, QFont::DemiBold, AppTheme::AmberInk);
    m_errorTitle->setFixedHeight(16);
    m_errorDesc = makeLabel(copy, QStringLiteral("请以手机当前显示为准，端口可能会变化"),
                            kFontCaption, QFont::Normal, AppTheme::Subtle);
    m_errorDesc->setWordWrap(true);
    copyLayout->addWidget(m_errorTitle);
    copyLayout->addWidget(m_errorDesc);
    bannerLayout->addWidget(copy, 1);
    layout->addWidget(banner);
    layout->addSpacing(8);

    layout->addWidget(buildAddressEditor(&m_errorIpEdit, &m_errorPortEdit, &m_errorHelper,
                                         QStringLiteral("wirelessError")));
    layout->addSpacing(8);

    m_retryButton = makePrimaryButton(page, QStringLiteral("重试连接"),
                                      QStringLiteral("wirelessRetryButton"));
    m_retryButton->setAccessibleName(QStringLiteral("重试连接"));
    connect(m_retryButton, &QPushButton::clicked, this, [this] {
        const QString ip = m_errorIpEdit->text().trimmed();
        const QString port = m_errorPortEdit->text().trimmed();
        QString error;
        if (!validateIpPort(ip, port, &error)) {
            auto *box = fieldBoxFor(m_errorIpEdit);
            if (box) box->setInvalid(!validIp(ip));
            const bool portOk = validPort(port);
            if (m_errorPortEdit->property("invalid").toBool() != !portOk) {
                m_errorPortEdit->setProperty("invalid", !portOk);
                m_errorPortEdit->style()->unpolish(m_errorPortEdit);
                m_errorPortEdit->style()->polish(m_errorPortEdit);
            }
            setErrorHelper(error, QStringLiteral("is-error"));
            (validIp(ip) ? m_errorPortEdit : m_errorIpEdit)->setFocus();
            return;
        }
        auto *box = fieldBoxFor(m_errorIpEdit);
        if (box) box->setInvalid(false);
        if (m_errorPortEdit->property("invalid").toBool()) {
            m_errorPortEdit->setProperty("invalid", false);
            m_errorPortEdit->style()->unpolish(m_errorPortEdit);
            m_errorPortEdit->style()->polish(m_errorPortEdit);
        }
        setErrorHelper(QString::fromUtf8(kErrorHelper));
        m_ipEdit->setText(ip);
        m_portEdit->setText(port);
        startConnectTo(ip, port);
    });
    layout->addWidget(m_retryButton);
    layout->addSpacing(2);

    m_errorPairButton = makeGhostButton(page, QStringLiteral("首次连接？配对新设备"),
                                        QStringLiteral("wirelessErrorPairButton"));
    m_errorPairButton->setAccessibleName(QStringLiteral("配对新设备"));
    connect(m_errorPairButton, &QPushButton::clicked, this, &WirelessCastWindow::openPairSheet);
    layout->addWidget(m_errorPairButton, 0, Qt::AlignHCenter);
    layout->addStretch(1);

    m_errorHelpButton = makeCardButton(page, QStringLiteral("wirelessErrorHelpEntry"),
        QStringLiteral("book-open"), QStringLiteral("仍然连不上？查看完整步骤"),
        QStringLiteral("首次配对与调试地址的获取方法"), true);
    connect(m_errorHelpButton, &QPushButton::clicked, this, &WirelessCastWindow::openHelpSheet);
    layout->addWidget(m_errorHelpButton);
    return page;
}

QWidget *WirelessCastWindow::buildFoot()
{
    auto *foot = new QWidget(this);
    foot->setFixedHeight(14);
    auto *layout = new QHBoxLayout(foot);
    layout->setContentsMargins(2, 0, 0, 0);
    layout->setSpacing(5);
    auto *dot = new QLabel(foot);
    dot->setFixedSize(4, 4);
    dot->setStyleSheet(AppTheme::style(QStringLiteral("background:${accent}; border-radius:2px;")));
    m_footDot = dot;
    layout->addWidget(dot, 0, Qt::AlignVCenter);
    auto *text = new ElidedLabel(foot);
    text->setObjectName(QStringLiteral("wirelessFootText"));
    text->setFont(UIHelper::uiFont(kFontCaption));
    setTextColor(text, AppTheme::Faint);
    text->setFixedHeight(13);
    m_footText = text;
    layout->addWidget(text, 1);
    m_foot = foot;
    return foot;
}

void WirelessCastWindow::buildPairSheet()
{
    auto *overlay = new SheetOverlay(this);
    overlay->setObjectName(QStringLiteral("wirelessPairOverlay"));
    overlay->onDismiss = [this] { closePairSheet(); };
    m_pairOverlay = overlay;

    auto *sheet = new QFrame(overlay);
    sheet->setObjectName(QStringLiteral("wirelessPairSheet"));
    sheet->setAttribute(Qt::WA_StyledBackground, true);
    // 底部半径跟着面板玻璃走（内缩 1px 后取 -1），圆角才不会在窗口边缘溢出。
    const int sheetBottomRadius = qRound(surfaceRadius(this)) - 1;
    sheet->setStyleSheet(QStringLiteral(
        "QFrame#wirelessPairSheet { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 #fdfeff, stop:1 #f7fbfd); border-top:1px solid rgba(255,255,255,217);"
        " border-top-left-radius:20px; border-top-right-radius:20px;"
        " border-bottom-left-radius:%1px; border-bottom-right-radius:%1px; }")
        .arg(sheetBottomRadius));
    sheet->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_pairSheet = sheet;
    auto *layout = new QVBoxLayout(sheet);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *gripRow = new QWidget(sheet);
    gripRow->setFixedHeight(13);
    auto *gripLayout = new QHBoxLayout(gripRow);
    gripLayout->setContentsMargins(0, 7, 0, 2);
    gripLayout->setSpacing(0);
    gripLayout->addStretch(1);
    auto *grip = new QWidget(gripRow);
    grip->setFixedSize(34, 4);
    grip->setAttribute(Qt::WA_StyledBackground, true);
    grip->setStyleSheet(QStringLiteral("background:rgba(120,150,170,71); border-radius:2px;"));
    gripLayout->addWidget(grip);
    gripLayout->addStretch(1);
    layout->addWidget(gripRow);

    auto *head = new QWidget(sheet);
    head->setFixedHeight(48);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(16, 4, 12, 8);
    headLayout->setSpacing(10);
    auto *titleCopy = new QWidget(head);
    auto *titleLayout = new QVBoxLayout(titleCopy);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(1);
    auto *title = makeLabel(titleCopy, QStringLiteral("配对新设备"), kFontSheet, QFont::DemiBold, AppTheme::Ink);
    title->setFixedHeight(20);
    auto *sub = makeLabel(titleCopy, QStringLiteral("设备未授权或重新授权时使用，只需一次"),
                          kFontCaption, QFont::Normal, AppTheme::Faint);
    sub->setFixedHeight(13);
    titleLayout->addWidget(title);
    titleLayout->addWidget(sub);
    headLayout->addWidget(titleCopy, 1);
    auto *close = new QPushButton(head);
    close->setObjectName(QStringLiteral("wirelessPairClose"));
    close->setAccessibleName(QStringLiteral("关闭配对"));
    close->setFixedSize(28, 28);
    close->setCursor(Qt::PointingHandCursor);
    close->setStyleSheet(AppTheme::sheetCloseStyle());
    close->setIcon(toneIcon(QStringLiteral("x"), AppTheme::Subtle, close));
    close->setIconSize(QSize(12, 12));
    connect(close, &QPushButton::clicked, this, &WirelessCastWindow::closePairSheet);
    m_pairCloseButton = close;
    headLayout->addWidget(close, 0, Qt::AlignTop);
    layout->addWidget(head);

    auto *body = new QWidget(sheet);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(16, 2, 16, 14);
    bodyLayout->setSpacing(0);
    auto *lede = makeLabel(body,
        QStringLiteral("已经授权过这台电脑？不需要配对码，关闭本页直接输入无线调试地址即可。"),
        kFontBody, QFont::Normal, AppTheme::Subtle);
    lede->setWordWrap(true);
    lede->setAttribute(Qt::WA_TransparentForMouseEvents);
    bodyLayout->addWidget(lede);
    bodyLayout->addSpacing(10);

    auto addLabelRow = [body, bodyLayout](const QString &labelText, const QString &hintText) {
        auto *row = new QWidget(body);
        row->setFixedHeight(18);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        auto *label = makeLabel(row, labelText, kFontBody, QFont::DemiBold, AppTheme::Subtle);
        auto *hint = makeLabel(row, hintText, kFontCaption, QFont::Normal, AppTheme::Faint);
        rowLayout->addWidget(label);
        rowLayout->addStretch(1);
        rowLayout->addWidget(hint);
        bodyLayout->addWidget(row);
        return row;
    };

    addLabelRow(QStringLiteral("配对地址"), QStringLiteral("IP:配对端口"));
    auto *addrField = new FieldBox(body, QStringLiteral("wifi"), QStringLiteral("粘贴"));
    addrField->edit()->setObjectName(QStringLiteral("wirelessPairAddress"));
    addrField->edit()->setAccessibleName(QStringLiteral("配对地址"));
    addrField->edit()->setPlaceholderText(QStringLiteral("IP:配对端口"));
    m_pairAddressEdit = addrField->edit();
    bodyLayout->addWidget(addrField);
    bodyLayout->addSpacing(7);

    addLabelRow(QStringLiteral("配对码"), QStringLiteral("6 位数字"));
    auto *codeField = new FieldBox(body, QStringLiteral("key"), QStringLiteral("粘贴"));
    codeField->edit()->setObjectName(QStringLiteral("wirelessPairCode"));
    codeField->edit()->setAccessibleName(QStringLiteral("6 位配对码"));
    codeField->edit()->setPlaceholderText(QStringLiteral("6 位数字"));
    codeField->edit()->setMaxLength(6);
    codeField->edit()->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("\\d{0,6}")), codeField->edit()));
    codeField->edit()->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    m_pairCodeEdit = codeField->edit();
    bodyLayout->addWidget(codeField);
    bodyLayout->addSpacing(3);

    m_pairError = makeLabel(body, QString(), kFontCaption, QFont::Normal, AppTheme::AmberInk);
    m_pairError->setObjectName(QStringLiteral("wirelessPairError"));
    m_pairError->setWordWrap(true);
    m_pairError->hide();
    bodyLayout->addWidget(m_pairError);
    bodyLayout->addSpacing(4);

    m_pairButton = makePrimaryButton(body, QStringLiteral("配对设备"),
                                     QStringLiteral("wirelessPairButton"));
    m_pairButton->setAccessibleName(QStringLiteral("配对设备"));
    connect(m_pairButton, &QPushButton::clicked, this, &WirelessCastWindow::startPair);
    connect(addrField->actionButton(), &QPushButton::clicked, this, [this] {
        const QString text = QApplication::clipboard()->text().trimmed();
        const QRegularExpressionMatch match = QRegularExpression(
            QStringLiteral("(\\d{1,3}(?:\\.\\d{1,3}){3}:\\d{1,5})")).match(text);
        if (match.hasMatch()) {
            m_pairAddressEdit->setText(match.captured(1));
            m_pairAddressEdit->setFocus();
        } else {
            showToast(QStringLiteral("剪贴板中没有有效的配对地址"));
        }
    });
    connect(codeField->actionButton(), &QPushButton::clicked, this, [this] {
        const QString digits = QApplication::clipboard()->text().remove(QRegularExpression(
            QStringLiteral("\\D"))).left(6);
        if (digits.isEmpty()) {
            showToast(QStringLiteral("剪贴板中没有 6 位配对码"));
            return;
        }
        m_pairCodeEdit->setText(digits);
        m_pairCodeEdit->setFocus();
    });
    bodyLayout->addWidget(m_pairButton);
    bodyLayout->addSpacing(10);

    auto *note = new QFrame(body);
    note->setObjectName(QStringLiteral("wirelessPairNote"));
    note->setAttribute(Qt::WA_StyledBackground, true);
    note->setStyleSheet(QStringLiteral(
        "QFrame#wirelessPairNote { background:#fbf3e3; border:1px solid rgba(210,139,34,51);"
        " border-radius:11px; }"));
    auto *noteLayout = new QHBoxLayout(note);
    noteLayout->setContentsMargins(9, 8, 9, 8);
    noteLayout->setSpacing(8);
    auto *noteIcon = makeIconLabel(note, QStringLiteral("info"), AppTheme::Amber, 10, 18,
        QStringLiteral("rgba(255,255,255,153)"), QStringLiteral("rgba(210,139,34,46)"));
    noteLayout->addWidget(noteIcon, 0, Qt::AlignTop);
    auto *noteCopy = new QWidget(note);
    auto *noteCopyLayout = new QVBoxLayout(noteCopy);
    noteCopyLayout->setContentsMargins(0, 0, 0, 0);
    noteCopyLayout->setSpacing(1);
    auto *noteTitle = makeLabel(noteCopy, QStringLiteral("配对后返回连接页"),
                                kFontBody, QFont::DemiBold, AppTheme::AmberInk);
    auto *noteDesc = makeLabel(noteCopy,
        QStringLiteral("配对端口和调试端口不同；请在无线调试主页查看新的 IP:端口。"),
        kFontCaption, QFont::Normal, AppTheme::Subtle);
    noteDesc->setWordWrap(true);
    noteCopyLayout->addWidget(noteTitle);
    noteCopyLayout->addWidget(noteDesc);
    noteLayout->addWidget(noteCopy, 1);
    bodyLayout->addWidget(note);
    layout->addWidget(body);

    auto *shadow = new QGraphicsDropShadowEffect(sheet);
    shadow->setBlurRadius(30);
    shadow->setOffset(0, -6);
    shadow->setColor(QColor(25, 55, 75, 64));
    sheet->setGraphicsEffect(shadow);

    overlay->setSheet(sheet);
}

void WirelessCastWindow::buildHelpSheet()
{
    auto *overlay = new SheetOverlay(this);
    overlay->setObjectName(QStringLiteral("wirelessHelpOverlay"));
    overlay->onDismiss = [this] { closeHelpSheet(); };
    m_helpOverlay = overlay;

    auto *sheet = new QFrame(overlay);
    sheet->setObjectName(QStringLiteral("wirelessHelpSheet"));
    sheet->setAttribute(Qt::WA_StyledBackground, true);
    const int sheetBottomRadius = qRound(surfaceRadius(this)) - 1;
    sheet->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpSheet { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 #fdfeff, stop:1 #f7fbfd); border-top:1px solid rgba(255,255,255,217);"
        " border-top-left-radius:20px; border-top-right-radius:20px;"
        " border-bottom-left-radius:%1px; border-bottom-right-radius:%1px; }")
        .arg(sheetBottomRadius));
    sheet->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_helpSheet = sheet;
    auto *layout = new QVBoxLayout(sheet);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *gripRow = new QWidget(sheet);
    gripRow->setFixedHeight(13);
    auto *gripLayout = new QHBoxLayout(gripRow);
    gripLayout->setContentsMargins(0, 7, 0, 2);
    gripLayout->setSpacing(0);
    gripLayout->addStretch(1);
    auto *grip = new QWidget(gripRow);
    grip->setFixedSize(34, 4);
    grip->setAttribute(Qt::WA_StyledBackground, true);
    grip->setStyleSheet(QStringLiteral("background:rgba(120,150,170,71); border-radius:2px;"));
    gripLayout->addWidget(grip);
    gripLayout->addStretch(1);
    layout->addWidget(gripRow);

    auto *head = new QWidget(sheet);
    head->setFixedHeight(48);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(16, 4, 12, 8);
    headLayout->setSpacing(10);
    auto *titleCopy = new QWidget(head);
    auto *titleLayout = new QVBoxLayout(titleCopy);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(1);
    auto *title = makeLabel(titleCopy, QStringLiteral("连接无线调试"), kFontSheet, QFont::DemiBold, AppTheme::Ink);
    title->setFixedHeight(20);
    auto *sub = makeLabel(titleCopy, QStringLiteral("已授权直接连接 · 未授权先配对"),
                          kFontCaption, QFont::Normal, AppTheme::Faint);
    titleLayout->addWidget(title);
    titleLayout->addWidget(sub);
    headLayout->addWidget(titleCopy, 1);
    auto *close = new QPushButton(head);
    close->setObjectName(QStringLiteral("wirelessHelpClose"));
    close->setAccessibleName(QStringLiteral("关闭帮助"));
    close->setFixedSize(28, 28);
    close->setCursor(Qt::PointingHandCursor);
    close->setStyleSheet(AppTheme::sheetCloseStyle());
    close->setIcon(toneIcon(QStringLiteral("x"), AppTheme::Subtle, close));
    close->setIconSize(QSize(12, 12));
    connect(close, &QPushButton::clicked, this, &WirelessCastWindow::closeHelpSheet);
    m_helpCloseButton = close;
    headLayout->addWidget(close, 0, Qt::AlignTop);
    layout->addWidget(head);

    auto *scroll = new QScrollArea(sheet);
    scroll->setObjectName(QStringLiteral("wirelessHelpScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background:transparent; border:none; }"
        "QScrollArea > QWidget > QWidget { background:transparent; }"
        "QScrollBar:vertical { background:transparent; width:4px; margin:0; }"
        "QScrollBar::handle:vertical { background:rgba(105,142,162,71); border-radius:2px; min-height:24px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }"));
    auto *content = new QWidget;
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(16, 4, 16, 10);
    contentLayout->setSpacing(0);

    auto *ready = new QFrame(content);
    ready->setObjectName(QStringLiteral("wirelessHelpReady"));
    ready->setAttribute(Qt::WA_StyledBackground, true);
    ready->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpReady { background:#eaf7f0; border:1px solid rgba(28,157,91,41);"
        " border-radius:10px; }"));
    auto *readyLayout = new QHBoxLayout(ready);
    readyLayout->setContentsMargins(9, 7, 9, 7);
    readyLayout->setSpacing(7);
    auto *check = new QLabel(ready);
    check->setFixedSize(10, 10);
    check->setPixmap(toneIcon(QStringLiteral("check"), AppTheme::Green, check).pixmap(10, 10));
    readyLayout->addWidget(check, 0, Qt::AlignTop);
    auto *readyText = makeLabel(ready,
        QStringLiteral("已配对过？直接输入无线调试主页的 IP:端口，无需重复配对。"),
        kFontBody, QFont::Normal, AppTheme::GreenInk);
    readyText->setWordWrap(true);
    readyLayout->addWidget(readyText, 1);
    contentLayout->addWidget(ready);
    contentLayout->addSpacing(6);

    auto addStep = [content, contentLayout](int number, const QString &stepTitle,
                                            const QString &stepDesc) {
        auto *row = new QWidget(content);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 8, 0, 8);
        rowLayout->setSpacing(9);
        auto *badge = makeLabel(row, QString::number(number), kFontCaption, QFont::DemiBold, AppTheme::AccentStrong);
        badge->setFixedSize(18, 18);
        badge->setAlignment(Qt::AlignCenter);
        badge->setStyleSheet(AppTheme::style(QStringLiteral(
            "QLabel { background:${accent:26}; border-radius:6px; color:${accentStrong}; }")));
        rowLayout->addWidget(badge, 0, Qt::AlignTop);
        auto *copy = new QWidget(row);
        auto *copyLayout = new QVBoxLayout(copy);
        copyLayout->setContentsMargins(0, 0, 0, 0);
        copyLayout->setSpacing(2);
        auto *title = makeLabel(copy, stepTitle, kFontEmphasis, QFont::DemiBold, AppTheme::Ink);
        auto *desc = makeLabel(copy, stepDesc, kFontBody, QFont::Normal, AppTheme::Subtle);
        desc->setWordWrap(true);
        copyLayout->addWidget(title);
        copyLayout->addWidget(desc);
        rowLayout->addWidget(copy, 1);
        contentLayout->addWidget(row);
        auto *line = new QFrame(content);
        line->setFixedHeight(1);
        line->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
        contentLayout->addWidget(line);
    };
    addStep(1, QStringLiteral("连接同一个网络"), QStringLiteral("手机和电脑连接同一个 Wi-Fi。"));
    addStep(2, QStringLiteral("开启无线调试"), QStringLiteral("设置 → 开发者选项 → 无线调试。"));
    addStep(3, QStringLiteral("未授权设备先配对"), QStringLiteral("使用配对码配对设备；已授权可跳过。"));
    addStep(4, QStringLiteral("输入地址并连接"), QStringLiteral("回到无线调试主页，查看 IP:端口并输入。"));

    auto *note = new QFrame(content);
    note->setObjectName(QStringLiteral("wirelessHelpPortNote"));
    note->setAttribute(Qt::WA_StyledBackground, true);
    note->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpPortNote { background:#fbf3e3; border:1px solid rgba(210,139,34,51);"
        " border-radius:10px; }"));
    auto *noteLayout = new QHBoxLayout(note);
    noteLayout->setContentsMargins(9, 8, 9, 8);
    noteLayout->setSpacing(8);
    auto *noteIcon = makeIconLabel(note, QStringLiteral("info"), AppTheme::Amber, 10, 18,
        QStringLiteral("rgba(255,255,255,153)"), QStringLiteral("rgba(210,139,34,46)"));
    noteLayout->addWidget(noteIcon, 0, Qt::AlignTop);
    auto *noteCopy = new QWidget(note);
    auto *noteCopyLayout = new QVBoxLayout(noteCopy);
    noteCopyLayout->setContentsMargins(0, 0, 0, 0);
    noteCopyLayout->setSpacing(1);
    auto *noteTitle = makeLabel(noteCopy, QStringLiteral("配对端口 ≠ 调试端口"),
                                kFontBody, QFont::DemiBold, AppTheme::AmberInk);
    auto *noteDesc = makeLabel(noteCopy,
        QStringLiteral("配对完成后，以无线调试主页顶部的 IP:端口 为准。"),
        kFontCaption, QFont::Normal, AppTheme::Subtle);
    noteDesc->setWordWrap(true);
    noteCopyLayout->addWidget(noteTitle);
    noteCopyLayout->addWidget(noteDesc);
    noteLayout->addWidget(noteCopy, 1);
    contentLayout->addSpacing(8);
    contentLayout->addWidget(note);
    contentLayout->addStretch(1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);

    auto *footer = new QFrame(sheet);
    footer->setObjectName(QStringLiteral("wirelessHelpFooter"));
    footer->setAttribute(Qt::WA_StyledBackground, true);
    footer->setFixedHeight(58);
    footer->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpFooter { background:rgba(255,255,255,168);"
        " border-top:1px solid rgba(120,150,170,41);"
        " border-bottom-left-radius:%1px; border-bottom-right-radius:%1px; }")
        .arg(sheetBottomRadius));
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(16, 10, 16, 12);
    m_helpDoneButton = makePrimaryButton(footer, QStringLiteral("知道了"),
                                         QStringLiteral("wirelessHelpDone"));
    m_helpDoneButton->setAccessibleName(QStringLiteral("知道了"));
    m_helpDoneButton->setFixedHeight(36);
    connect(m_helpDoneButton, &QPushButton::clicked, this, &WirelessCastWindow::closeHelpSheet);
    footerLayout->addWidget(m_helpDoneButton);
    layout->addWidget(footer);

    auto *shadow = new QGraphicsDropShadowEffect(sheet);
    shadow->setBlurRadius(30);
    shadow->setOffset(0, -6);
    shadow->setColor(QColor(25, 55, 75, 64));
    sheet->setGraphicsEffect(shadow);

    overlay->setSheet(sheet);
}
