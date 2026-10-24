#ifndef EXTERNALLAUNCHER_H
#define EXTERNALLAUNCHER_H

#include <QString>

// 通过系统 Shell 打开下载的工具：可按目标程序清单弹 UAC、为控制台程序创建窗口，
// 并复用系统文件关联。不接管进程生命周期，设备通道占用仍由调用方检查。
class ExternalLauncher
{
public:
    enum class Kind { Unknown, Gui, Console };

    // 读取 PE 子系统；非 PE、无法读取或非 Windows 可执行格式返回 Unknown。
    static Kind executableKind(const QString &path);

    // 成功返回空字符串；失败返回可直接展示的中文原因。
    static QString launch(const QString &program, const QString &workingDirectory);

    // 仅用于测试与诊断：把 Win32 Shell 错误码翻译为中文原因。
    static QString describeError(int errorCode);
};

#endif // EXTERNALLAUNCHER_H
