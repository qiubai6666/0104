#include "../app/app-logging.h"
#include "deviceinfoformat.h"
#include "deviceoperationlease.h"
#include "devicecheckwindow.h"
#include "device-flash-controller.h"
#include "elidedlabel.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "resourceextractor.h"
#include "uihelper.h"
#include "devicemanager.h"
#include "fastbootdiagnostics.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMimeData>
#include <QMoveEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcessEnvironment>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QWindow>
#include <QtMath>
#include <cmath>
#include <functional>
#include <memory>

#include "widgets/device-check-widgets.h"

using namespace DeviceCheckUi;

namespace {
QString decodeToolBytes(const QByteArray &bytes)
{
    // fastboot 自身输出多为 ASCII/UTF-8；Windows 本地化错误是 ANSI/GBK。
    // 先按 UTF-8 解，出现替换字符再回退本地编码，两种来源都不乱码。
    const QString utf8 = QString::fromUtf8(bytes);
    if (!utf8.contains(QChar::ReplacementCharacter)) return utf8;
    return QString::fromLocal8Bit(bytes);
}

QString decodeProcessOutput(QProcess *process)
{
    const QString out = decodeToolBytes(process->readAllStandardOutput());
    const QString err = decodeToolBytes(process->readAllStandardError());
    QString text = out;
    if (!err.isEmpty())
        text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + err;
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text.trimmed();
}

} // namespace

DeviceCheckWindow::DeviceCheckWindow(QWidget *parent)
    : QWidget(parent)
    , currentProcess(nullptr)
    , waitTimer(nullptr)
    , waitCounter(0)
    , isDragging(false)
    , opacityTimer(nullptr)
{
    setAcceptDrops(true);

    if (!parentWidget()) {
        // 独立窗口：无边框、置顶；嵌入控制中心面板时保持普通子控件。
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground);
    }
    // The main menu owns this persistent submenu. Closing only hides it;
    // never destroy child QProcesses or trigger application exit here.
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_QuitOnClose, false);
    setProperty(DeviceOperationLease::RetainedWindowProperty, true);

    setWindowTitle("设备检测");

    opacityTimer = new QTimer(this);
    opacityTimer->setSingleShot(true);
    connect(opacityTimer, &QTimer::timeout, this, &DeviceCheckWindow::restoreOpacity);

    flashController = new DeviceFlashController(this);
    connect(flashController, &DeviceFlashController::progressChanged,
            this, &DeviceCheckWindow::setOperationLabel);
    connect(flashController, &DeviceFlashController::confirmationRequested, this,
        [this](quint64 requestId, const QString &title, const QString &text,
               const QString &acceptText, const QString &rejectText) {
            const QPointer<DeviceFlashController> controller(flashController);
            const bool accepted = promptFlashRetry(title, text, acceptText, rejectText);
            if (controller) controller->confirm(requestId, accepted);
        });
    connect(flashController, &DeviceFlashController::finished, this,
        [this](DeviceFlashController::MessageKind kind, const QString &title, const QString &text) {
            finishOperation();
            if (!text.isEmpty()) UIHelper::showCenteredMessageBox(
                kind == DeviceFlashController::MessageKind::Critical ? QMessageBox::Critical : QMessageBox::Warning,
                title, text, this);
        });

    setupUI();

    auto *manager = DeviceManager::instance();
    connect(manager, &DeviceManager::deviceModeChanged,
            this, &DeviceCheckWindow::onDeviceModeChanged);
    connect(manager, &DeviceManager::deviceSnapshotUpdated,
            this, &DeviceCheckWindow::onDeviceInfoUpdated);
    connect(manager, &DeviceManager::manualPauseChanged,
            this, [this](bool) {
        updateUIForMode(DeviceManager::instance()->currentMode());
    });
    connect(manager, &DeviceManager::detectionWarningChanged,
            this, [this](const QString &) { updateFooter(); });

    const auto snapshot = manager->deviceSnapshot();
    if (snapshot.mode == manager->currentMode() && snapshot.targetSerial == manager->deviceSerial())
        lastInfoSnapshot = snapshot;
    updateUIForMode(manager->currentMode());
}

DeviceCheckWindow::~DeviceCheckWindow()
{
    if (clickAwayFilterInstalled) {
        qApp->removeEventFilter(this);
        clickAwayFilterInstalled = false;
    }
    // Dispose the controller before widget members and the shared operation lease.
    delete flashController;
    flashController = nullptr;
    // 真正销毁时先断开业务回调，避免终止进程触发下一步操作。
    if (currentProcess) {
        ProcessManager::disconnectBusiness(currentProcess);
        AsyncProcess::dispose(currentProcess);
        currentProcess = nullptr;
    }
    if (cmdProcess) {
        disconnect(cmdProcess, nullptr, this, nullptr);
        AsyncProcess::dispose(cmdProcess);
        cmdProcess = nullptr;
    }
    DeviceManager::instance()->endConsoleSession(this);
    finishOperation();
    monitoringLease.reset();
}

void DeviceCheckWindow::updateMonitoringReference()
{
    const bool needed = isVisible() || operationInProgress;
    if (needed && !monitoringLease)
        monitoringLease = DeviceManager::instance()->acquireMonitoring(DeviceManager::MonitoringMode::Full);
    else if (!needed) monitoringLease.reset();
}

void DeviceCheckWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateMonitoringReference();
}

void DeviceCheckWindow::closeEvent(QCloseEvent *event)
{
    closeRebootPopup(false);
    closeDeviceDetails(false);
    // Active reboot/flash/transfer operations continue in the retained window.
    QWidget::closeEvent(event);
}

void DeviceCheckWindow::hideEvent(QHideEvent *event)
{
    closeRebootPopup(false);
    closeDeviceDetails(false);
    setDropHighlight(false);
    QWidget::hideEvent(event);
    updateMonitoringReference();
}

void DeviceCheckWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (detailsSheet) {
        detailsSheet->setGeometry(rect());
        static_cast<DetailsOverlay *>(detailsSheet)->setRoundedTop(isWindow());
        if (detailsSheet->isVisible() && detailsPanel) {
            detailsPanel->setFixedHeight(qMax(160, qMin(402, height() - 28)));
        }
    }
    if (rebootPopup && rebootPopup->isVisible()) positionRebootPopup();
}

bool DeviceCheckWindow::beginOperation(DeviceOperationLease::OperationKind kind)
{
    if (operationInProgress || rebootDisplayPending) {
        return false;
    }
    QString error;
    const QString serial = DeviceManager::instance()->operableDeviceSerial(&error);
    if (serial.isEmpty()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法操作设备", error, this);
        return false;
    }
    QString leaseError;
    if (!DeviceOperationLease::acquire(this, &leaseError, kind)) {
        // 设备通道被占用时明确提示，避免点击后无任何反馈。
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", leaseError, this);
        return false;
    }
    closeRebootPopup(false);
    operationSerial = serial;
    operationInProgress = true;
    updateMonitoringReference();
    ++operationGeneration;
    operationLabelText = QStringLiteral("正在准备设备操作…");
    updateUIForMode(DeviceManager::instance()->currentMode());
    return true;
}

void DeviceCheckWindow::finishOperation(bool keepRebootDisplay)
{
    if (flashController && flashController->isActive()) {
        flashController->cancel();
        return; // The finished signal releases the lease after process exit.
    }
    if (currentProcess && currentProcess->state() != QProcess::NotRunning) {
        const QPointer<QProcess> process(currentProcess);
        ProcessManager::disconnectBusiness(process);
        process->kill();
        AsyncProcess::waitForStopped({process}, this, -1, [this, process, keepRebootDisplay](bool) {
            if (process && currentProcess == process) finishOperation(keepRebootDisplay);
        });
        return;
    }
    if (currentProcess) {
        releaseOperationProcess(currentProcess);
    }
    if (waitTimer) {
        waitTimer->stop();
        waitTimer->deleteLater();
        waitTimer = nullptr;
    }
    fileTransfer = FileTransfer();
    fileTransferSource.clear();
    pendingFlashPartition.clear();
    pendingFlashImage.clear();
    operationSerial.clear();
    ++operationGeneration;
    if (rebootDisplayPending) {
        if (keepRebootDisplay) {
            DeviceManager::instance()->invalidateSnapshot();
        } else {
            rebootDisplayPending = false;
            lastInfoSnapshot = DeviceManager::instance()->deviceSnapshot();
        }
    }
    operationInProgress = false;
    updateMonitoringReference();
    DeviceOperationLease::release(this);
    if (monitoringPausedByOperation) {
        monitoringPausedByOperation = false;
        DeviceManager::instance()->resumeMonitoring();
    }
    operationLabelText.clear();
    closeRebootPopup(false);
    updateUIForMode(DeviceManager::instance()->currentMode());
}

bool DeviceCheckWindow::validateOperation(DeviceManager::DeviceMode expectedMode, QString *error) const
{
    const auto *manager = DeviceManager::instance();
    const QString serial = manager->operableDeviceSerial(error);
    if (serial.isEmpty() || manager->currentMode() != expectedMode || serial != operationSerial) {
        if (error && error->isEmpty()) {
            *error = QStringLiteral("设备已断开、切换模式或目标序列号发生变化。");
        }
        return false;
    }
    return true;
}

QStringList DeviceCheckWindow::deviceArguments(const QStringList &arguments) const
{
    QStringList result{QStringLiteral("-s"), operationSerial};
    result += arguments;
    return result;
}

void DeviceCheckWindow::startDeviceCommand(QProcess *process, DeviceManager::DeviceMode mode,
                                           const QStringList &arguments)
{
    const QPointer<QProcess> target(process);
    const QString serial = operationSerial;
    DeviceManager::instance()->verifyOperationTarget(mode, serial, this,
        [this, target, serial, mode, arguments](const QString &verificationError) {
        if (!target || target != currentProcess || !operationInProgress || operationSerial != serial) return;
        QString error = verificationError;
        if (error.isEmpty()) validateOperation(mode, &error);
        if (error.isEmpty() && mode == DeviceManager::Fastboot
            && DeviceManager::instance()->externalFastbootRunning()) {
            error = QStringLiteral("其他终端或工具正在运行 Fastboot，本条命令未执行。");
        }
        if (!error.isEmpty()) {
            releaseOperationProcess(target);
            if (!fileTransfer.files.isEmpty()) {
                finishFileTransfer(error);
            } else {
                finishOperation();
                UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备已变化", error, this);
            }
            return;
        }
        if (mode == DeviceManager::Fastboot) {
            auto trace = std::make_shared<FastbootDiagnostics::CommandTrace>();
            auto clock = std::make_shared<QElapsedTimer>();
            trace->source = QStringLiteral("device-check-reboot");
            trace->serial = serial;
            trace->arguments = deviceArguments(arguments);
            connect(target, &QProcess::started, target, [target, trace, clock] {
                clock->start();
                trace->pid = target->processId();
                trace->reason = QStringLiteral("command-start");
                FastbootDiagnostics::record(*trace);
            });
            connect(target, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    target, [target, trace, clock](int code, QProcess::ExitStatus status) {
                trace->elapsedMs = clock->isValid() ? clock->elapsed() : 0;
                trace->exitCode = code;
                trace->output = ProcessManager::registration(target).traceOutput;
                trace->reason = FastbootDiagnostics::failureName(
                    FastbootDiagnostics::classify(trace->output, false, false, code,
                                                 status == QProcess::NormalExit));
                FastbootDiagnostics::record(*trace);
            });
            connect(target, &QProcess::errorOccurred, target,
                    [target, trace](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart) return;
                trace->reason = QStringLiteral("start-failure");
                trace->output = target->errorString();
                FastbootDiagnostics::record(*trace);
            });
        }
        target->start(mode == DeviceManager::ADB ? ResourceExtractor::getAdbPath()
                                                 : ResourceExtractor::getFastbootPath(),
                      deviceArguments(arguments));
    });
}

QProcess *DeviceCheckWindow::createOperationProcess(bool handleStartFailure)
{
    Q_ASSERT(!currentProcess);
    QProcess *process = ProcessManager::createProcess(this);
    currentProcess = process;
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    if (handleStartFailure) {
        ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
            // Crashed 随后还会触发 finished；只在启动失败时单独收尾。
            if (error != QProcess::FailedToStart || currentProcess != process) {
                return;
            }
            if (!fileTransfer.files.isEmpty()) {
                finishFileTransferProcess(process, false, true);
                return;
            }
            const QString message = process->errorString();
            releaseOperationProcess(process);
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Critical, "启动失败", message, this);
        });
    }
    return process;
}

bool DeviceCheckWindow::releaseOperationProcess(QProcess *process)
{
    if (!process) return true;
    ProcessManager::disconnectBusiness(process);
    if (currentProcess == process) {
        currentProcess = nullptr;
    }
    if (process->state() != QProcess::NotRunning) {
        AsyncProcess::dispose(process);
        return false;
    }
    process->deleteLater();
    return true;
}

bool DeviceCheckWindow::canAcceptFileTransfer() const
{
    const auto *manager = DeviceManager::instance();
    const QObject *owner = DeviceOperationLease::owner();
    return displayedDeviceMode() == DeviceManager::ADB
           && !manager->operableDeviceSerial().isEmpty()
           && !operationInProgress
           && (!owner || owner == this);
}

QStringList DeviceCheckWindow::droppedFiles(const QMimeData *mime)
{
    QStringList files;
    if (!mime || !mime->hasUrls()) return files;
    for (const QUrl &url : mime->urls()) {
        const QFileInfo file(url.toLocalFile());
        // Reject the whole drop rather than silently skipping directories or remote URLs.
        if (!url.isLocalFile() || !file.isFile() || !file.isReadable()) return {};
        const QString path = file.absoluteFilePath();
        if (!files.contains(path)) files.append(path);
    }
    return files;
}

void DeviceCheckWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->possibleActions().testFlag(Qt::CopyAction) && canAcceptFileTransfer()
        && !droppedFiles(event->mimeData()).isEmpty()) {
        // ADB push copies files; never tell Explorer to remove the local originals.
        setDropHighlight(true);
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void DeviceCheckWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->possibleActions().testFlag(Qt::CopyAction) && canAcceptFileTransfer()
        && !droppedFiles(event->mimeData()).isEmpty()) {
        setDropHighlight(true);
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void DeviceCheckWindow::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDropHighlight(false);
    QWidget::dragLeaveEvent(event);
}

void DeviceCheckWindow::dropEvent(QDropEvent *event)
{
    setDropHighlight(false);
    const QStringList files = droppedFiles(event->mimeData());
    if (!event->possibleActions().testFlag(Qt::CopyAction) || !canAcceptFileTransfer()
        || files.isEmpty()) {
        event->ignore();
        return;
    }
    if (transferFiles(files)) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

bool DeviceCheckWindow::transferFiles(const QStringList &files, QWidget *source)
{
    if (files.isEmpty() || !canAcceptFileTransfer() || !beginOperation()) return false;
    fileTransferSource = source ? source : this;
    fileTransfer.files = files;
    fileTransfer.serial = operationSerial;
    transferNextFile();
    return true;
}

void DeviceCheckWindow::transferNextFile()
{
    if (fileTransfer.next >= fileTransfer.files.size()) {
        finishFileTransfer();
        return;
    }
    const auto *manager = DeviceManager::instance();
    if (manager->currentMode() != DeviceManager::ADB
        || !manager->deviceSerials().contains(fileTransfer.serial)
        || manager->deviceSerial() != fileTransfer.serial
        || operationSerial != fileTransfer.serial) {
        finishFileTransfer(QStringLiteral("原设备已断开或改变，未继续传输剩余文件。"));
        return;
    }
    updateUIForMode(manager->currentMode());
    const QString path = fileTransfer.files.at(fileTransfer.next);
    QProcess *process = createOperationProcess();
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process](int exitCode, QProcess::ExitStatus status) {
        if (currentProcess != process) return;
        finishFileTransferProcess(process, exitCode == 0 && status == QProcess::NormalExit);
    });
    // Keep Unicode paths intact and pin every push to the device selected for this batch.
    startDeviceCommand(process, DeviceManager::ADB,
                       {"push", path, "/sdcard/" + QFileInfo(path).fileName()});
}

void DeviceCheckWindow::finishFileTransferProcess(QProcess *process, bool success, bool failedToStart)
{
    if (currentProcess != process || fileTransfer.files.isEmpty()) return;
    if (success) {
        ++fileTransfer.succeeded;
    } else {
        QString error = QString::fromUtf8(process->readAllStandardError()).trimmed();
        if (error.isEmpty()) error = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
        if (error.isEmpty()) error = process->errorString();
        fileTransfer.failures.append(QFileInfo(fileTransfer.files.at(fileTransfer.next)).fileName()
                                     + ": " + error.right(512));
    }
    ++fileTransfer.next;
    releaseOperationProcess(process);
    if (failedToStart) {
        finishFileTransfer(QStringLiteral("ADB 启动失败，未继续传输剩余文件。"));
    } else {
        transferNextFile();
    }
}

void DeviceCheckWindow::finishFileTransfer(const QString &interruption)
{
    if (fileTransfer.failures.isEmpty() && interruption.isEmpty()) {
        finishOperation();
        return;
    }
    const int skipped = fileTransfer.files.size() - fileTransfer.next;
    QString message = QStringLiteral("目标：手机共享存储根目录 /sdcard/\n成功：%1，失败：%2，未传输：%3")
                       .arg(fileTransfer.succeeded).arg(fileTransfer.failures.size()).arg(skipped);
    if (!interruption.isEmpty()) message += "\n" + interruption;
    // Bound the dialog size even when a large batch fails.
    for (const QString &error : fileTransfer.failures.mid(0, 5)) message += "\n" + error;
    if (fileTransfer.failures.size() > 5) message += QStringLiteral("\n其余失败文件未展开。");
    // A hidden device page cannot interrupt an active transfer.
    const QPointer<QWidget> source = fileTransferSource;
    finishOperation();
    UIHelper::showCenteredMessageBox(QMessageBox::Warning,
                                    "文件传输未全部完成", message, source.data());
}

void DeviceCheckWindow::setPosition(int mainMenuX, int mainMenuY, int mainMenuHeight)
{
    UIHelper::positionDrawer(this, QRect(mainMenuX, mainMenuY, UIHelper::MainMenuWidth, mainMenuHeight));
}

bool DeviceCheckWindow::dismissOverlay()
{
    bool handled = false;
    if (detailsSheet && detailsSheet->isVisible()) {
        closeDeviceDetails();
        handled = true;
    }
    if (rebootPopup && rebootPopup->isVisible()) {
        closeRebootPopup(true);
        handled = true;
    }
    return handled;
}

bool DeviceCheckWindow::isDetailsOpen() const
{
    return detailsSheet && detailsSheet->isVisible();
}

void DeviceCheckWindow::mountClickAwayFilter(bool enabled)
{
    if (enabled == clickAwayFilterInstalled) return;
    clickAwayFilterInstalled = enabled;
    if (enabled) qApp->installEventFilter(this);
    else qApp->removeEventFilter(this);
}

bool DeviceCheckWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == rebootSelectButton && event->type() == QEvent::KeyPress
        && rebootPopup && !rebootPopup->isVisible()) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
            if (rebootSelectButton->isEnabled()) {
                openRebootPopup(true);
                return true;
            }
        }
    }

    const bool detailsOpen = detailsSheet && detailsSheet->isVisible();
    const bool popupOpen = rebootPopup && rebootPopup->isVisible();
    if (!detailsOpen && !popupOpen) return QWidget::eventFilter(watched, event);

    auto *widget = qobject_cast<QWidget *>(watched);
    if (!widget || widget->window() != window()) return QWidget::eventFilter(watched, event);

    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            dismissOverlay();
            return true;
        }
        if (detailsOpen) {
            if (key->key() == Qt::Key_Tab) {
                QWidget *focus = QApplication::focusWidget();
                const bool onClose = focus == detailsCloseButton;
                const bool onBody = focus && (focus == detailsScrollArea
                                              || detailsScrollArea->isAncestorOf(focus));
                if (key->modifiers() & Qt::ShiftModifier) {
                    if (onClose || !onBody) detailsScrollArea->setFocus(Qt::BacktabFocusReason);
                    else detailsCloseButton->setFocus(Qt::BacktabFocusReason);
                } else {
                    if (onBody || !onClose) detailsCloseButton->setFocus(Qt::TabFocusReason);
                    else detailsScrollArea->setFocus(Qt::TabFocusReason);
                }
                return true;
            }
            return QWidget::eventFilter(watched, event);
        }
        if (key->key() == Qt::Key_Tab) {
            closeRebootPopup(false);
            if (key->modifiers() & Qt::ShiftModifier) rebootSelectButton->setFocus(Qt::BacktabFocusReason);
            else executeButton->setFocus(Qt::TabFocusReason);
            return true;
        }
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up
            || key->key() == Qt::Key_Home || key->key() == Qt::Key_End) {
            QWidget *focus = QApplication::focusWidget();
            int index = rebootTargetIndex;
            bool onOption = false;
            for (int i = 0; i < rebootOptionButtons.size(); ++i) {
                if (rebootOptionButtons.at(i) == focus) {
                    index = i;
                    onOption = true;
                    break;
                }
            }
            if (!onOption) {
                rebootOptionButtons.at(rebootTargetIndex)->setFocus(Qt::OtherFocusReason);
                return true;
            }
            if (key->key() == Qt::Key_Down) index = (index + 1) % rebootOptionButtons.size();
            else if (key->key() == Qt::Key_Up) index = (index - 1 + rebootOptionButtons.size())
                                                       % rebootOptionButtons.size();
            else if (key->key() == Qt::Key_Home) index = 0;
            else index = rebootOptionButtons.size() - 1;
            rebootOptionButtons.at(index)->setFocus(Qt::OtherFocusReason);
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton) return QWidget::eventFilter(watched, event);
        if (detailsOpen) {
            if (widget != detailsPanel && !detailsPanel->isAncestorOf(widget)) closeDeviceDetails();
        } else if (popupOpen) {
            const bool insidePopup = widget == rebootPopup || rebootPopup->isAncestorOf(widget);
            const bool insideSelect = widget == rebootSelectButton
                                      || rebootSelectButton->isAncestorOf(widget);
            if (!insidePopup && !insideSelect) closeRebootPopup(false);
        }
        return QWidget::eventFilter(watched, event);
    }
    return QWidget::eventFilter(watched, event);
}

DeviceManager::DeviceMode DeviceCheckWindow::displayedDeviceMode() const
{
    return rebootDisplayPending ? DeviceManager::None : DeviceManager::instance()->currentMode();
}

void DeviceCheckWindow::updateDeviceCard()
{
    auto *manager = DeviceManager::instance();
    const auto mode = displayedDeviceMode();
    const bool connected = mode != DeviceManager::None;
    const bool manualPaused = manager->manuallyPaused();
    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    const bool operating = operationInProgress && fileTransfer.files.isEmpty();

    connectedState->setVisible(connected);
    emptyState->setVisible(!connected);
    detailsButton->setVisible(connected);
    detectionPauseButton->setVisible(connected || manualPaused);
    detectionPauseButton->setEnabled(!operationInProgress);
    detectionPauseButton->setText(manualPaused ? QStringLiteral("恢复检测")
                                               : QStringLiteral("暂停检测"));
    detectionPauseButton->setAccessibleName(manualPaused ? QStringLiteral("恢复设备检测")
                                                        : QStringLiteral("暂停设备检测"));
    detectionPauseButton->setToolTip(manualPaused
        ? QStringLiteral("恢复后台设备检测")
        : QStringLiteral("暂停后台设备检测，保留最后已知信息"));
    static_cast<DeviceCard *>(deviceCard)->setInteractive(connected);

    QString stateText;
    QColor pillText;
    QColor pillDot;
    QColor pillFill;
    QColor pillBorder;
    if (!connected) {
        stateText = QStringLiteral("未连接");
        pillText = AppTheme::Subtle;
        pillDot = AppTheme::Faint;
        pillFill = AppTheme::withAlpha(QColor(120, 150, 170), 26);
        pillBorder = AppTheme::withAlpha(QColor(120, 150, 170), 31);
    } else if (transferring) {
        stateText = QStringLiteral("传输中");
        pillText = AppTheme::AccentStrong;
        pillDot = AppTheme::Accent;
        pillFill = AppTheme::BlueBackground;
        pillBorder = AppTheme::withAlpha(AppTheme::Accent, 41);
    } else if (operating) {
        stateText = QStringLiteral("执行中");
        pillText = AppTheme::AmberInk;
        pillDot = AppTheme::Amber;
        pillFill = AppTheme::AmberBackground;
        pillBorder = AppTheme::withAlpha(AppTheme::Amber, 46);
    } else if (manualPaused) {
        stateText = QStringLiteral("检测已暂停");
        pillText = AppTheme::Subtle;
        pillDot = AppTheme::Faint;
        pillFill = AppTheme::withAlpha(QColor(120, 150, 170), 26);
        pillBorder = AppTheme::withAlpha(QColor(120, 150, 170), 31);
    } else if (mode == DeviceManager::Fastboot) {
        stateText = QStringLiteral("Fastboot 模式");
        pillText = AppTheme::AmberInk;
        pillDot = AppTheme::Amber;
        pillFill = AppTheme::AmberBackground;
        pillBorder = AppTheme::withAlpha(AppTheme::Amber, 46);
    } else {
        stateText = QStringLiteral("ADB 模式");
        pillText = AppTheme::GreenInk;
        pillDot = AppTheme::Green;
        pillFill = AppTheme::GreenBackground;
        pillBorder = AppTheme::withAlpha(AppTheme::Green, 36);
    }
    auto *pill = static_cast<ModePill *>(modePillLabel);
    pill->setText(stateText);
    pill->setTone(pillText, pillDot, pillFill, pillBorder);
    pill->setFixedSize(pill->sizeHint());

    if (!connected) {
        deviceNameLabel->setText(QStringLiteral("未检测到设备"));
        deviceNameLabel->setToolTip(QString());
        deviceSerialLabel->setText(QStringLiteral("—"));
        deviceLinkLabel->setText(QStringLiteral("等待接入"));
        codenameValueLabel->setText(QStringLiteral("—"));
        slotValueLabel->setText(QStringLiteral("—"));
        unlockValueLabel->setText(QStringLiteral("—"));
        for (QLabel *label : {deviceSerialLabel, codenameValueLabel, slotValueLabel, unlockValueLabel})
            label->setToolTip(QString());
        deviceCard->setToolTip(QString());
        deviceCard->setAccessibleName(QStringLiteral("未检测到设备"));
        return;
    }

    const auto &snapshot = lastInfoSnapshot;
    const QString serial = manager->deviceSerial();
    QString name = snapshot.model;
    if (name.isEmpty()) name = manager->deviceDisplayName();
    if (name.isEmpty()) name = DeviceInfoFormat::codename(snapshot.codename, QString());
    if (name.isEmpty()) name = (snapshot.ready || manualPaused)
        ? QStringLiteral("Android 设备") : QStringLiteral("获取中…");
    const QString missing = (snapshot.ready || manualPaused)
        ? QStringLiteral("未知") : QStringLiteral("获取中…");
    const QString codename = DeviceInfoFormat::codename(snapshot.codename, missing);
    const QString slot = DeviceInfoFormat::slot(snapshot.slot, missing);
    const QString unlock = DeviceInfoFormat::unlock(snapshot, missing);

    deviceNameLabel->setText(name);
    deviceNameLabel->setToolTip(name);
    deviceSerialLabel->setText(serial.isEmpty() ? QStringLiteral("—") : serial);
    deviceSerialLabel->setToolTip(serial);
    QString link;
    if (transferring) link = QStringLiteral("USB · 正在传输");
    else if (operating) link = QStringLiteral("USB · 执行中");
    else if (manualPaused) link = QStringLiteral("USB · 检测已暂停");
    else if (mode == DeviceManager::Fastboot) link = QStringLiteral("Fastboot · USB");
    else link = QStringLiteral("USB · 在线");
    deviceLinkLabel->setText(link);
    codenameValueLabel->setText(codename);
    codenameValueLabel->setToolTip(codename);
    slotValueLabel->setText(slot);
    slotValueLabel->setToolTip(slot);
    unlockValueLabel->setText(unlock);
    unlockValueLabel->setToolTip(unlock);
    setTextColor(unlockValueLabel, snapshot.unlockState == DeviceManager::UnlockState::Unlocked ? AppTheme::GreenInk
                               : snapshot.unlockState == DeviceManager::UnlockState::Locked ? AppTheme::AmberInk : AppTheme::Ink);

    deviceCard->setToolTip(QStringLiteral("双击查看完整设备信息"));
    deviceCard->setAccessibleName(QStringLiteral("设备信息，双击查看详情"));
}

void DeviceCheckWindow::updateActionSection()
{
    auto *manager = DeviceManager::instance();
    const auto mode = displayedDeviceMode();
    const bool connected = mode != DeviceManager::None;
    const bool consoleActive = manager->consoleSessionActive();
    const bool manualPaused = manager->manuallyPaused();
    const bool available = connected && !operationInProgress;
    rebootSelectButton->setEnabled(available);
    executeButton->setEnabled(available);
    bootButton->setEnabled(available);
    initBootButton->setEnabled(available);
    cmdButton->setEnabled(!operationInProgress && !consoleActive);
    detailsButton->setEnabled(connected);
    detailsButton->setVisible(connected);
    cmdButton->setToolTip(consoleActive
        ? QStringLiteral("CMD 使用中，请先关闭当前控制台")
        : QString());

    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    if (rebootDisplayPending) flashNoteLabel->setText(QStringLiteral("等待设备接入"));
    else if (transferring) flashNoteLabel->setText(QStringLiteral("传输期间已锁定"));
    else if (operationInProgress) flashNoteLabel->setText(QStringLiteral("操作进行中"));
    else if (consoleActive) flashNoteLabel->setText(
        QStringLiteral("CMD 已打开 · 刷写时勿在终端执行命令"));
    else if (manualPaused) flashNoteLabel->setText(QStringLiteral("检测已暂停，仍可执行设备操作"));
    else if (!connected) flashNoteLabel->setText(QStringLiteral("等待设备接入"));
    else if (mode == DeviceManager::Fastboot) flashNoteLabel->setText(QStringLiteral("刷写后自动重启"));
    else flashNoteLabel->setText(QStringLiteral("选择镜像后刷入"));

    const QString transferHint = QStringLiteral("拖入文件传到手机共享存储根目录 /sdcard/（同名文件会覆盖）");
    setToolTip(connected && mode == DeviceManager::ADB && !operationInProgress
        ? transferHint : QString());
}

void DeviceCheckWindow::updateBottomSlot()
{
    const auto mode = displayedDeviceMode();
    const bool connected = mode != DeviceManager::None;
    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    const bool operating = operationInProgress && !rebootDisplayPending && fileTransfer.files.isEmpty();

    if (transferring) {
        const int total = fileTransfer.files.size();
        const int current = qMin(fileTransfer.next + 1, total);
        transferCountLabel->setText(QStringLiteral("正在传输 %1 / %2").arg(current).arg(total));
        const int percent = total > 0 ? qRound(current * 100.0 / total) : 0;
        transferPercentLabel->setText(QStringLiteral("%1%").arg(percent));
        const QString path = fileTransfer.next < total ? fileTransfer.files.at(fileTransfer.next) : QString();
        const QString name = path.isEmpty() ? QString() : QFileInfo(path).fileName();
        transferNameLabel->setText(name);
        transferNameLabel->setToolTip(name);
        static_cast<ProgressTrack *>(transferProgressTrack)->setValue(total > 0
            ? qreal(current) / total : 0);
        slotStack->setCurrentWidget(transferPage);
    } else if (operating) {
        const QString label = operationLabelText.isEmpty()
            ? QStringLiteral("正在执行设备操作…") : operationLabelText;
        operationLabel->setText(label);
        operationLabel->setToolTip(label);
        slotStack->setCurrentWidget(operationPage);
    } else if (connected && mode == DeviceManager::Fastboot) {
        slotStack->setCurrentWidget(safetyPage);
    } else {
        slotStack->setCurrentWidget(dropZonePage);
    }
    updateDropZoneStyle();
}

void DeviceCheckWindow::updateFooter()
{
    const QString warning = rebootDisplayPending ? QString() : DeviceManager::instance()->detectionWarning();
    footLabel->setToolTip(warning);
    const auto mode = displayedDeviceMode();
    const bool connected = mode != DeviceManager::None;
    const bool consoleActive = !rebootDisplayPending && DeviceManager::instance()->consoleSessionActive();
    const bool manualPaused = DeviceManager::instance()->manuallyPaused();
    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    const bool operating = operationInProgress && !rebootDisplayPending && fileTransfer.files.isEmpty();

    auto *dot = static_cast<StatusDot *>(footDot);
    if (transferring) {
        footLabel->setText(QStringLiteral("传输期间请保持设备连接"));
        dot->setColor(AppTheme::Accent);
        dot->setPulse(false);
    } else if (operating) {
        footLabel->setText(QStringLiteral("完成后将自动恢复设备检测"));
        dot->setColor(AppTheme::Amber);
        dot->setPulse(true);
    } else if (manualPaused) {
        footLabel->setText(QStringLiteral("检测已暂停 · 点“恢复检测”继续刷新"));
        dot->setColor(AppTheme::Amber);
        dot->setPulse(false);
    } else if (!warning.isEmpty()) {
        footLabel->setText(warning);
        dot->setColor(AppTheme::Amber);
        dot->setPulse(false);
    } else if (consoleActive) {
        footLabel->setText(QStringLiteral("CMD 已打开 · 检测继续运行"));
        dot->setColor(AppTheme::Amber);
        dot->setPulse(false);
    } else if (!connected) {
        footLabel->setText(QStringLiteral("持续检测中 · 设备接入后自动刷新"));
        dot->setColor(AppTheme::Faint);
        dot->setPulse(true);
    } else if (mode == DeviceManager::Fastboot) {
        footLabel->setText(QStringLiteral("可刷写 Boot / Init_Boot，或重启到系统"));
        dot->setColor(AppTheme::Amber);
        dot->setPulse(false);
    } else {
        footLabel->setText(QStringLiteral("双击设备卡片可查看完整设备信息"));
        dot->setColor(AppTheme::Green);
        dot->setPulse(false);
    }
}

void DeviceCheckWindow::updateDropZoneStyle()
{
    const auto mode = displayedDeviceMode();
    const bool connected = mode != DeviceManager::None;
    const bool active = connected && mode == DeviceManager::ADB
                        && !operationInProgress;
    auto *surface = static_cast<DropSurface *>(dropZonePage);
    surface->setActive(active);
    if (!active) surface->setHighlighted(false);

    if (connected) {
        dropTitleLabel->setTextFormat(Qt::RichText);
        dropTitleLabel->setText(AppTheme::style(QStringLiteral(
            "<span style=\"color:#22364a;\">拖入文件传到 "
            "<span style=\"font-family:Consolas;color:${accentStrong};font-size:10px;\">/sdcard/</span></span>")));
        dropSubLabel->setText(QStringLiteral("同名文件会覆盖 · 仅 ADB 模式"));
    } else {
        dropTitleLabel->setTextFormat(Qt::PlainText);
        dropTitleLabel->setText(QStringLiteral("等待设备接入"));
        dropSubLabel->setText(QStringLiteral("接入后可拖入文件传到 /sdcard/"));
    }
    dropTitleLabel->setToolTip(QStringLiteral("拖入文件传到手机共享存储根目录 /sdcard/"));
    auto *well = static_cast<WellWidget *>(dropWell);
    well->setMuted(!active);
    well->setIcon(toneIcon(QStringLiteral("file-down"), active ? AppTheme::Accent : AppTheme::Faint, well));
    dropZonePage->setAccessibleName(connected ? QStringLiteral("ADB 文件传输投放区")
                                              : QStringLiteral("文件传输投放区，等待设备接入"));
}

void DeviceCheckWindow::setDropHighlight(bool highlighted)
{
    if (!dropZonePage) return;
    static_cast<DropSurface *>(dropZonePage)->setHighlighted(highlighted && canAcceptFileTransfer());
}

void DeviceCheckWindow::updateUIForMode(DeviceManager::DeviceMode mode)
{
    lastUiMode = mode;
    if (mode == DeviceManager::None) {
        rebootDisplayPending = false;
        lastInfoSnapshot = {};
        closeRebootPopup(false);
        closeDeviceDetails(false);
    } else if (operationInProgress) {
        closeRebootPopup(false);
    }
    updateDeviceCard();
    updateActionSection();
    updateBottomSlot();
    updateFooter();
    if (detailsSheet && detailsSheet->isVisible()) updateDetailsContent();
}

void DeviceCheckWindow::updateDetailsContent()
{
    if (detailsValueLabels.isEmpty()) return;
    auto *manager = DeviceManager::instance();
    const auto &snapshot = lastInfoSnapshot;
    const QString serial = DeviceInfoFormat::value(manager->deviceSerial());
    QString name = snapshot.model;
    if (name.isEmpty()) name = manager->deviceDisplayName();
    if (name.isEmpty()) name = DeviceInfoFormat::codename(snapshot.codename, QString());
    const auto setValue = [this](const QString &key, const QString &value) {
        detailsValueLabels.value(key)->setText(DeviceInfoFormat::value(value));
    };
    setValue(QStringLiteral("设备序列号"), serial);
    setValue(QStringLiteral("设备名称"), name);
    setValue(QStringLiteral("设备代号"), DeviceInfoFormat::codename(snapshot.codename));
    setValue(QStringLiteral("安卓版本"), snapshot.androidVersion);
    setValue(QStringLiteral("版本信息"), snapshot.versionInfo);
    setValue(QStringLiteral("构建日期"), snapshot.buildDate);
    setValue(QStringLiteral("内核版本"), snapshot.kernelVersion);
    setValue(QStringLiteral("SELinux"), DeviceInfoFormat::selinux(snapshot.selinux));
    setValue(QStringLiteral("解锁状态"), DeviceInfoFormat::unlock(snapshot));
    setTextColor(detailsValueLabels.value(QStringLiteral("解锁状态")),
                 snapshot.unlockState == DeviceManager::UnlockState::Unlocked ? AppTheme::GreenInk
                 : snapshot.unlockState == DeviceManager::UnlockState::Locked ? AppTheme::AmberInk : AppTheme::Ink);
    setValue(QStringLiteral("A/B 分区"), DeviceInfoFormat::slot(snapshot.slot));
    setValue(QStringLiteral("CPU 代号"), snapshot.cpu);
    setValue(QStringLiteral("操作系统"), QStringLiteral("Android ") + DeviceInfoFormat::value(snapshot.androidVersion));

    for (auto it = detailsValueLabels.constBegin(); it != detailsValueLabels.constEnd(); ++it)
        it.value()->setToolTip(it.value()->text());

    QString modeText;
    if (manager->currentMode() == DeviceManager::None) modeText = QStringLiteral("未连接");
    else if (operationInProgress && !fileTransfer.files.isEmpty()) modeText = QStringLiteral("传输中");
    else if (operationInProgress) modeText = QStringLiteral("执行中");
    else if (manager->currentMode() == DeviceManager::Fastboot) modeText = QStringLiteral("Fastboot 模式");
    else modeText = QStringLiteral("ADB 模式");
    detailsSubLabel->setText(serial + QStringLiteral(" · ") + modeText);
    detailsSubLabel->setToolTip(detailsSubLabel->text());
    updateDetailsScrollHint();
}

void DeviceCheckWindow::updateDetailsScrollHint()
{
    if (!detailsScrollArea || !detailsScrollHint) return;
    QScrollBar *bar = detailsScrollArea->verticalScrollBar();
    const bool scrollable = bar->maximum() > 0;
    const bool atTop = bar->value() <= 0;
    const bool atBottom = bar->value() >= bar->maximum();
    QString text;
    if (!scrollable) text = QStringLiteral("全部信息可见 · 可选中复制");
    else if (atBottom) text = QStringLiteral("已到底部 · 可选中复制");
    else if (atTop) text = QStringLiteral("向下滚动 · 可选中复制");
    else text = QStringLiteral("继续滚动 · 可选中复制");
    detailsScrollHint->setText(text);
    static_cast<FadeScrollArea *>(detailsScrollArea)->setEdgeFades(scrollable && !atTop,
                                                                    scrollable && !atBottom);
}

void DeviceCheckWindow::showDeviceDetails()
{
    if (rebootDisplayPending || DeviceManager::instance()->currentMode() == DeviceManager::None) return;
    if (detailsSheet && detailsSheet->isVisible()) return;
    closeRebootPopup(false);
    if (!detailsSheet) buildDetailsSheet();
    updateDetailsContent();
    detailsSheet->setGeometry(rect());
    static_cast<DetailsOverlay *>(detailsSheet)->setRoundedTop(isWindow());
    detailsPanel->setFixedHeight(qMax(160, qMin(402, height() - 28)));
    detailsSheet->show();
    detailsSheet->raise();
    detailsScrollArea->verticalScrollBar()->setValue(0);
    detailsCloseButton->setFocus(Qt::PopupFocusReason);
    mountClickAwayFilter(true);
    QTimer::singleShot(0, this, [this]() {
        if (!detailsSheet || !detailsSheet->isVisible()) return;
        updateDetailsScrollHint();
    });
}

void DeviceCheckWindow::closeDeviceDetails(bool restoreFocus)
{
    if (!detailsSheet || !detailsSheet->isVisible()) return;
    detailsSheet->hide();
    if (restoreFocus && DeviceManager::instance()->currentMode() != DeviceManager::None) {
        detailsButton->setFocus(Qt::OtherFocusReason);
    }
    mountClickAwayFilter(rebootPopup && rebootPopup->isVisible());
}

void DeviceCheckWindow::toggleRebootPopup()
{
    if (rebootPopup && rebootPopup->isVisible()) closeRebootPopup(true);
    else openRebootPopup(false);
}

void DeviceCheckWindow::openRebootPopup(bool focusSelected)
{
    if (!rebootPopup || !rebootSelectButton->isEnabled()) return;
    closeDeviceDetails(false);
    positionRebootPopup();
    rebootPopup->show();
    rebootPopup->raise();
    static_cast<SelectButton *>(rebootSelectButton)->setExpanded(true);
    if (focusSelected) {
        rebootOptionButtons.at(rebootTargetIndex)->setFocus(Qt::PopupFocusReason);
    }
    mountClickAwayFilter(true);
}

void DeviceCheckWindow::closeRebootPopup(bool restoreFocus)
{
    if (!rebootPopup) return;
    const bool wasOpen = rebootPopup->isVisible();
    rebootPopup->hide();
    if (rebootSelectButton)
        static_cast<SelectButton *>(rebootSelectButton)->setExpanded(false);
    if (wasOpen && restoreFocus && rebootSelectButton && rebootSelectButton->isEnabled()) {
        rebootSelectButton->setFocus(Qt::PopupFocusReason);
    }
    mountClickAwayFilter(detailsSheet && detailsSheet->isVisible());
}

void DeviceCheckWindow::positionRebootPopup()
{
    if (!rebootPopup || !rebootSelectButton) return;
    const QPoint topLeft = rebootSelectButton->mapTo(this, QPoint(0, 0));
    const int width = this->width() - mainLayout->contentsMargins().left()
                      - mainLayout->contentsMargins().right();
    rebootPopup->setFixedSize(width, rebootPopup->height());
    rebootPopup->move(topLeft.x(), topLeft.y() + rebootSelectButton->height() + 6);
}

void DeviceCheckWindow::setRebootTarget(int index, bool notifySelection)
{
    Q_UNUSED(notifySelection);
    if (rebootTargets.isEmpty()) return;
    rebootTargetIndex = qBound(0, index, rebootTargets.size() - 1);
    rebootSelectButton->setText(rebootTargets.at(rebootTargetIndex));
    rebootSelectButton->setAccessibleName(QStringLiteral("重启目标：")
                                          + rebootTargets.at(rebootTargetIndex));
    rebuildRebootOptions();
}

void DeviceCheckWindow::rebuildRebootOptions()
{
    for (int index = 0; index < rebootOptionButtons.size(); ++index) {
        static_cast<RebootOptionButton *>(rebootOptionButtons.at(index))
            ->setSelected(index == rebootTargetIndex);
    }
}

void DeviceCheckWindow::onDeviceModeChanged(DeviceManager::DeviceMode mode)
{
    updateUIForMode(mode);
}

void DeviceCheckWindow::onDeviceInfoUpdated(const DeviceManager::DeviceSnapshot &snapshot)
{
    auto *manager = DeviceManager::instance();
    const auto mode = manager->currentMode();
    if (snapshot.mode != mode || snapshot.targetSerial != manager->deviceSerial()) return;

    if (rebootDisplayPending) {
        // 操作期间保留过渡状态，直到重启收尾后取得新的完整快照。
        if (operationInProgress || !snapshot.ready) return;
        rebootDisplayPending = false;
        lastInfoSnapshot = snapshot;
        if (mode == lastUiMode) updateUIForMode(mode);
        return;
    }
    lastInfoSnapshot = snapshot;
    // 模式切换时 DeviceManager 先发布快照，再发出模式信号，由模式回调刷新整页。
    if (mode != lastUiMode) return;
    updateDeviceCard();
    if (detailsSheet && detailsSheet->isVisible()) updateDetailsContent();
}

void DeviceCheckWindow::onRebootButtonClicked()
{
    const auto mode = DeviceManager::instance()->currentMode();
    const bool fastbootChannel = rebootTargetIndex >= 1 || mode == DeviceManager::Fastboot;
    if (mode == DeviceManager::None
        || !beginOperation(fastbootChannel
                           ? DeviceOperationLease::OperationKind::Fastboot
                           : DeviceOperationLease::OperationKind::Generic)) {
        return;
    }
    closeRebootPopup(false);
    closeDeviceDetails(false);
    rebootDisplayPending = true;
    lastInfoSnapshot = {};
    const QString target = rebootTargets.value(rebootTargetIndex);
    const QString shortTarget = target.mid(QStringLiteral("重启到").size()).trimmed();
    operationLabelText = (shortTarget.isEmpty() || shortTarget == QStringLiteral("系统"))
        ? QStringLiteral("正在重启…")
        : QStringLiteral("正在重启到 %1…").arg(shortTarget);
    updateUIForMode(mode);

    QStringList arguments;
    if (mode == DeviceManager::ADB) {
        arguments << "reboot";
        if (rebootTargetIndex == 1) arguments << "bootloader";
        else if (rebootTargetIndex == 2) arguments << "fastboot";
        else if (rebootTargetIndex == 3) arguments << "edl";
    } else {
        if (rebootTargetIndex == 1) arguments << "reboot-bootloader";
        else if (rebootTargetIndex == 2) arguments << "reboot-fastboot";
        else if (rebootTargetIndex == 3) arguments << "oem" << "edl";
        else arguments << "reboot";
        DeviceManager::instance()->pauseMonitoring();
        monitoringPausedByOperation = true;
    }
    QProcess *process = createOperationProcess();
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process, mode](int exitCode, QProcess::ExitStatus status) {
        const QString error = decodeProcessOutput(process);
        if (mode == DeviceManager::Fastboot)
            ProcessManager::registration(process).traceOutput = error;
        releaseOperationProcess(process);
        finishRebootCommand(mode, exitCode == 0 && status == QProcess::NormalExit, error);
    });
    startDeviceCommand(process, mode, arguments);
}

void DeviceCheckWindow::finishRebootCommand(DeviceManager::DeviceMode mode, bool succeeded,
                                          const QString &output, std::function<void()> rebooted)
{
    // 与 Violet 主页重启保持一致：命令退出后全局清理同名工具，再恢复检测。
    // 此时仍持有操作锁，避免清理误杀刚恢复的后台查询。
    DeviceManager::instance()->pauseMonitoring();
    monitoringPausedByOperation = true;
    setOperationLabel(QStringLiteral("正在清理设备进程…"));
    const quint64 generation = operationGeneration;
    const QString serial = operationSerial;
    const QPointer<DeviceCheckWindow> guard(this);
    if (!rebooted) rebooted = [guard] { if (guard) guard->finishOperation(true); };
    DeviceRebootSupport::cleanupTools(this, serial,
        [guard, generation, serial, mode, succeeded, output, rebooted] {
        if (!guard || !guard->operationInProgress || guard->operationGeneration != generation
            || guard->operationSerial != serial) return;
        if (succeeded) {
            rebooted();
            return;
        }
        // 传输报错不代表命令一定没生效，清理后仍需复核是否已离开原模式。
        guard->setOperationLabel(QStringLiteral("正在确认设备状态…"));
        guard->confirmReboot(mode, serial, [guard, mode, output, rebooted](RebootOutcome outcome) {
            if (!guard) return;
            if (outcome == RebootOutcome::LeftMode) {
                rebooted();
                return;
            }
            guard->finishOperation();
            guard->showRebootFailureDialog(QStringLiteral("重启失败"), QString(), mode, output,
                                           outcome == RebootOutcome::Unknown);
        });
    });
}

void DeviceCheckWindow::onOpenCmdClicked()
{
    if (operationInProgress) return;
    auto *manager = DeviceManager::instance();
    if (cmdProcess) {
        UIHelper::showCenteredMessageBox(QMessageBox::Information, "CMD 使用中",
            QStringLiteral("CMD 窗口已打开，请先关闭当前控制台后再打开新的窗口。"), this);
        return;
    }
    if (manager->consoleSessionActive()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用",
            QStringLiteral("已有 CMD 窗口正在使用设备通道，请先关闭后再打开。"), this);
        return;
    }
    // 设备列表还没加载出来时也允许打开 CMD，供用户手动执行 adb devices；
    // 有目标设备就注入 ANDROID_SERIAL，确保命令与面板所选设备一致。
    const QString serial = manager->operableDeviceSerial();
    const QString qiubaiPath = ResourceExtractor::getResourcePath();
    const QString cmdBatPath = qiubaiPath + "/CMD.bat";

    // 缺少 CMD.bat 仍是唯一阻止原因；不能因为持有 lease 而提前拒绝。
    if (!QFile::exists(cmdBatPath)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            "找不到 CMD.bat 文件！\n路径: " + cmdBatPath, this);
        return;
    }

    // 登记 CMD 会话，启动终端前等待已有 Fastboot 属性查询自然退出。
    if (!manager->beginConsoleSession(this)) {
        updateUIForMode(manager->currentMode());
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用",
            QStringLiteral("已有 CMD 窗口正在使用设备通道，请先关闭后再打开。"), this);
        return;
    }

    // 直接持有运行批处理的 CMD，不使用 start 创建无法持有的中间进程。
    bool newConsole = true;
    newConsole = cmdUseNewConsoleForTest;
    // CMD 是用户交互终端，不计入设备通道占用；检测与刷写操作可同时进行。
    QProcess *process = ProcessManager::createProcess(this, newConsole, true);
    process->setWorkingDirectory(qiubaiPath);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    if (!serial.isEmpty()) environment.insert(QStringLiteral("ANDROID_SERIAL"), serial);
    else environment.remove(QStringLiteral("ANDROID_SERIAL"));
    process->setProcessEnvironment(environment);
    cmdProcess = process;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process](int, QProcess::ExitStatus) { finishCmdSession(process); });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
        if (error == QProcess::Crashed || error == QProcess::FailedToStart) {
            const QString message = process->errorString();
            finishCmdSession(process);
            if (error == QProcess::FailedToStart)
                UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "无法打开 CMD：" + message, this);
        }
    });
    ProcessManager::connectBusiness(process, &QObject::destroyed, this, [this, process]() {
        if (cmdProcess == process) {
            cmdProcess = nullptr;
            DeviceManager::instance()->endConsoleSession(this);
            updateUIForMode(DeviceManager::instance()->currentMode());
        }
    });
    updateUIForMode(manager->currentMode());
    ProcessManager::connectBusiness(process, &QProcess::started, this, [process, serial] {
        qCDebug(AppLogging::devices) << "CMD已启动，PID:" << process->processId() << "ANDROID_SERIAL:" << serial;
    });
    manager->whenConsoleInformationReady(this, [this, process](bool ready) {
        if (cmdProcess != process) return;
        if (!ready) {
            finishCmdSession(process);
            UIHelper::showCenteredMessageBox(QMessageBox::Information, QStringLiteral("设备信息查询中"),
                QStringLiteral("Fastboot 查询仍在运行，请稍后再打开 CMD。"), this);
            return;
        }
        process->start("cmd.exe", QStringList() << "/d" << "/c" << "CMD.bat");
    });
}

void DeviceCheckWindow::finishCmdSession(QProcess *process)
{
    if (!process || cmdProcess != process) return;
    ProcessManager::disconnectBusiness(process);
    cmdProcess = nullptr;
    if (process->state() != QProcess::NotRunning) {
        process->kill();
    }
    DeviceManager::instance()->endConsoleSession(this);
    process->deleteLater();
    updateUIForMode(DeviceManager::instance()->currentMode());
}

void DeviceCheckWindow::onFlashBootClicked()
{
    flashPartition("boot");
}

void DeviceCheckWindow::onFlashInitBootClicked()
{
    flashPartition("init_boot");
}

void DeviceCheckWindow::onToggleDetectionPauseClicked()
{
    auto *manager = DeviceManager::instance();
    if (operationInProgress) return;
    manager->setManualPause(!manager->manuallyPaused());
}

void DeviceCheckWindow::flashPartition(const QString &partition)
{
    // 选择镜像、等待 Fastboot、刷写及后续重启均属于同一次互斥操作。
    if (!beginOperation(DeviceOperationLease::OperationKind::Fastboot)) return;
    operationLabelText = QStringLiteral("正在选择镜像…");
    updateUIForMode(DeviceManager::instance()->currentMode());
    const QString desktopPath = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    const QString imgPath = desktopPath + "/IMG";
    const QString imagePath = QFileDialog::getOpenFileName(this,
        QString("选择%1镜像文件").arg(partition), QDir(imgPath).exists() ? imgPath : desktopPath,
        "镜像文件 (*.img);;所有文件 (*.*)");
    if (imagePath.isEmpty()) {
        finishOperation();
        return;
    }
    if (UIHelper::showCenteredQuestion("确认刷入",
            QString("确定要刷入以下镜像到%1分区吗？\n\n%2")
                .arg(partition, QFileInfo(imagePath).fileName()), this) != QMessageBox::Yes) {
        finishOperation();
        return;
    }
    const auto mode = DeviceManager::instance()->currentMode();
    if (mode == DeviceManager::ADB) {
        pendingFlashPartition = partition;
        pendingFlashImage = imagePath;
        operationLabelText = QStringLiteral("正在重启到 Fastboot…");
        updateUIForMode(mode);
        QProcess *process = createOperationProcess();
        ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, process](int exitCode, QProcess::ExitStatus status) {
            const QString error = decodeProcessOutput(process);
            releaseOperationProcess(process);
            finishRebootCommand(DeviceManager::ADB, exitCode == 0 && status == QProcess::NormalExit,
                                error, [this] { waitForFastbootMode(); });
        });
        if (!validateOperation(DeviceManager::ADB)) {
            releaseOperationProcess(process);
            finishOperation();
            return;
        }
        startDeviceCommand(process, DeviceManager::ADB, {"reboot", "bootloader"});
    } else if (mode == DeviceManager::Fastboot) {
        performFlash(partition, imagePath);
    } else {
        finishOperation();
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            "请先连接设备并进入Fastboot模式", this);
    }
}

void DeviceCheckWindow::waitForFastbootMode()
{
    Q_ASSERT(!waitTimer);
    // No write is running here. The lease owner explicitly permits read-only
    // mode detection, then suspends it again before the flash delay.
    monitoringPausedByOperation = true;
    DeviceManager::instance()->resumeMonitoring(this);
    operationLabelText = QStringLiteral("等待设备进入 Fastboot…");
    updateUIForMode(DeviceManager::instance()->currentMode());
    waitCounter = 0;
    waitTimer = new QTimer(this);
    connect(waitTimer, &QTimer::timeout, this, [this]() {
        ++waitCounter;
        if (DeviceManager::instance()->currentMode() == DeviceManager::Fastboot
            && DeviceManager::instance()->deviceSerials().contains(operationSerial)
            && DeviceManager::instance()->deviceSerial() == operationSerial) {
            DeviceManager::instance()->pauseMonitoring();
            waitTimer->stop();
            waitTimer->deleteLater();
            waitTimer = nullptr;
            const QString partition = pendingFlashPartition;
            const QString image = pendingFlashImage;
            // 延迟期间仍保持互斥，参数属于当前任务，不读取可变的共享字段。
            const quint64 generation = operationGeneration;
            QTimer::singleShot(2000, this, [this, partition, image, generation]() {
                if (operationInProgress && generation == operationGeneration) performFlash(partition, image);
            });
        } else if (waitCounter >= 40) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "超时",
                "设备未能进入Fastboot模式，请手动重试", this);
        }
    });
    waitTimer->start(500);
}

void DeviceCheckWindow::confirmReboot(DeviceManager::DeviceMode mode, const QString &serial,
                                      std::function<void(RebootOutcome)> done)
{
    const quint64 generation = operationGeneration;
    DeviceRebootSupport::confirm(this, mode, serial, [this, serial, generation] {
        return operationInProgress && operationSerial == serial && operationGeneration == generation;
    }, std::move(done));
}

void DeviceCheckWindow::showRebootFailureDialog(const QString &title, const QString &lead,
                                                DeviceManager::DeviceMode mode,
                                                const QString &rawOutput, bool unverified)
{
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, title,
        DeviceRebootSupport::failureMessage(lead, mode, rawOutput, unverified), this);
}

void DeviceCheckWindow::performFlash(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess || flashController->isActive()) return;
    monitoringPausedByOperation = true;
    DeviceManager::instance()->pauseMonitoring();
    if (!flashController->start(this, operationSerial, partition, imagePath)) finishOperation();
}

void DeviceCheckWindow::setOperationLabel(const QString &text)
{
    if (operationLabelText == text) return;
    operationLabelText = text;
    if (operationInProgress) updateUIForMode(DeviceManager::instance()->currentMode());
}

bool DeviceCheckWindow::promptFlashRetry(const QString &title, const QString &text,
                                         const QString &acceptText,
                                         const QString &rejectText)
{
    lastFlashPromptTextForTest = text;
    if (flashRetryPromptForTest) return flashRetryPromptForTest();
    return UIHelper::showCenteredChoice(title, text, acceptText, rejectText, this);
}

void DeviceCheckWindow::mousePressEvent(QMouseEvent *event)
{
    if (!isWindow()) {
        // 面板内嵌页不支持拖动窗口。
        event->ignore();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        // 拖动时设置不透明，提高流畅度
        setWindowOpacity(1.0);
        isDragging = true;

        // 使用系统原生拖动
        if (windowHandle()) {
            windowHandle()->startSystemMove();
        }
        event->accept();
    }
}

void DeviceCheckWindow::mouseMoveEvent(QMouseEvent *event)
{
    Q_UNUSED(event);
}

void DeviceCheckWindow::mouseReleaseEvent(QMouseEvent *event)
{
    Q_UNUSED(event);
}

void DeviceCheckWindow::moveEvent(QMoveEvent *event)
{
    QWidget::moveEvent(event);

    // 窗口移动时重置定时器，移动停止200ms后恢复透明度
    if (isDragging) {
        opacityTimer->start(200);
    }
}

void DeviceCheckWindow::restoreOpacity()
{
    isDragging = false;
    setWindowOpacity(0.95);  // 恢复到轻微透明
}
