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
    void finishOperation();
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

    // 串行 Fastboot 命令执行器：一次只允许一个进程，带空闲/总时长看门狗。
    struct FastbootCommandResult {
        int exitCode = -1;
        bool normalExit = false;
        bool timedOut = false;
        bool startFailed = false;
        bool released = true;
        QString output;
    };
    void runFastbootCommand(const QStringList &arguments, int idleMs, int totalMs,
                            const QString &label,
                            std::function<void(const FastbootCommandResult &)> done,
                            bool useAdb = false);
    void completeFastbootCommand(quint64 generation, bool timedOut);
    void updateFlashProgressLabel(const QByteArray &chunk);
    void setOperationLabel(const QString &text);
    QString flashDiagnosticText() const;

    enum class FlashStep {
        Idle,
        ProductProbe,
        Write,
        RecoveryReboot,
        WaitReappear,
        RetryProbe,
        PostReboot,
        SystemReboot,
        WaitSystem,
        AdbReboot,
        WaitSystemFastboot
    };
    enum class FlashFailure {
        Transport,
        Remote,
        NoFinish,
        StartFailed,
        Busy,
        Crash
    };
    void startFlashPipeline(const QString &partition, const QString &imagePath);
    void runFlashProductProbe(const QString &partition, const QString &imagePath,
                              bool recoveryTrial = false);
    void startFlashWrite(const QString &partition, const QString &imagePath);
    static bool flashSucceeded(const FastbootCommandResult &result);
    static FlashFailure classifyFlashFailure(const FastbootCommandResult &result);
    void handleFlashFailure(FlashFailure failure, const QString &output, bool timedOut,
                            const QString &partition, const QString &imagePath);
    QString flashFailureMessage(FlashFailure failure, const QString &output,
                                bool autoRetried, bool timedOut) const;
    QString flashStageText() const;
    void startFastbootRecovery(const QString &partition, const QString &imagePath);
    void waitForFastbootReappear(const QString &partition, const QString &imagePath,
                                 bool rebootConfirmed);
    void pollFastbootReappearance(const QString &partition, const QString &imagePath,
                                  quint64 generation);
    // 用户验证过的恢复路径：重启到系统，等 ADB 后重新进入 Fastboot。
    void startSystemRecovery(const QString &partition, const QString &imagePath);
    void waitForAdb(const QString &partition, const QString &imagePath);
    void pollAdbReappearance(const QString &partition, const QString &imagePath,
                             quint64 generation);
    void startAdbRebootBootloader(const QString &partition, const QString &imagePath);
    void waitForSystemFastboot(const QString &partition, const QString &imagePath);
    void pollSystemFastbootReappearance(const QString &partition, const QString &imagePath,
                                        quint64 generation);
    // 快速恢复失败时升级到系统往返恢复；已用过则转手动。
    void escalateFlashRecovery(const QString &partition, const QString &imagePath,
                               const QString &output);
    void promptManualRecovery(const QString &partition, const QString &imagePath,
                              const QString &output, bool finalFailure);
    void retryFlashAfterManualRecovery(const QString &partition, const QString &imagePath);
    void rebootAfterFlash();
    bool promptFlashRetry(const QString &title, const QString &text,
                          const QString &acceptText, const QString &rejectText);

    // 重启命令失败后的设备状态复核结果。
    enum class RebootOutcome { LeftMode, StillInMode, Unknown };
    void confirmReboot(DeviceManager::DeviceMode mode, const QString &serial,
                       std::function<void(RebootOutcome)> done);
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
    QString operationLabelText;
    bool operationInProgress = false;
    bool monitoringPausedByOperation = false;
    bool monitoringReferenceHeld = false;
    bool clickAwayFilterInstalled = false;
    
    QProcess *currentProcess = nullptr;
    QPointer<QProcess> cmdProcess;
#ifdef ORANGE_DEVICE_OPERATION_TEST_HOOKS
    bool cmdUseNewConsoleForTest = true;
#endif
    QTimer *waitTimer = nullptr;
    QString pendingFlashPartition;
    QString pendingFlashImage;
    QString operationSerial;
    int waitCounter = 0;

    // 刷写流水线与串行命令执行器的状态。
    QTimer *commandIdleTimer = nullptr;
    QTimer *commandTotalTimer = nullptr;
    quint64 commandGeneration = 0;
    quint64 operationGeneration = 0;
    QByteArray commandStdout;
    QByteArray commandStderr;
    int commandExitCode = -1;
    bool commandNormalExit = false;
    bool commandStartFailed = false;
    QElapsedTimer commandClock;
    QString commandDescription;
    QString commandTimeoutReason;
    QStringList commandArguments;
    qint64 commandProcessId = 0;
    bool commandUsesAdb = false;
    QString firstCommandFailure;
    QString lastCommandReport;
    std::function<void(const FastbootCommandResult &)> commandDone;
    FlashStep flashStep = FlashStep::Idle;
    bool autoRecoveryUsed = false;
    bool systemRecoveryUsed = false;
    int recoveryProbeFailures = 0;
    bool recoverySawAbsent = false;
    bool recoveryRebootConfirmed = false;
    QElapsedTimer recoveryClock;
    QElapsedTimer systemRecoveryClock;
#ifdef ORANGE_DEVICE_OPERATION_TEST_HOOKS
    std::function<bool()> flashRetryPromptForTest;
    QString lastFlashPromptTextForTest;
#endif
    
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
