#include "device-flash-controller.h"
#include "device-reboot-support.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "resourceextractor.h"
#include "asyncprocess.h"
#include <QRegularExpression>
#include <utility>

namespace {
QString decodeToolBytes(const QByteArray &bytes)
{
    // fastboot 自身输出多为 ASCII/UTF-8；Windows 本地化错误是 ANSI/GBK。
    // 先按 UTF-8 解，出现替换字符再回退本地编码，两种来源都不乱码。
    const QString utf8 = QString::fromUtf8(bytes);
    if (!utf8.contains(QChar::ReplacementCharacter)) return utf8;
    return QString::fromLocal8Bit(bytes);
}

bool isUsbWriteTimeout(const QString &output)
{
    return FastbootDiagnostics::classify(output) == FastbootDiagnostics::FailureKind::UsbTimeout121;
}

bool isUsbTransportFailure(const QString &output)
{
    return FastbootDiagnostics::isTransportFailure(output);
}

int flashTimeoutMs(const char *name, int fallback)
{
    bool ok = false;
    const int value = qEnvironmentVariableIntValue(name, &ok);
    return ok && value > 0 ? value : fallback;
}

constexpr int kDefaultFastbootSettleMs = 1500;

QString decodeCommandOutput(const QByteArray &standardOutput, const QByteArray &standardError)
{
    QString text = decodeToolBytes(standardOutput);
    const QString error = decodeToolBytes(standardError);
    if (!error.isEmpty()) {
        text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + error;
    }
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text.trimmed();
}

bool containsFastbootProduct(const QString &output)
{
    static const QRegularExpression pattern(
        QStringLiteral("(^|\\n)\\s*(?:\\(bootloader\\)\\s*)?product:\\s*\\S+"));
    return pattern.match(output).hasMatch();
}

QString partitionDisplayName(const QString &partition)
{
    return partition == QStringLiteral("init_boot") ? QStringLiteral("Init_Boot")
                                                    : QStringLiteral("Boot");
}

QString outputTail(const QString &output)
{
    return output.size() > 600 ? QStringLiteral("…") + output.right(600) : output;
}

}

DeviceFlashController::DeviceFlashController(QObject *parent) : QObject(parent)
{
    commandIdleTimer = new QTimer(this);
    commandIdleTimer->setSingleShot(true);
    commandTotalTimer = new QTimer(this);
    commandTotalTimer->setSingleShot(true);
}

DeviceFlashController::~DeviceFlashController()
{
    ++operationGeneration;
    ++commandGeneration;
    commandIdleTimer->stop();
    commandTotalTimer->stop();
    disposeOwnedProcesses();
    delete taskContext;
}

bool DeviceFlashController::start(QObject *owner, const QString &serial,
                                  const QString &partition, const QString &imagePath)
{
    if (operationInProgress || !owner || DeviceOperationLease::owner() != owner
        || serial.isEmpty() || partition.isEmpty() || imagePath.isEmpty()) return false;
    leaseOwner = owner;
    operationSerial = serial;
    operationInProgress = true;
    stopping = false;
    ++operationGeneration;
    taskContext = new QObject(this);
    connect(owner, &QObject::destroyed, taskContext, [this] { cancel(); });
    flashStep = FlashStep::Idle;
    firstCommandFailure.clear();
    lastCommandReport.clear();
    completionKind = MessageKind::None;
    completionTitle.clear();
    completionText.clear();
    performFlash(partition, imagePath);
    return true;
}

void DeviceFlashController::cancel()
{
    finishOperation();
}

QVector<QPointer<QProcess>> DeviceFlashController::disposeOwnedProcesses()
{
    QVector<QPointer<QProcess>> processes;
    if (taskContext) {
        // Presence probes also create processes under this task's context.
        for (QProcess *process : taskContext->findChildren<QProcess *>()) {
            ProcessManager::disconnectBusiness(process);
            ProcessManager::disconnectBusiness(process);
            for (QTimer *timer : process->findChildren<QTimer *>()) timer->stop();
            processes.append(process);
            AsyncProcess::dispose(process);
        }
    }
    currentProcess = nullptr;
    return processes;
}

void DeviceFlashController::finishOperation()
{
    if (!operationInProgress || stopping) return;
    stopping = true;
    ++operationGeneration;
    ++commandGeneration;
    pendingRequestId = 0;
    confirmationAccepted = nullptr;
    commandDone = nullptr;
    commandIdleTimer->stop();
    commandTotalTimer->stop();
    const auto processes = disposeOwnedProcesses();
    delete taskContext;
    taskContext = nullptr;
    const auto stopped = [processes] {
        for (const auto &process : processes)
            if (process && process->state() != QProcess::NotRunning) return false;
        // A presence probe may have detached itself while reporting a timeout.
        return !ProcessManager::hasPendingDeviceReleases();
    };
    const auto complete = [this] {
        const MessageKind kind = completionKind;
        const QString title = completionTitle;
        const QString text = completionText;
        commandStdout.clear();
        commandStderr.clear();
        commandExitCode = -1;
        commandNormalExit = false;
        commandStartFailed = false;
        commandIsReboot = false;
        pendingFlashPartition.clear();
        pendingFlashImage.clear();
        operationSerial.clear();
        leaseOwner.clear();
        flashStep = FlashStep::Idle;
        operationInProgress = false;
        stopping = false;
        // Last action: a direct receiver may immediately start another task.
        emit finished(kind, title, text);
    };
    if (stopped()) complete();
    else AsyncProcess::waitUntil(this, stopped, -1, [complete](bool) { complete(); },
        [processes](QObject *waiter, const std::function<void()> &check) {
            QObject::connect(ProcessManager::events(), &ProcessManager::deviceProcessesChanged, waiter, check);
            for (const auto &process : processes) {
                if (!process) continue;
                QObject::connect(process, &QProcess::stateChanged, waiter, [check](QProcess::ProcessState) { check(); });
                QObject::connect(process, &QObject::destroyed, waiter, check);
            }
        });
}

void DeviceFlashController::finishWithMessage(MessageKind kind, const QString &title,
                                             const QString &text)
{
    if (!operationInProgress || stopping) return;
    completionKind = kind;
    completionTitle = title;
    completionText = text;
    finishOperation();
}

void DeviceFlashController::requestConfirmation(const QString &title, const QString &text,
                                               const QString &acceptText, const QString &rejectText,
                                               std::function<void()> accepted)
{
    if (!operationInProgress || stopping) return;
    pendingRequestId = ++nextRequestId;
    confirmationAccepted = std::move(accepted);
    emit confirmationRequested(pendingRequestId, title, text, acceptText, rejectText);
}

void DeviceFlashController::confirm(quint64 requestId, bool accepted)
{
    if (!operationInProgress || stopping || requestId == 0 || requestId != pendingRequestId) return;
    pendingRequestId = 0;
    auto next = std::move(confirmationAccepted);
    confirmationAccepted = nullptr;
    if (accepted && leaseOwner && DeviceOperationLease::owner() == leaseOwner) {
        if (next) next();
    } else {
        finishOperation();
    }
}

QProcess *DeviceFlashController::createOperationProcess(bool)
{
    Q_ASSERT(!currentProcess && taskContext);
    currentProcess = ProcessManager::createProcess(taskContext);
    currentProcess->setWorkingDirectory(ResourceExtractor::getResourcePath());
    return currentProcess;
}

bool DeviceFlashController::releaseOperationProcess(QProcess *process)
{
    if (!process) return true;
    ProcessManager::disconnectBusiness(process);
    if (currentProcess == process) currentProcess = nullptr;
    if (process->state() != QProcess::NotRunning) {
        AsyncProcess::dispose(process);
        return false;
    }
    process->deleteLater();
    return true;
}

QStringList DeviceFlashController::deviceArguments(const QStringList &arguments) const
{
    return QStringList{QStringLiteral("-s"), operationSerial} + arguments;
}

bool DeviceFlashController::validateOperation(DeviceManager::DeviceMode mode, QString *error) const
{
    const auto *manager = DeviceManager::instance();
    const QString serial = manager->operableDeviceSerial(error);
    if (!leaseOwner || DeviceOperationLease::owner() != leaseOwner || serial.isEmpty()
        || manager->currentMode() != mode || serial != operationSerial) {
        if (error && error->isEmpty())
            *error = QStringLiteral("设备已断开、切换模式或目标序列号发生变化。");
        return false;
    }
    return true;
}

void DeviceFlashController::performFlash(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess || flashStep != FlashStep::Idle) return;
    QString error;
    if (!validateOperation(DeviceManager::Fastboot, &error)) {
        finishWithMessage(MessageKind::Warning, "错误",
            error.isEmpty() ? "设备已离开Fastboot模式" : error);
        return;
    }
    pendingFlashPartition = partition;
    pendingFlashImage = imagePath;
    // 先占住流水线状态，覆盖 quiesce/settle 期间的空档，避免重复进入。
    flashStep = FlashStep::ProductProbe;
    autoRecoveryUsed = false;
    systemRecoveryUsed = false;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = false;
    if (!setOperationLabel(QStringLiteral("正在检查 Fastboot 通道…"))) return;
    const quint64 generation = operationGeneration;
    // 必须等旧的 getvar/探测进程真正退出后再发 8MB 写入，否则接口可能仍被占用。
    DeviceManager::instance()->quiesceDeviceChannels(taskContext,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            finishWithMessage(MessageKind::Critical, "Fastboot 通道尚未就绪",
                QStringLiteral("后台 Fastboot 查询未能自然完成，或进程尚未退出。本次未发送刷写命令。\n\n"
                               "请重新插拔数据线，或长按电源键约 10 秒后重新进入 Fastboot，再试一次。"));
            return;
        }
        // 应用内 CMD 与其他工具可能正在执行 fastboot；等它们结束后再占用 USB 通道。
        if (DeviceManager::instance()->externalFastbootRunning()) {
            finishWithMessage(MessageKind::Warning, "Fastboot 通道被占用",
                QStringLiteral("检测到其他终端或工具正在运行 fastboot。\n\n"
                               "请先结束该命令，再重新点击刷入。"));
            return;
        }
        QTimer::singleShot(flashTimeoutMs("ORANGE_FASTBOOT_SETTLE_MS", kDefaultFastbootSettleMs), taskContext,
                           [this, generation, partition, imagePath]() {
            if (!operationInProgress || generation != operationGeneration) return;
            runFlashProductProbe(partition, imagePath, false);
        });
    });
}

void DeviceFlashController::runFastbootCommand(
    const QStringList &arguments, int idleMs, int totalMs, const QString &label,
    std::function<void(const FastbootCommandResult &)> done, bool useAdb)
{
    if (!operationInProgress || stopping || currentProcess || operationSerial.isEmpty()) {
        FastbootCommandResult result;
        result.startFailed = true;
        result.output = QStringLiteral("无法启动 fastboot：设备操作已结束或 USB 通道被占用");
        if (done) done(result);
        return;
    }
    // 覆盖预检、重启和恢复命令，不能只在 flash 前检查一次。
    if (!useAdb && DeviceManager::instance()->externalFastbootRunning()) {
        if (flashStep == FlashStep::PostReboot) {
            finishWithMessage(MessageKind::Warning, QStringLiteral("刷写后未重启"),
                QStringLiteral("镜像已写入，但其他终端正在运行 Fastboot，未发送重启命令。请等待该命令结束后手动重启。"));
            return;
        }
        handleFlashFailure(FlashFailure::Busy,
            QStringLiteral("其他终端或工具正在运行 Fastboot，本条命令未执行。"), false,
            pendingFlashPartition, pendingFlashImage);
        return;
    }
    ++commandGeneration;
    const quint64 generation = commandGeneration;
    commandStdout.clear();
    commandStderr.clear();
    commandExitCode = -1;
    commandNormalExit = false;
    commandStartFailed = false;
    commandDone = done;
    commandClock.start();
    commandDescription = (useAdb ? QStringLiteral("adb ") : QStringLiteral("fastboot "))
        + arguments.mid(0, arguments.value(0) == QStringLiteral("flash") ? 2 : arguments.size()).join(' ');
    commandTimeoutReason.clear();
    commandArguments = deviceArguments(arguments);
    commandProcessId = 0;
    commandUsesAdb = useAdb;
    const QString command = arguments.value(0);
    commandIsReboot = command == QStringLiteral("reboot")
        || command == QStringLiteral("reboot-bootloader")
        || command == QStringLiteral("reboot-fastboot");
    if (!label.isEmpty() && !setOperationLabel(label)) return;

    QProcess *process = createOperationProcess(false);
    ProcessManager::connectBusiness(process, &QProcess::started, this, [this, process, generation] {
        if (generation != commandGeneration || process != currentProcess) return;
        commandProcessId = process->processId();
        if (commandUsesAdb) return;
        FastbootDiagnostics::CommandTrace trace;
        trace.source = QStringLiteral("device-check-flash/") + flashStageText();
        trace.serial = operationSerial;
        trace.arguments = commandArguments;
        trace.pid = commandProcessId;
        trace.reason = QStringLiteral("command-start");
        FastbootDiagnostics::record(trace);
    });
    auto consume = [this, process, generation](bool standardChannel) {
        if (generation != commandGeneration || process != currentProcess) return;
        const QByteArray chunk = standardChannel ? process->readAllStandardOutput()
                                                 : process->readAllStandardError();
        if (standardChannel) commandStdout += chunk;
        else commandStderr += chunk;
        if (commandIdleTimer) commandIdleTimer->start();
        updateFlashProgressLabel(chunk);
    };
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, this, [consume]() { consume(true); });
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, this, [consume]() { consume(false); });
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus status) {
        if (generation != commandGeneration || process != currentProcess) return;
        commandExitCode = exitCode;
        commandNormalExit = status == QProcess::NormalExit;
        completeFastbootCommand(generation, false);
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process, generation](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || generation != commandGeneration
            || process != currentProcess) return;
        commandStartFailed = true;
        completeFastbootCommand(generation, false);
    });

    // 每次命令重新绑定定时器，避免上一条命令的到期事件误杀新的进程。
    disconnect(commandIdleTimer, nullptr, this, nullptr);
    disconnect(commandTotalTimer, nullptr, this, nullptr);
    connect(commandIdleTimer, &QTimer::timeout, this,
            [this, generation]() {
                if (generation != commandGeneration) return;
                commandTimeoutReason = QStringLiteral("应用静默超时");
                completeFastbootCommand(generation, true);
            });
    connect(commandTotalTimer, &QTimer::timeout, this,
            [this, generation]() {
                if (generation != commandGeneration) return;
                commandTimeoutReason = QStringLiteral("应用总时长超时");
                completeFastbootCommand(generation, true);
            });
    commandIdleTimer->start(idleMs);
    commandTotalTimer->start(totalMs);
    process->start(useAdb ? ResourceExtractor::getAdbPath()
                          : ResourceExtractor::getFastbootPath(),
                   deviceArguments(arguments));
}

void DeviceFlashController::completeFastbootCommand(quint64 generation, bool timedOut)
{
    if (generation != commandGeneration || !currentProcess) return;
    QProcess *process = currentProcess;
    ++commandGeneration;
    if (commandIdleTimer) commandIdleTimer->stop();
    if (commandTotalTimer) commandTotalTimer->stop();
    ProcessManager::disconnectBusiness(process);
    if (process->state() != QProcess::NotRunning) {
        const quint64 completing = commandGeneration;
        process->kill();
        AsyncProcess::waitForStopped({process}, this, -1,
            [this, process, completing, timedOut](bool) {
                if (completing != commandGeneration || currentProcess != process) return;
                completeFastbootCommand(completing, timedOut);
            });
        return;
    }
    commandStdout += process->readAllStandardOutput();
    commandStderr += process->readAllStandardError();
    FastbootCommandResult result;
    result.exitCode = commandExitCode;
    result.normalExit = commandNormalExit;
    result.timedOut = timedOut;
    result.startFailed = commandStartFailed;
    result.output = decodeCommandOutput(commandStdout, commandStderr);
    if (result.startFailed && result.output.isEmpty()) {
        result.output = QStringLiteral("无法启动 fastboot");
    }
    if (!commandUsesAdb) {
        FastbootDiagnostics::CommandTrace trace;
        trace.source = QStringLiteral("device-check-flash/") + flashStageText();
        trace.serial = operationSerial;
        trace.arguments = commandArguments;
        trace.pid = commandProcessId;
        trace.elapsedMs = commandClock.elapsed();
        trace.exitCode = result.exitCode;
        trace.reason = FastbootDiagnostics::failureName(FastbootDiagnostics::classify(
            result.output, timedOut, result.startFailed, result.exitCode, result.normalExit));
        if (timedOut) trace.reason += QStringLiteral(": ") + commandTimeoutReason;
        trace.output = result.output;
        FastbootDiagnostics::record(trace);
    }
    result.released = releaseOperationProcess(process);
    lastCommandReport = QStringLiteral("%1 | %2 | %3 ms | exit=%4 | %5\n%6")
        .arg(flashStageText(), commandDescription)
        .arg(commandClock.elapsed()).arg(result.exitCode)
        .arg(timedOut ? commandTimeoutReason
                     : (result.normalExit ? QStringLiteral("正常退出") : QStringLiteral("异常退出")),
             outputTail(result.output));
    const bool commandFailed = result.startFailed || timedOut || !result.normalExit || result.exitCode != 0
        || result.output.contains(QStringLiteral("FAILED"), Qt::CaseInsensitive)
        || (flashStep == FlashStep::Write && !flashSucceeded(result))
        || ((flashStep == FlashStep::ProductProbe || flashStep == FlashStep::RetryProbe)
            && !containsFastbootProduct(result.output));
    if (firstCommandFailure.isEmpty() && commandFailed) {
        firstCommandFailure = lastCommandReport;
    }
    const bool cleanupRebootTools = commandIsReboot && !result.startFailed && result.released;
    commandStdout.clear();
    commandStderr.clear();
    commandExitCode = -1;
    commandNormalExit = false;
    commandStartFailed = false;
    commandIsReboot = false;
    auto done = commandDone;
    commandDone = nullptr;
    if (!cleanupRebootTools) {
        if (done) done(result);
        return;
    }
    // Preserve the lease until reboot clients have exited and the global tool cleanup completes.
    const quint64 completedGeneration = commandGeneration;
    const quint64 taskGeneration = operationGeneration;
    const QString serial = operationSerial;
    const QPointer<DeviceFlashController> guard(this);
    const QPointer<QObject> context(taskContext);
    if (!setOperationLabel(QStringLiteral("正在清理设备进程…"))) return;
    if (commandGeneration != completedGeneration || taskContext != context
        || !leaseOwner || DeviceOperationLease::owner() != leaseOwner) return;
    DeviceRebootSupport::cleanupTools(taskContext, serial,
        [guard, context, completedGeneration, taskGeneration, serial, done, result] {
        if (!guard || !context || !guard->operationInProgress || guard->stopping
            || guard->operationGeneration != taskGeneration
            || guard->commandGeneration != completedGeneration
            || guard->operationSerial != serial || guard->taskContext != context
            || !guard->leaseOwner || DeviceOperationLease::owner() != guard->leaseOwner) return;
        if (done) done(result);
    });
}

void DeviceFlashController::updateFlashProgressLabel(const QByteArray &chunk)
{
    if (flashStep != FlashStep::Write || chunk.isEmpty()) return;
    const QString text = QString::fromUtf8(chunk);
    const QString display = partitionDisplayName(pendingFlashPartition);
    if (text.contains(QStringLiteral("Sending"), Qt::CaseInsensitive)) {
        if (!setOperationLabel(QStringLiteral("正在发送 %1 镜像…").arg(display))) return;
    } else if (text.contains(QStringLiteral("Writing"), Qt::CaseInsensitive)) {
        if (!setOperationLabel(QStringLiteral("正在写入 %1 分区…").arg(display))) return;
    }
}

bool DeviceFlashController::setOperationLabel(const QString &text)
{
    const QPointer<DeviceFlashController> guard(this);
    const quint64 generation = operationGeneration;
    emit progressChanged(text);
    return guard && operationInProgress && !stopping && generation == operationGeneration;
}

void DeviceFlashController::runFlashProductProbe(const QString &partition,
                                             const QString &imagePath,
                                             bool recoveryTrial)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = recoveryTrial ? FlashStep::RetryProbe : FlashStep::ProductProbe;
    const quint64 generation = operationGeneration;
    const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_PROBE_TIMEOUT_MS", 8000);
    const QString label = recoveryTrial ? QStringLiteral("正在重试刷入…")
                                        : QStringLiteral("正在检查 Fastboot 通道…");
    runFastbootCommand({"getvar", "product"}, timeout, timeout, label,
        [this, generation, partition, imagePath, recoveryTrial](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (result.startFailed) {
                finishWithMessage(MessageKind::Critical, "无法启动 Fastboot",
                    result.output.isEmpty() ? QStringLiteral("fastboot 无法启动。") : result.output);
                return;
            }
            if (!result.released) {
                // 旧进程仍占用接口时，再发 reboot-bootloader 只会继续争用；
                // 直接引导用户重进 Fastboot。
                autoRecoveryUsed = true;
                promptManualRecovery(partition, imagePath, result.output, true);
                return;
            }
            const bool productReady = result.normalExit && !result.timedOut
                && result.exitCode == 0 && containsFastbootProduct(result.output);
            if (productReady) {
                // 刚收完 getvar 响应就发 8MB 以上写入容易再次撞到端点超时。
                const int delay = flashTimeoutMs("ORANGE_FASTBOOT_WRITE_DELAY_MS", 500);
                if (!setOperationLabel(QStringLiteral("正在准备写入镜像…"))) return;
                QTimer::singleShot(delay, taskContext,
                    [this, generation, partition, imagePath]() {
                        if (!operationInProgress || generation != operationGeneration) return;
                        startFlashWrite(partition, imagePath);
                    });
                return;
            }
            const FlashFailure failure = classifyFlashFailure(result);
            const bool retryable = failure == FlashFailure::Transport
                || failure == FlashFailure::NoFinish;
            const int recoveryWindow =
                flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_TIMEOUT_MS", 30000);
            if (recoveryTrial && retryable && recoveryProbeFailures < 3
                && recoveryClock.isValid() && recoveryClock.elapsed() < recoveryWindow) {
                ++recoveryProbeFailures;
                if (!setOperationLabel(QStringLiteral("等待 Fastboot 通道恢复…"))) return;
                QTimer::singleShot(1500, taskContext, [this, generation, partition, imagePath]() {
                    if (!operationInProgress || generation != operationGeneration) return;
                    runFlashProductProbe(partition, imagePath, true);
                });
                return;
            }
            handleFlashFailure(failure, result.output, result.timedOut, partition, imagePath);
        });
}

void DeviceFlashController::startFlashWrite(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    if (DeviceManager::instance()->externalFastbootRunning()) {
        finishWithMessage(MessageKind::Warning, "Fastboot 通道被占用",
            QStringLiteral("检测到其他终端或工具正在运行 fastboot。\n\n"
                           "请先结束该命令，再重新点击刷入。"));
        return;
    }
    flashStep = FlashStep::Write;
    const quint64 generation = operationGeneration;
    const QString display = partitionDisplayName(partition);
    // 真正的 121 会由 fastboot 自己返回；不要把慢速但仍在传输的写入误杀。
    const int idle = flashTimeoutMs("ORANGE_FLASH_IDLE_TIMEOUT_MS", 90000);
    const int total = flashTimeoutMs("ORANGE_FLASH_TOTAL_TIMEOUT_MS", 300000);
    if (!setOperationLabel(QStringLiteral("正在刷入 %1 分区…").arg(display))) return;
    runFastbootCommand({"flash", partition, imagePath}, idle, total,
        QStringLiteral("正在刷入 %1 分区…").arg(display),
        [this, generation, partition, imagePath](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (!result.released) {
                // 旧进程仍占用接口时，再发 reboot-bootloader 只会继续争用；
                // 直接引导用户重进 Fastboot。
                autoRecoveryUsed = true;
                promptManualRecovery(partition, imagePath, result.output, true);
                return;
            }
            if (flashSucceeded(result)) {
                rebootAfterFlash();
                return;
            }
            handleFlashFailure(classifyFlashFailure(result), result.output, result.timedOut,
                               partition, imagePath);
        });
}

bool DeviceFlashController::flashSucceeded(const FastbootCommandResult &result)
{
    if (result.startFailed || result.timedOut || !result.normalExit || result.exitCode != 0) {
        return false;
    }
    const QString output = result.output;
    if (output.contains(QStringLiteral("FAILED"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("fastboot: error:"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("error: Command failed"), Qt::CaseInsensitive)) {
        return false;
    }
    return output.contains(QStringLiteral("Finished"), Qt::CaseInsensitive);
}

DeviceFlashController::FlashFailure DeviceFlashController::classifyFlashFailure(
    const FastbootCommandResult &result)
{
    if (result.startFailed) return FlashFailure::StartFailed;
    if (result.timedOut) return FlashFailure::Transport;
    const QString output = result.output;
    if (isUsbTransportFailure(output)
        || output.contains(QStringLiteral("< waiting for"), Qt::CaseInsensitive)) {
        return FlashFailure::Transport;
    }
    static const QRegularExpression remotePattern(
        QStringLiteral("FAILED\\s*\\(remote:"),
        QRegularExpression::CaseInsensitiveOption);
    if (remotePattern.match(output).hasMatch()
        || output.contains(QStringLiteral("Flashing is not allowed"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("not found"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("does not exist"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("cannot load"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("image is too large"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("too large"), Qt::CaseInsensitive)) {
        return FlashFailure::Remote;
    }
    if (!result.normalExit || result.exitCode != 0) return FlashFailure::Crash;
    return FlashFailure::NoFinish;
}

QString DeviceFlashController::flashStageText() const
{
    switch (flashStep) {
    case FlashStep::ProductProbe:
    case FlashStep::RetryProbe:
        return QStringLiteral("预检阶段");
    case FlashStep::Write:
        return QStringLiteral("写入阶段");
    case FlashStep::RecoveryReboot:
    case FlashStep::WaitReappear:
        return QStringLiteral("重新进入 Fastboot 阶段");
    case FlashStep::SystemReboot:
    case FlashStep::WaitSystem:
    case FlashStep::AdbReboot:
    case FlashStep::WaitSystemFastboot:
        return QStringLiteral("重启到系统恢复阶段");
    case FlashStep::PostReboot:
        return QStringLiteral("重启阶段");
    case FlashStep::Idle:
        break;
    }
    return QStringLiteral("刷写阶段");
}

QString DeviceFlashController::flashFailureMessage(FlashFailure failure, const QString &output,
                                               bool autoRetried, bool timedOut) const
{
    const QString display = partitionDisplayName(pendingFlashPartition);
    QString summary;
    switch (failure) {
    case FlashFailure::Transport: {
        const bool deviceTimeout = isUsbWriteTimeout(output);
        if (timedOut && !deviceTimeout) {
            summary = QStringLiteral("fastboot 长时间没有输出，应用已中止等待"
                                     "（不是设备返回的 121）");
        } else if (deviceTimeout) {
            summary = QStringLiteral("Fastboot 报告 USB 超时（Windows 错误 121）");
        } else if (output.contains(QStringLiteral("< waiting for"), Qt::CaseInsensitive)) {
            summary = QStringLiteral("Fastboot 未连接到目标设备");
        } else {
            summary = QStringLiteral("Fastboot USB 通信失败，详见原始输出");
        }
        break;
    }
    case FlashFailure::NoFinish:
        summary = QStringLiteral("命令结束但未出现 Finished，写入结果无法确认");
        break;
    case FlashFailure::Remote:
        summary = QStringLiteral("设备拒绝了刷写命令");
        break;
    case FlashFailure::StartFailed:
        summary = QStringLiteral("无法启动 fastboot");
        break;
    case FlashFailure::Busy:
        summary = QStringLiteral("其他终端正在使用 Fastboot，本条命令未执行");
        break;
    case FlashFailure::Crash:
        summary = QStringLiteral("刷写进程异常结束");
        break;
    }
    QString text = QStringLiteral("%1 分区%2失败：%3。")
                       .arg(display, flashStageText(), summary);
    if (failure == FlashFailure::Transport || failure == FlashFailure::NoFinish) {
        text += QStringLiteral("\n\n建议按以下顺序处理：\n"
                               "1. 重新插拔数据线，直插主机后置 USB 口（避免 Hub、前置口和转接头）。\n"
                               "2. 仍失败可更换数据线或 USB 口。\n"
                               "3. 长按电源键约 10 秒强制关机，再按住音量减+电源键进入 Fastboot。");
    } else if (failure == FlashFailure::Remote) {
        text += QStringLiteral("\n\n请确认 bootloader 已解锁、目标分区存在，且镜像与机型匹配。");
    }
    if (autoRetried) {
        text += QStringLiteral("\n\n自动恢复仍未成功，请先完成上述操作，再点击重试。");
    } else if (failure == FlashFailure::Transport || failure == FlashFailure::NoFinish) {
        text += QStringLiteral("\n\n应用将先重新进入 Fastboot 重试；若仍失败，会自动重启手机到系统，"
                               "等 ADB 就绪后再进入 Fastboot 重试一次（约 1–2 分钟）。");
    }
    if (output.contains(QStringLiteral("avb footer"), Qt::CaseInsensitive)) {
        text += QStringLiteral("\n\n提示：输出中的 avb footer 警告不是本次失败原因。");
    }
    if (lastCommandReport.isEmpty() && !output.isEmpty()) {
        text += QStringLiteral("\n\n原始输出：\n") + outputTail(output);
    }
    text += flashDiagnosticText();
    return text;
}

QString DeviceFlashController::flashDiagnosticText() const
{
    QString text;
    if (!firstCommandFailure.isEmpty())
        text += QStringLiteral("\n\n首次失败记录：\n") + firstCommandFailure;
    if (!lastCommandReport.isEmpty() && lastCommandReport != firstCommandFailure)
        text += QStringLiteral("\n\n最近命令记录：\n") + lastCommandReport;
    return text;
}

void DeviceFlashController::handleFlashFailure(FlashFailure failure, const QString &output,
                                           bool timedOut, const QString &partition,
                                           const QString &imagePath)
{
    if (failure == FlashFailure::Transport || failure == FlashFailure::NoFinish) {
        if (!autoRecoveryUsed) {
            const QString text = flashFailureMessage(failure, output, false, timedOut);
            requestConfirmation(QStringLiteral("刷入失败"), text,
                                QStringLiteral("开始自动恢复"), QStringLiteral("取消"),
                                [this, partition, imagePath] {
                startFastbootRecovery(partition, imagePath);
            });
            return;
        }
        if (!systemRecoveryUsed) {
            // 快速 reboot-bootloader 没有恢复，改走用户验证过的系统往返恢复。
            startSystemRecovery(partition, imagePath);
            return;
        }
        promptManualRecovery(partition, imagePath, output, true);
        return;
    }

    const QString display = partitionDisplayName(pendingFlashPartition);
    QString summary;
    if (failure == FlashFailure::Remote) {
        summary = QStringLiteral("设备拒绝了刷写命令。请确认 bootloader 已解锁、目标分区存在，"
                                 "且镜像与机型匹配。");
    } else if (failure == FlashFailure::Busy) {
        summary = QStringLiteral("其他终端正在运行 Fastboot，请等待其结束后重试。");
    } else if (failure == FlashFailure::StartFailed) {
        summary = QStringLiteral("无法启动 fastboot，请重新解压/部署应用后再试。");
    } else {
        summary = QStringLiteral("刷写进程异常结束，请重新进入 Fastboot 后再试。");
    }
    QString text = QStringLiteral("%1 分区刷入失败：%2").arg(display, summary);
    if (!output.isEmpty() && (lastCommandReport.isEmpty() || failure == FlashFailure::Busy)) {
        text += QStringLiteral("\n\n原始输出：\n") + outputTail(output);
    }
    text += flashDiagnosticText();
    finishWithMessage(MessageKind::Critical, QStringLiteral("刷入失败"), text);
}

void DeviceFlashController::startFastbootRecovery(const QString &partition,
                                              const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    autoRecoveryUsed = true;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = false;
    flashStep = FlashStep::RecoveryReboot;
    if (!setOperationLabel(QStringLiteral("USB 通道异常，正在重新进入 Fastboot…"))) return;
    const quint64 generation = operationGeneration;
    DeviceManager::instance()->quiesceDeviceChannels(taskContext,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            finishWithMessage(MessageKind::Critical, "USB 通道仍被占用",
                QStringLiteral("旧的 fastboot 进程尚未退出，无法自动重新进入 Fastboot。\n\n"
                               "请重新插拔数据线，或长按电源键约 10 秒后重新进入 Fastboot，再试一次。"));
            return;
        }
        // 失败进程刚被回收，给 USB 端点一个短暂稳定时间再发恢复命令。
        const int settle = flashTimeoutMs("ORANGE_FASTBOOT_RECOVERY_SETTLE_MS", 1000);
        QTimer::singleShot(settle, taskContext, [this, generation, partition, imagePath]() {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::RecoveryReboot) return;
            const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", 8000);
            runFastbootCommand({"reboot-bootloader"}, timeout, timeout,
                QStringLiteral("正在重新进入 Fastboot…"),
                [this, generation, partition, imagePath](const FastbootCommandResult &result) {
                    if (!operationInProgress || generation != operationGeneration) return;
                    if (result.startFailed) {
                        finishWithMessage(MessageKind::Critical, "无法启动 Fastboot",
                            result.output.isEmpty() ? QStringLiteral("fastboot 无法启动。") : result.output);
                        return;
                    }
                    // 121/超时不代表命令未送达；统一等待设备重新枚举。
                    const bool confirmed = result.normalExit && !result.timedOut
                        && result.exitCode == 0;
                    waitForFastbootReappear(partition, imagePath, confirmed);
                });
        });
    });
}

void DeviceFlashController::waitForFastbootReappear(const QString &partition,
                                                 const QString &imagePath,
                                                 bool rebootConfirmed)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::WaitReappear;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = rebootConfirmed;
    recoveryClock.start();
    if (!setOperationLabel(QStringLiteral("等待设备重新进入 Fastboot…"))) return;
    const quint64 generation = operationGeneration;
    QTimer::singleShot(1500, taskContext, [this, generation, partition, imagePath]() {
        if (!operationInProgress || generation != operationGeneration) return;
        pollFastbootReappearance(partition, imagePath, generation);
    });
}

void DeviceFlashController::pollFastbootReappearance(const QString &partition,
                                                  const QString &imagePath,
                                                  quint64 generation)
{
    if (!operationInProgress || generation != operationGeneration
        || flashStep != FlashStep::WaitReappear) return;
    const int window = flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_TIMEOUT_MS", 30000);
    if (recoveryClock.elapsed() >= window) {
        escalateFlashRecovery(partition, imagePath, QString());
        return;
    }
    DeviceManager::instance()->probeTargetPresence(
        DeviceManager::Fastboot, operationSerial, taskContext,
        [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                 const QString &) {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::WaitReappear) return;
            if (presence == DeviceManager::TargetPresence::Present) {
                if (!recoverySawAbsent) {
                    const int grace = recoveryRebootConfirmed
                        ? flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_CONFIRMED_GRACE_MS", 2500)
                        : flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_GRACE_MS", 8000);
                    if (recoveryClock.elapsed() < grace) {
                        QTimer::singleShot(700, taskContext,
                            [this, generation, partition, imagePath]() {
                                pollFastbootReappearance(partition, imagePath, generation);
                            });
                        return;
                    }
                    if (!recoveryRebootConfirmed) {
                        escalateFlashRecovery(partition, imagePath, QString());
                        return;
                    }
                }
                // 设备已重新出现（或 reboot-bootloader 明确成功且已过稳定期）。
                const int stable = flashTimeoutMs("ORANGE_FASTBOOT_RECOVERY_STABLE_MS", 1500);
                QTimer::singleShot(stable, taskContext, [this, generation, partition, imagePath]() {
                    if (!operationInProgress || generation != operationGeneration
                        || flashStep != FlashStep::WaitReappear) return;
                    runFlashProductProbe(partition, imagePath, true);
                });
                return;
            }
            if (presence == DeviceManager::TargetPresence::Absent) recoverySawAbsent = true;
            QTimer::singleShot(700, taskContext, [this, generation, partition, imagePath]() {
                pollFastbootReappearance(partition, imagePath, generation);
            });
        });
}

void DeviceFlashController::escalateFlashRecovery(const QString &partition,
                                               const QString &imagePath,
                                               const QString &output)
{
    if (!operationInProgress) return;
    if (!systemRecoveryUsed) {
        startSystemRecovery(partition, imagePath);
        return;
    }
    promptManualRecovery(partition, imagePath, output, true);
}

void DeviceFlashController::startSystemRecovery(const QString &partition,
                                            const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    systemRecoveryUsed = true;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = false;
    flashStep = FlashStep::SystemReboot;
    if (!setOperationLabel(QStringLiteral("USB 通道卡住，正在重启手机到系统…"))) return;
    const quint64 generation = operationGeneration;
    DeviceManager::instance()->quiesceDeviceChannels(taskContext,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            promptManualRecovery(partition, imagePath, QString(), true);
            return;
        }
        const int settle = flashTimeoutMs("ORANGE_FASTBOOT_RECOVERY_SETTLE_MS", 1000);
        QTimer::singleShot(settle, taskContext, [this, generation, partition, imagePath]() {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::SystemReboot) return;
            const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", 8000);
            runFastbootCommand({"reboot"}, timeout, timeout,
                QStringLiteral("正在重启手机到系统…"),
                [this, generation, partition, imagePath](const FastbootCommandResult &result) {
                    if (!operationInProgress || generation != operationGeneration) return;
                    if (result.startFailed || !result.released) {
                        promptManualRecovery(partition, imagePath, result.output, true);
                        return;
                    }
                    // 121/超时可能已经送达；继续等待系统启动，不重复发送重启命令。
                    waitForAdb(partition, imagePath);
                });
        });
    });
}

void DeviceFlashController::waitForAdb(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::WaitSystem;
    systemRecoveryClock.start();
    if (!setOperationLabel(QStringLiteral("等待手机进入系统并连接 ADB…"))) return;
    const quint64 generation = operationGeneration;
    QTimer::singleShot(1000, taskContext, [this, generation, partition, imagePath]() {
        if (!operationInProgress || generation != operationGeneration) return;
        pollAdbReappearance(partition, imagePath, generation);
    });
}

void DeviceFlashController::pollAdbReappearance(const QString &partition,
                                            const QString &imagePath,
                                            quint64 generation)
{
    if (!operationInProgress || generation != operationGeneration
        || flashStep != FlashStep::WaitSystem) return;
    const int window = flashTimeoutMs("ORANGE_SYSTEM_RECOVERY_ADB_TIMEOUT_MS", 90000);
    if (systemRecoveryClock.elapsed() >= window) {
        promptManualRecovery(partition, imagePath, QString(), true);
        return;
    }
    DeviceManager::instance()->probeTargetPresence(
        DeviceManager::ADB, operationSerial, taskContext,
        [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                 const QString &) {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::WaitSystem) return;
            if (presence == DeviceManager::TargetPresence::Present) {
                startAdbRebootBootloader(partition, imagePath);
                return;
            }
            QTimer::singleShot(1000, taskContext, [this, generation, partition, imagePath]() {
                if (!operationInProgress || generation != operationGeneration) return;
                pollAdbReappearance(partition, imagePath, generation);
            });
        });
}

void DeviceFlashController::startAdbRebootBootloader(const QString &partition,
                                                  const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::AdbReboot;
    if (!setOperationLabel(QStringLiteral("正在重新进入 Fastboot…"))) return;
    const quint64 generation = operationGeneration;
    const int timeout = flashTimeoutMs("ORANGE_ADB_REBOOT_TIMEOUT_MS", 8000);
    runFastbootCommand({"reboot", "bootloader"}, timeout, timeout,
        QStringLiteral("正在重新进入 Fastboot…"),
        [this, generation, partition, imagePath](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (result.startFailed || !result.released) {
                promptManualRecovery(partition, imagePath, result.output, true);
                return;
            }
            // adb reboot 报错也常常已经送达；以 Fastboot 是否重新出现为准。
            waitForSystemFastboot(partition, imagePath);
        }, true);
}

void DeviceFlashController::waitForSystemFastboot(const QString &partition,
                                               const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::WaitSystemFastboot;
    systemRecoveryClock.start();
    recoverySawAbsent = false;
    if (!setOperationLabel(QStringLiteral("等待手机重新进入 Fastboot…"))) return;
    const quint64 generation = operationGeneration;
    QTimer::singleShot(1500, taskContext, [this, generation, partition, imagePath]() {
        if (!operationInProgress || generation != operationGeneration) return;
        pollSystemFastbootReappearance(partition, imagePath, generation);
    });
}

void DeviceFlashController::pollSystemFastbootReappearance(const QString &partition,
                                                        const QString &imagePath,
                                                        quint64 generation)
{
    if (!operationInProgress || generation != operationGeneration
        || flashStep != FlashStep::WaitSystemFastboot) return;
    const int window = flashTimeoutMs("ORANGE_SYSTEM_RECOVERY_FASTBOOT_TIMEOUT_MS", 60000);
    if (systemRecoveryClock.elapsed() >= window) {
        promptManualRecovery(partition, imagePath, QString(), true);
        return;
    }
    DeviceManager::instance()->probeTargetPresence(
        DeviceManager::Fastboot, operationSerial, taskContext,
        [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                 const QString &) {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::WaitSystemFastboot) return;
            if (presence == DeviceManager::TargetPresence::Present) {
                if (!setOperationLabel(QStringLiteral("正在确认 Fastboot 稳定…"))) return;
                const int stable = flashTimeoutMs("ORANGE_SYSTEM_RECOVERY_STABLE_MS", 4000);
                QTimer::singleShot(stable, taskContext, [this, generation, partition, imagePath]() {
                    if (!operationInProgress || generation != operationGeneration
                        || flashStep != FlashStep::WaitSystemFastboot) return;
                    recoveryProbeFailures = 0;
                    runFlashProductProbe(partition, imagePath, true);
                });
                return;
            }
            QTimer::singleShot(700, taskContext, [this, generation, partition, imagePath]() {
                if (!operationInProgress || generation != operationGeneration) return;
                pollSystemFastbootReappearance(partition, imagePath, generation);
            });
        });
}

void DeviceFlashController::promptManualRecovery(const QString &partition,
                                              const QString &imagePath,
                                              const QString &output, bool finalFailure)
{
    QString text = QStringLiteral(
        "%1 分区刷写未确认成功。\n\n"
        "自动恢复没有成功，请按以下步骤操作：\n"
        "1. 长按电源键约 10 秒，让手机强制关机；\n"
        "2. 先正常开机进入系统，确认 USB 调试已开启并允许本机授权；\n"
        "3. 再按住音量减键和电源键，直到屏幕出现 Fastboot；\n"
        "4. 保持数据线直插主机后置 USB 口。\n\n"
        "完成后点击“已进入 Fastboot，重试”。").arg(partitionDisplayName(pendingFlashPartition));
    if (finalFailure) {
        text += QStringLiteral("\n\n自动恢复已结束，请先手动恢复设备。");
    }
    if (lastCommandReport.isEmpty() && !output.isEmpty()) {
        text += QStringLiteral("\n\n最近一次输出：\n") + outputTail(output);
    }
    text += flashDiagnosticText();
    requestConfirmation(QStringLiteral("需要手动恢复 Fastboot"), text,
                        QStringLiteral("已进入 Fastboot，重试"), QStringLiteral("取消"),
                        [this, partition, imagePath] {
        retryFlashAfterManualRecovery(partition, imagePath);
    });
}

void DeviceFlashController::retryFlashAfterManualRecovery(const QString &partition,
                                                       const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::RetryProbe;
    autoRecoveryUsed = false;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    if (!setOperationLabel(QStringLiteral("正在确认设备是否进入 Fastboot…"))) return;
    const quint64 generation = operationGeneration;
    DeviceManager::instance()->quiesceDeviceChannels(taskContext,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            finishWithMessage(MessageKind::Critical, "USB 通道仍被占用",
                QStringLiteral("旧的 fastboot 进程尚未退出，无法继续刷写。\n\n"
                               "请重新插拔数据线，或长按电源键约 10 秒后重新进入 Fastboot，再试一次。"));
            return;
        }
        DeviceManager::instance()->probeTargetPresence(
            DeviceManager::Fastboot, operationSerial, taskContext,
            [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                     const QString &reason) {
                if (!operationInProgress || generation != operationGeneration) return;
                if (presence != DeviceManager::TargetPresence::Present) {
                    finishWithMessage(MessageKind::Warning, "未检测到 Fastboot 设备",
                        reason.isEmpty() ? QStringLiteral("请确认手机已进入 Fastboot 模式并保持连接。")
                                         : reason);
                    return;
                }
                runFlashProductProbe(partition, imagePath, false);
            });
    });
}

void DeviceFlashController::rebootAfterFlash()
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::PostReboot;
    const quint64 generation = operationGeneration;
    if (!setOperationLabel(QStringLiteral("正在重启设备…"))) return;
    const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", 8000);
    runFastbootCommand({"reboot"}, timeout, timeout, QStringLiteral("正在重启设备…"),
        [this, generation](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (!result.startFailed && result.released && result.normalExit
                && result.exitCode == 0 && !result.timedOut) {
                finishOperation();
                return;
            }
            // 刷写已完成，但重启命令可能只是传输报错：复核后再决定是否提示。
            if (!setOperationLabel(QStringLiteral("正在确认设备状态…"))) return;
            const QString serial = operationSerial;
            const QString error = result.output;
            DeviceRebootSupport::confirm(taskContext, DeviceManager::Fastboot, serial,
                [this, generation] { return operationInProgress && generation == operationGeneration; },
                [this, error](DeviceRebootSupport::Outcome outcome) {
                if (outcome == DeviceRebootSupport::Outcome::LeftMode) {
                    finishOperation();
                    return;
                }
                finishWithMessage(MessageKind::Warning, QStringLiteral("刷写后重启失败"),
                    DeviceRebootSupport::failureMessage(QStringLiteral("镜像已写入，但"),
                        DeviceManager::Fastboot, error, outcome == DeviceRebootSupport::Outcome::Unknown));
            });
        });
}
