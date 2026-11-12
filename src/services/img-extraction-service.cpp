#include "img-extraction-service.h"

#include "asyncprocess.h"
#include "devicemanager.h"
#include "processmanager.h"
#include "resourceextractor.h"
#include <QDir>
#include <QFileInfo>

ImgExtractionService::ImgExtractionService(QObject *parent) : QObject(parent)
{
    m_watchdog.setObjectName(QStringLiteral("ImgExtractionWatchdog"));
    m_watchdog.setParent(this);
    m_watchdog.setSingleShot(true);
    connect(&m_watchdog, &QTimer::timeout, this, &ImgExtractionService::handleTimeout);
}

ImgExtractionService::~ImgExtractionService()
{
    m_watchdog.stop();
    if (m_process) {
        ProcessManager::disconnectBusiness(m_process);
        AsyncProcess::dispose(m_process);
    }
}

void ImgExtractionService::start(const QString &serial, const QString &desktop, int timeoutMs)
{
    if (running()) return;
    if (serial.trimmed().isEmpty()) {
        emit finished(QStringLiteral("未指定目标设备，未启动镜像提取。"), QString());
        return;
    }
    if (m_process) m_process->deleteLater();
    ++m_generation;
    m_serial = serial; m_desktop = desktop; m_timeoutMs = timeoutMs;
    m_outputDirectory.clear();
    m_process = ProcessManager::createProcess(this);
    m_process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    startCommand({"shell", "ls", "-t", "-1", "/sdcard/Download/*.img"}, true);
}

void ImgExtractionService::startCommand(const QStringList &arguments, bool listing)
{
    const QPointer<QProcess> process = m_process;
    const QString serial = m_serial;
    const quint64 generation = m_generation;
    const Stage verifyingStage = listing ? Stage::VerifyingListing : Stage::VerifyingPull;
    m_stage = verifyingStage;
    DeviceManager::instance()->verifyOperationTarget(DeviceManager::ADB, serial, this,
        [this, process, serial, generation, verifyingStage, arguments, listing](const QString &error) {
        if (!process || process != m_process || generation != m_generation || m_stage != verifyingStage) return;
        if (!error.isEmpty()) { finish(error); return; }
        m_stage = listing ? Stage::Listing : Stage::Pulling;
        ProcessManager::disconnectBusiness(process);
        ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, this,
                                         [this] { m_watchdog.start(m_timeoutMs); });
        ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, this,
                                         [this] { m_watchdog.start(m_timeoutMs); });
        ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process, generation](QProcess::ProcessError code) {
                if (process == m_process && generation == m_generation && code == QProcess::FailedToStart)
                    finish(process->errorString());
            });
        ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation, listing](int code, QProcess::ExitStatus status) {
                if (process != m_process || generation != m_generation) return;
                m_watchdog.stop();
                if (listing) listed(code, status);
                else pulled(code, status);
            });
        QStringList scopedArguments{"-s", serial};
        scopedArguments += arguments;
        m_watchdog.start(m_timeoutMs);
        process->start(ResourceExtractor::getAdbPath(), scopedArguments);
    });
}

void ImgExtractionService::finish(const QString &error, const QString &outputDirectory)
{
    if (!running()) return;
    // A finished observer may restart or delete this service synchronously.
    // Keep the signal arguments independent of its mutable member storage.
    const QString resultError = error;
    const QString resultDirectory = outputDirectory;
    m_watchdog.stop();
    if (m_process) ProcessManager::disconnectBusiness(m_process);
    m_stage = Stage::Idle;
    m_serial.clear();
    emit finished(resultError, resultDirectory);
}

void ImgExtractionService::handleTimeout()
{
    if (!m_process || !running() || m_stage == Stage::Stopping) return;
    m_stage = Stage::Stopping;
    m_watchdog.stop();
    const quint64 generation = m_generation;
    ProcessManager::disconnectBusiness(m_process);
    const auto complete = [this, generation] {
        if (generation != m_generation || m_stage != Stage::Stopping) return;
        finish(QStringLiteral("设备命令长时间无响应，已停止本地 ADB 命令。提取结果可能不完整，请检查后重试，不要刷入未完成的镜像。"));
    };
    if (m_process->state() == QProcess::NotRunning) { complete(); return; }
    AsyncProcess::waitForStopped({m_process}, this, -1, [complete](bool) { complete(); });
    m_process->kill();
}

void ImgExtractionService::listed(int code, QProcess::ExitStatus status)
{
    const QString output = QString::fromUtf8(m_process->readAllStandardOutput());
    const QString error = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
    if (status != QProcess::NormalExit || code != 0) {
        finish(error.isEmpty() ? QStringLiteral("检索失败，请检查设备连接或权限。") : error);
        return;
    }
    const QStringList files = output.split('\n', Qt::SkipEmptyParts);
    if (files.isEmpty()) {
        finish(QStringLiteral("手机 /sdcard/Download 目录下没有 .img 文件。"));
        return;
    }
    const QString latest = files.first().trimmed();
    if (!latest.startsWith(QStringLiteral("/sdcard/Download/")) || !latest.endsWith(QStringLiteral(".img"))
        || QFileInfo(latest).path() != QStringLiteral("/sdcard/Download")) {
        finish(QStringLiteral("设备返回的镜像路径无效，已停止提取。"));
        return;
    }
    m_outputDirectory = QDir(m_desktop).filePath(QStringLiteral("IMG"));
    if (m_desktop.isEmpty() || !QDir().mkpath(m_outputDirectory)) {
        finish(QStringLiteral("无法创建桌面 IMG 目录。"));
        return;
    }
    const QPointer<ImgExtractionService> guard(this);
    const quint64 generation = m_generation;
    emit pulling();
    if (!guard || generation != m_generation || m_stage != Stage::Listing) return;
    startCommand({"pull", latest, m_outputDirectory}, false);
}

void ImgExtractionService::pulled(int code, QProcess::ExitStatus status)
{
    const QString error = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
    const bool success = status == QProcess::NormalExit && code == 0;
    finish(success ? QString() : error.isEmpty()
        ? QStringLiteral("提取失败，请检查设备连接或权限。未完成的镜像不可用于刷写。") : error,
        success ? m_outputDirectory : QString());
}
