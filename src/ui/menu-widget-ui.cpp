#include "menuwidget.h"
#include "devicepicker.h"
#include "elidedlabel.h"
#include "screencastcontroller.h"
#include "screencastnavbar.h"
#include "wirelesscastwindow.h"
#include "scaled-window-content.h"
#include "page-transition.h"
#include "deviceoperationlease.h"
#include "widgets/menu-widgets.h"
#include <QGridLayout>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QPropertyAnimation>

using namespace MenuUi;

void MenuWidget::setupUI()
{
    contentView = new ScaledWindowContent(this, 0.95);
    QWidget *content = contentView->content();
    content->setFixedSize(UIHelper::ControlCenterWidth, UIHelper::ControlCenterHeight);
    setFixedSize(content->size() * contentView->contentScale());
    UIHelper::applyControlCenterSurface(content);
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;

    mainLayout = new QVBoxLayout(content);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // 共享子页头部：主页隐藏，仅翻页显示。
    header = new QWidget(content);
    header->setFixedHeight(46);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(12, 8, 14, 6);
    headerLayout->setSpacing(8);
    backButton = new QPushButton(header);
    UIHelper::enableKeyboardFocusOutline(backButton);
    backButton->setObjectName("panelBackButton");
    backButton->setFixedSize(28, 28);
    backButton->setIcon(UIHelper::menuIcon(QStringLiteral("chevron-left"),
                                           (dark ? QColor("#93a7b6") : AppTheme::Subtle),
                                           devicePixelRatioF()));
    backButton->setIconSize(QSize(15, 15));
    backButton->setCursor(Qt::PointingHandCursor);
    backButton->setAccessibleName(QStringLiteral("返回"));
    backButton->setStyleSheet(AppTheme::style(QStringLiteral("QPushButton { background:rgba(146,166,181,40); border:1px solid transparent; border-radius:9px; outline:none; }"
                              "QPushButton:hover:enabled { background:${accent:30}; }"
                              "QPushButton:pressed:enabled { background:${accent:50}; }"
                              "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:${accentStrong}; }"
                              "QPushButton:disabled { background:rgba(146,166,181,20); }")));
    headerLayout->addWidget(backButton);
    pageTitle = new QLabel(header);
    pageTitle->setFont(UIHelper::uiFont(15, QFont::DemiBold));
    pageTitle->setStyleSheet(QString("background:transparent; color:%1;")
                             .arg(dark ? QStringLiteral("#e9edf3") : AppTheme::Ink.name()));
    headerLayout->addWidget(pageTitle);
    headerLayout->addStretch(1);
    mainLayout->addWidget(header);
    connect(backButton, &QPushButton::clicked, this, [this] {
        if (wirelessCastWindow && pages->currentWidget() == wirelessCastWindow &&
            wirelessCastWindow->dismissOverlay()) {
            return;
        }
        showHome();
    });

    pages = new QStackedWidget(content);
    mainLayout->addWidget(pages, 1);

    homePage = buildHomePage();
    applyPanelLabelStyle(homePage, dark);
    pages->addWidget(homePage);
    pageTitles.insert(homePage, QString());

    // 悬浮球：点击在面板显隐之间切换。
    ball = new FloatingBall;
    ball->activated = [this] { togglePanel(); };

    screenCastSpinnerTimer->setInterval(40);
    connect(screenCastSpinnerTimer, &QTimer::timeout, this, [this] {
        screenCastSpinnerAngle = (screenCastSpinnerAngle + 16) % 360;
        paintScreenCastSpinner();
        if (ball) {
            ball->spinnerAngle = screenCastSpinnerAngle;
            ball->update();
        }
    });
    connect(screenCastController, &ScreenCastController::stateChanged,
            this, &MenuWidget::updateDeviceRow);
    // 导航条跟随投屏会话：按键请求转回控制器发送，会话窗口出现/结束驱动显隐。
    screenCastNavBar = new ScreenCastNavBar;
    connect(screenCastNavBar, &ScreenCastNavBar::keyRequested,
            screenCastController, &ScreenCastController::sendNavigationKey);
    connect(screenCastNavBar, &ScreenCastNavBar::topMostRequested,
            screenCastController, &ScreenCastController::setTopMostPreference);
    connect(screenCastController, &ScreenCastController::sessionWindowAppeared,
            screenCastNavBar, [this](qint64 pid) {
                screenCastNavBar->attachToSession(pid, screenCastController->currentSerial(),
                                                 screenCastController->topMostPreference(),
                                                 screenCastController->hasLaunchPlacement());
            });
    connect(screenCastController, &ScreenCastController::sessionEnded,
            screenCastNavBar, &ScreenCastNavBar::detach);
    auto *deviceManager = DeviceManager::instance();
    connect(deviceManager, &DeviceManager::deviceModeChanged,
            this, &MenuWidget::scheduleDeviceRowUpdate);
    connect(deviceManager, &DeviceManager::deviceListChanged,
            this, &MenuWidget::scheduleDeviceRowUpdate);
    connect(deviceManager, &DeviceManager::deviceSelectionChanged,
            this, &MenuWidget::scheduleDeviceRowUpdate);
    connect(deviceManager, &DeviceManager::deviceSnapshotUpdated,
            this, &MenuWidget::scheduleDeviceRowUpdate);
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed,
            this, [this](bool held) { if (held) closeDevicePicker(); });
    updateDeviceRow();
    // 主页不显示返回头部，仅进入子页时展示。
    showHome();
    pageTransition = new PageTransition(pages);
    panelReveal = new QPropertyAnimation(this, "windowOpacity", this);
    panelReveal->setObjectName(QStringLiteral("panelRevealAnimation"));
    panelReveal->setDuration(120);
    panelReveal->setStartValue(0.0);
    panelReveal->setEndValue(1.0);
    panelReveal->setEasingCurve(QEasingCurve::OutCubic);
}

QWidget *MenuWidget::buildHomePage()
{
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(0);

    // 品牌行
    auto *brandRow = new QHBoxLayout;
    brandRow->setContentsMargins(0, 0, 0, 0);
    brandRow->setSpacing(7);
    auto *brandIcon = new QLabel(page);
    brandIcon->setPixmap(UIHelper::menuIcon(QStringLiteral("command"),
        QColor(dark ? "#3f8cf2" : "#43779D"), devicePixelRatioF()).pixmap(14, 14));
    brandIcon->setFixedSize(14, 14);
    brandIcon->setScaledContents(true);
    auto *brandText = new QLabel(QStringLiteral("ORANGETOOLS"), page);
    brandText->setStyleSheet(QString("font-size:10px; font-weight:700; letter-spacing:1.65px; color:%1;")
                             .arg(dark ? "#93a7b6" : "#617B8D"));
    brandRow->addWidget(brandIcon);
    brandRow->addWidget(brandText);
    brandRow->addStretch(1);
    layout->addLayout(brandRow);
    layout->addSpacing(10);

    // 投屏主卡：点击直接开始/停止投屏（buttons[ScreenCast]）。
    // 卡片本体由 RowButton 绘制渐变与状态描边，图标 well 与文案分别排版。
    auto *castButton = new RowButton(page);
    castButton->setObjectName("screenCastButton");
    castButton->setAccessibleName(QStringLiteral("投屏"));
    castButton->setCursor(Qt::PointingHandCursor);
    castButton->setFixedHeight(58);
    castButton->setProperty("castCard", true);
    castButton->setProperty("castTone", "idle");
    auto *castGrid = new QGridLayout(castButton);
    castGrid->setContentsMargins(11, 0, 11, 0);
    castGrid->setSpacing(8);
    screenCastIconLabel = new QLabel(castButton);
    screenCastIconLabel->setObjectName("castWell");
    screenCastIconLabel->setFixedSize(30, 30);
    screenCastIconLabel->setAlignment(Qt::AlignCenter);
    screenCastIconLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *castTitle = new QLabel(QStringLiteral("手机投屏"), castButton);
    castTitle->setAttribute(Qt::WA_TransparentForMouseEvents);
    castTitle->setStyleSheet(QString("font-size:12.5px; font-weight:600; color:%1;")
                             .arg(dark ? QStringLiteral("#e9edf3") : AppTheme::Ink.name()));
    screenCastSubtitle = new ElidedLabel(castButton);
    screenCastSubtitle->setAttribute(Qt::WA_TransparentForMouseEvents);
    screenCastSubtitle->setStyleSheet(QString("font-size:11px; color:%1;")
                                      .arg(dark ? QStringLiteral("#a4b6c4") : AppTheme::Subtle.name()));
    screenCastPill = new StatusPill(castButton);
    screenCastPill->setObjectName("statusPill");
    screenCastPill->setProperty("state", "off");
    screenCastPill->setText(QStringLiteral("未投屏"));

    wirelessCastEntry = new QPushButton(castButton);
    UIHelper::enableKeyboardFocusOutline(wirelessCastEntry);
    wirelessCastEntry->setObjectName(QStringLiteral("wirelessCastEntry"));
    wirelessCastEntry->setAccessibleName(QStringLiteral("无线调试投屏"));
    wirelessCastEntry->setToolTip(QStringLiteral("无线调试投屏"));
    wirelessCastEntry->setCursor(Qt::PointingHandCursor);
    wirelessCastEntry->setFixedSize(46, 28);
    wirelessCastEntry->setIcon(UIHelper::menuIcon(QStringLiteral("wifi"),
        (dark ? QColor("#8fc0f5") : AppTheme::AccentStrong), devicePixelRatioF()));
    wirelessCastEntry->setIconSize(QSize(10, 10));
    wirelessCastEntry->setText(QStringLiteral("无线"));
    wirelessCastEntry->setStyleSheet(dark
        ? QStringLiteral(
            "QPushButton { border:1px solid rgba(63,140,242,72); border-radius:7px; outline:none;"
            " background:rgba(63,140,242,34); color:#8fc0f5; font-size:10px; font-weight:600; padding:0 3px; }"
            "QPushButton:hover:enabled { background:rgba(63,140,242,58); border-color:rgba(63,140,242,117); }"
            "QPushButton:pressed:enabled { background:rgba(63,140,242,82); }"
            "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:#8fc0f5; }"
            "QPushButton:disabled { background:rgba(146,166,181,18); color:#7f95a6; border-color:rgba(146,166,181,40); }")
        : AppTheme::style(QStringLiteral(
            "QPushButton { border:1px solid ${accent:61}; border-radius:7px; outline:none;"
            " background:${accent:26}; color:${accentStrong}; font-size:10px; font-weight:600; padding:0 3px; }"
            "QPushButton:hover:enabled { background:${accent:44}; border-color:${accent:107}; }"
            "QPushButton:pressed:enabled { background:${accent:66}; }"
            "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:${accentStrong}; }"
            "QPushButton:disabled { background:#f3f6f9; color:#8fa0ae; border-color:#e4ebf1; }")));
    connect(wirelessCastEntry, &QPushButton::clicked, this, &MenuWidget::openWirelessCast);

    auto *castTexts = new QVBoxLayout;
    castTexts->setContentsMargins(0, 0, 0, 0);
    castTexts->setSpacing(1);
    castTexts->addWidget(castTitle);
    castTexts->addWidget(screenCastSubtitle);
    auto *castRight = new QWidget(castButton);
    auto *castRightLayout = new QHBoxLayout(castRight);
    castRightLayout->setContentsMargins(0, 0, 0, 0);
    castRightLayout->setSpacing(5);
    castRightLayout->addWidget(screenCastPill, 0, Qt::AlignVCenter);
    castRightLayout->addWidget(wirelessCastEntry, 0, Qt::AlignVCenter);
    castGrid->addWidget(screenCastIconLabel, 0, 0, Qt::AlignVCenter);
    castGrid->addLayout(castTexts, 0, 1, Qt::AlignVCenter);
    castGrid->setColumnStretch(1, 1);
    castGrid->addWidget(castRight, 0, 2, Qt::AlignVCenter | Qt::AlignRight);
    layout->addWidget(castButton);
    layout->addSpacing(8);
    buttons.append(castButton);
    connect(castButton, &QPushButton::clicked, this, &MenuWidget::onButtonClicked);

    // 设备行：显示投屏与设备检测的共同目标，点击展开选择器。
    const QColor ink = dark ? QColor("#e9edf3") : AppTheme::Ink;
    const QColor inkFaint(dark ? "#7f95a6" : "#95a5b2");
    deviceRowButton = new QPushButton(page);
    UIHelper::enableKeyboardFocusOutline(deviceRowButton);
    deviceRowButton->setObjectName("deviceRowButton");
    deviceRowButton->setAccessibleName(QStringLiteral("选择目标设备"));
    deviceRowButton->setCursor(Qt::PointingHandCursor);
    deviceRowButton->setToolTip(QStringLiteral("选择投屏与设备检测使用的设备"));
    deviceRowButton->setFixedHeight(48);
    auto *deviceRowLayout = new QHBoxLayout(deviceRowButton);
    deviceRowLayout->setContentsMargins(9, 0, 9, 0);
    deviceRowLayout->setSpacing(8);

    // 设备头像：28px 渐变 well + 在线状态点。
    deviceAvatar = new QLabel(deviceRowButton);
    deviceAvatar->setFixedSize(28, 28);
    deviceAvatar->setAlignment(Qt::AlignCenter);
    deviceAvatar->setAttribute(Qt::WA_TransparentForMouseEvents);
    deviceAvatar->setPixmap(UIHelper::menuIcon(QStringLiteral("smartphone"),
                                              QColor(dark ? "#9db0be" : "#50738A"),
                                              devicePixelRatioF()).pixmap(14, 14));
    devicePresenceDot = new QLabel(deviceAvatar);
    devicePresenceDot->setFixedSize(7, 7);
    devicePresenceDot->move(20, 20);
    devicePresenceDot->setAttribute(Qt::WA_TransparentForMouseEvents);
    devicePresenceDot->setStyleSheet(QString(
        "background:#1C9D5B; border:1px solid %1; border-radius:3px;")
        .arg(dark ? "#1a2732" : "#FBFDFE"));
    devicePresenceDot->hide();

    auto *deviceTexts = new QVBoxLayout;
    deviceTexts->setContentsMargins(0, 0, 0, 0);
    deviceTexts->setSpacing(1);
    auto *eyebrowRow = new QHBoxLayout;
    eyebrowRow->setContentsMargins(0, 0, 0, 0);
    eyebrowRow->setSpacing(4);
    auto *eyebrow = new QLabel(QStringLiteral("目标设备"), deviceRowButton);
    eyebrow->setAttribute(Qt::WA_TransparentForMouseEvents);
    eyebrow->setStyleSheet(QString("font-size:10px; font-weight:600; color:%1;")
                           .arg(dark ? QStringLiteral("#a4b6c4") : AppTheme::Subtle.name()));
    auto *eyebrowDot = new QLabel(QStringLiteral("·"), deviceRowButton);
    eyebrowDot->setAttribute(Qt::WA_TransparentForMouseEvents);
    eyebrowDot->setStyleSheet(QString("font-size:10px; color:%1;")
                              .arg(dark ? "#7f95a6" : "#8b9ba8"));
    deviceSerialLabel = new ElidedLabel(deviceRowButton);
    deviceSerialLabel->setText(QStringLiteral("未连接"));
    deviceSerialLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    deviceSerialLabel->setStyleSheet(QString(
        "font-family:'Consolas'; font-size:10px; color:%1;")
        .arg(dark ? QStringLiteral("#a4b6c4") : AppTheme::Subtle.name()));
    eyebrowRow->addWidget(eyebrow);
    eyebrowRow->addWidget(eyebrowDot);
    eyebrowRow->addWidget(deviceSerialLabel, 1);
    deviceNameLabel = new ElidedLabel(deviceRowButton);
    deviceNameLabel->setText(QStringLiteral("未检测到设备"));
    deviceNameLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    deviceNameLabel->setStyleSheet(QString("font-size:12.5px; font-weight:600; color:%1;")
                                   .arg(ink.name()));
    deviceTexts->addLayout(eyebrowRow);
    deviceTexts->addWidget(deviceNameLabel);

    devicePill = new StatusPill(deviceRowButton);
    devicePill->setObjectName("statusPill");
    devicePill->setProperty("state", "off");
    devicePill->setText(QStringLiteral("未连接"));
    deviceEndmark = new QLabel(deviceRowButton);
    deviceEndmark->setAttribute(Qt::WA_TransparentForMouseEvents);
    deviceEndmark->setFixedSize(18, 18);
    deviceEndmark->setAlignment(Qt::AlignCenter);
    deviceEndmark->setPixmap(rotatedChevron(inkFaint, devicePixelRatioF(), 90));

    deviceRowLayout->addWidget(deviceAvatar, 0, Qt::AlignVCenter);
    deviceRowLayout->addLayout(deviceTexts, 1);
    deviceRowLayout->addWidget(devicePill, 0, Qt::AlignVCenter);
    deviceRowLayout->addWidget(deviceEndmark, 0, Qt::AlignVCenter);
    layout->addWidget(deviceRowButton);
    layout->addSpacing(8);
    connect(deviceRowButton, &QPushButton::clicked, this, &MenuWidget::toggleDevicePicker);
    refreshDeviceRowChrome();

    // 功能组 2×3：六个入口共享一张圆角面板，单元格用 1px 分隔线切分。
    auto *toolGroup = new QFrame(page);
    toolGroup->setObjectName("toolGroup");
    toolGroup->setFixedHeight(206);
    toolGroup->setStyleSheet(dark
        ? QStringLiteral("QFrame#toolGroup { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                         " stop:0 rgba(38,52,66,150), stop:1 rgba(34,47,60,140));"
                         " border:1px solid rgba(146,166,181,48); border-radius:14px; }")
        : QStringLiteral("QFrame#toolGroup { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                         " stop:0 rgba(254,255,255,184), stop:1 rgba(248,252,254,173));"
                         " border:1px solid rgba(111,144,166,43); border-radius:14px; }"));
    auto *tileGrid = new QGridLayout(toolGroup);
    tileGrid->setContentsMargins(1, 1, 1, 1);
    tileGrid->setHorizontalSpacing(0);
    tileGrid->setVerticalSpacing(0);
    tileGrid->setColumnStretch(0, 1);
    tileGrid->setColumnStretch(1, 1);
    const QVector<QPair<int, QString>> tiles = {
        {RepairTools, QStringLiteral("秋白工作室")}, {Payload, QStringLiteral("PAYLOAD")},
        {ExtractImg, QStringLiteral("提取IMG")}, {DeviceCheck, QStringLiteral("设备检测")},
        {Configuration, QStringLiteral("配置")}, {ContactAuthor, QStringLiteral("联系作者")}};
    const QStringList tileIcons = {QStringLiteral("wrench"), QStringLiteral("package-open"),
        QStringLiteral("file-down"), QStringLiteral("smartphone"), QStringLiteral("sliders-horizontal"),
        QStringLiteral("heart")};
    const QString divider = dark ? QStringLiteral("rgba(146,166,181,36)")
                                 : QStringLiteral("rgba(120,150,170,31)");
    const QString hoverBg = dark ? QStringLiteral("rgba(63,140,242,26)")
                                 : AppTheme::qssRgba(AppTheme::Accent, 13);
    const QString pressedBg = dark ? QStringLiteral("rgba(63,140,242,40)")
                                   : AppTheme::qssRgba(AppTheme::Accent, 22);
    for (int index = 0; index < tiles.size(); ++index) {
        auto *tile = new QPushButton(toolGroup);
        UIHelper::enableKeyboardFocusOutline(tile);
        tile->setObjectName(QString("menuAction%1").arg(tiles[index].first));
        tile->setFixedHeight(68);
        tile->setIconSize(QSize(128, 68));
        tile->setIcon(tileIcon(tileIcons[index], tiles[index].second, devicePixelRatioF()));
        tile->setToolTip(tiles[index].second);
        tile->setAccessibleName(tiles[index].second);
        tile->setCursor(Qt::PointingHandCursor);
        QString edges;
        if (index % 2 == 0)
            edges += QStringLiteral(" border-right:1px solid %1;").arg(divider);
        if (index < 4)
            edges += QStringLiteral(" border-bottom:1px solid %1;").arg(divider);
        QString cornerRadius;
        if (index == 0) cornerRadius = QStringLiteral("border-top-left-radius:13px;");
        else if (index == 1) cornerRadius = QStringLiteral("border-top-right-radius:13px;");
        else if (index == 4) cornerRadius = QStringLiteral("border-bottom-left-radius:13px;");
        else if (index == 5) cornerRadius = QStringLiteral("border-bottom-right-radius:13px;");
        tile->setStyleSheet(QStringLiteral(
            "QPushButton { background:transparent; border:1px solid transparent; outline:none; padding:0;%1 %3 }"
            "QPushButton:hover:enabled { background:%2; }"
            "QPushButton:pressed:enabled { background:%4; }"
            "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:%5; }"
            "QPushButton:disabled { background:rgba(146,166,181,12); }")
            .arg(edges, hoverBg, cornerRadius, pressedBg,
                 dark ? QStringLiteral("#8fc0f5") : AppTheme::AccentStrong.name()));
        tile->setProperty("menuDirectAction", tiles[index].first == ExtractImg ||
                                              tiles[index].first == ContactAuthor);
        tileGrid->addWidget(tile, index / 2, index % 2);
        buttons.append(tile);
        connect(tile, &QPushButton::clicked, this, &MenuWidget::onButtonClicked);
    }
    layout->addWidget(toolGroup);
    layout->addStretch(1);
    layout->addSpacing(8);

    // 底部：收起（buttons[Minimize]）与退出（buttons[Exit]）共用一段式描边底栏。
    auto *footer = new QFrame(page);
    footer->setObjectName("panelFooter");
    footer->setFixedHeight(36);
    footer->setStyleSheet(dark
        ? QStringLiteral("QFrame#panelFooter { background:rgba(255,255,255,12);"
                         " border:1px solid rgba(146,166,181,56); border-radius:11px; }")
        : QStringLiteral("QFrame#panelFooter { background:rgba(255,255,255,128);"
                         " border:1px solid rgba(117,149,171,56); border-radius:11px; }"));
    auto *footerRow = new QHBoxLayout(footer);
    footerRow->setContentsMargins(1, 1, 1, 1);
    footerRow->setSpacing(0);
    const struct { MenuAction action; const char *label; const char *icon; } footerEntries[] = {
        {Minimize, "收起", "panel-right-close"}, {Exit, "退出", "power"}};
    QPushButton *footerButtons[2] = {nullptr, nullptr};
    for (int index = 0; index < 2; ++index) {
        const auto &entry = footerEntries[index];
        auto *button = new QPushButton(QString::fromUtf8(entry.label), footer);
        UIHelper::enableKeyboardFocusOutline(button);
        button->setObjectName(QString("menuAction%1").arg(int(entry.action)));
        button->setFixedHeight(34);
        button->setIcon(UIHelper::menuIcon(QString::fromLatin1(entry.icon),
                                           QColor(dark ? "#93a7b6" : "#607687"),
                                           devicePixelRatioF()));
        button->setIconSize(QSize(14, 14));
        button->setCursor(Qt::PointingHandCursor);
        button->setAccessibleName(QString::fromUtf8(entry.label));
        const QString sideRadius = index == 0
            ? QStringLiteral("border-top-left-radius:10px; border-bottom-left-radius:10px;")
            : QStringLiteral("border-left:1px solid rgba(117,149,171,41);"
                             " border-top-right-radius:10px; border-bottom-right-radius:10px;");
        button->setStyleSheet(QStringLiteral(
            "QPushButton { background:transparent; border:1px solid transparent; outline:none; color:%1;"
            " font-size:11.5px; padding:0 6px; %2 }"
            "QPushButton:hover:enabled { background:%3; color:%4; }"
            "QPushButton:pressed:enabled { background:%5; }"
            "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:%4; }"
            "QPushButton:disabled { color:#8fa0ae; }")
            .arg(dark ? "#93a7b6" : "#607687", sideRadius,
                 dark ? QStringLiteral("rgba(63,140,242,22)") : AppTheme::qssRgba(AppTheme::Accent, 15),
                 dark ? QStringLiteral("#8fc0f5") : AppTheme::AccentStrong.name(),
                 dark ? QStringLiteral("rgba(63,140,242,38)") : AppTheme::qssRgba(AppTheme::Accent, 26)));
        footerRow->addWidget(button);
        connect(button, &QPushButton::clicked, this, &MenuWidget::onButtonClicked);
        footerButtons[index] = button;
    }
    // 视觉顺序为「收起、退出」，buttons 向量下标必须与 MenuAction 枚举一致
    // （Exit=7、Minimize=8），故按枚举顺序补入向量。
    buttons.append(footerButtons[1]);
    buttons.append(footerButtons[0]);
    layout->addWidget(footer);

    // 目标设备浮层与切换提示：浮层不参与布局，覆盖在设备行下方。
    devicePicker = new DevicePicker(page);
    devicePicker->hide();
    connect(devicePicker, &DevicePicker::deviceSelected, this, [this](const QString &serial) {
        closeDevicePicker();
        updateDeviceRow();
        QString name = targetDisplayName();
        if (name.isEmpty()) name = serial;
        showDeviceToast(QStringLiteral("已切换：%1").arg(name));
    });
    connect(devicePicker, &DevicePicker::closeRequested, this, &MenuWidget::closeDevicePicker);
    connect(devicePicker, &DevicePicker::refreshRequested, this, [this] {
        devicePicker->setScanning(true);
        devicePicker->showHint(QStringLiteral("正在扫描已连接的设备…"));
        DeviceManager::instance()->refreshDevices();
        QTimer::singleShot(900, this, [this] {
            if (!devicePicker) return;
            devicePicker->setScanning(false);
            devicePicker->showHint(QStringLiteral("刚刚刷新 · %1 台设备在线")
                                   .arg(devicePicker->onlineCount()));
        });
    });

    deviceToast = new QLabel(page);
    deviceToast->setObjectName("deviceTargetToast");
    deviceToast->setAlignment(Qt::AlignCenter);
    deviceToast->setFixedHeight(28);
    deviceToast->setTextFormat(Qt::RichText);
    deviceToast->setStyleSheet(QString(
        "QLabel#deviceTargetToast { background:rgba(28,48,64,242); color:#FFFFFF;"
        " border-radius:10px; padding:0 12px; font-size:10px; }"));
    deviceToast->hide();
    deviceToastTimer = new QTimer(this);
    deviceToastTimer->setSingleShot(true);
    deviceToastTimer->setInterval(1900);
    connect(deviceToastTimer, &QTimer::timeout, deviceToast, &QWidget::hide);
    return page;
}
