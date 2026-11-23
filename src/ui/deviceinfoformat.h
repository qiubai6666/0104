#ifndef DEVICEINFOFORMAT_H
#define DEVICEINFOFORMAT_H

#include "devicemanager.h"

// 显示文案只在界面层生成；服务层用空字段和枚举表示缺失或状态。
namespace DeviceInfoFormat {
inline QString value(const QString &text, const QString &missing = QStringLiteral("未知"))
{
    return text.isEmpty() ? missing : text;
}
inline QString codename(const QString &text, const QString &missing = QStringLiteral("未知"))
{
    return text.isEmpty() ? missing : text.toUpper();
}
inline QString slot(DeviceManager::Slot slot, const QString &missing = QStringLiteral("未知"))
{
    switch (slot) {
    case DeviceManager::Slot::A: return QStringLiteral("A");
    case DeviceManager::Slot::B: return QStringLiteral("B");
    case DeviceManager::Slot::None: return QStringLiteral("无");
    default: return missing;
    }
}
inline QString unlock(const DeviceManager::DeviceSnapshot &snapshot,
                      const QString &missing = QStringLiteral("未知"))
{
    switch (snapshot.unlockState) {
    case DeviceManager::UnlockState::Unlocked: return QStringLiteral("已解锁");
    case DeviceManager::UnlockState::Locked: return QStringLiteral("未解锁");
    default: return missing;
    }
}
inline QString selinux(const QString &status)
{
    if (status == QStringLiteral("Enforcing")) return QStringLiteral("严格模式");
    if (status == QStringLiteral("Permissive")) return QStringLiteral("宽容模式");
    if (status == QStringLiteral("Disabled")) return QStringLiteral("已禁用");
    return value(status);
}
}

#endif
