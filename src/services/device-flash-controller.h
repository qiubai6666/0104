#ifndef DEVICE_FLASH_CONTROLLER_H
#define DEVICE_FLASH_CONTROLLER_H

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QElapsedTimer>
#include <QStringList>
#include <functional>
#include "devicemanager.h"

// Owns one flash pipeline. Its caller keeps the device lease until finished.
// No widgets or modal event loops: confirmations are answered with their id.
class DeviceFlashController : public QObject
{
    Q_OBJECT
public:
    enum class MessageKind { None, Warning, Critical };
    Q_ENUM(MessageKind)
    explicit DeviceFlashController(QObject *parent = nullptr);
    ~DeviceFlashController() override;
    bool start(QObject *leaseOwner, const QString &serial,
               const QString &partition, const QString &imagePath);
    bool isActive() const { return operationInProgress; }
    void cancel();
    void confirm(quint64 requestId, bool accepted);

signals:
    void progressChanged(const QString &text);
    void confirmationRequested(quint64 requestId, const QString &title, const QString &text,
                               const QString &acceptText, const QString &rejectText);
    // Emitted after all owned commands stop. Empty text means no dialog.
    void finished(DeviceFlashController::MessageKind kind, const QString &title, const QString &text);

private:
    friend class DeviceOperationTests;
    void performFlash(const QString &partition, const QString &imagePath);
    void finishOperation();
    void finishWithMessage(MessageKind kind, const QString &title, const QString &text);
    void requestConfirmation(const QString &title, const QString &text,
                             const QString &acceptText, const QString &rejectText,
                             std::function<void()> accepted);
    QProcess *createOperationProcess(bool = false);
    bool releaseOperationProcess(QProcess *process);
    QStringList deviceArguments(const QStringList &arguments) const;
    bool validateOperation(DeviceManager::DeviceMode mode, QString *error) const;
    QVector<QPointer<QProcess>> disposeOwnedProcesses();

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
    bool setOperationLabel(const QString &text);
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
    QObject *taskContext = nullptr;
    QPointer<QObject> leaseOwner;
    QProcess *currentProcess = nullptr;
    bool operationInProgress = false;
    bool stopping = false;
    QString operationSerial;
    QString pendingFlashPartition;
    QString pendingFlashImage;
    quint64 nextRequestId = 0;
    quint64 pendingRequestId = 0;
    std::function<void()> confirmationAccepted;
    MessageKind completionKind = MessageKind::None;
    QString completionTitle;
    QString completionText;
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
    bool commandIsReboot = false;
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

};

#endif
