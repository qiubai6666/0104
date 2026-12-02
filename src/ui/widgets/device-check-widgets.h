#ifndef DEVICE_CHECK_WIDGETS_H
#define DEVICE_CHECK_WIDGETS_H

#include "../uihelper.h"
#include "../../app/apptheme.h"
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QHideEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QTimer>
#include <cmath>
#include <functional>

namespace DeviceCheckUi {
constexpr qreal kTwoPi = 6.28318530717958647692;

inline QFont uiFont(int pixelSize, QFont::Weight weight = QFont::Normal)
{
    QFont font;
    font.setFamilies(QStringList() << QStringLiteral("Microsoft YaHei UI")
                                   << QStringLiteral("Microsoft YaHei")
                                   << QStringLiteral("Segoe UI"));
    font.setStyleHint(QFont::SansSerif);
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    return font;
}

inline QFont monoFont(int pixelSize, QFont::Weight weight = QFont::Normal)
{
    QFont font;
    font.setFamilies(QStringList() << QStringLiteral("Consolas")
                                   << QStringLiteral("Cascadia Mono")
                                   << QStringLiteral("Courier New"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    return font;
}

inline void setTextColor(QWidget *widget, const QColor &color)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, color);
    palette.setColor(QPalette::Text, color);
    widget->setPalette(palette);
}

inline QIcon toneIcon(const QString &name, const QColor &color, QWidget *reference)
{
    return UIHelper::menuIcon(name, color, reference ? reference->devicePixelRatioF() : 1.0);
}

class ModePill final : public QLabel
{
public:
    explicit ModePill(QWidget *parent = nullptr) : QLabel(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFont(uiFont(10, QFont::DemiBold));
        setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    }

    void setTone(const QColor &textColor, const QColor &dotColor,
                 const QColor &fillColor, const QColor &borderColor)
    {
        m_textColor = textColor;
        m_dotColor = dotColor;
        m_fillColor = fillColor;
        m_borderColor = borderColor;
        update();
    }

    QSize sizeHint() const override
    {
        return QSize(QFontMetrics(font()).horizontalAdvance(text()) + 25, 20);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(m_borderColor, 1));
        painter.setBrush(m_fillColor);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_dotColor);
        painter.drawEllipse(QRectF(7.5, 7.5, 5, 5));
        painter.setPen(m_textColor);
        painter.setFont(font());
        painter.drawText(QRectF(17, 0, width() - 21, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text());
    }

private:
    QColor m_textColor = AppTheme::GreenInk;
    QColor m_dotColor = AppTheme::Green;
    QColor m_fillColor = AppTheme::GreenBackground;
    QColor m_borderColor = AppTheme::withAlpha(AppTheme::Green, 36);
};

class DeviceCard final : public QWidget
{
public:
    explicit DeviceCard(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_Hover, true);
    }

    void setInteractive(bool interactive)
    {
        if (m_interactive == interactive) return;
        m_interactive = interactive;
        setCursor(interactive ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

    std::function<void()> onDoubleClick;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        path.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
        painter.setClipPath(path);

        QLinearGradient base(0, 0, width(), height());
        base.setColorAt(0, QColor(255, 255, 255, 252));
        base.setColorAt(1, QColor(246, 251, 254, 242));
        painter.fillPath(path, base);

        QRadialGradient glow(QPointF(width() - 4, 0), width() * 0.58);
        glow.setColorAt(0, AppTheme::withAlpha(AppTheme::Accent, m_hover ? 36 : 26));
        glow.setColorAt(1, AppTheme::withAlpha(AppTheme::Accent, 0));
        painter.fillPath(path, glow);

        painter.setClipping(false);
        painter.setPen(QPen(m_hover && m_interactive ? AppTheme::withAlpha(AppTheme::Accent, 77) : AppTheme::withAlpha(QColor(108, 147, 173), 56),
                            1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QWidget::enterEvent(event);
        if (!m_interactive) return;
        m_hover = true;
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        m_hover = false;
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (m_interactive && event->button() == Qt::LeftButton && onDoubleClick) {
            onDoubleClick();
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

private:
    bool m_interactive = false;
    bool m_hover = false;
};

class InfoLinkButton final : public QPushButton
{
public:
    explicit InfoLinkButton(QWidget *parent = nullptr) : QPushButton(QStringLiteral("全部信息"), parent)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFont(uiFont(11, QFont::DemiBold));
        setAttribute(Qt::WA_Hover, true);
        UIHelper::enableKeyboardFocusOutline(this);
    }

    QSize sizeHint() const override
    {
        return QSize(QFontMetrics(font()).horizontalAdvance(text()) + 22, 28);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool keyboardFocus = hasFocus() && property("keyboardFocusVisible").toBool();
        const bool active = isEnabled() && (underMouse() || keyboardFocus);
        const QColor textColor = !isEnabled() ? AppTheme::DisabledText
                                             : active ? AppTheme::AccentStrong : AppTheme::Subtle;
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(AppTheme::withAlpha(AppTheme::Accent, isDown() ? 36 : 26));
            painter.drawRoundedRect(QRectF(rect()), 7, 7);
        }
        painter.setPen(textColor);
        painter.setFont(font());
        painter.drawText(QRectF(4, 0, width() - 18, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text());
        const qreal x = width() - 12;
        const qreal y = height() / 2.0;
        painter.setPen(QPen(textColor, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF chevron[] = {QPointF(x - 2.5, y - 4.5), QPointF(x + 2.5, y), QPointF(x - 2.5, y + 4.5)};
        painter.drawPolyline(chevron, 3);
        if (keyboardFocus && isEnabled()) {
            painter.setPen(QPen(AppTheme::AccentStrong, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

    void changeEvent(QEvent *event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::EnabledChange) update();
    }
};

class SelectButton final : public QPushButton
{
public:
    explicit SelectButton(const QIcon &powerIcon, QWidget *parent = nullptr)
        : QPushButton(QStringLiteral("重启到系统"), parent)
        , m_powerIcon(powerIcon)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFont(uiFont(12, QFont::DemiBold));
        setAttribute(Qt::WA_Hover, true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        UIHelper::enableKeyboardFocusOutline(this);
    }

    void setExpanded(bool expanded)
    {
        if (m_expanded == expanded) return;
        m_expanded = expanded;
        update();
    }

    bool isExpanded() const { return m_expanded; }

    QSize sizeHint() const override { return QSize(178, 40); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor fill = AppTheme::Field;
        QColor border = AppTheme::FieldBorder;
        if (!isEnabled()) {
            fill = AppTheme::DisabledField;
            border = AppTheme::DisabledBorder;
        } else if (m_expanded) {
            fill = Qt::white;
            border = AppTheme::withAlpha(AppTheme::Accent, 115);
        } else if (underMouse()) {
            fill = Qt::white;
            border = AppTheme::withAlpha(AppTheme::Accent, 102);
        }
        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        if (hasFocus() && property("keyboardFocusVisible").toBool() && isEnabled()) {
            painter.setPen(QPen(AppTheme::withAlpha(AppTheme::Accent, 133), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 9, 9);
        }

        const QColor content = isEnabled() ? AppTheme::Subtle : AppTheme::DisabledText;
        if (!m_powerIcon.isNull()) {
            m_powerIcon.paint(&painter, QRect(10, (height() - 13) / 2, 13, 13),
                              Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
        const int textLeft = 30;
        const int textRight = width() - 26;
        painter.setPen(isEnabled() ? AppTheme::Ink : AppTheme::DisabledText);
        painter.setFont(font());
        const QString shown = QFontMetrics(font()).elidedText(text(), Qt::ElideRight,
                                                              qMax(0, textRight - textLeft));
        painter.drawText(QRect(textLeft, 0, qMax(0, textRight - textLeft), height()),
                         Qt::AlignLeft | Qt::AlignVCenter, shown);

        const qreal x = width() - 16;
        const qreal y = height() / 2.0;
        painter.setPen(QPen(content, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF chevron[] = {
            QPointF(x - 4, y + (m_expanded ? 2 : -2)),
            QPointF(x, y + (m_expanded ? -2 : 2)),
            QPointF(x + 4, y + (m_expanded ? 2 : -2))};
        painter.drawPolyline(chevron, 3);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

    void changeEvent(QEvent *event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::EnabledChange) update();
    }

private:
    QIcon m_powerIcon;
    bool m_expanded = false;
};

class RebootOptionButton final : public QPushButton
{
public:
    RebootOptionButton(const QString &text, const QIcon &icon, const QIcon &checkIcon,
                       QWidget *parent = nullptr)
        : QPushButton(text, parent)
        , m_icon(icon)
        , m_checkIcon(checkIcon)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setFont(uiFont(12));
        setFixedHeight(31);
        setAttribute(Qt::WA_Hover, true);
        setFocusPolicy(Qt::NoFocus);
        UIHelper::enableKeyboardFocusOutline(this);
    }

    void setSelected(bool selected)
    {
        if (m_selected == selected) return;
        m_selected = selected;
        setFont(uiFont(12, selected ? QFont::DemiBold : QFont::Normal));
        setFocusPolicy(selected ? Qt::StrongFocus : Qt::NoFocus);
        update();
    }

    bool isSelected() const { return m_selected; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (m_selected || underMouse()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(AppTheme::withAlpha(AppTheme::Accent, m_selected ? 14 : 26));
            painter.drawRoundedRect(QRectF(rect()), 7, 7);
        }
        if (hasFocus() && property("keyboardFocusVisible").toBool() && isEnabled()) {
            painter.setPen(QPen(AppTheme::withAlpha(AppTheme::Accent, 102), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
        }
        if (!m_icon.isNull()) {
            m_icon.paint(&painter, QRect(9, (height() - 13) / 2, 13, 13),
                         Qt::AlignCenter, QIcon::Normal);
        }
        painter.setPen(m_selected ? AppTheme::AccentStrong : AppTheme::Ink);
        painter.setFont(font());
        const QString shown = QFontMetrics(font()).elidedText(text(), Qt::ElideRight, qMax(0, width() - 53));
        painter.drawText(QRect(30, 0, qMax(0, width() - 53), height()),
                         Qt::AlignLeft | Qt::AlignVCenter, shown);
        if (m_selected && !m_checkIcon.isNull()) {
            m_checkIcon.paint(&painter, QRect(width() - 21, (height() - 12) / 2, 12, 12),
                              Qt::AlignCenter, QIcon::Normal);
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

private:
    QIcon m_icon;
    QIcon m_checkIcon;
    bool m_selected = false;
};

class PopupSurface final : public QWidget
{
public:
    explicit PopupSurface(QWidget *parent = nullptr) : QWidget(parent) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(AppTheme::withAlpha(QColor(111, 144, 166), 77), 1));
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }
};

class ProgressTrack final : public QWidget
{
public:
    explicit ProgressTrack(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_timer = new QTimer(this);
        m_timer->setInterval(16);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_phase = (m_phase + 16) % 1250;
            update();
        });
    }

    void setTone(const QColor &tone)
    {
        m_tone = tone;
        update();
    }

    void setValue(qreal value)
    {
        m_value = qBound<qreal>(0, value, 1);
        update();
    }

    void setIndeterminate(bool indeterminate)
    {
        if (m_indeterminate == indeterminate) return;
        m_indeterminate = indeterminate;
        updateTimer();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF rect(0, 0, width(), height());
        painter.setPen(Qt::NoPen);
        painter.setBrush(AppTheme::withAlpha(m_tone, 38));
        painter.drawRoundedRect(rect, height() / 2.0, height() / 2.0);
        painter.setBrush(m_tone);
        if (m_indeterminate) {
            const qreal fillWidth = width() * 0.34;
            const qreal progress = m_phase / 1250.0;
            const qreal x = -fillWidth * 1.1 + progress * fillWidth * 4.3;
            painter.drawRoundedRect(QRectF(x, 0, fillWidth, height()), height() / 2.0, height() / 2.0);
        } else if (m_value > 0) {
            painter.drawRoundedRect(QRectF(0, 0, qMax<qreal>(height(), width() * m_value), height()),
                                    height() / 2.0, height() / 2.0);
        }
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updateTimer();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updateTimer();
    }

private:
    void updateTimer()
    {
        if (m_indeterminate && isVisible()) m_timer->start();
        else m_timer->stop();
    }

    QTimer *m_timer = nullptr;
    QColor m_tone = AppTheme::Accent;
    qreal m_value = 0;
    int m_phase = 0;
    bool m_indeterminate = false;
};

class WellWidget final : public QWidget
{
public:
    explicit WellWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFixedSize(30, 30);
        m_timer = new QTimer(this);
        m_timer->setInterval(16);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_angle = (m_angle + 18) % 360;
            update();
        });
    }

    void setIcon(const QIcon &icon)
    {
        m_icon = icon;
        m_spinner = false;
        updateTimer();
        update();
    }

    void setTone(const QColor &tone)
    {
        m_tone = tone;
        update();
    }

    void setMuted(bool muted)
    {
        m_muted = muted;
        update();
    }

    void setSpinner(bool spinner)
    {
        m_spinner = spinner;
        updateTimer();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QColor fill = AppTheme::withAlpha(Qt::white, m_tone == AppTheme::Amber ? 170 : 210);
        QColor border = AppTheme::withAlpha(m_tone, 51);
        if (m_muted) {
            fill = Qt::transparent;
            border = AppTheme::withAlpha(QColor(120, 150, 170), 41);
        }
        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(rect, 9, 9);

        if (m_spinner) {
            painter.save();
            painter.translate(width() / 2.0, height() / 2.0);
            painter.rotate(m_angle);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(AppTheme::withAlpha(m_tone, 56), 2, Qt::SolidLine, Qt::RoundCap));
            painter.drawEllipse(QRectF(-7, -7, 14, 14));
            painter.setPen(QPen(m_tone, 2, Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(QRectF(-7, -7, 14, 14), 60 * 16, 250 * 16);
            painter.restore();
        } else if (!m_icon.isNull()) {
            m_icon.paint(&painter, QRect((width() - 14) / 2, (height() - 14) / 2, 14, 14),
                         Qt::AlignCenter, QIcon::Normal);
        }
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updateTimer();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updateTimer();
    }

private:
    void updateTimer()
    {
        if (m_spinner && isVisible()) m_timer->start();
        else m_timer->stop();
    }

    QTimer *m_timer = nullptr;
    QIcon m_icon;
    QColor m_tone = AppTheme::Accent;
    int m_angle = 0;
    bool m_spinner = false;
    bool m_muted = false;
};

class StatusDot final : public QWidget
{
public:
    explicit StatusDot(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_timer = new QTimer(this);
        m_timer->setInterval(50);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_phase = (m_phase + 50) % 2200;
            update();
        });
    }

    void setColor(const QColor &color)
    {
        m_color = color;
        update();
    }

    void setPulse(bool pulse)
    {
        m_pulse = pulse;
        updateTimer();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor color = m_color;
        if (m_pulse && width() > 2) {
            const qreal wave = 0.5 + 0.5 * std::cos(kTwoPi * m_phase / 2200.0);
            color.setAlphaF(0.35 + 0.65 * wave);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QRectF(rect()));
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updateTimer();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updateTimer();
    }

private:
    void updateTimer()
    {
        if (m_pulse && isVisible()) m_timer->start();
        else m_timer->stop();
    }

    QTimer *m_timer = nullptr;
    QColor m_color = AppTheme::Green;
    int m_phase = 0;
    bool m_pulse = false;
};

class RadarWidget final : public QWidget
{
public:
    explicit RadarWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFixedSize(48, 48);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_icon = toneIcon(QStringLiteral("smartphone"), AppTheme::Accent, this);
        m_timer = new QTimer(this);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            update();
            scheduleFrame();
        });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const int phase = animationPhase();
        if (phase < kPulseDurationMs) {
            const qreal pulse = qreal(phase) / kPulseDurationMs;
            const qreal radius = 19 + 5 * pulse;
            painter.setPen(QPen(AppTheme::withAlpha(AppTheme::Accent, int(41 * (1.0 - pulse))), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(QPointF(24, 24), radius, radius);
        }
        painter.setPen(QPen(AppTheme::withAlpha(AppTheme::Accent, 71), 1, Qt::DashLine, Qt::RoundCap));
        painter.setBrush(AppTheme::withAlpha(AppTheme::Accent, 26));
        painter.drawEllipse(QRectF(5, 5, 38, 38));
        if (!m_icon.isNull())
            m_icon.paint(&painter, QRect(16, 16, 16, 16), Qt::AlignCenter, QIcon::Normal);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        if (!m_clock.isValid()) m_clock.start();
        scheduleFrame();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        m_timer->stop();
        m_pausedPhase = animationPhase();
        m_clock.invalidate();
    }

private:
    static constexpr int kFrameIntervalMs = 33;
    static constexpr int kCycleDurationMs = 2600;
    static constexpr int kPulseDurationMs = 1820;

    int animationPhase() const
    {
        const qint64 elapsed = m_clock.isValid() ? m_clock.elapsed() : 0;
        return int((m_pausedPhase + elapsed) % kCycleDurationMs);
    }

    void scheduleFrame()
    {
        const int phase = animationPhase();
        const int delay = phase < kPulseDurationMs
            ? qMin(kFrameIntervalMs, kPulseDurationMs - phase)
            : kCycleDurationMs - phase;
        const auto type = phase + kFrameIntervalMs < kPulseDurationMs
            ? Qt::CoarseTimer : Qt::PreciseTimer;
        if (!m_timer->isActive() || m_timer->interval() != delay ||
            m_timer->timerType() != type) {
            m_timer->setTimerType(type);
            m_timer->start(delay);
        }
    }

    QTimer *m_timer = nullptr;
    QIcon m_icon;
    QElapsedTimer m_clock;
    int m_pausedPhase = 0;
};

class Hairline final : public QWidget
{
public:
    explicit Hairline(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), AppTheme::withAlpha(QColor(120, 150, 170), 41));
    }

};

class GradientOverlay final : public QWidget
{
public:
    explicit GradientOverlay(bool top, QWidget *parent = nullptr)
        : QWidget(parent), m_top(top)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        QLinearGradient gradient(0, 0, 0, height());
        const QColor base(253, 254, 255, 255);
        gradient.setColorAt(m_top ? 0.0 : 1.0, base);
        gradient.setColorAt(m_top ? 1.0 : 0.0, AppTheme::withAlpha(base, 0));
        painter.fillRect(rect(), gradient);
    }

private:
    bool m_top = true;
};

class FadeScrollArea final : public QScrollArea
{
public:
    explicit FadeScrollArea(QWidget *parent = nullptr) : QScrollArea(parent)
    {
        setFrameShape(QFrame::NoFrame);
        viewport()->setAutoFillBackground(false);
        setAttribute(Qt::WA_TranslucentBackground);
        setStyleSheet(QStringLiteral(
            "QScrollArea { background:transparent; border:none; }"
            "QScrollArea > QWidget > QWidget { background:transparent; }"
            "QScrollBar:vertical { background:transparent; width:4px; margin:0; }"
            "QScrollBar::handle:vertical { background:rgba(105,142,162,71); border-radius:2px; min-height:24px; }"
            "QScrollBar::handle:vertical:hover { background:rgba(105,142,162,120); }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }"));
        m_topFade = new GradientOverlay(true, this);
        m_bottomFade = new GradientOverlay(false, this);
        m_topFade->hide();
        m_bottomFade->hide();
    }

    void setEdgeFades(bool top, bool bottom)
    {
        m_topFade->setVisible(top);
        m_bottomFade->setVisible(bottom);
        if (top) m_topFade->raise();
        if (bottom) m_bottomFade->raise();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QScrollArea::resizeEvent(event);
        const QRect viewportRect = viewport()->geometry();
        m_topFade->setGeometry(viewportRect.x(), viewportRect.y(), viewportRect.width(), 12);
        m_bottomFade->setGeometry(viewportRect.x(), viewportRect.bottom() - 15,
                                  viewportRect.width(), 16);
    }

private:
    GradientOverlay *m_topFade = nullptr;
    GradientOverlay *m_bottomFade = nullptr;
};

class DropSurface final : public QWidget
{
public:
    explicit DropSurface(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::ArrowCursor);
    }

    void setActive(bool active)
    {
        m_active = active;
        setCursor(active ? Qt::DragCopyCursor : Qt::ArrowCursor);
        update();
    }

    void setHighlighted(bool highlighted)
    {
        if (m_highlighted == highlighted) return;
        m_highlighted = highlighted;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool lit = m_active && (m_highlighted || m_hover);
        const QColor border = m_active ? AppTheme::withAlpha(AppTheme::Accent, lit ? 148 : 77)
                                       : AppTheme::withAlpha(QColor(120, 150, 170), 41);
        const QColor fill = m_active ? AppTheme::withAlpha(AppTheme::Accent, lit ? 26 : 11)
                                     : AppTheme::withAlpha(QColor(120, 150, 170), 11);
        painter.setPen(QPen(border, 1, lit ? Qt::SolidLine : Qt::DashLine));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QWidget::enterEvent(event);
        if (!m_active) return;
        m_hover = true;
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        m_hover = false;
        update();
    }

private:
    bool m_active = false;
    bool m_highlighted = false;
    bool m_hover = false;
};

class NoticePanel final : public QWidget
{
public:
    explicit NoticePanel(const QColor &tone, QWidget *parent = nullptr)
        : QWidget(parent), m_tone(tone) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool amber = m_tone == AppTheme::Amber;
        painter.setPen(QPen(AppTheme::withAlpha(m_tone, amber ? 56 : 46), 1));
        painter.setBrush(amber ? AppTheme::AmberBackground : AppTheme::withAlpha(AppTheme::Accent, 26));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }

private:
    QColor m_tone;
};

class DetailsOverlay final : public QWidget
{
public:
    explicit DetailsOverlay(QWidget *parent = nullptr) : QWidget(parent) {}

    void setPanel(QWidget *panel) { m_panel = panel; }

    void setRoundedTop(bool rounded)
    {
        m_roundedTop = rounded;
        update();
    }

    std::function<void()> outsideClick;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        const QRectF area(rect());
        if (m_roundedTop) {
            path.addRoundedRect(area, 24, 24);
        } else {
            path.moveTo(area.left(), area.top());
            path.lineTo(area.right(), area.top());
            path.lineTo(area.right(), area.bottom() - 24);
            path.quadTo(area.right(), area.bottom(), area.right() - 24, area.bottom());
            path.lineTo(area.left() + 24, area.bottom());
            path.quadTo(area.left(), area.bottom(), area.left(), area.bottom() - 24);
            path.closeSubpath();
        }
        painter.fillPath(path, QColor(22, 38, 52, 77));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_panel
            && !m_panel->geometry().contains(event->position().toPoint())) {
            if (outsideClick) outsideClick();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

private:
    QWidget *m_panel = nullptr;
    bool m_roundedTop = false;
};

} // namespace DeviceCheckUi

#endif // DEVICE_CHECK_WIDGETS_H
