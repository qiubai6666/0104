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
#include <QSaveFile>
#include <QNetworkRequest>
#include <QUrl>
#include <QDesktopServices>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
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

    // 创建网络管理器
    networkManager = new QNetworkAccessManager(this);
    connect(networkManager, &QNetworkAccessManager::finished, this, &ConfigWindow::onDownloadFinished);

    // 创建文件下载管理器
    fileDownloadManager = new QNetworkAccessManager(this);
    // Finish QNAM's reply bookkeeping before opening a nested message-box loop.
    connect(fileDownloadManager, &QNetworkAccessManager::finished, this,
            &ConfigWindow::onFileDownloadFinished, Qt::QueuedConnection);

    // 先检查配置文件是否存在
    QString qiubaiPath = ResourceExtractor::getResourcePath();
    QString configPath = qiubaiPath + "/download_config.txt";

    // 配置文件缺失时触发异步下载（通常启动预热已提前下载好），
    // 窗口立即显示占位文字，配置到达后自动刷新按钮，不再阻塞 UI。
    if (!QFile::exists(configPath)) {
        qDebug() << "配置文件不存在，开始下载...";
        downloadConfig();
    }

    setupUI();
}

ConfigWindow::~ConfigWindow()
{
    // Abort while writers still exist; suppress UI callbacks during destruction.
    for (QNetworkAccessManager *manager : {networkManager, fileDownloadManager}) {
        disconnect(manager, nullptr, this, nullptr);
        const auto replies = manager->findChildren<QNetworkReply *>();
        for (QNetworkReply *reply : replies) {
            disconnect(reply, nullptr, this, nullptr);
            reply->abort();
        }
    }
    if (extractProcess) {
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
    buttonTexts.append("打开程序所在目录");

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
        openApplicationDirectory();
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

void ConfigWindow::openApplicationDirectory()
{
    const QString directory = QCoreApplication::applicationDirPath();
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory))) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QStringLiteral("无法打开程序所在目录：\n%1").arg(QDir::toNativeSeparators(directory)), this);
    }
}

void ConfigWindow::downloadConfig()
{
    const QString configPath = ResourceExtractor::getResourcePath() + "/download_config.txt";
    if (QFile::exists(configPath) || !configDownloadFiles.isEmpty()) return;
    auto *writer = new DownloadFileWriter(configPath, this);
    if (!writer->isOpen()) {
        qWarning() << "无法创建配置临时文件:" << writer->errorString();
        delete writer;
        return;
    }
    QNetworkRequest request(configFileUrl());
    request.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    QNetworkReply *reply = networkManager->get(request);
    configDownloadFiles[reply] = writer;
    writer->attach(reply);
}

void ConfigWindow::loadConfigFile()
{
    QString qiubaiPath = ResourceExtractor::getResourcePath();
    QString configPath = qiubaiPath + "/download_config.txt";

    configData.clear();
    QFile file(configPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qDebug() << "无法打开配置文件:" << configPath;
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
                qWarning() << "忽略无效下载配置:" << line;
                continue;
            }
            configData[id] = DownloadConfig{fileType, fileName, url};
        } else {
            qWarning() << "忽略字段数量无效的下载配置:" << line;
        }
    }

    file.close();
    qDebug() << "配置文件加载完成，共" << configData.size() << "项";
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
    if (QFile::exists(configPath)) return;
    auto *manager = new QNetworkAccessManager(qApp);
    auto *writer = new DownloadFileWriter(configPath, manager);
    if (!writer->isOpen()) {
        qWarning() << "配置预热无法创建临时文件:" << writer->errorString();
        manager->deleteLater();
        return;
    }
    QNetworkRequest request(configFileUrl());
    request.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    QNetworkReply *reply = manager->get(request);
    writer->attach(reply);
    connect(reply, &QNetworkReply::finished, reply, [manager, reply, writer] {
        const QString error = writer->finish();
        if (!error.isEmpty()) qWarning() << "配置预热下载失败:" << error;
        reply->deleteLater();
        manager->deleteLater();
    });
}

void ConfigWindow::downloadFile(int id, bool retry)
{
    if (!retry && activeDownloadPaths.contains(id)) return;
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

    if (QFile::exists(filePath)) {
        if (entry.fileType == "exe") {
            if (hasExpectedSignature(filePath, "exe")) {
                restoreDownloadButton(id);
                openExecutable(filePath);
                return;
            }
            qWarning() << "缓存的程序文件无效，重新下载:" << filePath;
            QFile::remove(filePath);
        } else {
            // 已解压过的工具优先复用，避免重复解压；压缩包损坏不影响已解压结果。
            const QString extracted = findFileRecursively(extractionDirectory(id), entry.fileName);
            if (!extracted.isEmpty()) {
                restoreDownloadButton(id);
                openExecutable(extracted);
                return;
            }
            if (hasExpectedSignature(filePath, "zip")) {
                restoreDownloadButton(id);
                extractZipAndOpen(id, filePath, entry.fileName);
                return;
            }
            qWarning() << "缓存的压缩包无效，重新下载:" << filePath;
            QFile::remove(filePath);
        }
    }

    if (!QDir().mkpath(toolDir)) {
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QString("无法创建工具目录：%1").arg(toolDir), this);
        return;
    }
    auto *writer = new DownloadFileWriter(filePath, this);
    if (!writer->isOpen()) {
        const QString error = writer->errorString();
        delete writer;
        restoreDownloadButton(id);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "无法创建下载临时文件：" + error, this);
        return;
    }
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferNetwork);
    QNetworkReply *reply = fileDownloadManager->get(request);
    downloadingFiles[reply] = id;
    downloadFiles[reply] = writer;
    downloadPaths[reply] = filePath;
    activeDownloadPaths[id] = filePath;
    writer->attach(reply);
    connect(reply, &QNetworkReply::downloadProgress, this, &ConfigWindow::onDownloadProgress);
    if (id >= 1 && id <= buttons.size()) {
        buttons[id - 1]->setText("0%");
        buttons[id - 1]->setEnabled(false);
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

void ConfigWindow::onDownloadProgress(qint64 bytesReceived, qint64 bytesTotal)
{
    QNetworkReply *reply = qobject_cast<QNetworkReply*>(sender());
    if (!reply || !downloadingFiles.contains(reply)) {
        return;
    }

    int id = downloadingFiles[reply];

    if (bytesTotal > 0) {
        int progress = (bytesReceived * 100) / bytesTotal;

        // 更新按钮文本显示进度
        if (id >= 1 && id <= DownloadOptionCount) {
            buttons[id - 1]->setText(QString("%1%").arg(progress));
        }
    } else {
        // 如果服务器没有返回总大小，显示已下载的字节数
        if (id >= 1 && id <= DownloadOptionCount) {
            double mb = bytesReceived / (1024.0 * 1024.0);
            buttons[id - 1]->setText(QString("%1MB").arg(mb, 0, 'f', 1));
        }
    }
}

void ConfigWindow::onFileDownloadFinished(QNetworkReply *reply)
{
    if (!downloadingFiles.contains(reply)) {
        reply->deleteLater();
        return;
    }
    const int id = downloadingFiles.take(reply);
    const QString path = downloadPaths.take(reply);
    DownloadFileWriter *writer = downloadFiles.take(reply);
    const QString error = writer ? writer->finish() : QStringLiteral("下载临时文件不存在");
    const bool retry = writer && writer->timedOut() && retryCount.value(id, 0) < 3;
    const qint64 written = writer ? writer->bytesWritten() : 0;
    // finish() already closes the temporary file. Defer object destruction in
    // case a timeout is still unwinding through the writer's abort callback.
    if (writer) writer->deleteLater();
    reply->deleteLater();
    if (retry) {
        ++retryCount[id];
        buttons[id - 1]->setText("重试中...");
        QTimer::singleShot(1000, this, [this, id] { downloadFile(id, true); });
        return;
    }
    restoreDownloadButton(id);
    if (!error.isEmpty()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "下载失败", "文件下载失败：" + error, this);
        return;
    }
    qDebug() << "文件保存完成:" << path << "写入字节:" << written;
    const DownloadConfig entry = configData.value(id);
    if (!hasExpectedSignature(path, entry.fileType)) {
        QFile::remove(path);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "下载内容无效",
            QString("下载的文件不是有效的%1，可能被网络拦截或链接已失效。\n请检查远程配置后重试。")
                .arg(entry.fileType == "exe" ? QStringLiteral("程序") : QStringLiteral("压缩包")), this);
        return;
    }
    handleDownloadedFile(id, path, entry);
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
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray head = file.read(8);
    if (fileType == "exe") {
        return head.startsWith(QByteArrayLiteral("MZ"));
    }
    if (fileType == "zip") {
        return head.startsWith(QByteArrayLiteral("PK"))
            || head.startsWith(QByteArray::fromHex("377abcaf271c"));
    }
    return false;
}

void ConfigWindow::handleDownloadedFile(int id, const QString &path, const DownloadConfig &entry)
{
    if (entry.fileType == "exe") {
        openExecutable(path);
        return;
    }
    const QString extracted = findFileRecursively(extractionDirectory(id), entry.fileName);
    if (!extracted.isEmpty()) {
        openExecutable(extracted);
        return;
    }
    extractZipAndOpen(id, path, entry.fileName);
}

void ConfigWindow::extractZipAndOpen(int id, const QString &zipPath, const QString &exeName)
{
    if (DeviceOperationLease::busyFor(this)) { UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    if (!isSafeFileName(exeName)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "解压配置中的目标文件名无效。", this);
        return;
    }
    if (extractProcess && extractProcess->state() != QProcess::NotRunning) {
        UIHelper::showCenteredMessageBox(QMessageBox::Information, "正在解压",
            "上一个压缩包仍在解压，请稍后再试。", this);
        return;
    }

    const QString sevenZip = OugaProcessRunner::bundledToolPath(ResourceExtractor::getResourcePath(), "7z");
    if (sevenZip.isEmpty()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "缺少解压组件",
            "找不到内置的 7z.exe/7z.dll，请重新安装或部署完整程序。", this);
        return;
    }

    const QString outputDir = extractionDirectory(id);
    QDir output(outputDir);
    if (output.exists() && !output.removeRecursively()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法准备解压目录",
            QString("无法清理旧文件，请先关闭正在运行的工具后重试。\n%1").arg(outputDir), this);
        return;
    }
    if (!QDir().mkpath(outputDir)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QString("无法创建解压目录：%1").arg(outputDir), this);
        return;
    }

    pendingToolId = id;
    pendingToolDir = outputDir;
    pendingExeName = exeName;

    if (extractProcess) {
        extractProcess->deleteLater();
    }
    extractProcess = ProcessManager::createProcess(this);
    extractProcess->setProcessChannelMode(QProcess::MergedChannels);
    connect(extractProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &ConfigWindow::onExtractFinished);
    connect(extractProcess, &QProcess::errorOccurred,
            this, &ConfigWindow::onExtractError);

    extractProcess->setWorkingDirectory(QFileInfo(sevenZip).absolutePath());
    extractProcess->start(sevenZip, QStringList()
        << "x" << "-y" << "-bd" << "-sccUTF-8"
        << "-o" + QDir::toNativeSeparators(outputDir)
        << "--" << QDir::toNativeSeparators(zipPath));
}

void ConfigWindow::onExtractFinished(int exitCode, QProcess::ExitStatus)
{
    QProcess *process = extractProcess;
    if (!process) {
        return;
    }
    disconnect(process, nullptr, this, nullptr);
    const QString output = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
    const int id = pendingToolId;
    const QString outputDir = pendingToolDir;
    const QString exeName = pendingExeName;
    pendingToolId = 0;
    pendingToolDir.clear();
    pendingExeName.clear();
    extractProcess = nullptr;
    process->deleteLater();

    if (exitCode != 0 && exitCode != 1) {
        QString detail = output;
        if (detail.size() > 800) {
            detail = detail.right(800);
        }
        if (detail.isEmpty()) {
            detail = QStringLiteral("没有更多输出。");
        }
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "解压失败",
            QString("解压失败（7z 退出码 %1）：\n%2").arg(exitCode).arg(detail), this);
        return;
    }

    const QString found = findFileRecursively(outputDir, exeName);
    if (!found.isEmpty()) {
        qDebug() << "解压完成，找到文件:" << found;
        openExecutable(found);
        return;
    }

    QStringList programs;
    QDirIterator it(outputDir, QStringList{QStringLiteral("*.exe")},
                    QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext() && programs.size() < 5) {
        programs.append(QFileInfo(it.next()).fileName());
    }
    const QString hint = programs.isEmpty()
        ? QStringLiteral("压缩包内未发现 .exe 文件。")
        : QStringLiteral("压缩包内找到：%1").arg(programs.join("、"));
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "解压后找不到文件",
        QString("配置项 %1 期望文件：%2\n解压目录：%3\n%4")
            .arg(id).arg(exeName).arg(outputDir).arg(hint), this);
}

void ConfigWindow::onExtractError(QProcess::ProcessError error)
{
    QProcess *process = extractProcess;
    if (!process) {
        return;
    }
    if (error == QProcess::Crashed) {
        // 崩溃会继续触发 finished(CrashExit)，由 onExtractFinished 统一提示。
        qWarning() << "解压进程异常退出:" << process->errorString();
        return;
    }
    if (error != QProcess::FailedToStart) {
        return;
    }

    const QString errorMsg = process->errorString().trimmed();
    disconnect(process, nullptr, this, nullptr);
    pendingToolId = 0;
    pendingToolDir.clear();
    pendingExeName.clear();
    extractProcess = nullptr;
    process->deleteLater();
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法解压",
        QString("无法启动内置解压组件：%1").arg(errorMsg), this);
}

QString ConfigWindow::findFileRecursively(const QString &dirPath, const QString &fileName) const
{
    if (dirPath.isEmpty() || fileName.isEmpty() || !QDir(dirPath).exists()) {
        return QString();
    }
    QString best;
    QDirIterator it(dirPath, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (it.fileInfo().fileName().compare(fileName, Qt::CaseInsensitive) != 0) {
            continue;
        }
        // 绝对路径前缀相同，字符更短即层级更浅，优先选择最外层同名文件。
        if (best.isEmpty() || path.size() < best.size()) {
            best = path;
        }
    }
    return best;
}

void ConfigWindow::openExecutable(const QString &exePath)
{
    if (DeviceOperationLease::busyFor(this)) { UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", "请等待设备操作完成后再启动外部工具。", this); return; }
    if (!QFile::exists(exePath)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            QString("找不到文件：%1").arg(exePath), this);
        return;
    }

    QFileInfo fileInfo(exePath);
    const QString workingDir = fileInfo.absolutePath();
    const QString fileName = fileInfo.fileName();
    qDebug() << "正在启动程序:" << exePath;

    if (ExternalLauncher::executableKind(exePath) == ExternalLauncher::Kind::Gui) {
        ProcessManager::startProcessAsync(exePath, {}, workingDir, this,
            [this, exePath, workingDir, fileName](QProcess *process, const QString &) {
                if (process) return;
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
        qDebug() << "程序已通过系统 Shell 启动:" << exePath;
        return;
    }
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法启动程序",
        QString("无法启动程序：%1\n%2").arg(fileName).arg(error), this);
}

void ConfigWindow::onDownloadFinished(QNetworkReply *reply)
{
    DownloadFileWriter *writer = configDownloadFiles.take(reply);
    const QString error = writer ? writer->finish() : QStringLiteral("下载临时文件不存在");
    if (error.isEmpty()) {
        loadConfigFile();
        refreshConfigButtonLabels();
    } else {
        qWarning() << "配置文件下载失败:" << error;
    }
    reply->deleteLater();
}
