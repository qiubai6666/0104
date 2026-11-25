#include "app-logging.h"
#include "deviceoperationlease.h"
#include "configwindow.h"
#include "externallauncher.h"
#include "mirrorcomparedialog.h"
#include "ougacommandrunner.h"
#include "processmanager.h"
#include "resourceextractor.h"
#include "uihelper.h"
#include <QApplication>
#include <QScreen>
#include <QGuiApplication>
#include <QFile>
#include <QTextStream>
#include <QUrl>
#include <QDesktopServices>
#include <QFileInfo>
#include <QDir>
#include <QTimer>

namespace {
QString configFileUrl()
{
    return QStringLiteral("https://gitee.com/qiuabi19/orange-box/raw/master/download_config.txt");
}
}  // namespace

bool ConfigWindow::isSafeFileName(const QString &fileName)
{
    if (fileName.isEmpty() || fileName.contains("..") || fileName.endsWith('.')
        || fileName.endsWith(' ') || QDir::isAbsolutePath(fileName)) return false;
    const QString forbidden = QStringLiteral("<>:\"/\\|?*");
    for (const QChar ch : fileName) {
        if (ch.unicode() < 32 || forbidden.contains(ch)) return false;
    }
    // Windows device names remain reserved even with an extension.
    const QString base = fileName.section('.', 0, 0).toUpper();
    if (QStringList{"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}.contains(base)) return false;
    if (base.size() == 4 && (base.startsWith("COM") || base.startsWith("LPT"))
        && QStringLiteral("123456789¹²³").contains(base.at(3))) return false;
    return QFileInfo(fileName).fileName() == fileName;
}
ConfigWindow::ConfigWindow(QWidget *parent)
    : QWidget(parent)
    , extractProcess(nullptr)
    , pendingToolId(0)
{
    if (!parentWidget()) {
        // 独立窗口：无边框、置顶；嵌入控制中心面板时保持普通子控件。
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground);
    }

    // 设置窗口标题
    setWindowTitle("配置");

    // 先检查配置文件是否存在
    QString qiubaiPath = ResourceExtractor::getResourcePath();
    QString configPath = qiubaiPath + "/download_config.txt";

    // 配置文件缺失时触发异步下载（通常启动预热已提前下载好），
    // 窗口立即显示占位文字，配置到达后自动刷新按钮，不再阻塞 UI。
    if (!QFile::exists(configPath)) {
        qCDebug(AppLogging::configuration()) << "配置文件不存在，开始下载...";
        downloadConfig();
    }

    setupUI();
}

ConfigWindow::~ConfigWindow()
{
    // The service cancels this window subscription on QObject destruction.
    if (extractProcess) {
        ProcessManager::disconnectBusiness(extractProcess);
        extractProcess->kill();
        extractProcess->deleteLater();
    }
}

void ConfigWindow::setupUI()
{
    mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(0, 0, 0, 0);

    // 先加载配置文件
    loadConfigFile();

    QStringList buttonTexts;

    // 前 DownloadOptionCount 个按钮来自配置，其余按钮保持固定。
    for (int id = 1; id <= DownloadOptionCount; ++id) {
        QString displayName = QString("配置选项%1").arg(id);
        if (configData.contains(id)) {
            const QString fullName = configData.value(id).fileName;
            const int dotIndex = fullName.lastIndexOf('.');
            displayName = (dotIndex > 0) ? fullName.left(dotIndex) : fullName;
        }
        buttonTexts.append(displayName);
        originalButtonTexts[id] = displayName;
    }

    // 其余按钮固定
    buttonTexts.append("GeekFlashTool");
    buttonTexts.append("123网盘");
    buttonTexts.append("打开NDM");
    buttonTexts.append("镜像对比");
    buttonTexts.append("打开配置目录");

    buttons = UIHelper::createDrawerButtons(this, mainLayout,
        QStringLiteral("配置与工具"), QStringLiteral(""), buttonTexts,
        6, QStringLiteral("下载资源"), QStringLiteral("外部工具"),
        parentWidget() == nullptr,
        QStringList{"hard-drive", "smartphone", "cpu", "shield", "wrench", "zap",
                    "wrench", "cloud", "external", "git-compare", "folder"},
        DownloadOptionCount + 4);
    for (QPushButton *button : buttons) {
        connect(button, &QPushButton::clicked, this, &ConfigWindow::onButtonClicked);
    }
    if (!parentWidget()) {
        setFixedHeight(qMax(int(UIHelper::DrawerHeight), mainLayout->minimumSize().height()));
    }
}

void ConfigWindow::setPosition(int mainMenuX, int mainMenuY, int mainMenuHeight)
{
    UIHelper::positionDrawer(this, QRect(mainMenuX, mainMenuY, UIHelper::MainMenuWidth, mainMenuHeight));
}

void ConfigWindow::onButtonClicked()
{
    QPushButton *btn = qobject_cast<QPushButton*>(sender());
    if (!btn) return;

    int index = buttons.indexOf(btn);

    // 根据按钮索引执行不同的配置操作
    if (index >= 0 && index < DownloadOptionCount) {
        // 配置选项1-6：下载对应的文件
        downloadFile(index + 1);  // id从1开始
    } else if (index == DownloadOptionCount) {
        openGeekFlashTool();
    } else if (index == DownloadOptionCount + 1) {
        openWebLink();
    } else if (index == DownloadOptionCount + 2) {
        openNDM();
    } else if (index == DownloadOptionCount + 3) {
        openMirrorCompare();
    } else if (index == DownloadOptionCount + 4) {
        openConfigDirectory();
    }
}

void ConfigWindow::openGeekFlashTool()
{
    if (DeviceOperationLease::busyFor(this)) { UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    // 使用默认浏览器打开GeekFlashTool链接
    QUrl url("https://syxz.lanzoue.com/b0mbywcli");
    bool success = QDesktopServices::openUrl(url);

    if (!success) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "无法打开链接！", this);
    }
}

void ConfigWindow::openWebLink()
{
    // 使用默认浏览器打开网盘链接
    QUrl url("https://www.123865.com/s/Rvc4jv-LhZPA");
    bool success = QDesktopServices::openUrl(url);

    if (!success) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "无法打开链接！", this);
    }
}

void ConfigWindow::openNDM()
{
    if (DeviceOperationLease::busyFor(this)) { UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    QString qiubaiPath = ResourceExtractor::getResourcePath();
    QString ndmPath = qiubaiPath + "/NDM.exe";

    // 检查文件是否存在
    if (!QFile::exists(ndmPath)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "找不到 NDM.exe 文件！", this);
        return;
    }

    ProcessManager::startProcessAsync(ndmPath, {}, qiubaiPath, this,
        [this](QProcess *process, const QString &error) {
            if (!process) UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
                QStringLiteral("无法启动 NDM.exe：") + error, this);
        }, false, true);
}
void ConfigWindow::openMirrorCompare()
{
    MirrorCompareDialog dialog(this);
    dialog.exec();
}

void ConfigWindow::openConfigDirectory()
{
    const QString directory = ResourceExtractor::getResourcePath();
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory))) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QStringLiteral("无法打开配置目录：\n%1").arg(QDir::toNativeSeparators(directory)), this);
    }
}

void ConfigWindow::downloadConfig()
{
    const QString configPath = ResourceExtractor::getResourcePath() + "/download_config.txt";
    if (QFile::exists(configPath) || loadingConfig || !ConfigIoService::accepting()) return;
    loadingConfig = true;
    if (!ConfigIoService::start("config:" + configPath, this,
        [configPath](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &progress) {
            return ConfigIoService::download(QUrl(configFileUrl()), configPath, {}, cancel, progress);
        }, [this](const ConfigIoService::Result &result) {
            loadingConfig = false;
            if (result.error.isEmpty()) { loadConfigFile(); refreshConfigButtonLabels(); }
            else if (!result.cancelled) qCWarning(AppLogging::configuration()) << "配置文件下载失败:" << result.error;
        })) loadingConfig = false;
}

void ConfigWindow::loadConfigFile()
{
    QString qiubaiPath = ResourceExtractor::getResourcePath();
    QString configPath = qiubaiPath + "/download_config.txt";

    configData.clear();
    QFile file(configPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qCDebug(AppLogging::configuration()) << "无法打开配置文件:" << configPath;
        return;
    }

    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);

    // 跳过第一行标题
    if (!in.atEnd()) {
        in.readLine();
    }

    // 读取数据行
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty()) continue;

        QStringList parts = line.split('|');
        if (parts.size() == 4) {
            const int id = parts[0].toInt();
            const QString fileType = parts[1].trimmed().toLower();
            const QString fileName = parts[2].trimmed();
            const QString url = parts[3].trimmed();
            const QUrl parsedUrl(url);
            if (id < 1 || id > DownloadOptionCount ||
                (fileType != "exe" && fileType != "zip") ||
                !isSafeFileName(fileName) || !parsedUrl.isValid() || parsedUrl.host().isEmpty() ||
                (fileType == "exe" && !fileName.endsWith(".exe", Qt::CaseInsensitive)) ||
                parsedUrl.scheme().compare("https", Qt::CaseInsensitive) != 0) {
                qCWarning(AppLogging::configuration()) << "忽略无效下载配置:" << line;
                continue;
            }
            configData[id] = DownloadConfig{fileType, fileName, url};
        } else {
            qCWarning(AppLogging::configuration()) << "忽略字段数量无效的下载配置:" << line;
        }
    }

    file.close();
    qCDebug(AppLogging::configuration()) << "配置文件加载完成，共" << configData.size() << "项";
}

void ConfigWindow::refreshConfigButtonLabels()
{
    for (int id = 1; id <= DownloadOptionCount; ++id) {
        if (!configData.contains(id) || id > buttons.size()) {
            continue;
        }
        const QString fullName = configData.value(id).fileName;
        const int dotIndex = fullName.lastIndexOf('.');
        const QString displayName = (dotIndex > 0) ? fullName.left(dotIndex) : fullName;
        originalButtonTexts[id] = displayName;
        // 下载进行中的按钮显示进度，不打扰。
        if (buttons[id - 1]->isEnabled()) {
            buttons[id - 1]->setText(displayName);
        }
    }
}

void ConfigWindow::preloadConfigFile()
{
    const QString configPath = ResourceExtractor::getResourcePath() + "/download_config.txt";
    if (QFile::exists(configPath) || !ConfigIoService::accepting()) return;
    ConfigIoService::start("config:" + configPath, qApp,
        [configPath](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &progress) {
            return ConfigIoService::download(QUrl(configFileUrl()), configPath, {}, cancel, progress);
        }, [](const ConfigIoService::Result &result) {
            if (!result.error.isEmpty() && !result.cancelled) qCWarning(AppLogging::configuration()) << "配置预热下载失败:" << result.error;
        });
}

void ConfigWindow::downloadFile(int id, bool retry, bool forceDownload)
{
    if (!ConfigIoService::accepting() || (!retry && activeDownloadPaths.contains(id))) return;
    if (!configData.contains(id)) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QString("配置项 %1 未配置或无效，请检查 download_config.txt 的格式与 HTTPS 地址。").arg(id), this);
        return;
    }
    const DownloadConfig entry = configData.value(id);
    const QUrl url(entry.url);
    if (!isSafeFileName(entry.fileName) || (entry.fileType != "exe" && entry.fileType != "zip")
        || (entry.fileType == "exe" && !entry.fileName.endsWith(".exe", Qt::CaseInsensitive))
        || !url.isValid() || url.host().isEmpty()
        || url.scheme().compare("https", Qt::CaseInsensitive) != 0) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "下载配置中的文件名、类型或 HTTPS 地址无效。", this);
        return;
    }
    QString actualFileName = entry.fileName;
    if (entry.fileType == "zip") {
        if (actualFileName.endsWith(".exe", Qt::CaseInsensitive)) actualFileName.chop(4);
        if (!actualFileName.endsWith(".zip", Qt::CaseInsensitive)) actualFileName += ".zip";
    }
    const QString toolDir = toolDirectory(id);
    const QString filePath = toolDir + "/" + actualFileName;

    activeDownloadPaths[id] = filePath;
    if (id >= 1 && id <= buttons.size()) {
        buttons[id - 1]->setText("准备中...");
        buttons[id - 1]->setEnabled(false);
    }
    const QString outputDir = extractionDirectory(id);
    if (!ConfigIoService::start("tool:" + filePath, this,
        [url, filePath, outputDir, entry, forceDownload](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &progress,
                                        const ConfigIoService::Status &status) {
            if (forceDownload) {
                auto result = ConfigIoService::download(url, filePath, entry.fileType, cancel, progress, status);
                result.needsExtraction = true;
                return result;
            }
            return ConfigIoService::resolveTool(url, filePath, entry.fileType, outputDir, entry.fileName, cancel, progress, status);
        }, [this, id, entry, forceDownload](const ConfigIoService::Result &result) {
            onFileDownloadFinished(id, entry, result, forceDownload);
        }, [this, id](qint64 done, qint64 total) { onDownloadProgress(id, done, total); },
        entry.url + "|" + entry.fileType + "|" + entry.fileName + (forceDownload ? "|replace" : ""),
        [this, id](ConfigIoService::Phase phase) {
            if (!ConfigIoService::accepting() || !activeDownloadPaths.contains(id)
                || id < 1 || id > buttons.size()) return;
            switch (phase) {
            case ConfigIoService::Phase::FindingExecutable:
                buttons[id - 1]->setText("查找程序...");
                break;
            case ConfigIoService::Phase::Connecting:
                buttons[id - 1]->setText("连接下载...");
                break;
            case ConfigIoService::Phase::CheckingFile:
                buttons[id - 1]->setText("检查文件...");
                break;
            }
        })) {
        restoreDownloadButton(id);
    }
}
void ConfigWindow::restoreDownloadButton(int id)
{
    activeDownloadPaths.remove(id);
    retryCount.remove(id);
    if (id >= 1 && id <= buttons.size()) {
        buttons[id - 1]->setText(originalButtonTexts.value(id));
        buttons[id - 1]->setEnabled(true);
    }
}

void ConfigWindow::onDownloadProgress(int id, qint64 bytesReceived, qint64 bytesTotal)
{
    if (!ConfigIoService::accepting() || !activeDownloadPaths.contains(id) || id < 1 || id > buttons.size()) return;
    const QString value = bytesTotal > 0
        ? QString("%1%").arg(qBound(0, int(100.0 * bytesReceived / bytesTotal), 100))
        : QString("%1MB").arg(bytesReceived / (1024.0 * 1024.0), 0, 'f', 1);
    if (buttons[id - 1]->text() != value) buttons[id - 1]->setText(value);
}

void ConfigWindow::onFileDownloadFinished(int id, const DownloadConfig &entry, const ConfigIoService::Result &result, bool forceDownload)
{
    if (!ConfigIoService::accepting()) return;
    if (result.timedOut && retryCount.value(id, 0) < 3) {
        ++retryCount[id];
        buttons[id - 1]->setText("重试中...");
        QTimer::singleShot(1000, this, [this, id, forceDownload] {
            if (ConfigIoService::accepting()) downloadFile(id, true, forceDownload);
        });
        return;
    }
    if (!result.error.isEmpty()) {
        restoreDownloadButton(id);
        if (!result.cancelled) UIHelper::showCenteredMessageBox(QMessageBox::Warning, "下载失败",
            "文件下载失败：" + result.error, this);
        return;
    }
    if (result.legacyConfirmation) {
        restoreDownloadButton(id);
        QMessageBox choice(QMessageBox::Question, "旧版工具缓存",
            "本机保留了旧版程序，但缺少可核对的安装记录和归档。", QMessageBox::Cancel, this);
        const auto use = choice.addButton("仅本次使用旧版", QMessageBox::ActionRole);
        const auto fetch = choice.addButton("重新下载", QMessageBox::AcceptRole);
        choice.setDefaultButton(QMessageBox::Cancel);
        choice.exec();
        if (choice.clickedButton() == use) openExecutable(result.path);
        else if (choice.clickedButton() == fetch) downloadFile(id, false, true);
    } else if (result.needsExtraction) {
        extractZipAndOpen(id, result.path, entry.fileName);
    } else {
        restoreDownloadButton(id);
        openExecutable(result.path);
    }
}

QString ConfigWindow::toolDirectory(int id)
{
    return ResourceExtractor::getResourcePath() + "/config-tools/" + QString::number(id);
}

QString ConfigWindow::extractionDirectory(int id)
{
    return toolDirectory(id) + "/app";
}

bool ConfigWindow::hasExpectedSignature(const QString &path, const QString &fileType)
{
    return ConfigIoService::hasExpectedSignature(path, fileType);
}

void ConfigWindow::extractZipAndOpen(int id, const QString &zipPath, const QString &exeName)
{
    if (!ConfigIoService::accepting()) return;
    if (DeviceOperationLease::busyFor(this)) { restoreDownloadButton(id); UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    if (!isSafeFileName(exeName)) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "解压配置中的目标文件名无效。", this);
        return;
    }
    if (pendingToolId || (extractProcess && extractProcess->state() != QProcess::NotRunning)) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Information, "正在解压",
            "上一个压缩包仍在解压，请稍后再试。", this);
        return;
    }

    const QString sevenZip = OugaProcessRunner::bundledToolPath(ResourceExtractor::getResourcePath(), "7z");
    if (sevenZip.isEmpty()) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "缺少解压组件",
            "找不到内置的 7z.exe/7z.dll，请重新安装或部署完整程序。", this);
        return;
    }

    auto staging = std::make_shared<QTemporaryDir>(toolDirectory(id) + "/app-stage-XXXXXX");
    if (!staging->isValid()) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法准备解压", staging->errorString(), this);
        return;
    }
    const QString outputDir = staging->path();
    pendingStaging = staging;
    pendingToolId = id;
    pendingToolDir = outputDir;
    pendingExeName = exeName;
    activeDownloadPaths[id] = zipPath;
    buttons[id - 1]->setEnabled(false);
    buttons[id - 1]->setText("准备解压...");
    extractProcess = ProcessManager::createProcess(this);
    // Keep files alive until the process has closed its handles, even during shutdown.
    connect(extractProcess, &QObject::destroyed, [staging] {});
    extractProcess->setProcessChannelMode(QProcess::MergedChannels);
    ProcessManager::connectBusiness(extractProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &ConfigWindow::onExtractFinished);
    ProcessManager::connectBusiness(extractProcess, &QProcess::errorOccurred, this, &ConfigWindow::onExtractError);
    extractProcess->setWorkingDirectory(QFileInfo(sevenZip).absolutePath());
    buttons[id - 1]->setText("解压中...");
    extractProcess->start(sevenZip, {"x", "-y", "-bd", "-sccUTF-8", "-o" + QDir::toNativeSeparators(outputDir),
                                    "--", QDir::toNativeSeparators(zipPath)});
}

void ConfigWindow::onExtractFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    QProcess *process = extractProcess;
    if (!process) {
        return;
    }
    ProcessManager::disconnectBusiness(process);
    const QString output = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
    const int id = pendingToolId;
    const QString outputDir = pendingToolDir;
    const QString exeName = pendingExeName;
    const auto staging = std::move(pendingStaging);
    extractProcess = nullptr;
    process->deleteLater();
    if (!ConfigIoService::accepting()) return;
    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        pendingToolId = 0; pendingToolDir.clear(); pendingExeName.clear();
        restoreDownloadButton(id);
        QString detail = output;
        if (detail.size() > 800) {
            detail = detail.right(800);
        }
        if (detail.isEmpty()) {
            detail = QStringLiteral("没有更多输出。");
        }
        if (UIHelper::showCenteredChoice("解压失败", QString("解压未完整完成（7z 退出码 %1）。\n%2")
                .arg(exitCode).arg(detail), "重新下载", "关闭", this))
            downloadFile(id, false, true);
        return;
    }

    buttons[id - 1]->setText("查找程序...");
    if (!ConfigIoService::start("find:" + outputDir + ":" + exeName, this,
        [staging, target = extractionDirectory(id), exeName](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
            return ConfigIoService::publishExtraction(staging->path(), target, exeName, cancel);
        }, [this, id](const ConfigIoService::Result &result) {
            pendingToolId = 0; pendingToolDir.clear(); pendingExeName.clear();
            restoreDownloadButton(id);
            if (result.cancelled || !ConfigIoService::accepting()) return;
            if (!result.path.isEmpty()) { openExecutable(result.path); return; }
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法启用工具", result.error, this);
        })) {
        pendingToolId = 0; pendingToolDir.clear(); pendingExeName.clear();
        restoreDownloadButton(id);
    }
}

void ConfigWindow::onExtractError(QProcess::ProcessError error)
{
    QProcess *process = extractProcess;
    if (!process) {
        return;
    }
    if (error == QProcess::Crashed) {
        // 崩溃会继续触发 finished(CrashExit)，由 onExtractFinished 统一提示。
        qCWarning(AppLogging::configuration()) << "解压进程异常退出:" << process->errorString();
        return;
    }
    if (error != QProcess::FailedToStart) {
        return;
    }

    const QString errorMsg = process->errorString().trimmed();
    pendingStaging.reset();
    const int id = pendingToolId;
    ProcessManager::disconnectBusiness(process);
    pendingToolId = 0;
    pendingToolDir.clear();
    pendingExeName.clear();
    extractProcess = nullptr;
    process->deleteLater();
    restoreDownloadButton(id);
    if (!ConfigIoService::accepting()) return;
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法解压",
        QString("无法启动内置解压组件：%1").arg(errorMsg), this);
}


void ConfigWindow::openExecutable(const QString &exePath)
{
    if (!ConfigIoService::accepting()) return;
    if (DeviceOperationLease::busyFor(this)) { UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    if (!QFile::exists(exePath)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QString("找不到文件：%1").arg(exePath), this);
        return;
    }

    QFileInfo fileInfo(exePath);
    const QString workingDir = fileInfo.absolutePath();
    const QString fileName = fileInfo.fileName();
    qCDebug(AppLogging::configuration()) << "正在启动程序:" << exePath;

    if (ExternalLauncher::executableKind(exePath) == ExternalLauncher::Kind::Gui) {
        ProcessManager::startProcessAsync(exePath, {}, workingDir, this,
            [this, exePath, workingDir, fileName](QProcess *process, const QString &) {
                if (process || !ConfigIoService::accepting()) return;
                if (DeviceOperationLease::busyFor(this)) return;
                const QString error = ExternalLauncher::launch(exePath, workingDir);
                if (!error.isEmpty()) UIHelper::showCenteredMessageBox(QMessageBox::Warning,
                    "无法启动程序", QString("无法启动程序：%1\n%2").arg(fileName, error), this);
            });
        return;
    }
    // 受管启动可能刚失败，重新确认设备通道，避免绕过占用检查。
    if (DeviceOperationLease::busyFor(this)) { UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    const QString error = ExternalLauncher::launch(exePath, workingDir);
    if (error.isEmpty()) {
        qCDebug(AppLogging::configuration()) << "程序已通过系统 Shell 启动:" << exePath;
        return;
    }
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法启动程序",
        QString("无法启动程序：%1\n%2").arg(fileName).arg(error), this);
}
