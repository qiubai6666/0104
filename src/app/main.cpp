#include <QApplication>
#include <QDebug>
#include <QMessageBox>
#include <QDir>
#include <QLockFile>
#include <QStandardPaths>
#include <QStringList>
#include "menuwidget.h"
#include "deviceoperationlease.h"
#include "passworddialog.h"
#include "processmanager.h"
#include "devicemanager.h"
#include "resourceextractor.h"
#include "integritychecker.h"
#include "version.h"
#include "apptheme.h"

int main(int argc, char *argv[])
{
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

    // 提取嵌入的资源文件
    QStringList failedResources;
    if (!ResourceExtractor::extractResources(&failedResources)) {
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

    // 覆盖正常退出方式；仅清理当前应用持有的进程对象。
    QObject::connect(&application, &QCoreApplication::aboutToQuit, &application, []() {
        DeviceManager::instance()->stopMonitoring();
        ProcessManager::stopAllProcesses();
    });

    DeviceOperationLease::setIdleCheck([] {
        return !ProcessManager::hasActiveDeviceProcesses()
               && !DeviceManager::instance()->consoleSessionActive();
    });
    QObject::connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, &application, [](bool held) {
        if (held) DeviceManager::instance()->pauseMonitoring();
        else DeviceManager::instance()->resumeMonitoring();
    });

    // 密码验证
    PasswordDialog passwordDialog;
    if (passwordDialog.exec() != QDialog::Accepted) {
        // 用户取消或密码错误次数过多，退出程序
        qDebug() << OrangeSecrets::passwordRejected();
        return 0;
    }

    qDebug() << OrangeSecrets::passwordAccepted();

    // 密码验证通过后，仅显示悬浮球；控制中心面板由悬浮球唤起。
    MenuWidget menu;
    menu.showBall();

    return application.exec();
}
