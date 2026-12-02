#include "app-logging.h"
#include "processmanager.h"
#include "ougaflashwindow.h"
#include "xiaomiflashwindow.h"
#include "visualflashwindow.h"
#include "openlistwindow.h"
#include "tool-workspace-window.h"
#include "deviceoperationlease.h"
#include <QCloseEvent>
#include "shellcommand.h"
#include "repairwindow.h"
#include "resourceextractor.h"
#include "devicemanager.h"
#include "uihelper.h"
#include <QApplication>
#include <QScreen>
#include <QGuiApplication>
#include <QMessageBox>
#include <QFileDialog>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QPointer>
#include <QRegularExpression>

namespace {
bool installationSucceeded(QProcess *process, const QString &output, bool apk)
{
    if (process->exitStatus() != QProcess::NormalExit || process->exitCode() != 0) return false;
    static const QRegularExpression failure(QStringLiteral(R"(\b(?:error|failed|failure|unsuccessful|not installed)\b|失败|错误)"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (failure.match(output).hasMatch()) return false;
    static const QRegularExpression apkSuccess(QStringLiteral(R"((?:^|[\r\n])\s*Success\s*(?:$|[\r\n]))"),
                                                QRegularExpression::CaseInsensitiveOption);
    return !apk || apkSuccess.match(output).hasMatch();
}
}

RepairWindow::RepairWindow(QWidget *parent, OpenListService *openListService)
    : QWidget(parent)
    , openListService(openListService)
    , repairProcess(nullptr)
    , usbFixStep(UsbFixStep::Push)
    , tmpFixStep(TmpFixStep::CreateDirectory)
    , usbFixExecutionFailed(false)
    , currentApkIndex(0)
    , successCount(0)
    , failCount(0)
    , apkInstallStep(ApkInstallStep::Push)
    , currentModuleIndex(0)
    , moduleSuccessCount(0)
    , moduleFailCount(0)
    , moduleInstallStep(ModuleInstallStep::Push)
    , rootManagerType(RootManager::Magisk)
{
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

    // 设置窗口标题
    setWindowTitle("修复");

    setupUI();
    commandWatchdog.setSingleShot(true);
    connect(&commandWatchdog, &QTimer::timeout, this, &RepairWindow::onCommandTimeout);
    m_monitoring = DeviceManager::instance()->acquireMonitoring(
        DeviceManager::MonitoringMode::AdbOnly, DeviceManager::AdbDetails::OnDemand);
}

RepairWindow::~RepairWindow()
{
    commandWatchdog.stop();
    if (repairProcess) ProcessManager::disconnectBusiness(repairProcess);
    DeviceOperationLease::release(this);
    m_monitoring.reset();
    if (repairProcess) {
        repairProcess->kill();
        repairProcess->deleteLater();
    }
}

void RepairWindow::setupUI()
{
    mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(0, 0, 0, 0);

    QStringList buttonTexts = {
        "USB修复",
        "修复TMP",
        "安装APK",
        "安装模块",
        "欧加线刷",
        "小米线刷",
        "Openlist",
        "可视刷写"
    };

    buttons = UIHelper::createDrawerButtons(this, mainLayout,
        QStringLiteral("修复工具"), QStringLiteral("秋白工作室"), buttonTexts,
        4, QStringLiteral("维护"), QStringLiteral("线刷与资源"),
        parentWidget() == nullptr,
        QStringList{"usb", "folder", "package", "blocks", "cpu", "zap", "cloud", "hard-drive"});
    for (QPushButton *button : buttons) {
        connect(button, &QPushButton::clicked, this, &RepairWindow::onButtonClicked);
    }

}

void RepairWindow::setPosition(int mainMenuX, int mainMenuY, int mainMenuHeight)
{
    UIHelper::positionDrawer(this, QRect(mainMenuX, mainMenuY, UIHelper::MainMenuWidth, mainMenuHeight));
}

void RepairWindow::onButtonClicked()
{
    QPushButton *button = qobject_cast<QPushButton *>(sender());
    const int index = buttons.indexOf(button);
    if (index < 0) {
        return;
    }

    switch (static_cast<RepairAction>(index)) {
    case UsbFix:
        executeUsbFix();
        break;
    case TmpFix:
        fixTmpFolder();
        break;
    case InstallApk:
        installApk();
        break;
    case InstallModule:
        installModule();
        break;
    case OpenList:
        if (!openListWindow)
            openListWindow = new OpenListWindow(nullptr, openListService, nullptr, {}, nullptr,
                                                toolPageParent());
        openListWindow->prefetchMtVersion();
        openTool(openListWindow, QStringLiteral("Openlist"), QStringLiteral("cloud"));
        break;
    case XiaomiFlash:
        if (!xiaomiWindow) xiaomiWindow = new XiaomiFlashWindow(nullptr, toolPageParent());
        openTool(xiaomiWindow, QStringLiteral("小米线刷"), QStringLiteral("zap"),
                 [this] { return xiaomiWindow->isBusy(); });
        break;
    case OugaFlash:
        if (!ougaWindow) ougaWindow = new OugaFlashWindow(nullptr, nullptr, {}, [] {
            return DeviceManager::instance()->deviceSerial();
        }, [] {
            return DeviceManager::instance()->monitoringEnabled();
        }, toolPageParent());
        openTool(ougaWindow, QStringLiteral("欧加线刷"), QStringLiteral("cpu"),
                 [this] { return ougaWindow->isBusy(); });
        break;
    case VisualFlash:
        if (!visualWindow) visualWindow = new VisualFlashWindow(nullptr, toolPageParent());
        openTool(visualWindow, QStringLiteral("可视刷写"), QStringLiteral("hard-drive"),
                 [this] { return visualWindow->isBusy(); });
        break;
    }
}

QWidget *RepairWindow::toolPageParent()
{
    if (!toolWorkspace) toolWorkspace = new ToolWorkspaceWindow(this);
    return toolWorkspace->pageContainer();
}

void RepairWindow::openTool(QWidget *page, const QString &title, const QString &icon,
                            std::function<bool()> closeBlocked)
{
    toolWorkspace->openTool(page, title,
        UIHelper::menuIcon(icon, QColor(QStringLiteral("#2863b1")), devicePixelRatioF()),
        std::move(closeBlocked));
}

bool RepairWindow::ownsToolWindow(const QWidget *window) const
{
    return window && (window == toolWorkspace || window == ougaWindow || window == xiaomiWindow ||
                      window == openListWindow || window == visualWindow);
}

bool RepairWindow::setButtonsEnabled(bool enabled)
{
    if (!enabled && !DeviceOperationLease::acquire(this)) return false;
    if (enabled) {
        commandWatchdog.stop();
        DeviceOperationLease::release(this);
        operationSerial.clear();
        buttons[UsbFix]->setText("USB修复");
        buttons[TmpFix]->setText("修复TMP");
        buttons[InstallApk]->setText("安装APK");
        buttons[InstallModule]->setText("安装模块");
    }
    for (QPushButton *btn : buttons) {
        btn->setEnabled(enabled);
    }
    return true;
}

bool RepairWindow::beginAdbOperation()
{
    QString error;
    const QString serial = DeviceManager::instance()->uniqueDeviceSerial(&error);
    if (serial.isEmpty() || DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        if (error.isEmpty()) error = QStringLiteral("请连接唯一的 ADB 设备后重试。");
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法操作设备", error, this);
        return false;
    }
    operationSerial = serial;
    if (!setButtonsEnabled(false)) {
        operationSerial.clear();
        return false;
    }
    return true;
}

bool RepairWindow::validateAdbOperation()
{
    QString error;
    const QString serial = DeviceManager::instance()->uniqueDeviceSerial(&error);
    if (!operationSerial.isEmpty() && serial == operationSerial && DeviceManager::instance()->currentMode() == DeviceManager::ADB) {
        return true;
    }
    if (repairProcess) {
        ProcessManager::disconnectBusiness(repairProcess);
        if (repairProcess->state() != QProcess::NotRunning) repairProcess->kill();
    }
    setButtonsEnabled(true);
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备已变化",
        error.isEmpty() ? "设备已断开或目标序列号发生变化，未继续后续操作。" : error, this);
    return false;
}

void RepairWindow::startAdbCommand(const QStringList &arguments)
{
    if (!validateAdbOperation()) return;
    const QPointer<QProcess> process(repairProcess);
    const QString serial = operationSerial;
    DeviceManager::instance()->verifyOperationTarget(DeviceManager::ADB, serial, this,
        [this, process, serial, arguments](const QString &error) {
        if (!process || process != repairProcess || serial != operationSerial) return;
        if (!error.isEmpty()) {
            ProcessManager::disconnectBusiness(process);
            setButtonsEnabled(true);
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备已变化", error, this);
            return;
        }
        if (!validateAdbOperation()) return;
        ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
                [this, process, serial](QProcess::ProcessError code) {
            if (code != QProcess::FailedToStart || serial != operationSerial) return;
            const QString error = process->errorString();
            ProcessManager::disconnectBusiness(process);
            setButtonsEnabled(true);
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "启动失败", error, this);
        });
        // 每次命令重接看门狗，避免复用进程时积累连接。
        disconnect(process, &QProcess::readyReadStandardOutput, &commandWatchdog, nullptr);
        disconnect(process, &QProcess::readyReadStandardError, &commandWatchdog, nullptr);
        disconnect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &commandWatchdog, nullptr);
        ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, &commandWatchdog, [this] { commandWatchdog.start(commandTimeoutMs); });
        ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, &commandWatchdog, [this] { commandWatchdog.start(commandTimeoutMs); });
        ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &commandWatchdog, [this] { commandWatchdog.stop(); });
        commandWatchdog.start(commandTimeoutMs);
        process->start(ResourceExtractor::getAdbPath(), adbArguments(arguments));
    });
}

void RepairWindow::onCommandTimeout()
{
    QProcess *process = repairProcess;
    if (!process || operationSerial.isEmpty()) return;
    ProcessManager::disconnectBusiness(process);
    auto finish = [this, process] {
        ProcessManager::disconnectBusiness(process);
        setButtonsEnabled(true);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "操作超时",
            "设备命令长时间无响应，已停止本地 ADB 命令，未继续后续步骤。设备端操作结果未确认，请检查手机和临时文件后重试。", this);
    };
    if (process->state() == QProcess::NotRunning) { finish(); return; }
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [finish](int, QProcess::ExitStatus) { finish(); });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError e) { if (e == QProcess::FailedToStart) finish(); });
    process->kill();
}

QStringList RepairWindow::adbArguments(const QStringList &arguments) const
{
    QStringList result{QStringLiteral("-s"), operationSerial};
    result += arguments;
    return result;
}

void RepairWindow::executeUsbFix()
{
    if (DeviceOperationLease::busyFor(this)) return;
    if (DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "未检测到设备，请检查设备连接与授权。", this);
        return;
    }
    QString usbShPath = ResourceExtractor::getResourcePath() + "/usb.sh";

    // 检查文件是否存在
    if (!QFile::exists(usbShPath)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "找不到 usb.sh 文件！", this);
        return;
    }

    if (!beginAdbOperation()) return;
    buttons[UsbFix]->setText("修复中...");

    // 创建进程对象
    if (repairProcess) {
        repairProcess->deleteLater();
    }
    repairProcess = ProcessManager::createProcess(this);
    repairProcess->setWorkingDirectory(ResourceExtractor::getResourcePath());
    usbFixStep = UsbFixStep::Push;
    usbFixExecutionFailed = false;
    usbFixError.clear();

    // 第1步：推送 usb.sh 到手机
    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onUsbFixStep1Finished);
    ProcessManager::connectBusiness(repairProcess, &QProcess::errorOccurred,
            this, &RepairWindow::onUsbFixProcessError);

    startAdbCommand(QStringList() << "push" << usbShPath << "/storage/emulated/0/usb.sh");
}

void RepairWindow::onUsbFixStep1Finished(int exitCode, QProcess::ExitStatus exitStatus)
{
    ProcessManager::disconnectBusiness(repairProcess);

    if (!validateAdbOperation()) return;

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        finishUsbFix(false, "传送 usb.sh 失败，请检查设备连接与授权。\n" +
            QString::fromLocal8Bit(repairProcess->readAllStandardError()).trimmed());
        return;
    }

    // 第2步：执行 usb.sh
    usbFixStep = UsbFixStep::Execute;
    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onUsbFixStep2Finished);
    ProcessManager::connectBusiness(repairProcess, &QProcess::errorOccurred,
            this, &RepairWindow::onUsbFixProcessError);

    startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("sh /storage/emulated/0/usb.sh"));
}

void RepairWindow::onUsbFixStep2Finished(int exitCode, QProcess::ExitStatus exitStatus)
{
    ProcessManager::disconnectBusiness(repairProcess);

    if (!validateAdbOperation()) return;

    const QString output = QString::fromUtf8(repairProcess->readAllStandardOutput()).trimmed();
    const QString errorOutput = QString::fromUtf8(repairProcess->readAllStandardError()).trimmed();
    if (exitStatus != QProcess::NormalExit || exitCode != 0 ||
        !output.contains("USB_FIX_OK")) {
        usbFixExecutionFailed = true;
        usbFixError = errorOutput.isEmpty() ? output : errorOutput;
        if (usbFixError.isEmpty()) {
            usbFixError = "未确认 USB 安装配置修改成功，请检查 Shell ROOT 授权和系统兼容性。";
        }
    }

    // 即使执行失败也尝试删除临时脚本，避免残留在设备上。
    startUsbFixCleanup();
}

void RepairWindow::onUsbFixStep3Finished(int exitCode, QProcess::ExitStatus exitStatus)
{
    ProcessManager::disconnectBusiness(repairProcess);

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        const QString cleanupError = QString::fromLocal8Bit(repairProcess->readAllStandardError()).trimmed();
        if (!cleanupError.isEmpty()) {
            usbFixError += (usbFixError.isEmpty() ? QString() : "\n") +
                "清理 usb.sh 失败：" + cleanupError;
        } else if (usbFixError.isEmpty()) {
            usbFixError = "清理 usb.sh 失败。";
        }
        usbFixExecutionFailed = true;
    }

    finishUsbFix(!usbFixExecutionFailed, usbFixError);
}

void RepairWindow::onUsbFixProcessError(QProcess::ProcessError error)
{
    if (error != QProcess::FailedToStart) {
        return;
    }

    const QString errorText = repairProcess->errorString().trimmed();
    if (usbFixStep == UsbFixStep::Execute) {
        usbFixExecutionFailed = true;
        usbFixError = errorText.isEmpty() ? "无法启动 usb.sh 执行命令。" : errorText;
        startUsbFixCleanup();
    } else if (usbFixStep == UsbFixStep::Cleanup) {
        usbFixExecutionFailed = true;
        usbFixError += (usbFixError.isEmpty() ? QString() : "\n") +
            (errorText.isEmpty() ? "无法启动清理命令。" : "清理 usb.sh 失败：" + errorText);
        finishUsbFix(false, usbFixError);
    } else {
        finishUsbFix(false, errorText.isEmpty() ? "无法启动 ADB 传送命令。" : errorText);
    }
}

void RepairWindow::finishUsbFix(bool success, const QString &detail)
{
    ProcessManager::disconnectBusiness(repairProcess);
    setButtonsEnabled(true);
    buttons[UsbFix]->setText("USB修复");

    if (success) {
        UIHelper::showCenteredMessageBox(QMessageBox::Information, "完成", "USB 安装已开启，安装拦截已关闭。\n请重新打开手机设置查看；开关未刷新时请重启手机。", this);
    } else {
        const QString message = detail.isEmpty() ? "USB修复失败。" : "USB修复失败：\n" + detail;
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", message, this);
    }
}

void RepairWindow::startUsbFixCleanup()
{
    ProcessManager::disconnectBusiness(repairProcess);
    if (!validateAdbOperation()) return;
    usbFixStep = UsbFixStep::Cleanup;
    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onUsbFixStep3Finished);
    ProcessManager::connectBusiness(repairProcess, &QProcess::errorOccurred,
            this, &RepairWindow::onUsbFixProcessError);
    startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("rm -f /storage/emulated/0/usb.sh"));
}

void RepairWindow::fixTmpFolder()
{
    if (DeviceOperationLease::busyFor(this)) return;
    // 检查设备连接
    if (DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "未检测到设备，请检查设备连接与授权。", this);
        return;
    }

    if (!beginAdbOperation()) return;
    buttons[TmpFix]->setText("修复中...");

    // 创建进程对象
    if (repairProcess) {
        repairProcess->deleteLater();
    }
    repairProcess = ProcessManager::createProcess(this);
    repairProcess->setWorkingDirectory(ResourceExtractor::getResourcePath());

    // 第1步：创建目录
    startTmpFixCommand(QStringList() << "shell" << "su" << "-c" << "mkdir -p /data/local/tmp",
                       TmpFixStep::CreateDirectory);
}

void RepairWindow::onTmpFixStepFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    ProcessManager::disconnectBusiness(repairProcess);
    const bool succeeded = exitStatus == QProcess::NormalExit && exitCode == 0;

    switch (tmpFixStep) {
    case TmpFixStep::CreateDirectory:
        if (succeeded) {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-c" << "chcon -R u:object_r:shell_data_file:s0 /data/local/tmp",
                               TmpFixStep::SetContext);
        } else {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-s" << "mkdir -p /data/local/tmp",
                               TmpFixStep::CreateDirectoryFallback);
        }
        break;
    case TmpFixStep::CreateDirectoryFallback:
        if (succeeded) {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-c" << "chcon -R u:object_r:shell_data_file:s0 /data/local/tmp",
                               TmpFixStep::SetContext);
        } else {
            finishTmpFix(false, "创建 /data/local/tmp 失败：" +
                QString::fromLocal8Bit(repairProcess->readAllStandardError()).trimmed());
        }
        break;
    case TmpFixStep::SetContext:
        if (succeeded) {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-c" << "chmod 777 /data/local/tmp",
                               TmpFixStep::SetPermissions);
        } else {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-s" << "chcon -R u:object_r:shell_data_file:s0 /data/local/tmp",
                               TmpFixStep::SetContextFallback);
        }
        break;
    case TmpFixStep::SetContextFallback:
        if (succeeded) {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-c" << "chmod 777 /data/local/tmp",
                               TmpFixStep::SetPermissions);
        } else {
            finishTmpFix(false, "设置 /data/local/tmp 的 SELinux 上下文失败：" +
                QString::fromLocal8Bit(repairProcess->readAllStandardError()).trimmed());
        }
        break;
    case TmpFixStep::SetPermissions:
        if (succeeded) {
            finishTmpFix(true, QString());
        } else {
            startTmpFixCommand(QStringList() << "shell" << "su" << "-s" << "chmod 777 /data/local/tmp",
                               TmpFixStep::SetPermissionsFallback);
        }
        break;
    case TmpFixStep::SetPermissionsFallback:
        if (succeeded) {
            finishTmpFix(true, QString());
        } else {
            finishTmpFix(false, "设置 /data/local/tmp 权限失败：" +
                QString::fromLocal8Bit(repairProcess->readAllStandardError()).trimmed());
        }
        break;
    }
}

void RepairWindow::onTmpFixProcessError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart) {
        const QString errorText = repairProcess->errorString().trimmed();
        finishTmpFix(false, errorText.isEmpty() ? "无法启动修复命令。" : errorText);
    }
}

void RepairWindow::finishTmpFix(bool success, const QString &detail)
{
    ProcessManager::disconnectBusiness(repairProcess);
    setButtonsEnabled(true);
    buttons[TmpFix]->setText("修复TMP");

    if (success) {
        UIHelper::showCenteredMessageBox(QMessageBox::Information, "完成", "/data/local/tmp 修复完成！", this);
    } else {
        const QString message = detail.isEmpty() ? "/data/local/tmp 修复失败。" : "/data/local/tmp 修复失败：\n" + detail;
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", message, this);
    }
}

void RepairWindow::startTmpFixCommand(const QStringList &arguments, TmpFixStep step)
{
    ProcessManager::disconnectBusiness(repairProcess);
    if (!validateAdbOperation()) return;
    tmpFixStep = step;
    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onTmpFixStepFinished);
    ProcessManager::connectBusiness(repairProcess, &QProcess::errorOccurred,
            this, &RepairWindow::onTmpFixProcessError);
    startAdbCommand(arguments);
}

void RepairWindow::installApk()
{
    if (DeviceOperationLease::busyFor(this)) return;
    // 检查设备连接
    if (DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "未检测到设备，请检查设备连接与授权。", this);
        return;
    }

    // 让用户选择APK文件或文件夹
    QMessageBox::StandardButton choice = UIHelper::showCenteredQuestion("选择安装方式",
        "请选择安装方式：\n\n"
        "点击 [是] - 选择单个APK文件\n"
        "点击 [否] - 选择包含APK的文件夹", this);

    apkFilesToInstall.clear();
    QString desktopPath = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);

    if (choice == QMessageBox::Yes) {
        // 选择单个APK文件
        QStringList files = QFileDialog::getOpenFileNames(
            this,
            "选择APK文件",
            desktopPath,
            "APK文件 (*.apk);;All Files (*.*)"
        );

        if (files.isEmpty()) {
            return;
        }

        apkFilesToInstall = files;
    } else if (choice == QMessageBox::No) {
        // 选择文件夹
        QString folder = QFileDialog::getExistingDirectory(
            this,
            "选择包含APK的文件夹",
            desktopPath,
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
        );

        if (folder.isEmpty()) {
            return;
        }

        // 扫描文件夹中的所有APK文件
        QDir dir(folder);
        QStringList apkFiles = dir.entryList(QStringList() << "*.apk", QDir::Files);

        if (apkFiles.isEmpty()) {
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "所选文件夹中没有找到APK文件！", this);
            return;
        }

        for (const QString &apk : apkFiles) {
            apkFilesToInstall.append(folder + "/" + apk);
        }
    } else {
        // 用户取消
        return;
    }

    // 确认安装
    QString confirmMsg = QString("即将安装 %1 个APK文件：\n\n").arg(apkFilesToInstall.size());
    for (int i = 0; i < qMin(apkFilesToInstall.size(), 5); ++i) {
        confirmMsg += QFileInfo(apkFilesToInstall[i]).fileName() + "\n";
    }
    if (apkFilesToInstall.size() > 5) {
        confirmMsg += QString("...等共 %1 个文件").arg(apkFilesToInstall.size());
    }
    confirmMsg += "\n是否继续？";

    QMessageBox::StandardButton reply = UIHelper::showCenteredQuestion("确认安装", confirmMsg, this);
    if (reply != QMessageBox::Yes) {
        return;
    }

    // 开始安装
    if (!beginAdbOperation()) return;
    buttons[InstallApk]->setText("安装中...");

    currentApkIndex = 0;
    successCount = 0;
    failCount = 0;
    apkInstallStep = ApkInstallStep::Push;

    // 创建进程对象
    if (repairProcess) {
        repairProcess->deleteLater();
    }
    repairProcess = ProcessManager::createProcess(this);
    repairProcess->setWorkingDirectory(ResourceExtractor::getResourcePath());

    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onApkInstallStepFinished);

    // 第一步：推送APK到设备
    QString apkPath = apkFilesToInstall[currentApkIndex];
    QString apkName = QFileInfo(apkPath).fileName();
    QString remotePath = "/data/local/tmp/" + apkName;

    buttons[InstallApk]->setText(QString("推送中(%1/%2)").arg(1).arg(apkFilesToInstall.size()));
    startAdbCommand(QStringList() << "push" << apkPath << remotePath);
}

void RepairWindow::onApkInstallStepFinished()
{
    if (!validateAdbOperation()) return;
    int exitCode = repairProcess->exitCode();
    QString output = QString::fromLocal8Bit(repairProcess->readAllStandardOutput());
    QString error = QString::fromLocal8Bit(repairProcess->readAllStandardError());
    QString apkPath = apkFilesToInstall[currentApkIndex];
    QString apkName = QFileInfo(apkPath).fileName();
    QString remotePath = "/data/local/tmp/" + apkName;

    switch (apkInstallStep) {
    case ApkInstallStep::Push:  // push完成
        if (exitCode != 0) {
            qCDebug(AppLogging::devices()) << "推送失败:" << apkName << error;
            failCount++;
            // 跳过这个APK，继续下一个
            currentApkIndex++;
            apkInstallStep = ApkInstallStep::Push;
            if (currentApkIndex < apkFilesToInstall.size()) {
                QString nextApk = apkFilesToInstall[currentApkIndex];
                QString nextName = QFileInfo(nextApk).fileName();
                QString nextRemote = "/data/local/tmp/" + nextName;
                buttons[InstallApk]->setText(QString("推送中(%1/%2)").arg(currentApkIndex + 1).arg(apkFilesToInstall.size()));
                startAdbCommand(QStringList() << "push" << nextApk << nextRemote);
            } else {
                goto finished;
            }
        } else {
            // push成功，执行pm install (su -c)
            apkInstallStep = ApkInstallStep::InstallWithSuC;
            buttons[InstallApk]->setText(QString("安装中(%1/%2)").arg(currentApkIndex + 1).arg(apkFilesToInstall.size()));
            // 路径先按内层 shell 引用，再引用完整的 su 命令字符串
            startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("pm install -r " + ShellCommand::quote(remotePath)));
        }
        break;

    case ApkInstallStep::InstallWithSuC:  // install with -c 完成
        if (installationSucceeded(repairProcess, output + "\n" + error, true)) {
            successCount++;
            qCDebug(AppLogging::devices()) << "安装成功:" << apkName;
            // 删除临时文件
            apkInstallStep = ApkInstallStep::DeleteTemporaryFile;
            startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("rm -f " + ShellCommand::quote(remotePath)));
        } else {
            // -c 失败，尝试使用 -s
            qCDebug(AppLogging::devices()) << "su -c 失败，尝试 su -s:" << apkName;
            apkInstallStep = ApkInstallStep::InstallWithSuS;
            startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("pm install -r " + ShellCommand::quote(remotePath), "-s"));
        }
        break;

    case ApkInstallStep::InstallWithSuS:  // install with -s 完成
        if (installationSucceeded(repairProcess, output + "\n" + error, true)) {
            successCount++;
            qCDebug(AppLogging::devices()) << "安装成功(su -s):" << apkName;
        } else {
            failCount++;
            qCDebug(AppLogging::devices()) << "安装失败:" << apkName << output << error;
        }
        // 删除临时文件
        apkInstallStep = ApkInstallStep::DeleteTemporaryFile;
        startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("rm -f " + ShellCommand::quote(remotePath)));
        break;

    case ApkInstallStep::DeleteTemporaryFile:  // delete完成
        // 继续下一个APK
        currentApkIndex++;
        apkInstallStep = ApkInstallStep::Push;

        if (currentApkIndex < apkFilesToInstall.size()) {
            QString nextApk = apkFilesToInstall[currentApkIndex];
            QString nextName = QFileInfo(nextApk).fileName();
            QString nextRemote = "/data/local/tmp/" + nextName;
            buttons[InstallApk]->setText(QString("推送中(%1/%2)").arg(currentApkIndex + 1).arg(apkFilesToInstall.size()));
            startAdbCommand(QStringList() << "push" << nextApk << nextRemote);
        } else {
            goto finished;
        }
        break;
    }
    return;

finished:
    // 全部安装完成
    ProcessManager::disconnectBusiness(repairProcess);
    setButtonsEnabled(true);
    buttons[InstallApk]->setText("安装APK");

    // 只有失败时才显示结果
    if (failCount > 0) {
        QString resultMsg = QString("安装完成！\n\n"
            "成功：%1 个\n"
            "失败：%2 个").arg(successCount).arg(failCount);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "安装结果", resultMsg, this);
    }
}

void RepairWindow::installModule()
{
    if (DeviceOperationLease::busyFor(this)) return;
    // 检查设备连接
    if (DeviceManager::instance()->currentMode() != DeviceManager::ADB) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "未检测到设备，请检查设备连接与授权。", this);
        return;
    }

    // 让用户选择模块文件或文件夹
    QMessageBox::StandardButton choice = UIHelper::showCenteredQuestion("选择安装方式",
        "请选择安装方式：\n\n"
        "点击 [是] - 选择单个或多个ZIP模块文件\n"
        "点击 [否] - 选择包含模块的文件夹", this);

    moduleFilesToInstall.clear();
    QString desktopPath = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);

    if (choice == QMessageBox::Yes) {
        // 选择ZIP文件
        QStringList files = QFileDialog::getOpenFileNames(
            this,
            "选择模块文件",
            desktopPath,
            "模块文件 (*.zip);;All Files (*.*)"
        );

        if (files.isEmpty()) {
            return;
        }

        moduleFilesToInstall = files;
    } else if (choice == QMessageBox::No) {
        // 选择文件夹
        QString folder = QFileDialog::getExistingDirectory(
            this,
            "选择包含模块的文件夹",
            desktopPath,
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
        );

        if (folder.isEmpty()) {
            return;
        }

        // 扫描文件夹中的所有ZIP文件
        QDir dir(folder);
        QStringList zipFiles = dir.entryList(QStringList() << "*.zip", QDir::Files);

        if (zipFiles.isEmpty()) {
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "所选文件夹中没有找到ZIP模块文件！", this);
            return;
        }

        for (const QString &zip : zipFiles) {
            moduleFilesToInstall.append(folder + "/" + zip);
        }
    } else {
        return;
    }

    // 禁用按钮，开始检测Root管理器
    if (!beginAdbOperation()) return;
    buttons[InstallModule]->setText("检测中...");

    // 创建进程对象
    if (repairProcess) {
        repairProcess->deleteLater();
    }
    repairProcess = ProcessManager::createProcess(this);
    repairProcess->setWorkingDirectory(ResourceExtractor::getResourcePath());

    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onRootDetectFinished);

    // 检测Root管理器类型：检查特定目录是否存在（需要root权限）
    // Magisk: /data/adb/magisk
    // APatch: /data/adb/ap
    // KernelSU: /data/adb/ksu
    // 使用 su -c 执行，因为 /data/adb 需要root权限访问
    startAdbCommand(QStringList() << "shell"
        << "su -c 'echo MAGISK:$([ -d /data/adb/magisk ] && echo YES || echo NO):AP:$([ -d /data/adb/ap ] && echo YES || echo NO):KSU:$([ -d /data/adb/ksu ] && echo YES || echo NO)'");
}

void RepairWindow::onRootDetectFinished()
{
    ProcessManager::disconnectBusiness(repairProcess);
    if (!validateAdbOperation()) return;

    QString output = QString::fromLocal8Bit(repairProcess->readAllStandardOutput());
    QString error = QString::fromLocal8Bit(repairProcess->readAllStandardError());
    QString combined = output + error;

    qCDebug(AppLogging::devices()) << "Root检测结果:" << combined;

    // 解析检测结果
    bool hasMagisk = combined.contains("MAGISK:YES");
    bool hasApatch = combined.contains("AP:YES");
    bool hasKsu = combined.contains("KSU:YES");

    // 确定使用哪个Root管理器（优先级：APatch > KSU > Magisk）
    QString detectedRoot;
    if (hasApatch) {
        rootManagerType = RootManager::APatch;
        detectedRoot = "APatch";
    } else if (hasKsu) {
        rootManagerType = RootManager::KernelSU;
        detectedRoot = "KernelSU";
    } else if (hasMagisk) {
        rootManagerType = RootManager::Magisk;
        detectedRoot = "Magisk";
    } else {
        // 未检测到Root管理器
        setButtonsEnabled(true);
        buttons[InstallModule]->setText("安装模块");
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            "未检测到支持的Root管理器！\n\n"
            "支持的类型：Magisk/Alpha、APatch、KernelSU", this);
        return;
    }

    // 确认安装
    QString confirmMsg = QString("检测到 %1，即将安装 %2 个模块：\n\n").arg(detectedRoot).arg(moduleFilesToInstall.size());
    for (int i = 0; i < qMin(moduleFilesToInstall.size(), 5); ++i) {
        confirmMsg += QFileInfo(moduleFilesToInstall[i]).fileName() + "\n";
    }
    if (moduleFilesToInstall.size() > 5) {
        confirmMsg += QString("...等共 %1 个文件").arg(moduleFilesToInstall.size());
    }
    confirmMsg += "\n是否继续？";

    QMessageBox::StandardButton reply = UIHelper::showCenteredQuestion("确认安装", confirmMsg, this);
    if (reply != QMessageBox::Yes) {
        setButtonsEnabled(true);
        buttons[InstallModule]->setText("安装模块");
        return;
    }

    // 开始安装
    startModuleInstall();
}

void RepairWindow::startModuleInstall()
{
    if (DeviceOperationLease::busyFor(this)) return;
    if (!validateAdbOperation()) return;
    buttons[InstallModule]->setText("安装中...");

    currentModuleIndex = 0;
    moduleSuccessCount = 0;
    moduleFailCount = 0;
    moduleInstallStep = ModuleInstallStep::Push;

    ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &RepairWindow::onModuleInstallStepFinished);

    // 第一步：推送模块到设备
    QString modulePath = moduleFilesToInstall[currentModuleIndex];
    QString moduleName = QFileInfo(modulePath).fileName();
    QString remotePath = "/data/local/tmp/" + moduleName;

    buttons[InstallModule]->setText(QString("推送中(%1/%2)").arg(1).arg(moduleFilesToInstall.size()));
    startAdbCommand(QStringList() << "push" << modulePath << remotePath);
}

void RepairWindow::onModuleInstallStepFinished()
{
    if (!validateAdbOperation()) return;
    int exitCode = repairProcess->exitCode();
    QString output = QString::fromLocal8Bit(repairProcess->readAllStandardOutput());
    QString error = QString::fromLocal8Bit(repairProcess->readAllStandardError());
    QString modulePath = moduleFilesToInstall[currentModuleIndex];
    QString moduleName = QFileInfo(modulePath).fileName();
    QString remotePath = "/data/local/tmp/" + moduleName;

    switch (moduleInstallStep) {
    case ModuleInstallStep::Push:  // push完成
        if (exitCode != 0) {
            qCDebug(AppLogging::devices()) << "推送失败:" << moduleName << error;
            moduleFailCount++;
            // 跳过这个模块，继续下一个
            currentModuleIndex++;
            moduleInstallStep = ModuleInstallStep::Push;
            if (currentModuleIndex < moduleFilesToInstall.size()) {
                QString nextModule = moduleFilesToInstall[currentModuleIndex];
                QString nextName = QFileInfo(nextModule).fileName();
                QString nextRemote = "/data/local/tmp/" + nextName;
                buttons[InstallModule]->setText(QString("推送中(%1/%2)").arg(currentModuleIndex + 1).arg(moduleFilesToInstall.size()));
                startAdbCommand(QStringList() << "push" << nextModule << nextRemote);
            } else {
                goto module_finished;
            }
        } else {
            // push成功，执行安装命令
            moduleInstallStep = ModuleInstallStep::Install;
            buttons[InstallModule]->setText(QString("安装中(%1/%2)").arg(currentModuleIndex + 1).arg(moduleFilesToInstall.size()));

            // 根据Root管理器类型执行不同的安装命令
            QString installCmd;
            switch (rootManagerType) {
                case RootManager::Magisk:  // Magisk/Alpha
                    installCmd = QString("magisk --install-module %1").arg(ShellCommand::quote(remotePath));
                    break;
                case RootManager::APatch:  // APatch
                    installCmd = QString("/data/adb/ap/bin/apd module install %1").arg(ShellCommand::quote(remotePath));
                    break;
                case RootManager::KernelSU:  // KernelSU
                    installCmd = QString("/data/adb/ksu/bin/ksud module install %1").arg(ShellCommand::quote(remotePath));
                    break;
            }
            startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot(installCmd));
        }
        break;

    case ModuleInstallStep::Install:  // install完成
        {
            // 检查安装结果
            QString combined = output + error;
            const bool success = installationSucceeded(repairProcess, combined, false);

            if (success) {
                moduleSuccessCount++;
                qCDebug(AppLogging::devices()) << "模块安装成功:" << moduleName;
            } else {
                moduleFailCount++;
                qCDebug(AppLogging::devices()) << "模块安装失败:" << moduleName << combined;
            }

            // 删除临时文件
            moduleInstallStep = ModuleInstallStep::DeleteTemporaryFile;
            startAdbCommand(QStringList() << "shell" << ShellCommand::asRoot("rm -f " + ShellCommand::quote(remotePath)));
        }
        break;

    case ModuleInstallStep::DeleteTemporaryFile:  // delete完成
        // 继续下一个模块
        currentModuleIndex++;
        moduleInstallStep = ModuleInstallStep::Push;

        if (currentModuleIndex < moduleFilesToInstall.size()) {
            QString nextModule = moduleFilesToInstall[currentModuleIndex];
            QString nextName = QFileInfo(nextModule).fileName();
            QString nextRemote = "/data/local/tmp/" + nextName;
            buttons[InstallModule]->setText(QString("推送中(%1/%2)").arg(currentModuleIndex + 1).arg(moduleFilesToInstall.size()));
            startAdbCommand(QStringList() << "push" << nextModule << nextRemote);
        } else {
            goto module_finished;
        }
        break;
    }
    return;

module_finished:
    // 全部安装完成
    ProcessManager::disconnectBusiness(repairProcess);

    if (moduleFailCount > 0) {
        // 有失败，显示结果
        setButtonsEnabled(true);
        buttons[InstallModule]->setText("安装模块");
        QString resultMsg = QString("模块安装完成！\n\n"
            "成功：%1 个\n"
            "失败：%2 个").arg(moduleSuccessCount).arg(moduleFailCount);
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "安装结果", resultMsg, this);
    } else {
        // 全部成功，自动重启设备
        buttons[InstallModule]->setText("重启中...");

        ProcessManager::connectBusiness(repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this](int, QProcess::ExitStatus) {
            ProcessManager::disconnectBusiness(repairProcess);
            setButtonsEnabled(true);
            buttons[InstallModule]->setText("安装模块");
        });
        if (!validateAdbOperation()) return;
        startAdbCommand(QStringList() << "reboot");
    }
}

bool RepairWindow::hasActiveOugaTask() const {
    if ((xiaomiWindow && xiaomiWindow->isBusy()) || (ougaWindow && ougaWindow->isBusy()) ||
        (visualWindow && visualWindow->isBusy()))
        return true;
    // Include read-only discovery and modal operations owned by a tool service.
    for (QObject *owner = DeviceOperationLease::owner(); owner; owner = owner->parent())
        if (owner == ougaWindow || owner == xiaomiWindow || owner == visualWindow) return true;
    return false;
}
void RepairWindow::closeEvent(QCloseEvent *event) {
    // Keep services, signal connections and logs alive while hidden.
    QWidget::closeEvent(event);
}
