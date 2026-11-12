#include "app-logging.h"
#include "resourceextractor.h"
#include "version.h"
#include <QCryptographicHash>
#include <QFile>
#include <QDir>
#include <QStandardPaths>
#include <QDebug>
#include <QDirIterator>

QString ResourceExtractor::getResourcePath()
{
    // 直接使用AppData/Local/qiubai目录
    QString appDataPath = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return appDataPath + "/" + RESOURCE_FOLDER;
}

bool ResourceExtractor::extractFile(const QString &resourcePath, const QString &outputPath)
{
    QFile resourceFile(resourcePath);
    if (!resourceFile.open(QIODevice::ReadOnly)) {
        qCWarning(AppLogging::resources()) << "无法打开资源文件:" << resourcePath << resourceFile.errorString();
        return false;
    }

    QFile outputFile(outputPath);
    if (!outputFile.open(QIODevice::WriteOnly)) {
        qCWarning(AppLogging::resources()) << "无法创建输出文件:" << outputPath << outputFile.errorString();
        resourceFile.close();
        return false;
    }

    // Bound the working buffer even for large embedded tools.
    bool success = true;
    while (!resourceFile.atEnd()) {
        const QByteArray data = resourceFile.read(256 * 1024);
        if (data.isEmpty() || outputFile.write(data) != data.size()) {
            success = false;
            break;
        }
    }
    success = success && resourceFile.error() == QFileDevice::NoError && outputFile.flush();
    if (!success) {
        qCWarning(AppLogging::resources()) << "写入资源失败:" << outputPath << outputFile.errorString();
    }
    outputFile.close();
    resourceFile.close();

    return success;
}

bool ResourceExtractor::isIdenticalToResource(const QString &resourcePath, const QString &outputPath)
{
    QFile resourceFile(resourcePath);
    if (!resourceFile.open(QIODevice::ReadOnly)) {
        return false;
    }
    QFile outputFile(outputPath);
    if (!outputFile.open(QIODevice::ReadOnly) || outputFile.size() != resourceFile.size()) {
        return false;
    }

    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&outputFile) || outputFile.error() != QFileDevice::NoError) {
        return false;
    }
    QCryptographicHash resourceHash(QCryptographicHash::Sha256);
    return resourceHash.addData(&resourceFile) && resourceFile.error() == QFileDevice::NoError
        && hash.result() == resourceHash.result();
}

bool ResourceExtractor::extractResources(QStringList *failedFiles)
{
    return extractResources(getResourcePath(), getNeilImagePath(), failedFiles);
}

bool ResourceExtractor::extractResources(const QString &targetPath, const QString &neilImagePath,
                                         QStringList *failedFiles)
{
    if (failedFiles) {
        failedFiles->clear();
    }
    QStringList failures;

    QDir targetDir(targetPath);

    // 如果目录已存在，先删除；被运行中工具占用的文件会保留，后续按内容一致性复用。
    if (targetDir.exists()) {
        qCDebug(AppLogging::resources()) << "资源目录已存在，删除旧目录:" << targetPath;
        if (!targetDir.removeRecursively()) {
            qCDebug(AppLogging::resources()) << "警告：无法完全删除旧目录，尝试继续...";
        }
    }

    // 创建目录
    QDir dir;
    if (!dir.mkpath(targetPath)) {
        qCWarning(AppLogging::resources()) << "无法创建目录:" << targetPath;
        return false;
    }

    qCDebug(AppLogging::resources()) << "开始提取资源到:" << targetPath;

    // 遍历所有qiubai资源
    const QDir resourceRoot(":/qiubai/qiubai");
    QDirIterator it(resourceRoot.path(), QDirIterator::Subdirectories);
    int successCount = 0;
    int totalCount = 0;

    while (it.hasNext()) {
        QString resourcePath = it.next();
        QFileInfo fileInfo(resourcePath);

        if (fileInfo.isFile()) {
            totalCount++;
            QString fileName = fileInfo.fileName();
            const QString relativeName = resourceRoot.relativeFilePath(resourcePath);
            QString outputPath;

            // Neil.jpg 单独提取到 AppData/Local 目录
            if (fileName == "Neil.jpg") {
                outputPath = neilImagePath;
            } else {
                outputPath = targetDir.filePath(relativeName);
            }

            // 保留 bin/ 中解压及 Super 工具布局；设备工具在根目录共用一套。
            if (QFile::exists(outputPath) && isIdenticalToResource(resourcePath, outputPath)) {
                // 运行中的工具会锁定自身文件；内容一致时直接复用，避免整体启动失败。
                successCount++;
                qCDebug(AppLogging::resources()) << "资源已存在且一致，跳过写入:" << relativeName;
            } else if (dir.mkpath(QFileInfo(outputPath).absolutePath()) &&
                       extractFile(resourcePath, outputPath)) {
                successCount++;
                qCDebug(AppLogging::resources()) << "提取成功:" << relativeName;
            } else {
                failures.append(relativeName);
                qCDebug(AppLogging::resources()) << "提取失败:" << relativeName;
            }
        }
    }

    qCDebug(AppLogging::resources()) << "资源提取完成:" << successCount << "/" << totalCount;
    if (failedFiles) {
        *failedFiles = failures;
    }
    return totalCount > 0 && successCount == totalCount;
}

QString ResourceExtractor::getAdbPath()
{
    return getResourcePath() + "/adb.exe";
}

QString ResourceExtractor::getFastbootPath()
{
    return getResourcePath() + "/fastboot.exe";
}

QString ResourceExtractor::getNeilImagePath()
{
    // Neil.jpg 独立存放在 AppData/Local 目录（与 qiubai 同级）
    QString appDataPath = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return appDataPath + "/Neil.jpg";
}
