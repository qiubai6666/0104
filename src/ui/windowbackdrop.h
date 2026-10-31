#ifndef WINDOWBACKDROP_H
#define WINDOWBACKDROP_H

#include <QColor>
#include <QHash>
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QWidget>

namespace WindowBackdrop {

inline QPixmap coverPixmap(const QSize &logicalSize, qreal devicePixelRatio)
{
    static const QPixmap source(QStringLiteral(":/theme/window-bg.jpg"));
    static QHash<QString, QPixmap> cache;
    if (source.isNull() || logicalSize.isEmpty())
        return {};
    const QSize pixelSize(qMax(1, qRound(logicalSize.width() * devicePixelRatio)),
                          qMax(1, qRound(logicalSize.height() * devicePixelRatio)));
    const QString key = QStringLiteral("%1x%2@%3")
                            .arg(pixelSize.width())
                            .arg(pixelSize.height())
                            .arg(devicePixelRatio, 0, 'f', 2);
    const auto cached = cache.constFind(key);
    if (cached != cache.constEnd())
        return cached.value();

    QPixmap scaled = source.scaled(pixelSize, Qt::KeepAspectRatioByExpanding,
                                   Qt::SmoothTransformation);
    const int x = (scaled.width() - pixelSize.width()) / 2;
    const int y = (scaled.height() - pixelSize.height()) / 2;
    QPixmap result = scaled.copy(x, y, pixelSize.width(), pixelSize.height());
    result.setDevicePixelRatio(devicePixelRatio);
    if (cache.size() > 4)
        cache.clear();
    cache.insert(key, result);
    return result;
}

// Paint the shared window wallpaper and its light veil; child widgets stay on top.
inline void paint(QWidget *window, QPainter &painter)
{
    if (!window)
        return;
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.fillRect(window->rect(), QColor(QStringLiteral("#F3F6FA")));
    const QPixmap backdrop = coverPixmap(window->size(), window->devicePixelRatioF());
    if (!backdrop.isNull())
        painter.drawPixmap(0, 0, backdrop);

    QLinearGradient veil(0, 0, 0, window->height());
    veil.setColorAt(0.0, QColor(247, 251, 255, 46));
    veil.setColorAt(0.45, QColor(241, 247, 252, 13));
    veil.setColorAt(1.0, QColor(232, 241, 249, 51));
    painter.fillRect(window->rect(), veil);
}

} // namespace WindowBackdrop

#endif // WINDOWBACKDROP_H
