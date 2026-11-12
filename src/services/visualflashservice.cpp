#include "visualflashservice.h"

#include "deviceoperationlease.h"
#include "fastbootdiagnostics.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "resourceextractor.h"
#include "shellcommand.h"
#include "visualflashtable.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

namespace {

constexpr int kChunkSize = 1024 * 1024;          // 单次喂给 adb 的字节数
constexpr int kWriteHighWater = 4 * 1024 * 1024; // 未送出数据的上限，形成背压
constexpr int kIdleTimeoutMs = 120000;
constexpr int kTableTimeoutMs = 30000;

QString actionName(VisualFlash::JobKind kind)
{
    switch (kind) {
    case VisualFlash::JobKind::Flash:    return QStringLiteral("写入");
    case VisualFlash::JobKind::Erase:    return QStringLiteral("擦除");
    case VisualFlash::JobKind::Readback: return QStringLiteral("回读");
    case VisualFlash::JobKind::ReadTable:break;
    }
    return QStringLiteral("读取分区表");
}

}  // namespace

VisualFlashService::VisualFlashService(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<VisualFlash::TableSnapshot>("VisualFlash::TableSnapshot");
    m_adbPath = ResourceExtractor::getAdbPath();
    m_fastbootPath = ResourceExtractor::getFastbootPath();

    m_process = ProcessManager::createProcess(this);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    ProcessManager::connectBusiness(m_process, &QProcess::readyReadStandardOutput, this, &VisualFlashService::onStdout);
    ProcessManager::connectBusiness(m_process, &QProcess::readyReadStandardError, this, &VisualFlashService::onStderr);
    ProcessManager::connectBusiness(m_process, &QProcess::bytesWritten, this, &VisualFlashService::onBytesWritten);
    ProcessManager::connectBusiness(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &VisualFlashService::onProcessFinished);
    ProcessManager::connectBusiness(m_process, &QProcess::errorOccurred, this, &VisualFlashService::onProcessError);
    // 写入类作业要等进程真正启动后才有管道可写；started 是唯一的可靠起点。
    ProcessManager::connectBusiness(m_process, &QProcess::started, this, &VisualFlashService::pumpWrite);
    ProcessManager::connectBusiness(m_process, &QProcess::started, this, [this] {
        if (m_traceActive) {
            m_commandPid = m_process->processId();
            FastbootDiagnostics::CommandTrace trace;
            trace.source = QStringLiteral("visual-flash");
            trace.serial = m_serial;
            trace.arguments = m_commandArguments;
            trace.pid = m_commandPid;
            trace.reason = QStringLiteral("started");
            FastbootDiagnostics::record(trace);
        }
    });

    m_watchdog = new QTimer(this);
    m_watchdog->setSingleShot(true);
    connect(m_watchdog, &QTimer::timeout, this, &VisualFlashService::onWatchdog);

    m_rateTimer = new QTimer(this);
    m_rateTimer->setInterval(500);
    connect(m_rateTimer, &QTimer::timeout, this, &VisualFlashService::onRateTick);
}

VisualFlashService::~VisualFlashService()
{
    m_rateTimer->stop();
    m_watchdog->stop();
    if (m_process && m_process->state() != QProcess::NotRunning) {
        ProcessManager::disconnectBusiness(m_process);
        AsyncProcess::dispose(m_process);
    }
    closeStreams();
    DeviceOperationLease::release(this);
}

void VisualFlashService::configure(const QString &adbPath, const QString &fastbootPath)
{
    if (!adbPath.isEmpty()) m_adbPath = adbPath;
    if (!fastbootPath.isEmpty()) m_fastbootPath = fastbootPath;
}

void VisualFlashService::resetState()
{
    m_jobs.clear();
    m_index = -1;
    m_current = Job();
    m_eraseStage = EraseStage::Probe;
    m_stopRequested = false;
    m_retryWithRoot = false;
    m_failSeen = false;
    m_resultDetail.clear();
    m_currentBytes = 0;
    m_doneBytes = 0;
    m_totalBytes = 0;
    m_transferBytes = 0;
    m_lastRateBytes = 0;
    m_lastRateMs = 0;
    m_successCount = 0;
    m_failCount = 0;
    m_skipCount = 0;
    m_streaming = false;
    m_writeClosed = false;
    m_stdout.clear();
    m_stderr.clear();
    m_lineBuffer.clear();
    closeStreams();
}

bool VisualFlashService::begin(Task task, const QString &serial,
                               DeviceManager::DeviceMode mode, QString *error)
{
    if (isBusy()) {
        if (error) *error = QStringLiteral("已有可视刷写任务在执行，请等待其结束。");
        return false;
    }
    QString leaseError;
    const auto kind = mode == DeviceManager::Fastboot
        ? DeviceOperationLease::OperationKind::Fastboot : DeviceOperationLease::OperationKind::Generic;
    if (!DeviceOperationLease::acquire(this, &leaseError, kind)) {
        if (error) *error = leaseError;
        return false;
    }
    resetState();
    ++m_generation;
    m_task = task;
    m_taskName = actionName(task == Task::ReadTable ? VisualFlash::JobKind::ReadTable
                           : task == Task::Flash     ? VisualFlash::JobKind::Flash
                           : task == Task::Erase     ? VisualFlash::JobKind::Erase
                                                     : VisualFlash::JobKind::Readback);
    m_serial = serial;
    m_mode = mode;
    m_fastbootMode = mode == DeviceManager::Fastboot;
    m_role = Role::Preflight;
    m_clock.start();
    return true;
}

void VisualFlashService::stopProcessThen(std::function<void()> completed)
{
    if (m_stoppingProcess) return;
    m_watchdog->stop();
    m_rateTimer->stop();
    m_role = Role::None;
    if (!m_process || m_process->state() == QProcess::NotRunning) {
        completed();
        return;
    }
    m_stoppingProcess = true;
    m_process->kill();
    AsyncProcess::waitForStopped({m_process}, this, -1, [this, completed](bool) {
        m_stoppingProcess = false;
        completed();
    });
}

void VisualFlashService::failStart(const QString &message)
{
    finish(false, message);
}
bool VisualFlashService::readTable(QString *error)
{
    QString serialError;
    const QString serial = DeviceManager::instance()->uniqueDeviceSerial(&serialError);
    if (serial.isEmpty()) {
        if (error)
            *error = serialError.isEmpty() ? QStringLiteral("请连接唯一的设备后重试。")
                                           : serialError;
        return false;
    }
    const DeviceManager::DeviceMode mode = DeviceManager::instance()->currentMode();
    if (mode == DeviceManager::None) {
        if (error) *error = QStringLiteral("未检测到可操作的设备，请连接 USB 并确认已授权。");
        return false;
    }
    if (!begin(Task::ReadTable, serial, mode, error)) return false;
    emit log(stamp() + QStringLiteral("读取分区表 ..."));
    verifyTarget();
    return true;
}

bool VisualFlashService::start(const VisualFlash::Request &request, QString *error)
{
    if (isBusy()) {
        if (error) *error = QStringLiteral("已有可视刷写任务在执行，请等待其结束。");
        return false;
    }
    if (request.items.isEmpty()) {
        if (error) *error = QStringLiteral("请先勾选要操作的分区。");
        return false;
    }

    QString serialError;
    const QString serial = DeviceManager::instance()->uniqueDeviceSerial(&serialError);
    if (serial.isEmpty()) {
        if (error)
            *error = serialError.isEmpty() ? QStringLiteral("请连接唯一的设备后重试。")
                                           : serialError;
        return false;
    }
    const DeviceManager::DeviceMode mode = DeviceManager::instance()->currentMode();
    if (mode == DeviceManager::None) {
        if (error) *error = QStringLiteral("未检测到可操作的设备，请连接 USB 并确认已授权。");
        return false;
    }
    if (request.serial.isEmpty() || request.serial != serial ||
        (request.mode == QStringLiteral("ADB") ? mode != DeviceManager::ADB
         : !request.mode.startsWith(QStringLiteral("Fastboot")) || mode != DeviceManager::Fastboot)) {
        if (error) *error = QStringLiteral("目标设备或模式已变化，请重新读取分区表并确认。");
        return false;
    }
    if (request.kind == VisualFlash::JobKind::Readback && mode != DeviceManager::ADB) {
        if (error)
            *error = QStringLiteral("回读只能在开机 ADB 模式下进行；Fastboot 没有读取分区的命令。");
        return false;
    }

    if (request.kind == VisualFlash::JobKind::Flash ||
        request.kind == VisualFlash::JobKind::Erase) {
        const VisualFlash::Transport transport = mode == DeviceManager::ADB
                                                     ? VisualFlash::Transport::Adb
                                                     : VisualFlash::Transport::Fastboot;
        const VisualFlash::Operation operation =
            request.kind == VisualFlash::JobKind::Flash ? VisualFlash::Operation::Write
                                                        : VisualFlash::Operation::Erase;
        const QString blocked = VisualFlash::writeBlockedReason(
            request.items, request.protectPartitions, transport, operation);
        if (!blocked.isEmpty()) {
            if (error) *error = blocked;
            return false;
        }
    }

    QVector<Job> jobs;
    qint64 total = 0;
    for (const VisualFlash::PartitionEntry &item : request.items) {
        if (!VisualFlash::validPartitionName(item.name)) {
            if (error) *error = QStringLiteral("分区名不合法：%1").arg(item.name);
            return false;
        }
        Job job;
        job.name = item.name;
        job.imagePath = item.imagePath;
        job.blockPath = item.blockPath;
        job.bytes = item.bytes;
        if (mode == DeviceManager::ADB &&
            !VisualFlash::validBlockPath(item.blockPath, item.name)) {
            if (error)
                *error = QStringLiteral("分区 %1 的块设备路径不合法，请重新读取分区表。")
                             .arg(item.name);
            return false;
        }
        if (request.kind == VisualFlash::JobKind::Flash) {
            const QFileInfo image(item.imagePath);
            if (!image.isFile() || image.size() <= 0) {
                if (error)
                    *error = QStringLiteral("镜像文件不存在或为空：%1").arg(item.imagePath);
                return false;
            }
            if (item.bytes > 0 && image.size() > item.bytes) {
                if (error)
                    *error = QStringLiteral("镜像 %1（%2 字节）大于分区 %3（%4 字节），"
                                            "已拒绝写入。")
                                 .arg(image.fileName())
                                 .arg(image.size())
                                 .arg(item.name)
                                 .arg(item.bytes);
                return false;
            }
            job.bytes = image.size();
        }
        total += job.bytes;
        jobs.append(job);
    }

    if (request.kind == VisualFlash::JobKind::Readback) {
        if (request.outputDirectory.trimmed().isEmpty()) {
            if (error) *error = QStringLiteral("请选择回读镜像的保存目录。");
            return false;
        }
        QDir dir(request.outputDirectory);
        if (!dir.exists() && !QDir().mkpath(request.outputDirectory)) {
            if (error) *error = QStringLiteral("无法创建回读目录：%1").arg(request.outputDirectory);
            return false;
        }
    }

    if (request.kind == VisualFlash::JobKind::Readback) {
        if (request.extension != QStringLiteral(".img") && request.extension != QStringLiteral(".bin")) {
            if (error) *error = QStringLiteral("回读格式无效。");
            return false;
        }
        for (const Job &job : jobs) {
            const QFileInfo target(QDir(request.outputDirectory).filePath(job.name + request.extension));
            if (target.exists() || target.isSymLink()) {
                if (error) *error = QStringLiteral("备份文件已存在，未覆盖：%1。请选择新的保存目录。").arg(target.fileName());
                return false;
            }
        }
    }

    Task task = request.kind == VisualFlash::JobKind::Flash     ? Task::Flash
                : request.kind == VisualFlash::JobKind::Erase   ? Task::Erase
                : request.kind == VisualFlash::JobKind::Readback ? Task::Readback
                                                                 : Task::ReadTable;
    if (task == Task::ReadTable) return readTable(error);
    if (!begin(task, serial, mode, error)) return false;

    m_jobs = jobs;
    // resetState() 用 -1 表示"没有当前作业"，进入执行前必须显式归零，
    // 否则 startNextItem() 会按 -1 取作业并越界。
    m_index = 0;
    m_totalBytes = total;
    m_outputDirectory = request.outputDirectory;
    m_extension = request.extension.isEmpty() ? QStringLiteral(".img") : request.extension;
    m_clock.start();
    m_lastRateMs = 0;
    m_lastRateBytes = 0;
    m_rateTimer->start();

    emit log(stamp() + QStringLiteral("准备处理 %1 个分区 ...").arg(m_jobs.size()));
    verifyTarget();
    return true;
}

void VisualFlashService::stop()
{
    if (!isBusy() || m_stopRequested) return;
    m_stopRequested = true;
    if (m_task == Task::Readback && m_role == Role::Item) {
        emit log(stamp() + QStringLiteral("已请求停止，正在中止当前回读 ..."));
        stopProcessThen([this] {
            completeItem(false, QStringLiteral("已按用户请求停止，未完成的镜像已删除。"));
        });
        return;
    }
    emit log(stamp() + QStringLiteral("已请求停止，将在当前分区处理完成后停止后续分区。"));
}

void VisualFlashService::verifyTarget()
{
    const DeviceManager::DeviceMode mode = m_mode;
    const quint64 generation = m_generation;
    DeviceManager::instance()->verifyOperationTarget(mode, m_serial, this,
        [this, mode, generation](const QString &error) {
        if (m_task == Task::Idle || generation != m_generation) return;
        if (!error.isEmpty()) {
            failStart(error);
            return;
        }
        if (m_task == Task::ReadTable) {
            startTableCommand();
        } else if (mode == DeviceManager::ADB) {
            checkRoot();
        } else {
            startNextItem();
        }
    });
}

void VisualFlashService::checkRoot()
{
    m_role = Role::Preflight;
    emit log(stamp() + QStringLiteral("检查 Root 权限 ..."));
    runAdb({QStringLiteral("shell"), ShellCommand::asRoot(QStringLiteral("id -u"))}, 20000);
}

void VisualFlashService::startTableCommand()
{
    m_role = Role::Preflight;
    if (m_fastbootMode) {
        m_stdout.clear();
        m_stderr.clear();
        emit log(stamp() + QStringLiteral("执行 getvar all ..."));
        runFastboot({QStringLiteral("getvar"), QStringLiteral("all")}, kTableTimeoutMs);
        return;
    }
    emit log(stamp() + (m_retryWithRoot
                            ? QStringLiteral("改用 su 重新读取分区表 ...")
                            : QStringLiteral("读取 by-name 与 /proc/partitions ...")));
    const QString script = VisualFlash::adbTableScript();
    runAdb({QStringLiteral("shell"),
            m_retryWithRoot ? ShellCommand::asRoot(script) : script},
           kTableTimeoutMs);
}

void VisualFlashService::startNextItem()
{
    if (m_task == Task::Idle) return;
    if (m_stopRequested) {
        skipRemaining();
        finish(false, summaryText(false));
        return;
    }
    if (m_index < 0 || m_index >= m_jobs.size()) {
        const bool success = m_failCount == 0;
        finish(success, summaryText(success));
        return;
    }

    m_current = m_jobs.at(m_index);
    m_currentBytes = m_current.bytes;
    m_transferBytes = 0;
    m_discardedBytes = 0;
    m_bytesFed = 0;
    m_writeClosed = false;
    m_eraseStage = EraseStage::Probe;
    m_failSeen = false;
    m_resultDetail.clear();
    m_lineBuffer.clear();
    m_stdout.clear();
    m_stderr.clear();
    m_streaming = false;
    m_role = Role::Item;

    emit itemStarted(m_current.name, actionName(m_task == Task::Flash     ? VisualFlash::JobKind::Flash
                                               : m_task == Task::Erase   ? VisualFlash::JobKind::Erase
                                                                         : VisualFlash::JobKind::Readback));
    switch (m_task) {
    case Task::Flash:    startFlashItem(m_current); break;
    case Task::Readback: startReadbackItem(m_current); break;
    case Task::Erase:    startEraseItem(m_current); break;
    case Task::ReadTable:
    case Task::Idle:     break;
    }
}

bool VisualFlashService::openInput(const Job &job)
{
    m_input = new QFile(job.imagePath, this);
    if (!m_input->open(QIODevice::ReadOnly)) {
        delete m_input;
        m_input = nullptr;
        return false;
    }
    return true;
}

bool VisualFlashService::openOutput(const Job &job)
{
    const QString path = QDir(m_outputDirectory)
                             .filePath(job.name + m_extension);
    // 唯一暂存文件 + 不覆盖目标的 rename，防止预检后出现的同名备份被替换。
    const QFileInfo target(path);
    if (target.exists() || target.isSymLink()) return false;
    m_outputPath = path;
    m_output.reset(new QTemporaryFile(QDir(m_outputDirectory).filePath(QStringLiteral(".readback-XXXXXX"))));
    return m_output->open();
}

void VisualFlashService::startFlashItem(const Job &job)
{
    if (m_fastbootMode) {
        runFastboot({QStringLiteral("flash"), job.name, job.imagePath}, 900000);
        return;
    }
    if (VisualFlash::isSparseImage(job.imagePath)) {
        completeItem(false, QStringLiteral("ADB 模式不支持 sparse 镜像，请解包为 raw 镜像。"));
        return;
    }
    if (!openInput(job)) {
        completeItem(false, QStringLiteral("无法读取镜像文件。"));
        return;
    }
    const QString command =
        ShellCommand::asRoot(QStringLiteral("dd of=%1 bs=4M && sync").arg(job.blockPath));
    m_streaming = true;
    runAdb({QStringLiteral("exec-in"), command}, kIdleTimeoutMs);
    pumpWrite();
}

void VisualFlashService::startReadbackItem(const Job &job)
{
    if (!openOutput(job)) {
        completeItem(false, QStringLiteral("无法创建本地镜像文件。"));
        return;
    }
    QString dd;
    if (job.bytes > 0) {
        // 按分区大小限定块数：设备端只读这么多，接收端再按同一长度截断 dd 统计。
        const qint64 blockSize = 4LL * 1024 * 1024;
        const qint64 blocks = (job.bytes + blockSize - 1) / blockSize;
        dd = QStringLiteral("dd if=%1 bs=4M count=%2").arg(job.blockPath).arg(blocks);
    } else {
        // 长度未知时接收端无法裁剪，只能让 dd 不打印统计信息。
        dd = QStringLiteral("dd if=%1 bs=4M status=none").arg(job.blockPath);
    }
    const QString command = ShellCommand::asRoot(dd);
    m_streaming = true;
    runAdb({QStringLiteral("exec-out"), command}, kIdleTimeoutMs);
}

void VisualFlashService::startEraseItem(const Job &job)
{
    if (m_fastbootMode) {
        runFastboot({QStringLiteral("erase"), job.name}, 600000);
        return;
    }
    m_eraseStage = EraseStage::Probe;
    const QString command =
        ShellCommand::asRoot(QStringLiteral("blkdiscard -f %1").arg(job.blockPath));
    runAdb({QStringLiteral("shell"), command}, 60000);
}

void VisualFlashService::startEraseFill(const Job &job)
{
    m_eraseStage = EraseStage::Fill;
    m_streaming = true;
    m_transferBytes = 0;
    m_bytesFed = 0;
    m_writeClosed = false;
    emit log(stamp() + QStringLiteral("%1 不支持 blkdiscard，改用零填充并显示进度。")
                           .arg(job.name));
    const QString command =
        ShellCommand::asRoot(QStringLiteral("dd of=%1 bs=4M && sync").arg(job.blockPath));
    runAdb({QStringLiteral("exec-in"), command}, kIdleTimeoutMs);
    pumpWrite();
}

void VisualFlashService::runAdb(const QStringList &arguments, int timeoutMs)
{
    if (!m_process) return;
    m_writeClosed = false;
    m_stdout.clear();
    m_stderr.clear();
    m_lineBuffer.clear();
    m_decoder.resetState();
    m_process->setWorkingDirectory(QFileInfo(m_adbPath).absolutePath());
    m_process->setProgram(m_adbPath);
    QStringList args{QStringLiteral("-s"), m_serial};
    args += arguments;
    m_process->setArguments(args);
    m_process->start();
    armWatchdog(timeoutMs);
}

void VisualFlashService::runFastboot(const QStringList &arguments, int timeoutMs)
{
    const quint64 generation = m_generation;
    DeviceOperationLease::whenReady(this, [this, generation, arguments, timeoutMs](bool ready) {
        if (!m_process || m_task == Task::Idle || generation != m_generation) return;
        const QString blocked = DeviceOperationLease::commandError(DeviceOperationLease::OperationKind::Fastboot);
        if (!ready || !blocked.isEmpty() || m_stopRequested) {
            const QString reason = !ready ? QStringLiteral("后台设备查询未能安全结束，未发送命令。")
                : !blocked.isEmpty() ? blocked : QStringLiteral("已请求停止，未发送下一条命令。");
            FastbootDiagnostics::recordEvent(QStringLiteral("visual-flash"), m_serial, reason);
            failStart(reason);
            return;
        }
        m_writeClosed = false;
        m_stdout.clear();
        m_stderr.clear();
        m_lineBuffer.clear();
        m_decoder.resetState();
        m_process->setWorkingDirectory(QFileInfo(m_fastbootPath).absolutePath());
        m_process->setProgram(m_fastbootPath);
        QStringList args{QStringLiteral("-s"), m_serial};
        args += arguments;
        m_process->setArguments(args);
        m_commandArguments = args;
        m_commandPid = 0;
        m_commandClock.start();
        m_traceActive = true;
        m_process->start();
        armWatchdog(timeoutMs);
    });
}

void VisualFlashService::recordFastbootResult(int code, const QString &reason)
{
    if (!m_traceActive) return;
    m_traceActive = false;
    FastbootDiagnostics::CommandTrace trace;
    trace.source = QStringLiteral("visual-flash");
    trace.serial = m_serial;
    trace.arguments = m_commandArguments;
    trace.pid = m_commandPid;
    trace.elapsedMs = m_commandClock.isValid() ? m_commandClock.elapsed() : 0;
    trace.exitCode = code;
    trace.reason = reason;
    trace.output = QString::fromUtf8(m_stdout + m_stderr);
    FastbootDiagnostics::record(trace);
}

void VisualFlashService::armWatchdog(int timeoutMs)
{
    if (timeoutMs > 0)
        m_watchdog->start(timeoutMs);
    else
        m_watchdog->stop();
}

void VisualFlashService::pumpWrite()
{
    if (!m_streaming || !m_process || m_process->state() != QProcess::Running || m_writeClosed)
        return;

    while (m_process->bytesToWrite() < kWriteHighWater) {
        const qint64 remaining = m_currentBytes - m_bytesFed;
        if (remaining <= 0) break;
        QByteArray chunk;
        if (m_task == Task::Erase) {
            chunk = QByteArray(int(qMin<qint64>(kChunkSize, remaining)), '\0');
        } else {
            if (!m_input) break;
            chunk = m_input->read(qMin<qint64>(kChunkSize, remaining));
            if (chunk.isEmpty()) {
                m_failSeen = true;
                m_resultDetail = QStringLiteral("镜像文件读取提前结束，写入可能不完整。");
                if (m_process->state() != QProcess::NotRunning) m_process->kill();
                return;
            }
        }
        const qint64 written = m_process->write(chunk);
        if (written <= 0) break;
        if (written < chunk.size() && m_input)
            m_input->seek(m_input->pos() - (chunk.size() - written));
        m_bytesFed += written;
        m_transferBytes = m_bytesFed;
        m_watchdog->start(kIdleTimeoutMs);
        updateProgress(m_currentBytes > 0 ? double(m_bytesFed) / double(m_currentBytes) : 0.0);
    }

    if (m_bytesFed >= m_currentBytes && m_currentBytes > 0) {
        m_process->closeWriteChannel();
        m_writeClosed = true;
    }
}

void VisualFlashService::onBytesWritten(qint64)
{
    m_watchdog->start(kIdleTimeoutMs);
    pumpWrite();
}

void VisualFlashService::consumeReadback(const QByteArray &data)
{
    if (data.isEmpty()) return;
    qint64 keep = data.size();
    if (m_currentBytes > 0) {
        const qint64 remaining = m_currentBytes - m_transferBytes;
        if (remaining <= 0) {
            // 设备端 dd 会把 "N+M records in/out ..." 打印到 stdout，
            // 超过分区长度的部分不是镜像数据，直接丢弃。
            m_discardedBytes += data.size();
            return;
        }
        keep = qMin<qint64>(keep, remaining);
    }
    if (keep > 0 && m_output && m_output->isOpen()) {
        const QByteArray chunk = data.left(int(keep));
        if (m_output->write(chunk) != chunk.size()) {
            m_failSeen = true;
            m_resultDetail = QStringLiteral("写入本地文件失败，请检查磁盘空间。");
            return;
        }
        m_transferBytes += keep;
    }
    if (keep < data.size()) m_discardedBytes += data.size() - keep;
    m_watchdog->start(kIdleTimeoutMs);
    updateProgress(m_currentBytes > 0
                       ? double(m_transferBytes) / double(m_currentBytes)
                       : 0.0);
}

void VisualFlashService::onStdout()
{
    const QByteArray data = m_process->readAllStandardOutput();
    if (data.isEmpty()) return;

    if (m_task == Task::Readback && m_role == Role::Item) {
        consumeReadback(data);
        return;
    }

    m_stdout.append(data);
    if (m_stdout.size() > 4 * 1024 * 1024) m_stdout = m_stdout.right(1024 * 1024);
    m_watchdog->start(kIdleTimeoutMs);
    if (!m_fastbootMode || m_role != Role::Item) return;

    m_lineBuffer += m_decoder(data);
    m_lineBuffer.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    int start = 0;
    for (int i = 0; i < m_lineBuffer.size(); ++i) {
        if (m_lineBuffer.at(i) != QLatin1Char('\n')) continue;
        applyFastbootLine(m_lineBuffer.mid(start, i - start));
        start = i + 1;
    }
    if (start > 0) m_lineBuffer.remove(0, start);
}

void VisualFlashService::onStderr()
{
    const QByteArray data = m_process->readAllStandardError();
    if (data.isEmpty()) return;
    m_stderr.append(data);
    if (m_stderr.size() > 512 * 1024) m_stderr = m_stderr.right(128 * 1024);
    m_watchdog->start(kIdleTimeoutMs);
    if (!m_fastbootMode) return;

    const QString text = QString::fromUtf8(data).replace(QLatin1Char('\r'), QLatin1Char('\n'));
    for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        applyFastbootLine(line);
}

void VisualFlashService::applyFastbootLine(const QString &line)
{
    const VisualFlash::FastbootLine parsed = VisualFlash::parseFastbootLine(line);
    switch (parsed.kind) {
    case VisualFlash::FastbootLine::Failed:
        m_failSeen = true;
        m_resultDetail = parsed.detail;
        break;
    case VisualFlash::FastbootLine::Sending:
        if (parsed.bytes > 0) m_currentBytes = qMax(m_currentBytes, parsed.bytes);
        m_transferBytes = qint64(double(m_currentBytes) * 0.35);
        updateProgress(0.35);
        emit progressInfoChanged(QStringLiteral("发送 %1 | Time:%2s")
                                     .arg(parsed.partition)
                                     .arg(m_clock.elapsed() / 1000));
        break;
    case VisualFlash::FastbootLine::Writing:
        m_transferBytes = qint64(double(m_currentBytes) * 0.75);
        updateProgress(0.75);
        emit progressInfoChanged(QStringLiteral("写入 %1 | Time:%2s")
                                     .arg(parsed.partition)
                                     .arg(m_clock.elapsed() / 1000));
        break;
    case VisualFlash::FastbootLine::Erasing:
        updateProgress(0.5);
        emit progressInfoChanged(QStringLiteral("擦除 %1 | Time:%2s")
                                     .arg(parsed.partition)
                                     .arg(m_clock.elapsed() / 1000));
        break;
    case VisualFlash::FastbootLine::Okay:
    case VisualFlash::FastbootLine::Other:
        break;
    }
}

void VisualFlashService::onProcessFinished(int code, QProcess::ExitStatus status)
{
    if (!m_process) return;
    // 收尾时可能还有未通过 readyRead 送达的数据；二进制通道直接落盘。
    if (m_task == Task::Readback && m_role == Role::Item) {
        consumeReadback(m_process->readAllStandardOutput());
    } else {
        m_stdout.append(m_process->readAllStandardOutput());
    }
    m_stderr.append(m_process->readAllStandardError());
    recordFastbootResult(code, FastbootDiagnostics::failureName(FastbootDiagnostics::classify(
        QString::fromUtf8(m_stdout + m_stderr), false, false, code, status == QProcess::NormalExit)));
    if (m_fastbootMode && FastbootDiagnostics::isTransportFailure(QString::fromUtf8(m_stdout + m_stderr))) {
        m_stopRequested = true;
        m_failSeen = true;
        if (m_resultDetail.isEmpty())
            m_resultDetail = QStringLiteral("Fastboot 通信失败，已停止后续查询与刷写，请检查连接后重试。");
        if (m_role == Role::Preflight) {
            failStart(m_resultDetail);
            return;
        }
    }

    const bool normal = status == QProcess::NormalExit && code == 0;
    if (m_role == Role::Preflight) {
        const QString output = QString::fromUtf8(m_stdout + m_stderr).trimmed();
        if (m_task == Task::ReadTable) {
            handleTableResult(code, normal);
            return;
        }
        if (m_task == Task::Idle) return;
        if (output != QStringLiteral("0")) {
            failStart(QStringLiteral("ADB 模式下写入、擦除与回读需要 Root 权限；"
                                     "请在手机上授予 su 后重试。"));
            return;
        }
        emit log(stamp() + QStringLiteral("已获得 Root 权限。"));
        m_role = Role::Item;
        startNextItem();
        return;
    }
    if (m_role == Role::None) return;
    if (m_role != Role::Item) return;
    handleItemResult(code, normal);
}

void VisualFlashService::onProcessError(QProcess::ProcessError error)
{
    if (m_stoppingProcess) return;
    if (error != QProcess::FailedToStart) return;
    recordFastbootResult(-1, QStringLiteral("start-failure"));
    if (m_fastbootMode) m_stopRequested = true;
    const QString message = QStringLiteral("无法启动 %1：%2")
                                .arg(m_fastbootMode ? QStringLiteral("fastboot")
                                                    : QStringLiteral("adb"),
                                     m_process ? m_process->errorString() : QString());
    if (m_role == Role::Item)
        completeItem(false, message);
    else
        failStart(message);
}

void VisualFlashService::onWatchdog()
{
    if (m_task == Task::Idle || m_stoppingProcess) return;
    recordFastbootResult(-1, QStringLiteral("application-timeout"));
    if (m_fastbootMode) m_stopRequested = true;
    const bool item = m_role == Role::Item;
    const QString message = QStringLiteral("命令超时（%1 秒无响应），已终止。"
                                           "请检查设备连接、Root 授权与镜像大小。")
                                .arg(kIdleTimeoutMs / 1000);
    stopProcessThen([this, item, message] {
        if (item) completeItem(false, message);
        else failStart(message);
    });
}
void VisualFlashService::onRateTick()
{
    if (m_task == Task::Idle) return;
    const qint64 now = m_clock.elapsed();
    const qint64 delta = m_transferBytes - m_lastRateBytes;
    const qint64 span = now - m_lastRateMs;
    m_lastRateBytes = m_transferBytes;
    m_lastRateMs = now;
    if (span <= 0) return;
    if (m_currentBytes <= 0) {
        emit progressInfoChanged(QStringLiteral("Time:%1s").arg(now / 1000));
        return;
    }
    const double rate = double(delta) * 1000.0 / double(span);
    emit progressInfoChanged(QStringLiteral("%1/s | Time:%2s")
                                 .arg(VisualFlash::formatBytes(qint64(rate)))
                                 .arg(now / 1000));
}

void VisualFlashService::handleTableResult(int code, bool normal)
{
    const QString output = QString::fromUtf8(m_stdout + m_stderr);
    if (m_fastbootMode) {
        if (!normal || FastbootDiagnostics::classify(output, false, false, code) != FastbootDiagnostics::FailureKind::None) {
            finish(false, QStringLiteral("Fastboot 分区表读取失败，未采用不完整的返回结果。"));
            return;
        }
        const VisualFlash::TableSnapshot table =
            VisualFlash::parseFastbootTable(m_serial, output);
        if (table.partitions.isEmpty()) {
            finish(false, QStringLiteral("未读取到分区表：请确认设备处于 Fastboot 或 FastbootD 模式。"));
            return;
        }
        emit tableReady(table);
        finish(true, QStringLiteral("分区表读取完成，共 %1 个分区。").arg(table.partitions.size()));
        return;
    }

    VisualFlash::TableSnapshot table;
    QString error;
    if (!VisualFlash::parseAdbTable(output, &table, &error)) {
        if (!m_retryWithRoot) {
            m_retryWithRoot = true;
            emit log(stamp() + error + QStringLiteral(" 改用 su 重试。"));
            startTableCommand();
            return;
        }
        finish(false, error);
        return;
    }
    table.serial = m_serial;
    emit tableReady(table);
    finish(true, QStringLiteral("分区表读取完成，共 %1 个分区。").arg(table.partitions.size()));
}

void VisualFlashService::handleItemResult(int code, bool normal)
{
    const QString stderrText = QString::fromUtf8(m_stderr).trimmed();
    const QString streamError = VisualFlash::streamErrorLine(stderrText);
    if (m_task == Task::Erase && !m_fastbootMode && m_eraseStage == EraseStage::Probe) {
        if (normal && !m_failSeen && streamError.isEmpty()) {
            completeItem(true, QStringLiteral("TRIM 擦除完成"));
            return;
        }
        if (m_currentBytes > 0) {
            startEraseFill(m_current);
            return;
        }
        completeItem(false, !streamError.isEmpty()
                                ? QStringLiteral("设备端报告错误：%1").arg(streamError)
                                : stderrText.isEmpty()
                                      ? QStringLiteral("该分区不支持 TRIM 擦除，且无法获取分区大小。")
                                      : stderrText);
        return;
    }

    const bool writeTask = m_task == Task::Flash || m_task == Task::Erase;
    bool success = normal && !m_failSeen && !(writeTask && !streamError.isEmpty());
    QString detail = m_resultDetail;
    if (m_task == Task::Readback) {
        if (success && m_currentBytes > 0 && m_transferBytes != m_currentBytes) {
            success = false;
            detail = QStringLiteral("读取长度与分区大小不一致（%1 / %2）。")
                         .arg(VisualFlash::formatBytes(m_transferBytes),
                              VisualFlash::formatBytes(m_currentBytes));
        } else if (success && m_transferBytes <= 0) {
            success = false;
            detail = QStringLiteral("没有读到任何数据，请确认该分区块设备存在并已授予 Root。");
        } else if (success) {
            detail = QStringLiteral("已保存 %1")
                         .arg(VisualFlash::formatBytes(m_transferBytes));
            if (m_discardedBytes > 0)
                detail += QStringLiteral("，已忽略 dd 统计输出 %1 字节")
                              .arg(m_discardedBytes);
        }
    } else if (!m_fastbootMode && (m_task == Task::Flash || m_eraseStage == EraseStage::Fill)) {
        if (success && m_bytesFed != m_currentBytes) {
            success = false;
            detail = QStringLiteral("喂入数据不完整（%1 / %2）。")
                         .arg(VisualFlash::formatBytes(m_bytesFed),
                              VisualFlash::formatBytes(m_currentBytes));
        } else if (success && m_process && m_process->bytesToWrite() > 0) {
            success = false;
            detail = QStringLiteral("仍有数据未送达 adb，写入结果无法确认。");
        }
    }

    if (!success && detail.isEmpty()) {
        if (!streamError.isEmpty())
            detail = QStringLiteral("设备端报告错误：%1").arg(streamError);
        else if (!stderrText.isEmpty())
            detail = QStringLiteral("失败：%1").arg(stderrText.left(240));
        else
            detail = QStringLiteral("命令返回 %1，写入结果无法确认。").arg(code);
    }
    if (success && detail.isEmpty() && m_task == Task::Flash)
        detail = QStringLiteral("写入完成（未做写后校验）");
    completeItem(success, detail);
}

void VisualFlashService::completeItem(bool success, const QString &detail)
{
    QString resultDetail = detail;
    m_watchdog->stop();
    m_streaming = false;
    m_writeClosed = true;
    m_role = Role::None;

    if (m_output) {
        if (success && m_output->isOpen()) {
            if (!m_output->flush()) {
                success = false;
                resultDetail = QStringLiteral("回读文件保存失败：%1").arg(m_output->errorString());
            } else {
                m_output->close();
                if (!m_output->rename(m_outputPath)) {
                    success = false;
                    resultDetail = QStringLiteral("无法发布回读文件（目标可能已存在），已保留原文件并删除本次半成品：%1").arg(m_outputPath);
                } else {
                    m_output->setAutoRemove(false);
                }
            }
        }
    }
    closeStreams();

    if (success) {
        ++m_successCount;
        m_doneBytes += m_currentBytes;
        updateProgress(0.0);
    } else {
        ++m_failCount;
        m_doneBytes += m_transferBytes;
    }
    emit itemFinished(m_current.name, success, resultDetail);
    ++m_index;
    QTimer::singleShot(0, this, &VisualFlashService::startNextItem);
}

void VisualFlashService::skipRemaining()
{
    while (m_index < m_jobs.size()) {
        const Job job = m_jobs.at(m_index);
        ++m_index;
        ++m_skipCount;
        emit itemFinished(job.name, false, QStringLiteral("已跳过"));
    }
}

void VisualFlashService::finish(bool success, const QString &summary)
{
    ++m_generation;
    stopProcessThen([this, success, summary] {
        closeStreams();
        m_task = Task::Idle;
        DeviceOperationLease::release(this);
        emit finished(success, summary);
    });
}
QString VisualFlashService::summaryText(bool success) const
{
    QStringList parts;
    parts << QStringLiteral("成功 %1 个").arg(m_successCount);
    parts << QStringLiteral("失败 %1 个").arg(m_failCount);
    if (m_skipCount > 0) parts << QStringLiteral("已跳过 %1 个").arg(m_skipCount);
    const QString action = m_task == Task::Flash     ? QStringLiteral("写入")
                           : m_task == Task::Erase   ? QStringLiteral("擦除")
                           : m_task == Task::Readback ? QStringLiteral("回读")
                                                      : QStringLiteral("读取");
    QString summary = QStringLiteral("%1%2：%3。")
        .arg(action, success ? QStringLiteral("完成") : QStringLiteral("结束"),
             parts.join(QStringLiteral("，")));
    if (success && m_task == Task::Flash)
        summary += QStringLiteral("未做写后校验，请以设备实际启动结果为准。");
    return summary;
}

void VisualFlashService::updateProgress(double fraction)
{
    const int percent = VisualFlash::weightedPercent(m_doneBytes, m_currentBytes,
                                                     m_totalBytes, fraction);
    emit progressChanged(percent < 0 ? -1 : qMin(percent, 99));
}

void VisualFlashService::closeStreams()
{
    if (m_input) {
        if (m_input->isOpen()) m_input->close();
        m_input->deleteLater();
        m_input = nullptr;
    }
    m_output.reset();
    m_outputPath.clear();
}
