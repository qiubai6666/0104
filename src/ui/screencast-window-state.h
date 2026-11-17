#ifndef SCREENCAST_WINDOW_STATE_H
#define SCREENCAST_WINDOW_STATE_H

#include <QRect>
#include <QSize>
#include <QString>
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
    static QVariantMap load(const QString &deviceSerial, bool landscape);
    static void save(const QString &deviceSerial, bool landscape,
                     const QVariantMap &saved);
};

#endif
