#ifndef STATUS_PILL_H
#define STATUS_PILL_H

#include "../uihelper.h"
#include <QLabel>
#include <QPainter>

inline QColor statusPillWithAlpha(const QColor &color, int alpha)
{
    QColor result(color);
    result.setAlpha(alpha);
    return result;
}
// A shared painter with the original menu and wireless-page geometry preserved.
class StatusPill final : public QLabel
{
public:
    enum class Variant { Menu, Wireless };

    explicit StatusPill(QWidget *parent = nullptr, Variant variant = Variant::Menu)
        : QLabel(parent), m_variant(variant)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        if (m_variant == Variant::Menu) {
            setAlignment(Qt::AlignCenter);
            setFixedHeight(19);
            QFont labelFont(QStringLiteral("Microsoft YaHei"));
            labelFont.setPixelSize(10);
            labelFont.setWeight(QFont::DemiBold);
            setFont(labelFont);
        } else {
            setFont(UIHelper::uiFont(9, QFont::DemiBold));
            setFixedHeight(20);
            setState(QStringLiteral("info"), QStringLiteral("待连接"));
        }
    }

    QSize sizeHint() const override
    {
        return QSize(fontMetrics().horizontalAdvance(text()) +
                         (m_variant == Variant::Menu ? 26 : 25),
                     m_variant == Variant::Menu ? 19 : 20);
    }

    void setState(const QString &state)
    {
        if (property("state").toString() == state) return;
        setProperty("state", state);
        update();
    }

    void setState(const QString &state, const QString &label)
    {
        setText(label);
        setState(state);
        updateGeometry();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const QString state = property("state").toString();
        const bool menu = m_variant == Variant::Menu;
        const bool dark = menu && palette().color(QPalette::Window).lightness() < 128;
        QColor fill, foreground, dot, border;
        if (state == QStringLiteral("ok")) {
            fill = dark ? QColor(34, 163, 90, 36) : QColor("#eaf7f0");
            foreground = dark ? QColor("#7ee2a8") : QColor("#127645");
            dot = dark ? QColor("#42c983") : QColor("#1c9d5b");
            border = statusPillWithAlpha(QColor("#1c9d5b"), 36);
        } else if (state == QStringLiteral("warn") || (menu && state == QStringLiteral("loading"))) {
            fill = dark ? QColor(226, 154, 45, 34) : QColor("#fbf3e3");
            foreground = dark ? QColor("#f4c66a") : QColor("#8b5a0b");
            dot = dark ? QColor("#e2a33e") : QColor("#d28b22");
            border = statusPillWithAlpha(QColor("#d28b22"), 46);
        } else if (menu) {
            fill = dark ? QColor(154, 168, 181, 28) : QColor("#EDF2F6");
            foreground = dark ? QColor("#93a7b6") : QColor("#6E8290");
            dot = dark ? QColor("#8fa3b2") : QColor("#8A99A5");
        } else {
            fill = QColor("#eaf2fe");
            foreground = QColor("#1f63c7");
            dot = QColor("#2f80ed");
            border = statusPillWithAlpha(QColor("#2f80ed"), 36);
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF pill(rect());
        painter.setPen(menu ? QPen(Qt::NoPen) : QPen(border, 1));
        painter.setBrush(fill);
        if (menu) painter.drawRoundedRect(pill, pill.height() / 2.0, pill.height() / 2.0);
        else painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        painter.setPen(Qt::NoPen);
        painter.setBrush(dot);
        if (menu) painter.drawEllipse(QPointF(10.5, pill.center().y()), 2.5, 2.5);
        else painter.drawEllipse(QRectF(7.5, 7.5, 5, 5));
        painter.setPen(foreground);
        painter.setFont(font());
        painter.drawText(menu ? QRectF(18, 0, pill.width() - 26, pill.height())
                              : QRectF(17, 0, width() - 21, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text());
    }

private:
    Variant m_variant;
};

#endif // STATUS_PILL_H
