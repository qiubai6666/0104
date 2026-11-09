#include <QApplication>
#include <QDebug>
#include <QMessageBox>
#include <QDir>
#include <QLockFile>
#include <QStandardPaths>
#include <QStringList>
#include <QEvent>
#include "startuppreparation.h"
#include "menuwidget.h"
#include "deviceoperationlease.h"
#include "passworddialog.h"
#include "processmanager.h"
#include "devicemanager.h"
#include "resourceextractor.h"
#include "integritychecker.h"
#include "version.h"
#include "apptheme.h"
#include "config-io-service.h"

namespace {
// Complete process cleanup while the application event loop is still running.
class ShutdownGuard : public QObject
{
public:
    explicit ShutdownGuard(QObject *parent) : QObject(parent) { qApp->installEventFilter(this); }
protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() != QEvent::Quit || ready || DeviceOperationLease::blocksApplicationExit())
            return false;
        if (!closing) {
            closing = true;
            for (QWidget *window : QApplication::topLevelWidgets()) window->setEnabled(false);
            DeviceManager::instance()->stopMonitoring();
            ConfigIoService::shutdown(this, [this] {
                ProcessManager::stopAllProcessesAsync(this, [this] {
                    ready = true;
                    QCoreApplication::quit();
                });
            });
        }
        event->ignore();
        return true;
    }
private:
    bool closing = false;
    bool ready = false;
};
}

int main(int argc, char *argv[])
{
    // ADB 在服务启动时读取此变量；USB 检测/投屏不需要常驻局域网发现。
    // 无线页自行按需发现设备，避免重启其他工具可能正在共享的 ADB 服务。
    qputenv("ADB_MDNS", "0");
    QApplication application(argc, argv);
    // 必须在任何窗口创建前锁定浅色外观，否则深色主题下会出现白底白字。
    applyLightAppearance(application);

    // 设置应用程序信息
    application.setApplicationName(APP_NAME);
    application.setApplicationDisplayName(APP_NAME);
    application.setOrganizationName(APP_ORGANIZATION);
    application.setApplicationVersion(APP_VERSION);

    // 锁放在资源目录之外，防止另一实例重建或清理正在使用的工具。
    const QString lockRoot = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (lockRoot.isEmpty() || !QDir().mkpath(lockRoot)) {
        QMessageBox::critical(nullptr, "启动失败", "无法创建应用锁目录。");
        return -1;
    }
    QLockFile instanceLock(QDir(lockRoot).filePath(QStringLiteral("orange-tools.instance.lock")));
    instanceLock.setStaleLockTime(0);
    if (!instanceLock.tryLock(0)) {
        QMessageBox::warning(nullptr, "无法启动", "程序已在运行，或无法取得应用锁。请先关闭已有实例。");
        return -1;
    }

    // 程序完整性验证
    IntegrityChecker::CheckResult integrityResult = IntegrityChecker::verifyIntegrity();
    if (!integrityResult.success) {
        QString errorMsg = integrityResult.errorMessage;
        if (!integrityResult.missingFiles.isEmpty()) {
            errorMsg += "\n\n缺失文件: " + integrityResult.missingFiles.join(", ");
        }
        if (!integrityResult.corruptedFiles.isEmpty()) {
            errorMsg += "\n\n损坏文件: " + integrityResult.corruptedFiles.join(", ");
        }
        QMessageBox::critical(nullptr, "完整性验证失败", errorMsg);
        qDebug() << "程序完整性验证失败，程序退出";
        return -1;
    }

    // 授权通过前不向磁盘释放工具资源。
    application.setQuitOnLastWindowClosed(false);
    PasswordDialog passwordDialog;
    bool authorized = false;
    StartupPreparation::Result preparationResult;
    QObject::connect(&passwordDialog, &PasswordDialog::passwordVerified, &passwordDialog, [&] {
        authorized = true;
        qDebug() << OrangeSecrets::passwordAccepted();
        const QString targetPath = ResourceExtractor::getResourcePath();
        const QString imagePath = ResourceExtractor::getNeilImagePath();
        StartupPreparation::start(authorized, &passwordDialog,
            [targetPath, imagePath] {
                StartupPreparation::Result result;
                result.success = ResourceExtractor::extractResources(targetPath, imagePath, &result.failedFiles);
                return result;
            }, [&](const StartupPreparation::Result &result) {
                preparationResult = result;
                passwordDialog.finishPreparation(result.success);
            });
    });
    if (passwordDialog.exec() != QDialog::Accepted) {
        if (!authorized) {
            qDebug() << OrangeSecrets::passwordRejected();
            return 0;
        }
        const QStringList failedResources = preparationResult.failedFiles;
        QString message = QStringLiteral("资源提取失败，已停止启动，避免使用不完整的工具。");
        if (!failedResources.isEmpty()) {
            message += QStringLiteral("\n\n未能写入: ") + failedResources.join(QStringLiteral(", "));
            message += QStringLiteral("\n\n请结束占用上述文件的后台进程后重试（通常无需重启电脑）。"
                                      "\n若为上次运行留下的 ADB 服务，可执行：\n\"%1\" kill-server")
                           .arg(QDir::toNativeSeparators(ResourceExtractor::getAdbPath()));
        } else {
            message += QStringLiteral("\n\n请检查磁盘空间、目录权限或安全软件拦截后重试。");
        }
        QMessageBox::critical(nullptr, "启动失败", message);
        return -1;
    }

    new ShutdownGuard(&application);

    DeviceOperationLease::setIdleCheck([] {
        return !ProcessManager::hasActiveDeviceProcesses();
    });
    DeviceOperationLease::setReadyCheck([](QObject *context, DeviceOperationLease::ReadyCallback done) {
        DeviceManager::instance()->whenChannelsReady(context, std::move(done));
    });
    DeviceOperationLease::setCommandCheck([](DeviceOperationLease::OperationKind kind) {
        return kind == DeviceOperationLease::OperationKind::Fastboot
                && DeviceManager::instance()->externalFastbootRunning()
            ? QStringLiteral("其他终端正在运行 Fastboot，未启动本次命令。请等待其结束后重试。")
            : QString();
    });
    QObject::connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, &application, [](bool held) {
        if (held) DeviceManager::instance()->pauseMonitoring();
        else DeviceManager::instance()->resumeMonitoring();
    });

    // 密码框准备完成后直接显示悬浮球；控制中心面板由悬浮球唤起。
    MenuWidget menu;
    menu.showBall();

    return application.exec();
}
