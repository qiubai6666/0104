#include "devicecheckwindow.h"
#include "../app/apptheme.h"
#include "elidedlabel.h"
#include "widgets/device-check-widgets.h"
#include <QScrollBar>
#include <QStackedWidget>

using namespace DeviceCheckUi;

void DeviceCheckWindow::setupUI()
{
    if (isWindow()) {
        UIHelper::applyFloatingSurface(this);
        setFixedSize(UIHelper::DrawerWidth, 406);
    }
    setFont(uiFont(12));
    mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(14, 7, 14, 10);

    buildDeviceCard(this);
    mainLayout->addWidget(deviceCard);
    mainLayout->addSpacing(10);
    buildRebootSection(this);
    mainLayout->addSpacing(10);
    buildFlashSection(this);
    mainLayout->addStretch(1);
    buildBottomSlot(this);

    buildRebootPopup();
    for (auto *button : findChildren<QPushButton *>())
        UIHelper::enableKeyboardFocusOutline(button);
}

void DeviceCheckWindow::buildDeviceCard(QWidget *parent)
{
    auto *card = new DeviceCard(parent);
    card->setObjectName(QStringLiteral("deviceCard"));
    card->setFixedHeight(138);
    card->setAccessibleName(QStringLiteral("设备信息，双击查看详情"));
    card->onDoubleClick = [this]() { showDeviceDetails(); };
    deviceCard = card;

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(12, 10, 12, 10);
    cardLayout->setSpacing(0);

    auto *topRow = new QWidget(card);
    auto *topLayout = new QHBoxLayout(topRow);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(10);
    auto *pill = new ModePill(topRow);
    pill->setObjectName(QStringLiteral("deviceModePill"));
    modePillLabel = pill;
    topLayout->addWidget(pill, 0, Qt::AlignVCenter);
    topLayout->addStretch(1);
    detectionPauseButton = new QPushButton(topRow);
    detectionPauseButton->setObjectName(QStringLiteral("deviceDetectionPauseButton"));
    detectionPauseButton->setFlat(true);
    detectionPauseButton->setCursor(Qt::PointingHandCursor);
    detectionPauseButton->setFocusPolicy(Qt::StrongFocus);
    detectionPauseButton->setFont(uiFont(11, QFont::DemiBold));
    detectionPauseButton->setFixedHeight(28);
    detectionPauseButton->setStyleSheet(AppTheme::textButtonStyle());
    detectionPauseButton->setText(QStringLiteral("暂停检测"));
    detectionPauseButton->setAccessibleName(QStringLiteral("暂停设备检测"));
    detectionPauseButton->setToolTip(QStringLiteral("暂停后台设备检测，保留最后已知信息"));
    connect(detectionPauseButton, &QPushButton::clicked,
            this, &DeviceCheckWindow::onToggleDetectionPauseClicked);
    topLayout->addWidget(detectionPauseButton, 0, Qt::AlignVCenter);
    detailsButton = new InfoLinkButton(topRow);
    detailsButton->setObjectName(QStringLiteral("deviceDetailsButton"));
    detailsButton->setAccessibleName(QStringLiteral("查看全部设备信息"));
    detailsButton->setToolTip(QStringLiteral("查看完整设备信息"));
    connect(detailsButton, &QPushButton::clicked, this, &DeviceCheckWindow::showDeviceDetails);
    topLayout->addWidget(detailsButton, 0, Qt::AlignVCenter);
    cardLayout->addWidget(topRow);

    connectedState = new QWidget(card);
    auto *connectedLayout = new QVBoxLayout(connectedState);
    connectedLayout->setContentsMargins(0, 0, 0, 0);
    connectedLayout->setSpacing(0);
    connectedLayout->addSpacing(4);

    deviceNameLabel = new ElidedLabel(connectedState);
    deviceNameLabel->setObjectName(QStringLiteral("deviceName"));
    deviceNameLabel->setFont(uiFont(14, QFont::DemiBold));
    deviceNameLabel->setFixedHeight(19);
    setTextColor(deviceNameLabel, AppTheme::Ink);
    connectedLayout->addWidget(deviceNameLabel);
    connectedLayout->addSpacing(2);

    auto *serialRow = new QWidget(connectedState);
    serialRow->setFixedHeight(16);
    auto *serialLayout = new QHBoxLayout(serialRow);
    serialLayout->setContentsMargins(0, 0, 0, 0);
    serialLayout->setSpacing(5);
    auto *serial = new ElidedLabel(serialRow);
    serial->setObjectName(QStringLiteral("deviceSerial"));
    serial->setFont(monoFont(11));
    serial->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    serial->setMaximumWidth(150);
    setTextColor(serial, AppTheme::Subtle);
    deviceSerialLabel = serial;
    serialLayout->addWidget(serial, 0, Qt::AlignVCenter);
    auto *separator = new StatusDot(serialRow);
    separator->setFixedSize(2, 2);
    separator->setColor(AppTheme::withAlpha(AppTheme::Faint, 210));
    serialLayout->addWidget(separator, 0, Qt::AlignVCenter);
    auto *link = new ElidedLabel(serialRow);
    link->setObjectName(QStringLiteral("deviceLink"));
    link->setFont(uiFont(11));
    setTextColor(link, AppTheme::Subtle);
    deviceLinkLabel = link;
    serialLayout->addWidget(link, 1, Qt::AlignVCenter);
    connectedLayout->addWidget(serialRow);
    connectedLayout->addSpacing(5);

    auto *stats = new QWidget(connectedState);
    stats->setFixedHeight(40);
    auto *statsLayout = new QHBoxLayout(stats);
    statsLayout->setContentsMargins(0, 0, 0, 0);
    statsLayout->setSpacing(0);

    auto makeStat = [stats](const QString &title, bool mono, int leftPadding,
                            QLabel **valueOut, const QString &objectName) {
        auto *block = new QWidget(stats);
        auto *layout = new QVBoxLayout(block);
        layout->setContentsMargins(leftPadding, 0, 0, 0);
        layout->setSpacing(2);
        auto *label = new QLabel(title, block);
        label->setFont(uiFont(11, QFont::DemiBold));
        label->setFixedHeight(15);
        setTextColor(label, AppTheme::Subtle);
        layout->addWidget(label);
        auto *value = new ElidedLabel(block);
        value->setObjectName(objectName);
        value->setFont(mono ? monoFont(11, QFont::DemiBold) : uiFont(12, QFont::DemiBold));
        value->setFixedHeight(16);
        setTextColor(value, AppTheme::Ink);
        layout->addWidget(value);
        layout->addStretch(1);
        *valueOut = value;
        return block;
    };

    statsLayout->addWidget(makeStat(QStringLiteral("代号"), true, 0,
                                    &codenameValueLabel, QStringLiteral("deviceCodenameValue")), 1);
    auto *line1 = new Hairline(stats);
    line1->setFixedSize(1, 24);
    statsLayout->addWidget(line1, 0, Qt::AlignVCenter);
    statsLayout->addWidget(makeStat(QStringLiteral("活动分区"), false, 11,
                                    &slotValueLabel, QStringLiteral("deviceSlotValue")), 1);
    auto *line2 = new Hairline(stats);
    line2->setFixedSize(1, 24);
    statsLayout->addWidget(line2, 0, Qt::AlignVCenter);
    statsLayout->addWidget(makeStat(QStringLiteral("解锁状态"), false, 11,
                                    &unlockValueLabel, QStringLiteral("deviceUnlockValue")), 1);
    connectedLayout->addWidget(stats);
    cardLayout->addWidget(connectedState);

    emptyState = new QWidget(card);
    emptyState->setObjectName(QStringLiteral("deviceEmptyState"));
    auto *emptyLayout = new QHBoxLayout(emptyState);
    emptyLayout->setContentsMargins(0, 0, 0, 0);
    emptyLayout->setSpacing(12);
    emptyLayout->addWidget(new RadarWidget(emptyState), 0, Qt::AlignVCenter);
    auto *emptyCopy = new QWidget(emptyState);
    auto *copyLayout = new QVBoxLayout(emptyCopy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(3);
    auto *emptyTitle = new QLabel(QStringLiteral("未检测到设备"), emptyCopy);
    emptyTitle->setFont(uiFont(13, QFont::DemiBold));
    setTextColor(emptyTitle, AppTheme::Ink);
    auto *emptyDescription = new QLabel(
        QStringLiteral("连接手机并开启 USB 调试<br>接入后自动识别 ADB / Fastboot"), emptyCopy);
    emptyDescription->setTextFormat(Qt::RichText);
    emptyDescription->setFont(uiFont(10));
    setTextColor(emptyDescription, AppTheme::Subtle);
    copyLayout->addWidget(emptyTitle);
    copyLayout->addWidget(emptyDescription);
    emptyLayout->addWidget(emptyCopy, 1, Qt::AlignVCenter);
    emptyState->hide();
    cardLayout->addWidget(emptyState);
    cardLayout->addStretch(1);
}

void DeviceCheckWindow::buildRebootSection(QWidget *parent)
{
    auto *section = new QWidget(parent);
    section->setObjectName(QStringLiteral("deviceRebootSection"));
    section->setFixedHeight(74);
    auto *layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *head = new QWidget(section);
    head->setFixedHeight(28);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("重启"), head);
    title->setFont(uiFont(12, QFont::DemiBold));
    setTextColor(title, AppTheme::Ink);
    headLayout->addWidget(title);
    headLayout->addStretch(1);
    cmdButton = new QPushButton(QStringLiteral("打开 CMD"), head);
    cmdButton->setObjectName(QStringLiteral("deviceCmdButton"));
    cmdButton->setFont(uiFont(11, QFont::DemiBold));
    cmdButton->setIcon(toneIcon(QStringLiteral("terminal"), AppTheme::Subtle, cmdButton));
    cmdButton->setIconSize(QSize(11, 11));
    cmdButton->setFixedHeight(28);
    cmdButton->setFocusPolicy(Qt::StrongFocus);
    cmdButton->setCursor(Qt::PointingHandCursor);
    cmdButton->setStyleSheet(AppTheme::textButtonStyle());
    cmdButton->setToolTip(QStringLiteral("无设备时也可打开，手动执行 adb devices 检测。"));
    connect(cmdButton, &QPushButton::clicked, this, &DeviceCheckWindow::onOpenCmdClicked);
    headLayout->addWidget(cmdButton, 0, Qt::AlignVCenter);
    layout->addWidget(head);
    layout->addSpacing(6);

    auto *row = new QWidget(section);
    row->setFixedHeight(40);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto *select = new SelectButton(toneIcon(QStringLiteral("power"), AppTheme::Subtle, row), row);
    select->setObjectName(QStringLiteral("deviceRebootSelect"));
    select->setAccessibleName(QStringLiteral("重启目标：重启到系统"));
    rebootSelectButton = select;
    connect(select, &QPushButton::clicked, this, &DeviceCheckWindow::toggleRebootPopup);
    select->installEventFilter(this);
    rowLayout->addWidget(select, 1);

    executeButton = new QPushButton(QStringLiteral("执行重启"), row);
    executeButton->setObjectName(QStringLiteral("deviceRebootButton"));
    executeButton->setFixedSize(82, 40);
    executeButton->setCursor(Qt::PointingHandCursor);
    executeButton->setStyleSheet(AppTheme::primaryButtonStyle(true));
    executeButton->setFont(uiFont(12, QFont::DemiBold));
    connect(executeButton, &QPushButton::clicked, this, &DeviceCheckWindow::onRebootButtonClicked);
    rowLayout->addWidget(executeButton, 0);
    layout->addWidget(row);
    mainLayout->addWidget(section);
}

void DeviceCheckWindow::buildFlashSection(QWidget *parent)
{
    auto *section = new QWidget(parent);
    section->setObjectName(QStringLiteral("deviceFlashSection"));
    section->setFixedHeight(62);
    auto *layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *head = new QWidget(section);
    head->setFixedHeight(16);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("刷写分区"), head);
    title->setFont(uiFont(12, QFont::DemiBold));
    setTextColor(title, AppTheme::Ink);
    headLayout->addWidget(title);
    headLayout->addStretch(1);
    flashNoteLabel = new QLabel(QStringLiteral("选择镜像后刷入"), head);
    flashNoteLabel->setObjectName(QStringLiteral("deviceFlashNote"));
    flashNoteLabel->setFont(uiFont(11));
    setTextColor(flashNoteLabel, AppTheme::Subtle);
    headLayout->addWidget(flashNoteLabel, 0, Qt::AlignVCenter);
    layout->addWidget(head);
    layout->addSpacing(6);

    auto *row = new QWidget(section);
    row->setFixedHeight(40);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    bootButton = new QPushButton(QStringLiteral("刷入 Boot"), row);
    bootButton->setObjectName(QStringLiteral("deviceBootButton"));
    bootButton->setFixedHeight(40);
    bootButton->setCursor(Qt::PointingHandCursor);
    bootButton->setStyleSheet(AppTheme::outlineButtonStyle(true));
    bootButton->setFont(uiFont(12, QFont::DemiBold));
    bootButton->setIcon(toneIcon(QStringLiteral("file-down"), AppTheme::Subtle, bootButton));
    bootButton->setIconSize(QSize(13, 13));
    connect(bootButton, &QPushButton::clicked, this, &DeviceCheckWindow::onFlashBootClicked);
    rowLayout->addWidget(bootButton, 1);

    initBootButton = new QPushButton(QStringLiteral("刷入 Init_Boot"), row);
    initBootButton->setObjectName(QStringLiteral("deviceInitBootButton"));
    initBootButton->setFixedHeight(40);
    initBootButton->setCursor(Qt::PointingHandCursor);
    initBootButton->setStyleSheet(AppTheme::outlineButtonStyle(true));
    initBootButton->setFont(uiFont(12, QFont::DemiBold));
    initBootButton->setIcon(toneIcon(QStringLiteral("file-down"), AppTheme::Subtle, initBootButton));
    initBootButton->setIconSize(QSize(13, 13));
    connect(initBootButton, &QPushButton::clicked, this, &DeviceCheckWindow::onFlashInitBootClicked);
    rowLayout->addWidget(initBootButton, 1);
    layout->addWidget(row);
    mainLayout->addWidget(section);
}

void DeviceCheckWindow::buildBottomSlot(QWidget *parent)
{
    slotStack = new QStackedWidget(parent);
    slotStack->setObjectName(QStringLiteral("deviceSlotStack"));
    slotStack->setFixedHeight(56);
    slotStack->setFrameShape(QFrame::NoFrame);

    auto *dropPage = new DropSurface(slotStack);
    dropPage->setObjectName(QStringLiteral("deviceDropZone"));
    auto *dropLayout = new QHBoxLayout(dropPage);
    dropLayout->setContentsMargins(11, 0, 11, 0);
    dropLayout->setSpacing(10);
    auto *well = new WellWidget(dropPage);
    well->setIcon(toneIcon(QStringLiteral("file-down"), AppTheme::Accent, well));
    well->setTone(AppTheme::Accent);
    dropWell = well;
    dropLayout->addWidget(well, 0, Qt::AlignVCenter);
    auto *dropCopy = new QWidget(dropPage);
    auto *dropCopyLayout = new QVBoxLayout(dropCopy);
    dropCopyLayout->setContentsMargins(0, 0, 0, 0);
    dropCopyLayout->setSpacing(1);
    auto *dropTitle = new QLabel(dropCopy);
    dropTitle->setObjectName(QStringLiteral("deviceDropTitle"));
    dropTitle->setFont(uiFont(11, QFont::DemiBold));
    dropTitle->setTextFormat(Qt::RichText);
    setTextColor(dropTitle, AppTheme::Ink);
    dropTitleLabel = dropTitle;
    auto *dropSub = new QLabel(dropCopy);
    dropSub->setObjectName(QStringLiteral("deviceDropSub"));
    dropSub->setFont(uiFont(10));
    dropSub->setWordWrap(true);
    setTextColor(dropSub, AppTheme::Subtle);
    dropSubLabel = dropSub;
    dropCopyLayout->addWidget(dropTitle);
    dropCopyLayout->addWidget(dropSub);
    dropLayout->addWidget(dropCopy, 1, Qt::AlignVCenter);
    dropZonePage = dropPage;
    slotStack->addWidget(dropPage);

    auto *safety = new NoticePanel(AppTheme::Amber, slotStack);
    safety->setObjectName(QStringLiteral("deviceSafetyNote"));
    auto *safetyLayout = new QHBoxLayout(safety);
    safetyLayout->setContentsMargins(11, 0, 11, 0);
    safetyLayout->setSpacing(10);
    auto *safetyWell = new WellWidget(safety);
    safetyWell->setIcon(toneIcon(QStringLiteral("shield"), AppTheme::Amber, safetyWell));
    safetyWell->setTone(AppTheme::Amber);
    safetyLayout->addWidget(safetyWell, 0, Qt::AlignVCenter);
    auto *safetyCopy = new QWidget(safety);
    auto *safetyCopyLayout = new QVBoxLayout(safetyCopy);
    safetyCopyLayout->setContentsMargins(0, 0, 0, 0);
    safetyCopyLayout->setSpacing(1);
    auto *safetyTitle = new QLabel(QStringLiteral("刷写前请确认镜像与机型匹配"), safetyCopy);
    safetyTitle->setFont(uiFont(11, QFont::DemiBold));
    setTextColor(safetyTitle, AppTheme::AmberInk);
    auto *safetySub = new QLabel(QStringLiteral("Boot / Init_Boot 镜像错误可能导致无法开机"), safetyCopy);
    safetySub->setFont(uiFont(10));
    safetySub->setWordWrap(true);
    setTextColor(safetySub, AppTheme::Subtle);
    safetyCopyLayout->addWidget(safetyTitle);
    safetyCopyLayout->addWidget(safetySub);
    safetyLayout->addWidget(safetyCopy, 1, Qt::AlignVCenter);
    safetyPage = safety;
    slotStack->addWidget(safety);

    auto *transfer = new NoticePanel(AppTheme::Accent, slotStack);
    transfer->setObjectName(QStringLiteral("deviceTransferProgress"));
    auto *transferLayout = new QHBoxLayout(transfer);
    transferLayout->setContentsMargins(11, 0, 11, 0);
    transferLayout->setSpacing(10);
    auto *transferWell = new WellWidget(transfer);
    transferWell->setIcon(toneIcon(QStringLiteral("file-down"), AppTheme::Accent, transferWell));
    transferWell->setTone(AppTheme::Accent);
    transferLayout->addWidget(transferWell, 0, Qt::AlignVCenter);
    auto *transferCopy = new QWidget(transfer);
    auto *transferCopyLayout = new QVBoxLayout(transferCopy);
    transferCopyLayout->setContentsMargins(0, 0, 0, 0);
    transferCopyLayout->setSpacing(1);
    auto *transferTop = new QWidget(transferCopy);
    auto *transferTopLayout = new QHBoxLayout(transferTop);
    transferTopLayout->setContentsMargins(0, 0, 0, 0);
    transferTopLayout->setSpacing(10);
    transferCountLabel = new QLabel(transferTop);
    transferCountLabel->setObjectName(QStringLiteral("deviceTransferCount"));
    transferCountLabel->setFont(uiFont(10, QFont::DemiBold));
    setTextColor(transferCountLabel, AppTheme::Subtle);
    transferPercentLabel = new QLabel(transferTop);
    transferPercentLabel->setObjectName(QStringLiteral("deviceTransferPercent"));
    transferPercentLabel->setFont(monoFont(10));
    transferPercentLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    setTextColor(transferPercentLabel, AppTheme::AccentStrong);
    transferTopLayout->addWidget(transferCountLabel, 1);
    transferTopLayout->addWidget(transferPercentLabel, 0);
    transferCopyLayout->addWidget(transferTop);

    auto *transferName = new ElidedLabel(transferCopy);
    transferName->setObjectName(QStringLiteral("deviceTransferName"));
    transferName->setFont(uiFont(11, QFont::DemiBold));
    transferName->setFixedHeight(16);
    setTextColor(transferName, AppTheme::Ink);
    transferNameLabel = transferName;
    transferCopyLayout->addWidget(transferName);

    auto *transferTrack = new ProgressTrack(transferCopy);
    transferTrack->setObjectName(QStringLiteral("deviceTransferProgressTrack"));
    transferTrack->setFixedHeight(3);
    transferTrack->setTone(AppTheme::Accent);
    transferProgressTrack = transferTrack;
    transferCopyLayout->addWidget(transferTrack);
    transferLayout->addWidget(transferCopy, 1, Qt::AlignVCenter);
    transferPage = transfer;
    slotStack->addWidget(transfer);

    auto *operation = new NoticePanel(AppTheme::Amber, slotStack);
    operation->setObjectName(QStringLiteral("deviceOperationProgress"));
    auto *operationLayout = new QHBoxLayout(operation);
    operationLayout->setContentsMargins(11, 0, 11, 0);
    operationLayout->setSpacing(10);
    auto *operationWell = new WellWidget(operation);
    operationWell->setTone(AppTheme::Amber);
    operationWell->setSpinner(true);
    operationLayout->addWidget(operationWell, 0, Qt::AlignVCenter);
    auto *operationCopy = new QWidget(operation);
    auto *operationCopyLayout = new QVBoxLayout(operationCopy);
    operationCopyLayout->setContentsMargins(0, 0, 0, 0);
    operationCopyLayout->setSpacing(1);
    auto *operationTop = new QLabel(QStringLiteral("正在执行 · 请勿断开设备"), operationCopy);
    operationTop->setFont(uiFont(10, QFont::DemiBold));
    setTextColor(operationTop, AppTheme::AmberInk);
    operationCopyLayout->addWidget(operationTop);
    auto *operationName = new ElidedLabel(operationCopy);
    operationName->setObjectName(QStringLiteral("deviceOperationLabel"));
    operationName->setFont(uiFont(11, QFont::DemiBold));
    operationName->setFixedHeight(16);
    setTextColor(operationName, AppTheme::Ink);
    operationLabel = operationName;
    operationCopyLayout->addWidget(operationName);
    auto *operationTrack = new ProgressTrack(operationCopy);
    operationTrack->setObjectName(QStringLiteral("deviceOperationProgressTrack"));
    operationTrack->setFixedHeight(3);
    operationTrack->setTone(AppTheme::Amber);
    operationTrack->setIndeterminate(true);
    operationProgressTrack = operationTrack;
    operationCopyLayout->addWidget(operationTrack);
    operationLayout->addWidget(operationCopy, 1, Qt::AlignVCenter);
    operationPage = operation;
    slotStack->addWidget(operation);

    slotStack->setCurrentWidget(dropPage);
    mainLayout->addWidget(slotStack);
    mainLayout->addSpacing(7);

    auto *foot = new QWidget(parent);
    foot->setObjectName(QStringLiteral("deviceFoot"));
    foot->setFixedHeight(15);
    auto *footLayout = new QHBoxLayout(foot);
    footLayout->setContentsMargins(0, 0, 0, 0);
    footLayout->setSpacing(5);
    auto *dot = new StatusDot(foot);
    dot->setObjectName(QStringLiteral("deviceFootDot"));
    dot->setFixedSize(4, 4);
    dot->setColor(AppTheme::Green);
    footDot = dot;
    footLayout->addWidget(dot, 0, Qt::AlignVCenter);
    auto *text = new ElidedLabel(foot);
    text->setObjectName(QStringLiteral("deviceFootStatus"));
    text->setFont(uiFont(10));
    text->setFixedHeight(15);
    setTextColor(text, AppTheme::Subtle);
    footLabel = text;
    footLayout->addWidget(text, 1, Qt::AlignVCenter);
    mainLayout->addWidget(foot);
}

void DeviceCheckWindow::buildRebootPopup()
{
    rebootTargets << QStringLiteral("重启到系统")
                  << QStringLiteral("重启到 Fastboot")
                  << QStringLiteral("重启到 Fastbootd")
                  << QStringLiteral("重启到 EDL");
    const QStringList icons{QStringLiteral("home"), QStringLiteral("zap"),
                            QStringLiteral("blocks"), QStringLiteral("hard-drive")};
    auto *popup = new PopupSurface(this);
    popup->setObjectName(QStringLiteral("deviceRebootMenu"));
    popup->hide();
    auto *layout = new QVBoxLayout(popup);
    layout->setContentsMargins(5, 5, 5, 5);
    layout->setSpacing(0);
    const QIcon check = toneIcon(QStringLiteral("check"), AppTheme::Accent, popup);
    for (int index = 0; index < rebootTargets.size(); ++index) {
        auto *option = new RebootOptionButton(rebootTargets.at(index),
            toneIcon(icons.at(index), AppTheme::Subtle, popup), check, popup);
        option->setObjectName(QStringLiteral("deviceRebootOption%1").arg(index));
        option->setAccessibleName(rebootTargets.at(index));
        connect(option, &QPushButton::clicked, this, [this, index]() {
            setRebootTarget(index);
            closeRebootPopup(true);
        });
        layout->addWidget(option);
        rebootOptionButtons.append(option);
    }
    popup->setFixedHeight(5 * 2 + 31 * rebootTargets.size());
    rebootPopup = popup;
    setRebootTarget(0, false);
}

void DeviceCheckWindow::buildDetailsSheet()
{
    auto *overlay = new DetailsOverlay(this);
    overlay->setObjectName(QStringLiteral("deviceDetailsSheet"));
    overlay->hide();
    detailsSheet = overlay;

    auto *panel = new QWidget(overlay);
    panel->setObjectName(QStringLiteral("deviceDetailsPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setStyleSheet(QStringLiteral(
        "QWidget#deviceDetailsPanel {"
        " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #fdfeff,stop:1 #f7fbfd);"
        " border-top:1px solid rgba(255,255,255,217);"
        " border-top-left-radius:20px; border-top-right-radius:20px;"
        " border-bottom-left-radius:24px; border-bottom-right-radius:24px; }"));
    detailsPanel = panel;

    auto *overlayLayout = new QVBoxLayout(overlay);
    overlayLayout->setContentsMargins(0, 0, 0, 0);
    overlayLayout->setSpacing(0);
    overlayLayout->addWidget(panel, 0, Qt::AlignBottom);

    auto *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(0);

    auto *gripRow = new QWidget(panel);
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
    panelLayout->addWidget(gripRow);

    auto *head = new QWidget(panel);
    head->setFixedHeight(50);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(16, 6, 12, 9);
    headLayout->setSpacing(12);
    auto *titleCopy = new QWidget(head);
    auto *titleLayout = new QVBoxLayout(titleCopy);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(2);
    auto *title = new QLabel(QStringLiteral("设备详情"), titleCopy);
    title->setFont(uiFont(14, QFont::DemiBold));
    title->setFixedHeight(18);
    setTextColor(title, AppTheme::Ink);
    detailsSubLabel = new ElidedLabel(titleCopy);
    detailsSubLabel->setObjectName(QStringLiteral("deviceDetailsSubtitle"));
    detailsSubLabel->setFont(monoFont(11));
    detailsSubLabel->setFixedHeight(15);
    setTextColor(detailsSubLabel, AppTheme::Subtle);
    titleLayout->addWidget(title);
    titleLayout->addWidget(detailsSubLabel);
    headLayout->addWidget(titleCopy, 1);

    detailsCloseButton = new QPushButton(head);
    UIHelper::enableKeyboardFocusOutline(detailsCloseButton);
    detailsCloseButton->setObjectName(QStringLiteral("deviceDetailsClose"));
    detailsCloseButton->setAccessibleName(QStringLiteral("关闭设备详情"));
    detailsCloseButton->setFixedSize(28, 28);
    detailsCloseButton->setCursor(Qt::PointingHandCursor);
    detailsCloseButton->setStyleSheet(AppTheme::sheetCloseStyle());
    detailsCloseButton->setIcon(toneIcon(QStringLiteral("x"), AppTheme::Subtle, detailsCloseButton));
    detailsCloseButton->setIconSize(QSize(12, 12));
    connect(detailsCloseButton, &QPushButton::clicked, this, [this]() { closeDeviceDetails(); });
    headLayout->addWidget(detailsCloseButton, 0, Qt::AlignTop);
    panelLayout->addWidget(head);

    auto *body = new FadeScrollArea(panel);
    body->setObjectName(QStringLiteral("deviceDetailsBody"));
    body->setWidgetResizable(true);
    body->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    body->setFocusPolicy(Qt::StrongFocus);
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("deviceDetailsContent"));
    content->setAttribute(Qt::WA_TranslucentBackground);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(16, 2, 16, 18);
    contentLayout->setSpacing(0);

    auto addGroupHeader = [content, contentLayout](const QString &text, bool first) {
        contentLayout->addSpacing(first ? 7 : 12);
        auto *row = new QWidget(content);
        row->setFixedHeight(16);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        auto *dot = new QLabel(row);
        dot->setFixedSize(3, 3);
        dot->setAttribute(Qt::WA_StyledBackground, true);
        dot->setStyleSheet(AppTheme::style(QStringLiteral("background:${accent:140}; border-radius:1px;")));
        layout->addWidget(dot, 0, Qt::AlignVCenter);
        auto *label = new QLabel(text, row);
        QFont font = uiFont(11, QFont::DemiBold);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.85);
        label->setFont(font);
        setTextColor(label, AppTheme::Subtle);
        layout->addWidget(label, 0, Qt::AlignVCenter);
        layout->addStretch(1);
        contentLayout->addWidget(row);
        contentLayout->addSpacing(4);
    };

    auto addDetailRow = [this, content, contentLayout](const QString &field, bool mono) {
        auto *row = new QWidget(content);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 4, 0, 4);
        layout->setSpacing(10);
        auto *label = new QLabel(field, row);
        label->setFont(uiFont(11));
        label->setFixedWidth(78);
        label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        setTextColor(label, AppTheme::Subtle);
        layout->addWidget(label, 0, Qt::AlignTop);
        auto *value = new QLabel(QStringLiteral("未知"), row);
        value->setProperty("field", field);
        value->setFont(mono ? monoFont(11) : uiFont(11));
        value->setWordWrap(true);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        value->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        value->setMinimumHeight(15);
        QPalette palette = value->palette();
        palette.setColor(QPalette::WindowText, AppTheme::Ink);
        palette.setColor(QPalette::Text, AppTheme::Ink);
        palette.setColor(QPalette::Highlight, QColor("#b8d8e5"));
        palette.setColor(QPalette::HighlightedText, AppTheme::Ink);
        value->setPalette(palette);
        value->setCursor(Qt::IBeamCursor);
        layout->addWidget(value, 1, Qt::AlignTop);
        contentLayout->addWidget(row);
        detailsValueLabels.insert(field, value);
    };

    addGroupHeader(QStringLiteral("基本信息"), true);
    addDetailRow(QStringLiteral("设备序列号"), true);
    addDetailRow(QStringLiteral("设备名称"), false);
    addDetailRow(QStringLiteral("设备代号"), true);
    addDetailRow(QStringLiteral("安卓版本"), false);
    addGroupHeader(QStringLiteral("系统"), false);
    addDetailRow(QStringLiteral("版本信息"), true);
    addDetailRow(QStringLiteral("构建日期"), true);
    addDetailRow(QStringLiteral("内核版本"), true);
    addDetailRow(QStringLiteral("SELinux"), false);
    addGroupHeader(QStringLiteral("启动与硬件"), false);
    addDetailRow(QStringLiteral("解锁状态"), false);
    addDetailRow(QStringLiteral("A/B 分区"), false);
    addDetailRow(QStringLiteral("CPU 代号"), true);
    addDetailRow(QStringLiteral("操作系统"), false);
    contentLayout->addStretch(1);

    body->setWidget(content);
    body->viewport()->setAutoFillBackground(false);
    detailsScrollArea = body;
    panelLayout->addWidget(body, 1);
    connect(body->verticalScrollBar(), &QScrollBar::valueChanged,
            this, [this](int) { updateDetailsScrollHint(); });
    connect(body->verticalScrollBar(), &QScrollBar::rangeChanged,
            this, [this](int, int) { updateDetailsScrollHint(); });

    auto *foot = new QWidget(panel);
    foot->setFixedHeight(42);
    auto *footLayout = new QVBoxLayout(foot);
    footLayout->setContentsMargins(16, 3, 16, 3);
    footLayout->setSpacing(2);
    auto *liveRow = new QWidget(foot);
    auto *liveLayout = new QHBoxLayout(liveRow);
    liveLayout->setContentsMargins(0, 0, 0, 0);
    liveLayout->setSpacing(6);
    auto *live = new StatusDot(liveRow);
    live->setFixedSize(4, 4);
    live->setColor(AppTheme::Green);
    liveLayout->addWidget(live, 0, Qt::AlignVCenter);
    auto *liveText = new QLabel(QStringLiteral("随设备状态自动刷新"), liveRow);
    liveText->setFont(uiFont(10));
    setTextColor(liveText, AppTheme::Subtle);
    liveLayout->addWidget(liveText, 1, Qt::AlignVCenter);
    footLayout->addWidget(liveRow);
    auto *hint = new QLabel(QStringLiteral("全部信息可见 · 可选中复制"), foot);
    hint->setObjectName(QStringLiteral("deviceDetailsScrollHint"));
    hint->setFont(uiFont(10));
    setTextColor(hint, AppTheme::Subtle);
    hint->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    detailsScrollHint = hint;
    footLayout->addWidget(hint, 0, Qt::AlignVCenter);
    panelLayout->addWidget(foot);

    overlay->setPanel(panel);
    static_cast<DetailsOverlay *>(overlay)->outsideClick = [this]() { closeDeviceDetails(); };
    detailsPanel->setFixedHeight(378);
    overlay->setGeometry(rect());
    static_cast<DetailsOverlay *>(overlay)->setRoundedTop(isWindow());
}
