#ifndef DEVICECHECKWINDOW_H
#define DEVICECHECKWINDOW_H

#include <QWidget>
#include <QPushButton>
#include <QLabel>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QProcess>
#include <QTimer>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QCoreApplication>
#include <QVector>
#include <QMouseEvent>
#include <QPointer>
#include <QStringList>
#include <QHash>
#include <QByteArray>
#include <functional>
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "device-reboot-support.h"

class DeviceFlashController;

class QMimeData;
class QDragEnterEvent;
class QDragMoveEvent;
class QDragLeaveEvent;
class QDropEvent;
class QStackedWidget;
class QScrollArea;

class DeviceCheckWindow : public QWidget
{
    Q_OBJECT

public:
    explicit DeviceCheckWindow(QWidget *parent = nullptr);
    ~DeviceCheckWindow();
    
    void setPosition(int mainMenuX, int mainMenuY, int mainMenuHeight);
    bool isOperationInProgress() const { return operationInProgress; }
    // 关闭详情浮层或重启目标菜单；返回是否消费了本次 Esc。
    bool dismissOverlay();
    bool isDetailsOpen() const;

private slots:
    void onRebootButtonClicked();
    void onOpenCmdClicked();
    void onFlashBootClicked();
    void onFlashInitBootClicked();
    void onToggleDetectionPauseClicked();
    void onDeviceModeChanged(DeviceManager::DeviceMode mode);
    void onDeviceInfoUpdated(const DeviceManager::DeviceSnapshot &snapshot);
    void restoreOpacity();
    bool eventFilter(QObject *watched, QEvent *event) override;

protected:
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void moveEvent(QMoveEvent *event) override;

private:
    friend class MenuWidget;
    friend class DeviceOperationTests;
    friend class DeviceInformationTests;
    bool beginOperation(DeviceOperationLease::OperationKind kind =
                        DeviceOperationLease::OperationKind::Generic);
    bool validateOperation(DeviceManager::DeviceMode expectedMode, QString *error = nullptr) const;
    QStringList deviceArguments(const QStringList &arguments) const;
    void startDeviceCommand(QProcess *process, DeviceManager::DeviceMode mode, const QStringList &arguments);
    void finishOperation(bool keepRebootDisplay = false);
    void updateMonitoringReference();
    QProcess *createOperationProcess(bool handleStartFailure = true);
    bool releaseOperationProcess(QProcess *process);
    bool canAcceptFileTransfer() const;
    static QStringList droppedFiles(const QMimeData *mime);
    bool transferFiles(const QStringList &files, QWidget *source = nullptr);
    void transferNextFile();
    void finishFileTransferProcess(QProcess *process, bool success, bool failedToStart = false);
    void finishFileTransfer(const QString &interruption = QString());
    void setupUI();
    void buildDeviceCard(QWidget *parent);
    void buildRebootSection(QWidget *parent);
    void buildFlashSection(QWidget *parent);
    void buildBottomSlot(QWidget *parent);
    void buildRebootPopup();
    void buildDetailsSheet();
    void updateUIForMode(DeviceManager::DeviceMode mode);
    DeviceManager::DeviceMode displayedDeviceMode() const;
    void updateDeviceCard();
    void updateActionSection();
    void updateBottomSlot();
    void updateFooter();
    void updateDetailsContent();
    void updateDetailsScrollHint();
    void updateDropZoneStyle();
    void setDropHighlight(bool highlighted);
    void showDeviceDetails();
    void closeDeviceDetails(bool restoreFocus = true);
    void toggleRebootPopup();
    void openRebootPopup(bool focusSelected);
    void closeRebootPopup(bool restoreFocus = false);
    void positionRebootPopup();
    void setRebootTarget(int index, bool notifySelection = true);
    void rebuildRebootOptions();
    void mountClickAwayFilter(bool enabled);
    void flashPartition(const QString &partition);
    void performFlash(const QString &partition, const QString &imagePath);
    void waitForFastbootMode();
    void finishCmdSession(QProcess *process);

    void setOperationLabel(const QString &text);
    bool promptFlashRetry(const QString &title, const QString &text,
                          const QString &acceptText, const QString &rejectText);

    // 重启命令失败后的设备状态复核结果。
    using RebootOutcome = DeviceRebootSupport::Outcome;
    void confirmReboot(DeviceManager::DeviceMode mode, const QString &serial,
                       std::function<void(RebootOutcome)> done);
    void finishRebootCommand(DeviceManager::DeviceMode mode, bool succeeded, const QString &output,
                            std::function<void()> rebooted = {});
    void showRebootFailureDialog(const QString &title, const QString &lead,
                                 DeviceManager::DeviceMode mode,
                                 const QString &rawOutput, bool unverified);
    
    QVBoxLayout *mainLayout = nullptr;
    QWidget *deviceCard = nullptr;
    QLabel *modePillLabel = nullptr;
    QPushButton *detailsButton = nullptr;
    QPushButton *detectionPauseButton = nullptr;
    QLabel *deviceNameLabel = nullptr;
    QLabel *deviceSerialLabel = nullptr;
    QLabel *deviceLinkLabel = nullptr;
    QLabel *codenameValueLabel = nullptr;
    QLabel *slotValueLabel = nullptr;
    QLabel *unlockValueLabel = nullptr;
    QWidget *connectedState = nullptr;
    QWidget *emptyState = nullptr;
    QPushButton *cmdButton = nullptr;
    QPushButton *rebootSelectButton = nullptr;
    QPushButton *executeButton = nullptr;
    QPushButton *bootButton = nullptr;
    QPushButton *initBootButton = nullptr;
    QLabel *flashNoteLabel = nullptr;
    QStackedWidget *slotStack = nullptr;
    QWidget *dropZonePage = nullptr;
    QWidget *dropWell = nullptr;
    QLabel *dropTitleLabel = nullptr;
    QLabel *dropSubLabel = nullptr;
    QWidget *safetyPage = nullptr;
    QWidget *transferPage = nullptr;
    QLabel *transferCountLabel = nullptr;
    QLabel *transferPercentLabel = nullptr;
    QLabel *transferNameLabel = nullptr;
    QWidget *transferProgressTrack = nullptr;
    QWidget *operationPage = nullptr;
    QLabel *operationLabel = nullptr;
    QWidget *operationProgressTrack = nullptr;
    QLabel *footLabel = nullptr;
    QWidget *footDot = nullptr;
    QWidget *rebootPopup = nullptr;
    QVector<QPushButton *> rebootOptionButtons;
    QStringList rebootTargets;
    int rebootTargetIndex = 0;
    QWidget *detailsSheet = nullptr;
    QWidget *detailsPanel = nullptr;
    QPushButton *detailsCloseButton = nullptr;
    QScrollArea *detailsScrollArea = nullptr;
    QLabel *detailsSubLabel = nullptr;
    QLabel *detailsScrollHint = nullptr;
    QHash<QString, QLabel *> detailsValueLabels;
    DeviceManager::DeviceSnapshot lastInfoSnapshot;
    DeviceManager::DeviceMode lastUiMode = DeviceManager::None;
    bool rebootDisplayPending = false;
    QString operationLabelText;
    bool operationInProgress = false;
    bool monitoringPausedByOperation = false;
    DeviceManager::MonitoringLease monitoringLease;
    bool clickAwayFilterInstalled = false;
    
    QProcess *currentProcess = nullptr;
    QPointer<QProcess> cmdProcess;
    bool cmdUseNewConsoleForTest = true;
    QTimer *waitTimer = nullptr;
    QString pendingFlashPartition;
    QString pendingFlashImage;
    QString operationSerial;
    int waitCounter = 0;

    DeviceFlashController *flashController = nullptr;
    quint64 operationGeneration = 0;
    std::function<bool()> flashRetryPromptForTest;
    QString lastFlashPromptTextForTest;

    struct FileTransfer {
        QStringList files;
        QString serial;
        int next = 0;
        int succeeded = 0;
        QStringList failures;
    } fileTransfer;
    QPointer<QWidget> fileTransferSource;

    // 拖动相关
    bool isDragging = false;
    QPoint dragStartPosition;
    QTimer *opacityTimer = nullptr;
};

#endif // DEVICECHECKWINDOW_H
