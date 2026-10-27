#ifndef RESOURCEEXTRACTOR_H
#define RESOURCEEXTRACTOR_H

#include <QString>
#include <QStringList>

// 把编译进 exe 的工具资源解包到用户数据目录，并统一提供路径。
class ResourceExtractor
{
public:
    // 提取所有资源到AppData目录；failedFiles 返回未能写入的资源相对路径。
    static bool extractResources(QStringList *failedFiles = nullptr);

    // 显式输出路径用于隔离验证，不触碰用户现有资源目录。
    static bool extractResources(const QString &targetPath, const QString &neilImagePath,
                                 QStringList *failedFiles = nullptr);

    // 获取资源目录路径
    static QString getResourcePath();

    // 获取adb.exe路径
    static QString getAdbPath();

    // 获取fastboot.exe路径
    static QString getFastbootPath();

    // 获取Neil.jpg路径（独立于qiubai目录）
    static QString getNeilImagePath();

private:
    ResourceExtractor() = default;
    static bool extractFile(const QString &resourcePath, const QString &outputPath);
    static bool isIdenticalToResource(const QString &resourcePath, const QString &outputPath);
};

#endif // RESOURCEEXTRACTOR_H
