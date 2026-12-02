#include "menuwidget.h"
#include "../app/app-logging.h"
#include "img-extraction-service.h"
#include "application-shutdown.h"
#include "deviceoperationlease.h"
#include "devicepicker.h"
#include "elidedlabel.h"
#include "configwindow.h"
#include "devicecheckwindow.h"
#include "screencastcontroller.h"
#include "screencastnavbar.h"
#include "payloadwindow.h"
#include "repairwindow.h"
#include "openlistservice.h"
#include "processmanager.h"
#include "resourceextractor.h"
#include "devicemanager.h"
#include "uihelper.h"
#include "../app/apptheme.h"
#include "scaled-window-content.h"
#include "page-transition.h"
#include "wirelesscastwindow.h"
#include "version.h"

#include <QApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QGridLayout>
#include <QKeyEvent>
#include <QList>
#include <QMovie>
#include <QMouseEvent>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QScreen>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QCloseEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QIcon>
#include <QLabel>
#include <QEvent>
#include <QDialog>
#include <QDropEvent>
#include <QMimeData>
#include <QPointer>
#include <QDynamicPropertyChangeEvent>
#include <QPropertyAnimation>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <algorithm>
#include <functional>

#include "widgets/menu-widgets.h"

using namespace MenuUi;

namespace {
bool menuAnimationsEnabled()
{
#ifdef Q_OS_WIN
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) return enabled;
#endif
    return true;
}
}

MenuWidget::MenuWidget(QWidget *parent)
    : QWidget(parent)
    , screenCastController(new ScreenCastController(this))
    , screenCastSpinnerTimer(new QTimer(this))
    , repairWindow(nullptr)
    , payloadWindow(nullptr)
    , deviceCheckWindow(nullptr)
    , configWindow(nullptr)
    , openListService(nullptr)
    , imgExtractionService(new ImgExtractionService(this))
{
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowTitle(APP_NAME);
    ApplicationShutdown::instance()->registerWindow(this, [this] {
        return (repairWindow && repairWindow->hasActiveOugaTask())
            || (deviceCheckWindow && deviceCheckWindow->isOperationInProgress());
    }, [this] {
        if (wirelessCastWindow) wirelessCastWindow->prepareForApplicationShutdown();
        screenCastController->stop();
    });
    connect(imgExtractionService, &ImgExtractionService::pulling, this, [this] {
        buttons[ExtractImg]->setToolTip(QStringLiteral("提取中..."));
    });
    connect(imgExtractionService, &ImgExtractionService::finished, this,
        [this](const QString &error, const QString &outputDirectory) {
            DeviceOperationLease::release(this);
            buttons[ExtractImg]->setEnabled(true);
            buttons[ExtractImg]->setToolTip(QStringLiteral("提取IMG"));
            if (!error.isEmpty())
                UIHelper::showCenteredMessageBox(QMessageBox::Warning, "提取失败", error, this);
            if (!outputDirectory.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(outputDirectory));
        });

    setupUI();
    pageWarmupTimer.setParent(this);
    pageWarmupTimer.setObjectName(QStringLiteral("menuPageWarmupTimer"));
    pageWarmupTimer.setSingleShot(true);
    connect(&pageWarmupTimer, &QTimer::timeout, this, &MenuWidget::warmNextPage);
    lastMenuInput.start();
    // Scope the application filter to our submenus, including their controls
    // and lazily-created tool windows. Unrelated windows keep their own drops.
    qApp->installEventFilter(this);
    updatePosition();
    // 主菜单持续检测 ADB/Fastboot 连接，详细 Fastboot 查询由功能窗口按需申请。
    m_monitoring = DeviceManager::instance()->acquireMonitoring(DeviceManager::MonitoringMode::Connection);

    // 启动预热：后台预下载配置文件，首次打开配置窗口无需等待网络。
    QTimer::singleShot(500, this, [] { ConfigWindow::preloadConfigFile(); });

    // OpenList 复用同一服务：启动后预加载列表，首次打开窗口直接显示快照。
    openListService = new OpenListService(this, nullptr, QString(), OpenList::defaultListingCacheFile());
    QTimer::singleShot(800, this, [this] {
        if (openListService) openListService->preload();
    });
}

MenuWidget::~MenuWidget()
{
    delete imgExtractionService;
    DeviceOperationLease::release(this);
    qApp->removeEventFilter(this);
    screenCastSpinnerTimer->stop();
    delete screenCastController;
    m_monitoring.reset();
    const QList<QWidget *> windows = {ball, repairWindow, payloadWindow, deviceCheckWindow,
                                      configWindow, screenCastNavBar};
    for (QWidget *window : windows) {
        if (window) {
            window->hide();
            window->deleteLater();
        }
    }

}

void MenuWidget::showSubmenu(MenuAction action, QWidget *window)
{
    if (window->isWindow()) {
        // 独立窗口（回归测试替身或旧用法）保持抽屉显隐路径。
        toggleSubmenu(action, window);
        return;
    }
    // 面板内嵌页：同页再点返回主页。
    if (pages->currentWidget() == window && isVisible()) {
        showHome();
        return;
    }
    const QPixmap outgoing = pageTransition && isVisible() && menuAnimationsEnabled()
        ? pageTransition->capture() : QPixmap();
    closeDevicePicker();
    pages->setCurrentWidget(window);
    pageTitle->setText(pageTitles.value(window));
    header->setVisible(true);
    if (!isVisible()) {
        positionPanel();
        show();
        raise();
        activateWindow();
    }
    if (contentView->content()->layout()) contentView->content()->layout()->activate();
    if (pageTransition) pageTransition->start(outgoing);
    Q_UNUSED(action);
    updateMenuSelection();
}

void MenuWidget::toggleSubmenu(MenuAction action, QWidget *window)
{
    const bool wasVisible = window->isVisible() && !window->isMinimized();
    const QList<QWidget *> windows = {repairWindow, payloadWindow, deviceCheckWindow, configWindow};
    for (QWidget *other : windows)
        if (other && other != window && other->isWindow()) other->hide();
    if (wasVisible) window->hide();
    else {
        UIHelper::positionDrawer(window, geometry());
        window->showNormal();
        window->raise();
        window->activateWindow();
    }
    Q_UNUSED(action);
    updateMenuSelection();
}

void MenuWidget::showHome(bool animate)
{
    QWidget *previousPage = pages->currentWidget();
    const bool changed = previousPage != homePage;
    // Returning from device detection should not repaint its entire control tree for a snapshot.
    const QPixmap outgoing = animate && changed && previousPage != deviceCheckWindow
        && pageTransition && isVisible() && menuAnimationsEnabled()
        ? pageTransition->capture() : QPixmap();
    closeDevicePicker();
    pages->setCurrentWidget(homePage);
    header->setVisible(false);
    if (contentView->content()->layout()) contentView->content()->layout()->activate();
    if (pageTransition && changed) pageTransition->start(outgoing, true);
    if (isVisible()) pageWarmupTimer.start(900);
    updateMenuSelection();
}

void MenuWidget::collapsePanel()
{
    showHome(false);
    hide();
}

void MenuWidget::warmNextPage()
{
    if (!isVisible() || isMinimized() || pages->currentWidget() != homePage ||
        ApplicationShutdown::instance()->inProgress()) return;
    if (DeviceOperationLease::owner() || screenCastController->state() != ScreenCastController::Idle) {
        pageWarmupTimer.start(900);
        return;
    }
    const qint64 idle = lastMenuInput.elapsed();
    if (idle < 900) {
        pageWarmupTimer.start(int(900 - idle));
        return;
    }
    // Warm one commonly used, local-only page per idle turn. Hidden device
    // pages acquire their full monitoring lease only when actually shown.
    QWidget *page = !deviceCheckWindow ? static_cast<QWidget *>(ensureDeviceCheckWindow())
                    : !payloadWindow ? static_cast<QWidget *>(ensurePayloadWindow()) : nullptr;
    if (!page) return;
    page->ensurePolished();
    page->resize(pages->size());
    if (page->layout()) page->layout()->activate();
    if (!deviceCheckWindow || !payloadWindow) pageWarmupTimer.start(900);
}

void MenuWidget::togglePanel()
{
    if (isVisible()) {
        collapsePanel();
        return;
    }
    positionPanel();
    show();
    raise();
    activateWindow();
}

RepairWindow *MenuWidget::ensureRepairWindow()
{
    if (!repairWindow) {
        repairWindow = new RepairWindow(pages, openListService);
        applyPanelLabelStyle(repairWindow, panelIsDark());
        pages->addWidget(repairWindow);
        pageTitles.insert(repairWindow, QStringLiteral("秋白工作室"));
    }
    return repairWindow;
}

PayloadWindow *MenuWidget::ensurePayloadWindow()
{
    if (!payloadWindow) {
        payloadWindow = new PayloadWindow(pages);
        applyPanelLabelStyle(payloadWindow, panelIsDark());
        pages->addWidget(payloadWindow);
        pageTitles.insert(payloadWindow, QStringLiteral("Payload 分区提取"));
        connect(payloadWindow, &QDialog::finished, this, [this](int) { showHome(); });
    }
    return payloadWindow;
}

DeviceCheckWindow *MenuWidget::ensureDeviceCheckWindow()
{
    if (!deviceCheckWindow) {
        deviceCheckWindow = new DeviceCheckWindow(pages);
        applyPanelLabelStyle(deviceCheckWindow, panelIsDark());
        pages->addWidget(deviceCheckWindow);
        pageTitles.insert(deviceCheckWindow, QStringLiteral("设备检测"));
        deviceCheckWindow->setAcceptDrops(true);
    }
    return deviceCheckWindow;
}

ConfigWindow *MenuWidget::ensureConfigWindow()
{
    if (!configWindow) {
        configWindow = new ConfigWindow(pages);
        applyPanelLabelStyle(configWindow, panelIsDark());
        pages->addWidget(configWindow);
        pageTitles.insert(configWindow, QStringLiteral("配置与工具"));
    }
    return configWindow;
}

WirelessCastWindow *MenuWidget::ensureWirelessCastWindow()
{
    if (!wirelessCastWindow) {
        wirelessCastWindow = new WirelessCastWindow(pages, screenCastController);
        pages->addWidget(wirelessCastWindow);
        pageTitles.insert(wirelessCastWindow, QStringLiteral("无线投屏"));
    }
    return wirelessCastWindow;
}

void MenuWidget::openWirelessCast()
{
    if (screenCastController->state() != ScreenCastController::Idle &&
        !screenCastController->isWireless()) {
        showDeviceToast(QStringLiteral("请先停止当前投屏"), true);
        return;
    }
    showSubmenu(WirelessCast, ensureWirelessCastWindow());
}

void MenuWidget::updateMenuSelection()
{
    const QList<QPair<MenuAction, QWidget *>> windows = {
        {RepairTools, repairWindow}, {Payload, payloadWindow},
        {DeviceCheck, deviceCheckWindow}, {Configuration, configWindow}};
    for (const auto &entry : windows) {
        bool selected = false;
        if (entry.second) {
            if (entry.second->isWindow())
                selected = entry.second->isVisible() && !entry.second->isMinimized();
            else
                selected = isVisible() && pages->currentWidget() == entry.second;
        }
        auto *button = buttons[entry.first];
        button->setProperty("menuSelected", selected);
    }
}

QWidget *MenuWidget::fileDropSurface(QWidget *widget)
{
    // Message boxes and file pickers keep their own interaction semantics.
    if (!widget) return nullptr;
    if (qobject_cast<QDialog *>(widget->window())) return nullptr;
    if (deviceCheckWindow &&
        (widget == deviceCheckWindow || deviceCheckWindow->isAncestorOf(widget)))
        return deviceCheckWindow;
    return nullptr;
}

bool MenuWidget::canAcceptFileTransfer() const
{
    return deviceCheckWindow && deviceCheckWindow->canAcceptFileTransfer();
}

bool MenuWidget::handleFileDrop(QWidget *surface, QEvent *event)
{
    auto *drop = static_cast<QDropEvent *>(event);
    const QStringList files = DeviceCheckWindow::droppedFiles(drop->mimeData());
    if (files.isEmpty()) {
        const auto *mime = drop->mimeData();
        if (!mime || !mime->hasUrls()) return false;
        drop->ignore();
        return true;
    }
    if (!drop->possibleActions().testFlag(Qt::CopyAction) || !canAcceptFileTransfer()) {
        drop->ignore();
        return true;
    }
    if (event->type() == QEvent::Drop) {
        if (!deviceCheckWindow->transferFiles(files, surface)) {
            drop->ignore();
            return true;
        }
    }
    // Always copy, including when Explorer proposes MoveAction.
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
    return true;
}

bool MenuWidget::eventFilter(QObject *watched, QEvent *event)
{
    const auto type = event->type();
    if (isVisible() && (type == QEvent::MouseMove || type == QEvent::MouseButtonPress ||
        type == QEvent::KeyPress || type == QEvent::Wheel || type == QEvent::TouchBegin)) {
        lastMenuInput.restart();
        if ((!deviceCheckWindow || !payloadWindow) && !pageWarmupTimer.isActive())
            pageWarmupTimer.start(900);
    }
    if ((type == QEvent::PaletteChange || type == QEvent::ApplicationPaletteChange ||
         type == QEvent::StyleChange || type == QEvent::DevicePixelRatioChange) &&
        (watched == this || (contentView && watched == contentView->content()))) {
        deviceChromeRatio = castIconRatio = 0;
        if (pageTransition) pageTransition->stop();
        scheduleDeviceRowUpdate();
    }
    if (type == QEvent::DynamicPropertyChange) {
        const QByteArray name = static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName();
        // Qt 的内部样式属性和业务元数据不能触发再次 polish。
        if (name != "state" && name != "menuSelected")
            return QWidget::eventFilter(watched, event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && isAncestorOf(widget)) {
            if (name == "state" && widget->objectName() == "statusPill") {
                widget->style()->unpolish(widget);
                widget->style()->polish(widget);
                widget->update();
            } else if (name == "menuSelected") {
                // 选中态由按钮绘制，不需要重算样式表及字体。
                widget->update();
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    if (type == QEvent::MouseButtonPress) {
        // 面板可见时，点击面板与悬浮球之外的区域收起面板。
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && isVisible()) {
            // 选择器展开时，面板内其他位置的点击先收起浮层，不吞掉本次点击。
            // The viewport receives the native press before the proxy forwards
            // it to a content widget. Wait for that mapped event before closing.
            if (devicePicker && devicePicker->isVisible() && widget != contentView &&
                widget != contentView->viewport()) {
                const bool insidePicker = widget == devicePicker || devicePicker->isAncestorOf(widget);
                const bool insideRow = widget == deviceRowButton || deviceRowButton->isAncestorOf(widget);
                if (!insidePicker && !insideRow && isAncestorOf(widget)) closeDevicePicker();
            }
            const bool insidePanel = widget == this || isAncestorOf(widget);
            const bool insideBall = ball && (widget == ball || ball->isAncestorOf(widget));
            // 下拉列表、对话框等独立顶层窗口不在 isAncestorOf 判定链内，
            // 其宿主控件属于面板/悬浮球时视为内部点击，不收起面板。
            bool insideOwnedWindow = false;
            if (!insidePanel && !insideBall && widget->window() != widget) {
                for (const QWidget *owner = widget->window()->parentWidget();
                     owner; owner = owner->parentWidget()) {
                    if (owner == this || (ball && owner == ball) ||
                        isAncestorOf(owner) || (ball && ball->isAncestorOf(owner))) {
                        insideOwnedWindow = true;
                        break;
                    }
                }
            }
            if (!insidePanel && !insideBall && !insideOwnedWindow) collapsePanel();
        }
        return QWidget::eventFilter(watched, event);
    }
    if (type == QEvent::KeyPress) {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && isVisible() && (widget->window() == this ||
            widget->window() == contentView->content()) &&
            static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
            if (wirelessCastWindow && pages->currentWidget() == wirelessCastWindow &&
                wirelessCastWindow->dismissOverlay())
                return true;
            if (deviceCheckWindow && deviceCheckWindow->isVisible() &&
                deviceCheckWindow->dismissOverlay())
                return true;
            if (devicePicker && devicePicker->isVisible()) closeDevicePicker();
            else collapsePanel();
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }
    // Do not walk widget ancestry for paint, timer or ordinary input events.
    if (type != QEvent::Show && type != QEvent::Hide && type != QEvent::WindowStateChange &&
        type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::DragLeave &&
        type != QEvent::Drop)
        return QWidget::eventFilter(watched, event);
    auto *widget = qobject_cast<QWidget *>(watched);
    if (type == QEvent::Show || type == QEvent::Hide || type == QEvent::WindowStateChange) {
        const QList<QWidget *> roots = {this, repairWindow, payloadWindow,
                                       deviceCheckWindow, configWindow};
        if (roots.contains(widget)) updateMenuSelection();
        if (type == QEvent::Hide && widget != homePage && pageTitles.contains(widget) &&
            pages->currentWidget() == widget && isVisible()) {
            // QStackedLayout hides the old page before updating currentWidget().
            // Wait for that transition to finish before handling an explicit hide.
            const QPointer<QWidget> page(widget);
            QTimer::singleShot(0, this, [this, page] {
                if (page && pages->currentWidget() == page && page->isHidden() && isVisible())
                    showHome();
            });
        }
    }
    QWidget *surface = fileDropSurface(widget);
    if (surface) {
        if (event->type() == QEvent::Show && widget == surface) {
            surface->setAcceptDrops(true);
            if (!surface->property("phoneFileDropTarget").toBool()) {
                surface->setProperty("phoneFileDropTarget", true);
                const QString hint = QStringLiteral("ADB 模式下拖入文件传到手机 /sdcard/（同名文件会覆盖）");
                surface->setToolTip(surface->toolTip().isEmpty() ? hint : surface->toolTip() + '\n' + hint);
            }
        }
        if (event->type() == QEvent::DragLeave) {
            if (deviceCheckWindow) deviceCheckWindow->setDropHighlight(false);
            return QWidget::eventFilter(watched, event);
        }
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove ||
            event->type() == QEvent::Drop) {
            const bool handled = handleFileDrop(surface, event);
            const auto *drop = static_cast<QDropEvent *>(event);
            const bool highlight = handled && event->type() != QEvent::Drop &&
                drop->isAccepted() && deviceCheckWindow->canAcceptFileTransfer();
            deviceCheckWindow->setDropHighlight(highlight);
            return handled;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void MenuWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && !isMinimized()) {
        updateMenuSelection();
        if (isVisible() && pages->currentWidget() == homePage && (!deviceCheckWindow || !payloadWindow))
            pageWarmupTimer.start(900);
    }
}

void MenuWidget::setVisible(bool visible)
{
    const bool reveal = visible && !isVisible();
    if (!visible) {
        pageWarmupTimer.stop();
        if (pageTransition) pageTransition->stop();
        if (panelReveal) panelReveal->stop();
        closeDevicePicker();
        if (deviceToast) deviceToast->hide();
        if (deviceToastTimer) deviceToastTimer->stop();
    }
    if (reveal && panelReveal && menuAnimationsEnabled()) setWindowOpacity(0.0);
    QWidget::setVisible(visible);
    if (reveal) {
        lastMenuInput.restart();
        pageWarmupTimer.start(900);
        if (panelReveal && menuAnimationsEnabled()) panelReveal->start();
        else setWindowOpacity(1.0);
    } else if (!visible) setWindowOpacity(1.0);
    updateMenuSelection();
}

void MenuWidget::updateScreenCastButton()
{
    auto *button = buttons[ScreenCast];
    const auto state = screenCastController->state();
    const bool loading = state == ScreenCastController::WaitingForDevice ||
                         state == ScreenCastController::Starting ||
                         state == ScreenCastController::Stopping;
    const bool streaming = state == ScreenCastController::Streaming;
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    const QString tone = streaming ? QStringLiteral("live")
                                   : loading ? QStringLiteral("pending")
                                             : QStringLiteral("idle");
    const bool toneChanged = button->property("castTone").toString() != tone;
    button->setProperty("screenCastLoading", loading);
    button->setProperty("castTone", tone);
    button->setProperty("menuSelected", loading || streaming);
    button->setToolTip(screenCastController->statusText());
    // Remain clickable while a disconnected session is stopping so the user
    // can immediately cancel auto-reconnect as well.
    button->setEnabled(true);
    button->setAccessibleName(QStringLiteral("投屏"));
    button->setAccessibleDescription(screenCastController->statusText());
    if (toneChanged) button->update();

    QString castSubtitle = screenCastController->statusText();
    if (state == ScreenCastController::Idle) {
        const QString target = targetDisplayName();
        if (!target.isEmpty())
            castSubtitle = QStringLiteral("%1 · %2").arg(target, castSubtitle);
    }
    screenCastSubtitle->setText(castSubtitle);

    auto *pill = static_cast<StatusPill *>(screenCastPill);
    pill->setText(streaming ? QStringLiteral("投屏中")
                            : loading ? QStringLiteral("连接中") : QStringLiteral("未投屏"));
    pill->setState(streaming ? QStringLiteral("ok")
                             : loading ? QStringLiteral("loading") : QStringLiteral("off"));

    UIHelper::setStyleSheetIfChanged(screenCastIconLabel, castWellStyle(tone, dark));
    if (ball) {
        ball->setCastState(loading ? FloatingBall::Loading
                         : streaming ? FloatingBall::Streaming : FloatingBall::Idle);
    }
    const quint64 paletteKey = QApplication::palette().cacheKey();
    const qreal ratio = devicePixelRatioF();
    const bool iconChanged = castIconTone != tone || castIconPalette != paletteKey ||
                             !qFuzzyCompare(castIconRatio, ratio);
    castIconTone = tone;
    castIconPalette = paletteKey;
    castIconRatio = ratio;
    if (loading) {
        button->setText(QString());
        if (iconChanged || !screenCastSpinnerTimer->isActive()) paintScreenCastSpinner();
        if (!screenCastSpinnerTimer->isActive()) screenCastSpinnerTimer->start();
    } else {
        screenCastSpinnerTimer->stop();
        button->setText(QString());
        if (!iconChanged) return;
        const QColor iconColor = streaming
            ? (dark ? QColor("#7ee2a8") : QColor("#127645"))
            : (dark ? QColor("#63a7e6") : QColor("#2E74B7"));
        const QPixmap pixmap = UIHelper::menuIcon(QStringLiteral("monitor-smartphone"),
                                                  iconColor,
                                                  devicePixelRatioF()).pixmap(17, 17);
        button->setIcon(pixmap);
        screenCastIconLabel->setPixmap(pixmap);
    }
}

QString MenuWidget::targetDisplayName() const
{
    auto *manager = DeviceManager::instance();
    const QString serial = manager->deviceSerial();
    if (serial.isEmpty()) return QString();
    const QString display = manager->deviceDisplayName();
    if (!display.isEmpty()) return display;
    for (const auto &entry : manager->deviceEntries())
        if (entry.serial == serial && !entry.model.isEmpty()) return entry.model;
    return QString();
}

void MenuWidget::updateDeviceRow()
{
    deviceRowUpdatePending = false;
    auto *manager = DeviceManager::instance();
    const QVector<DeviceManager::DeviceEntry> entries = manager->deviceEntries();
    const QString serial = manager->deviceSerial();
    const DeviceManager::DeviceEntry *target = nullptr;
    for (const auto &entry : entries)
        if (!serial.isEmpty() && entry.serial == serial) target = &entry;

    int operable = 0;
    bool hasUnauthorized = false;
    bool hasOtherUnavailable = false;
    for (const auto &entry : entries) {
        if (entry.isOperable()) {
            ++operable;
        } else if (entry.state == QStringLiteral("unauthorized")) {
            hasUnauthorized = true;
        } else {
            hasOtherUnavailable = true;
        }
    }
    // 仅有未授权设备时也在行内展示它，点击即可看到具体原因。
    if (!target && operable == 0 && !entries.isEmpty()) target = &entries.constFirst();

    QString name;
    if (target) {
        if (!serial.isEmpty() && target->serial == serial) name = manager->deviceDisplayName();
        if (name.isEmpty()) name = target->model;
        if (name.isEmpty()) {
            name = target->state == QStringLiteral("fastboot")
                ? QStringLiteral("Fastboot 设备") : QStringLiteral("Android 设备");
        }
    }

    deviceSerialLabel->setText(target ? target->serial : QStringLiteral("未连接"));
    deviceSerialLabel->setToolTip(target ? target->serial : QString());
    deviceNameLabel->setText(target ? name : QStringLiteral("未检测到设备"));
    deviceNameLabel->setToolTip(target ? name : QString());

    // Fastboot 使用琥珀色和模式名，避免与 ADB 的绿色“已连接”混淆。
    const bool fastboot = operable > 0 && manager->currentMode() == DeviceManager::Fastboot;
    auto *pill = static_cast<StatusPill *>(devicePill);
    if (operable > 1) {
        pill->setText(fastboot ? QStringLiteral("%1 台 Fastboot").arg(operable)
                               : QStringLiteral("%1 台在线").arg(operable));
        pill->setState(fastboot ? QStringLiteral("warn") : QStringLiteral("ok"));
    } else if (operable == 1) {
        pill->setText(fastboot ? QStringLiteral("Fastboot") : QStringLiteral("已连接"));
        pill->setState(fastboot ? QStringLiteral("warn") : QStringLiteral("ok"));
    } else if (!entries.isEmpty()) {
        pill->setText(hasUnauthorized && !hasOtherUnavailable
                          ? QStringLiteral("待授权") : QStringLiteral("不可用"));
        pill->setState(QStringLiteral("loading"));
    } else {
        pill->setText(QStringLiteral("未连接"));
        pill->setState(QStringLiteral("off"));
    }

    const bool locked = isTargetLocked();
    if (locked && devicePicker && devicePicker->isVisible()) closeDevicePicker();
    if (devicePresenceDot) {
        devicePresenceDot->setProperty("fastboot", fastboot);
        UIHelper::setStyleSheetIfChanged(devicePresenceDot, QStringLiteral(
                "background:%1; border:1px solid %2; border-radius:3px;")
                .arg(fastboot ? QStringLiteral("#D28B22") : QStringLiteral("#1C9D5B"),
                     QApplication::palette().color(QPalette::Window).lightness() < 128
                         ? QStringLiteral("#1a2732") : QStringLiteral("#FBFDFE")));
        devicePresenceDot->setVisible(target && target->isOperable());
    }
    const bool streaming = screenCastController &&
                           screenCastController->state() == ScreenCastController::Streaming;
    deviceRowButton->setAccessibleDescription(
        target ? QStringLiteral("目标设备 %1，序列号 %2%3")
                     .arg(name, target->serial,
                          locked ? QStringLiteral("，投屏流程进行中已锁定") : QString())
               : QStringLiteral("未检测到可操作设备"));
    deviceRowButton->setToolTip(target
        ? (locked ? (streaming ? QStringLiteral("投屏中，目标设备已锁定：%1").arg(name)
                               : QStringLiteral("正在连接，目标设备已锁定：%1").arg(name))
                  : QStringLiteral("当前目标：%1\n点击选择其他设备").arg(name))
        : QStringLiteral("选择投屏与设备检测使用的设备"));

    if (devicePicker) {
        const QString selectedDisplay = (!serial.isEmpty() && target && target->serial == serial)
            ? name : QString();
        devicePicker->setDevices(entries, serial, selectedDisplay);
        if (devicePicker->isVisible()) positionDevicePicker();
    }
    refreshDeviceRowChrome();
    updateScreenCastButton();
}

void MenuWidget::scheduleDeviceRowUpdate()
{
    if (deviceRowUpdatePending) return;
    deviceRowUpdatePending = true;
    QTimer::singleShot(0, this, [this] {
        if (deviceRowUpdatePending) updateDeviceRow();
    });
}

void MenuWidget::toggleDevicePicker()
{
    if (!devicePicker) return;
    if (devicePicker->isVisible()) {
        closeDevicePicker();
        return;
    }
    if (isTargetLocked()) {
        showDeviceToast(screenCastController->state() == ScreenCastController::Streaming
                            ? QStringLiteral("投屏中，目标设备已锁定")
                            : QStringLiteral("正在连接，目标设备已锁定"), true);
        return;
    }
    updateDeviceRow();
    devicePicker->resetHint();
    setDeviceRowOpen(true);
    positionDevicePicker();
    devicePicker->show();
    devicePicker->raise();
}

void MenuWidget::closeDevicePicker()
{
    if (!devicePicker) return;
    if (devicePicker->isVisible()) devicePicker->hide();
    devicePicker->setScanning(false);
    setDeviceRowOpen(false);
}

void MenuWidget::positionDevicePicker()
{
    if (!devicePicker || !homePage || !deviceRowButton) return;
    devicePicker->adjustSize();
    const int x = deviceRowButton->x();
    int y = deviceRowButton->y() + deviceRowButton->height() + 4;
    const int maxBottom = homePage->height() - 6;
    if (y + devicePicker->height() > maxBottom)
        y = qMax(6, maxBottom - devicePicker->height());
    devicePicker->move(x, y);
}

bool MenuWidget::isTargetLocked() const
{
    if (!screenCastController) return false;
    const auto state = screenCastController->state();
    return state == ScreenCastController::WaitingForDevice ||
           state == ScreenCastController::Starting ||
           state == ScreenCastController::Streaming;
}

void MenuWidget::refreshDeviceRowChrome()
{
    if (!deviceRowButton || !deviceAvatar || !deviceEndmark) return;
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    const bool locked = isTargetLocked();
    const bool open = deviceRowOpen && !locked;
    const quint64 paletteKey = QApplication::palette().cacheKey();
    const qreal ratio = devicePixelRatioF();
    if (deviceChromeOpen == open && deviceChromeLocked == locked &&
        deviceChromePalette == paletteKey && qFuzzyCompare(deviceChromeRatio, ratio)) return;
    deviceChromeOpen = open;
    deviceChromeLocked = locked;
    deviceChromePalette = paletteKey;
    deviceChromeRatio = ratio;
    const QColor accent = dark ? QColor("#63a7e6") : AppTheme::AccentStrong;

    QString rowStyle;
    if (open) {
        rowStyle = dark
            ? QStringLiteral("QPushButton#deviceRowButton { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(63,140,242,40), stop:1 rgba(63,140,242,22));"
                             " border:1px solid rgba(63,140,242,90); border-radius:12px; }"
                             "QPushButton#deviceRowButton:hover { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(63,140,242,54), stop:1 rgba(63,140,242,30)); }"
                             "QPushButton#deviceRowButton:pressed { background:rgba(63,140,242,64); }")
            : QStringLiteral("QPushButton#deviceRowButton { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(47,126,235,19), stop:1 rgba(47,126,235,9));"
                             " border:1px solid rgba(47,126,235,61); border-radius:12px; }"
                             "QPushButton#deviceRowButton:hover { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(47,126,235,23), stop:1 rgba(47,126,235,12)); }"
                             "QPushButton#deviceRowButton:pressed { background:rgba(47,126,235,31); }");
    } else if (locked) {
        rowStyle = dark
            ? QStringLiteral("QPushButton#deviceRowButton { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(255,255,255,8), stop:1 rgba(255,255,255,4));"
                             " border:1px solid rgba(146,166,181,40); border-radius:12px; }"
                             "QPushButton#deviceRowButton:hover, QPushButton#deviceRowButton:pressed {"
                             " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(255,255,255,8), stop:1 rgba(255,255,255,4)); }")
            : QStringLiteral("QPushButton#deviceRowButton { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(255,255,255,87), stop:1 rgba(248,252,254,51));"
                             " border:1px solid rgba(104,139,162,43); border-radius:12px; }"
                             "QPushButton#deviceRowButton:hover, QPushButton#deviceRowButton:pressed {"
                             " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(255,255,255,87), stop:1 rgba(248,252,254,51)); }");
    } else {
        rowStyle = dark
            ? QStringLiteral("QPushButton#deviceRowButton { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(255,255,255,10), stop:1 rgba(255,255,255,4));"
                             " border:1px solid rgba(146,166,181,56); border-radius:12px; }"
                             "QPushButton#deviceRowButton:hover { background:rgba(63,140,242,30);"
                             " border-color:rgba(63,140,242,90); }"
                             "QPushButton#deviceRowButton:pressed { background:rgba(63,140,242,44); }")
            : QStringLiteral("QPushButton#deviceRowButton { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
                             " stop:0 rgba(255,255,255,87), stop:1 rgba(248,252,254,51));"
                             " border:1px solid rgba(104,139,162,59); border-radius:12px; }"
                             "QPushButton#deviceRowButton:hover { background:rgba(139,165,182,26);"
                             " border-color:rgba(47,126,235,69); }"
                             "QPushButton#deviceRowButton:pressed { background:rgba(139,165,182,41); }");
    }
    rowStyle += QStringLiteral(
        "QPushButton#deviceRowButton { outline:none; }"
        "QPushButton#deviceRowButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:%1; }"
        "QPushButton#deviceRowButton:disabled { border-color:rgba(146,166,181,40); }")
        .arg(accent.name());
    UIHelper::setStyleSheetIfChanged(deviceRowButton, rowStyle);
    deviceRowButton->setCursor(locked ? Qt::ArrowCursor : Qt::PointingHandCursor);

    if (open) {
        UIHelper::setStyleSheetIfChanged(deviceAvatar, dark
            ? QStringLiteral("background:qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #2b3a48, stop:1 #24384a);"
                             " border:1px solid rgba(63,140,242,60); border-radius:9px;")
            : QStringLiteral("background:qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #F8FBFF, stop:1 #E7F1FD);"
                             " border:1px solid rgba(47,126,235,41); border-radius:9px;"));
    } else {
        UIHelper::setStyleSheetIfChanged(deviceAvatar, dark
            ? QStringLiteral("background:qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #2b3a46, stop:1 #26343f);"
                             " border:1px solid rgba(146,166,181,40); border-radius:9px;")
            : QStringLiteral("background:qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #F9FBFD, stop:1 #EAF2F8);"
                             " border:1px solid rgba(107,144,168,41); border-radius:9px;"));
    }
    deviceAvatar->setPixmap(UIHelper::menuIcon(QStringLiteral("smartphone"),
        open ? accent : (dark ? QColor("#9db0be") : QColor("#50738A")),
        devicePixelRatioF()).pixmap(14, 14));

    if (locked) {
        deviceEndmark->setPixmap(lockPixmap(accent, devicePixelRatioF()));
        UIHelper::setStyleSheetIfChanged(deviceEndmark, dark
            ? QStringLiteral("background:rgba(63,140,242,34); border:1px solid rgba(63,140,242,52); border-radius:6px;")
            : QStringLiteral("background:rgba(47,126,235,26); border:1px solid rgba(47,126,235,31); border-radius:6px;"));
    } else {
        const QColor chevronColor = open ? (dark ? QColor("#63a7e6") : QColor("#2F7EEB"))
                                         : (dark ? QColor("#7f95a6") : QColor("#95A6B2"));
        deviceEndmark->setPixmap(rotatedChevron(chevronColor, devicePixelRatioF(), open ? 270 : 90));
        UIHelper::setStyleSheetIfChanged(deviceEndmark,
            QStringLiteral("background:transparent; border:none; border-radius:6px;"));
    }
}

void MenuWidget::setDeviceRowOpen(bool open)
{
    deviceRowOpen = open;
    refreshDeviceRowChrome();
}

void MenuWidget::showDeviceToast(const QString &text, bool warning)
{
    if (!deviceToast || !homePage) return;
    const QString dotColor = warning ? QStringLiteral("#F4BF57") : QStringLiteral("#7EE0A7");
    deviceToast->setText(QStringLiteral("<span style=\"color:%1;\">●</span>&nbsp;&nbsp;%2")
                             .arg(dotColor, text.toHtmlEscaped()));
    deviceToast->setToolTip(text);
    deviceToast->setMaximumWidth(240);
    deviceToast->adjustSize();
    const int width = deviceToast->width();
    deviceToast->move((homePage->width() - width) / 2,
                      homePage->height() - 56 - deviceToast->height());
    deviceToast->raise();
    deviceToast->show();
    if (deviceToastTimer) deviceToastTimer->start();
}

void MenuWidget::paintScreenCastSpinner()
{
    auto *button = buttons[ScreenCast];
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    const qreal ratio = button->devicePixelRatioF();
    QPixmap pixmap(qRound(17 * ratio), qRound(17 * ratio));
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor spinner = dark ? QColor("#F2C879") : QColor("#C58A2B");
    painter.setPen(QPen(QColor(spinner.red(), spinner.green(), spinner.blue(), 56), 2.2));
    painter.drawEllipse(QRectF(1.4, 1.4, 14.2, 14.2));
    painter.setPen(QPen(spinner, 2.2, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(QRectF(1.4, 1.4, 14.2, 14.2), screenCastSpinnerAngle * 16, 260 * 16);
    painter.end();
    button->setIcon(QIcon(pixmap));
    screenCastIconLabel->setPixmap(pixmap);
}

void MenuWidget::updatePosition()
{
    QScreen *screen = QGuiApplication::primaryScreen();
    if (!screen || !ball) return;
    const QRect area = screen->availableGeometry();
    ball->move(area.right() - ball->width() - 15, area.center().y() - ball->height() / 2);
    positionPanel();
}

void MenuWidget::positionPanel()
{
    if (!ball) return;
    QScreen *screen = QGuiApplication::screenAt(ball->geometry().center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect area = screen->availableGeometry();
    int x = ball->geometry().left() - 10 - width();
    x = std::max(area.left(), std::min(x, area.right() - width() + 1));
    const int y = std::max(area.top(), std::min(ball->geometry().center().y() - height() / 2,
                                                area.bottom() - height() + 1));
    move(x, y);
}

void MenuWidget::showBall()
{
    if (!ball) return;
    updatePosition();
    ball->show();
}

void MenuWidget::onButtonClicked()
{
    QPushButton *button = qobject_cast<QPushButton *>(sender());
    const int index = buttons.indexOf(button);
    if (index < 0) {
        return;
    }

    switch (static_cast<MenuAction>(index)) {
    case ScreenCast:
        if (wirelessCastWindow && screenCastController->isWireless() &&
            screenCastController->state() != ScreenCastController::Idle) {
            wirelessCastWindow->notifyExternalCastStop();
        }
        screenCastController->toggle();
        break;
    case WirelessCast:
        openWirelessCast();
        break;
    case RepairTools:
        showSubmenu(RepairTools, ensureRepairWindow());
        break;
    case Payload:
        showSubmenu(Payload, ensurePayloadWindow());
        break;
    case ExtractImg:
        extractImg();
        break;
    case DeviceCheck:
        showSubmenu(DeviceCheck, ensureDeviceCheckWindow());
        break;
    case Configuration:
        showSubmenu(Configuration, ensureConfigWindow());
        break;
    case ContactAuthor:
        openAuthorImage();
        break;
    case Exit:
        cleanupAndExit();
        break;
    case Minimize:
        collapsePanel();
        break;
    }
}

void MenuWidget::openAuthorImage()
{
    QString neilImagePath = ResourceExtractor::getNeilImagePath();

    // 检查文件是否存在
    if (QFile::exists(neilImagePath)) {
        // 使用系统默认图片查看器打开
        if (QDesktopServices::openUrl(QUrl::fromLocalFile(neilImagePath))) {
            qCDebug(AppLogging::userInterface()) << "成功打开 Neil.jpg";
        } else {
            // 如果系统默认程序打开失败，尝试用浏览器打开
            qCDebug(AppLogging::userInterface()) << "系统默认程序打开失败，尝试使用浏览器打开";
            QString browserPath = "file:///" + neilImagePath;
            if (QDesktopServices::openUrl(QUrl(browserPath))) {
                qCDebug(AppLogging::userInterface()) << "使用浏览器打开成功";
            } else {
                UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
                    "无法打开图片，请检查系统是否有图片查看器或浏览器。");
            }
        }
    } else {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            "找不到作者图片文件！\n路径: " + neilImagePath);
    }
}

void MenuWidget::extractImg()
{
    if (DeviceOperationLease::busyFor(this)) return;
    QString error;
    const QString serial = DeviceManager::instance()->operableDeviceSerial(&error);
    if (serial.isEmpty() || DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法提取",
            error.isEmpty() ? QStringLiteral("请连接并选择已授权的 ADB 设备。") : error, this);
        return;
    }
    if (!DeviceOperationLease::acquire(this)) return;
    buttons[ExtractImg]->setEnabled(false);
    buttons[ExtractImg]->setToolTip("检索中...");
    QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (!imgDesktopForTest.isEmpty()) desktop = imgDesktopForTest;
    imgExtractionService->start(serial, desktop, imgTimeoutMs);
}
void MenuWidget::closeEvent(QCloseEvent *event)
{
    if (DeviceOperationLease::blocksApplicationExit() || (repairWindow && repairWindow->hasActiveOugaTask()) || (deviceCheckWindow && deviceCheckWindow->isOperationInProgress())) {
        event->ignore();
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "操作进行中",
            "正在重启或刷写设备，请等待操作结束后再关闭主菜单。", this);
        return;
    }
    QWidget::closeEvent(event);
}

void MenuWidget::cleanupAndExit()
{
    if (!ApplicationShutdown::instance()->requestExit()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "操作进行中",
            "正在重启或刷写设备，请等待操作结束后再退出。", this);
        return;
    }
}
