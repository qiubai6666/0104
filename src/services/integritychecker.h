#ifndef INTEGRITYCHECKER_H
#define INTEGRITYCHECKER_H

#include <QString>
#include <QStringList>

// 启动时检查调试器和嵌入资源是否存在、可读且非空。
// 当前启动流程不执行可信哈希比对。
class IntegrityChecker
{
public:
    // 验证结果结构
    struct CheckResult {
        bool success;
        QString errorMessage;
        QStringList missingFiles;
        QStringList corruptedFiles;
    };

    // 验证程序完整性
    static CheckResult verifyIntegrity();

    // 验证嵌入的资源文件是否完整
    static CheckResult verifyEmbeddedResources();

    // 获取关键文件列表
    static QStringList getCriticalFiles();

    // 反调试检测
    static bool isDebuggerAttached();

private:
    IntegrityChecker() = default;

};

#endif // INTEGRITYCHECKER_H
