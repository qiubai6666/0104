#ifndef DEVICE_REBOOT_SUPPORT_H
#define DEVICE_REBOOT_SUPPORT_H

#include "devicemanager.h"
#include "fastbootdiagnostics.h"
#include "processmanager.h"
#include <QTimer>
#include <functional>

// Shared by generic reboot actions and the UI-independent flash controller.
namespace DeviceRebootSupport {
enum class Outcome { LeftMode, StillInMode, Unknown };
using CleanupHandler = std::function<void(const QStringList &, QObject *, std::function<void()>)>;
inline CleanupHandler &cleanupToolsForTest()
{
    static CleanupHandler handler;
    return handler;
}
inline void cleanupTools(QObject *context, const QString &serial, std::function<void()> done)
{
    FastbootDiagnostics::recordEvent(QStringLiteral("device-reboot"), serial,
                                     QStringLiteral("global-tool-cleanup-start"));
    const auto completed = [serial, done = std::move(done)] {
        FastbootDiagnostics::recordEvent(QStringLiteral("device-reboot"), serial,
                                         QStringLiteral("global-tool-cleanup-finished"));
        if (done) done();
    };
    const QStringList names{QStringLiteral("adb.exe"), QStringLiteral("fastboot.exe")};
    const auto handler = cleanupToolsForTest();
    if (handler) handler(names, context, completed);
    else ProcessManager::stopProcessesByNameAsync(names, context, completed);
}

inline void confirm(QObject *context, DeviceManager::DeviceMode mode, const QString &serial,
                    std::function<bool()> stillCurrent, std::function<void(Outcome)> done)
{
    // 命令报错不代表一定没生效：给 USB 断开/重新枚举留出时间，再做两次探测，
    // 以最后一次确定结果为准；单轮 fastboot devices 偶发为空，不能凭一次判定。
    auto *manager = DeviceManager::instance();
    QTimer::singleShot(1500, context, [context, manager, mode, serial, done, stillCurrent]() {
        if (!stillCurrent()) return;
        manager->probeTargetPresence(mode, serial, context,
            [context, manager, mode, serial, done, stillCurrent](
                DeviceManager::TargetPresence first, const QString &) {
            if (!stillCurrent()) return;
            if (first == DeviceManager::TargetPresence::Unknown) {
                done(Outcome::Unknown);
                return;
            }
            QTimer::singleShot(2000, context,
                               [context, manager, mode, serial, done, stillCurrent, first]() {
                if (!stillCurrent()) return;
                manager->probeTargetPresence(mode, serial, context,
                    [context, done, stillCurrent, first](DeviceManager::TargetPresence second,
                                                      const QString &) {
                    if (!stillCurrent()) return;
                    const auto last = second == DeviceManager::TargetPresence::Unknown
                        ? first : second;
                    done(last == DeviceManager::TargetPresence::Present
                             ? Outcome::StillInMode : Outcome::LeftMode);
                });
            });
        });
    });
}

inline QString failureMessage(const QString &lead, DeviceManager::DeviceMode mode,
                              const QString &rawOutput, bool unverified)
{
    const QString modeName = mode == DeviceManager::ADB
        ? QStringLiteral("ADB 模式") : QStringLiteral("Fastboot");
    QString summary = unverified
        ? QStringLiteral("重启命令执行失败，且未能确认设备状态")
        : QStringLiteral("重启命令未送达设备");
    if (FastbootDiagnostics::classify(rawOutput) == FastbootDiagnostics::FailureKind::UsbTimeout121)
        summary += QStringLiteral("（USB 写入超时，Windows 错误 121）");
    if (!unverified)
        summary += QStringLiteral("，设备仍停留在 %1").arg(modeName);
    summary += QStringLiteral("。");
    if (unverified) {
        summary += QStringLiteral("如果手机已开始重启，可忽略此提示；若仍停留在 %1，请重新插拔数据线后重试。")
                       .arg(modeName);
    }
    QString message = lead + summary;
    message += QStringLiteral("\n\n请重新插拔数据线，直插主机后置 USB 口（避免 Hub、前置口和转接头）后重试；"
                              "仍失败可更换数据线、长按电源键强制重启，或换一台电脑测试。");
    if (!rawOutput.isEmpty()) {
        const QString tail = rawOutput.size() > 600
            ? QStringLiteral("…") + rawOutput.right(600) : rawOutput;
        message += QStringLiteral("\n\n原始输出：\n") + tail;
    }
    return message;
}
}
#endif
