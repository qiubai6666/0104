#include "integritychecker.h"
#include "sensitivestrings.h"
#include "app-logging.h"
#include <QFile>
#include <QDebug>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

// 关键文件列表（必须存在且完整）
QStringList IntegrityChecker::getCriticalFiles()
{
    return QStringList()
        << "adb.exe"
        << "fastboot.exe"
        << "scrcpy.exe"
        << "scrcpy-server"
        << "payload-dumper-go.exe"
        << "AdbWinApi.dll"
        << "AdbWinUsbApi.dll"
        << "libusb-1.0.dll"
        << "SDL3.dll"
        << "avcodec-62.dll"
        << "avformat-62.dll"
        << "avutil-60.dll"
        << "swresample-6.dll";
}

IntegrityChecker::CheckResult IntegrityChecker::verifyEmbeddedResources()
{
    CheckResult result;
    result.success = true;

    QStringList criticalFiles = getCriticalFiles();

    for (const QString &fileName : criticalFiles) {
        QString resourcePath = ":/qiubai/qiubai/" + fileName;
        QFile resourceFile(resourcePath);

        if (!resourceFile.exists() || !resourceFile.open(QIODevice::ReadOnly)) {
            result.missingFiles.append(fileName);
            result.success = false;
            qCDebug(AppLogging::startup()) << "嵌入资源缺失:" << fileName;
        } else {
            // Opening plus size validates presence/readability without loading every tool.
            const bool empty = resourceFile.size() <= 0;
            resourceFile.close();

            if (empty) {
                result.corruptedFiles.append(fileName);
                result.success = false;
                qCDebug(AppLogging::startup()) << "嵌入资源损坏:" << fileName;
            }
        }
    }

    if (!result.success) {
        result.errorMessage = "程序资源文件不完整，可能已被篡改或损坏！";
    }

    return result;
}

IntegrityChecker::CheckResult IntegrityChecker::verifyIntegrity()
{
    CheckResult result;
    result.success = true;

    qCDebug(AppLogging::startup()) << OrangeSecrets::integrityStarted();

    // 1. 反调试检测
    if (isDebuggerAttached()) {
        result.success = false;
        result.errorMessage = "检测到调试器，程序拒绝运行！";
        qCDebug(AppLogging::startup()) << OrangeSecrets::debuggerWarning();
        return result;
    }

    // 2. 验证嵌入的资源
    CheckResult embeddedResult = verifyEmbeddedResources();
    if (!embeddedResult.success) {
        result.success = false;
        result.errorMessage = embeddedResult.errorMessage;
        result.missingFiles = embeddedResult.missingFiles;
        result.corruptedFiles = embeddedResult.corruptedFiles;
        return result;
    }

    qCDebug(AppLogging::startup()) << OrangeSecrets::integrityAccepted();
    return result;
}

bool IntegrityChecker::isDebuggerAttached()
{
#ifdef Q_OS_WIN
    // Windows平台反调试检测
    return IsDebuggerPresent() != 0;
#else
    // 其他平台暂不实现
    return false;
#endif
}
