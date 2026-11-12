#ifndef DEVICE_MONITOR_SUPPORT_H
#define DEVICE_MONITOR_SUPPORT_H

#include "devicemanager.h"
#include <QRegularExpression>

namespace DeviceMonitorSupport {
inline int environmentTimeout(const char *name, int fallback)
{
    bool ok = false;
    const int value = qEnvironmentVariableIntValue(name, &ok);
    return ok && value > 0 ? value : fallback;
}

inline const QRegularExpression & lineSplitter()
{
    static const QRegularExpression re(QStringLiteral("[\\r\\n]+"));
    return re;
}
inline const QRegularExpression & fieldSplitter()
{
    static const QRegularExpression re(QStringLiteral("\\s+"));
    return re;
}
inline const QStringList & adbStates()
{
    static const QStringList states = {
        QStringLiteral("device"), QStringLiteral("unauthorized"), QStringLiteral("offline"),
        QStringLiteral("authorizing"), QStringLiteral("connecting"), QStringLiteral("recovery"),
        QStringLiteral("sideload"), QStringLiteral("bootloader"), QStringLiteral("rescue")};
    return states;
}
inline QVector<DeviceManager::DeviceEntry> parseAdbEntries(const QString &output)
{
    QVector<DeviceManager::DeviceEntry> entries;
    for (const QString &rawLine : output.split(lineSplitter(), Qt::SkipEmptyParts)) {
        const QStringList fields = rawLine.trimmed().split(fieldSplitter(), Qt::SkipEmptyParts);
        if (fields.size() < 2 || !adbStates().contains(fields.at(1))) continue;
        DeviceManager::DeviceEntry entry;
        entry.serial = fields.constFirst();
        entry.state = fields.at(1);
        for (int index = 2; index < fields.size(); ++index) {
            if (!fields.at(index).startsWith(QStringLiteral("model:"))) continue;
            entry.model = fields.at(index).mid(6);
            entry.model.replace('_', ' ');
            break;
        }
        if (!entry.serial.isEmpty() && entries.size() < 32) entries.append(entry);
    }
    return entries;
}
inline QVector<DeviceManager::DeviceEntry> parseFastbootEntries(const QString &output)
{
    QVector<DeviceManager::DeviceEntry> entries;
    for (const QString &rawLine : output.split(lineSplitter(), Qt::SkipEmptyParts)) {
        const QStringList fields = rawLine.trimmed().split(fieldSplitter(), Qt::SkipEmptyParts);
        if (fields.size() >= 2 && fields.at(1) == QStringLiteral("fastboot")
            && !fields.constFirst().isEmpty() && entries.size() < 32) {
            entries.append({fields.constFirst(), QString(), QStringLiteral("fastboot")});
        }
    }
    return entries;
}
inline QStringList operableSerials(const QVector<DeviceManager::DeviceEntry> &entries)
{
    QStringList serials;
    for (const auto &entry : entries)
        if (entry.isOperable() && !serials.contains(entry.serial)) serials.append(entry.serial);
    return serials;
}
}
#endif
