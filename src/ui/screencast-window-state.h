#ifndef SCREENCAST_WINDOW_STATE_H
#define SCREENCAST_WINDOW_STATE_H

#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Physical-pixel geometry shared by the native window adapter and pure tests.
class ScreenCastWindowState
{
public:
    static QRect initialRect(const QRect &windowRect, const QSize &clientSize,
                             const QRect &workArea, const QSize &navSize);
    static QRect restoreRect(const QRect &windowRect, const QSize &clientSize,
                             const QRect &workArea, const QSize &navSize,
                             const QVariantMap &saved);
    static QVariantMap capture(const QRect &windowRect, const QSize &clientSize,
                               const QRect &workArea, const QString &monitorName);
    // Layout memory lasts only for this application run and never uses disk settings.
    static QVariantMap load(const QString &deviceSerial, bool landscape);
    static QStringList launchArguments(const QString &deviceSerial);
    static void save(const QString &deviceSerial, bool landscape,
                     const QVariantMap &saved);
};

#endif
