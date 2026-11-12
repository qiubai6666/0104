#ifndef DEVICE_CHECK_WIDGETS_H
#define DEVICE_CHECK_WIDGETS_H

#include "../uihelper.h"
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
inline constexpr qreal kTwoPi = 6.28318530717958647692;
inline const QColor kInk("#22364a");
inline const QColor kSub("#647585");
inline const QColor kFaint("#8b9ba8");
inline const QColor kAccent("#2f80ed");
inline const QColor kAccentStrong("#1f63c7");
inline const QColor kGreen("#1c9d5b");
inline const QColor kGreenInk("#127645");
inline const QColor kAmber("#d28b22");
inline const QColor kAmberInk("#8b5a0b");
inline const QColor kGreenBg("#eaf7f0");
inline const QColor kAmberBg("#fbf3e3");
inline const QColor kBlueBg("#eaf2fe");
inline const QColor kField("#f7fafd");
inline const QColor kFieldBorder("#d7e3ec");
inline const QColor kDisabledField("#f3f6f9");
inline const QColor kDisabledBorder("#e4ebf1");
inline const QColor kDisabledText("#8fa0ae");
inline const QColor kOutlineInk("#2c4356");

inline QColor withAlpha(const QColor &color, int alpha)
{
    QColor result(color);
    result.setAlpha(alpha);
    return result;
}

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

inline QString primaryButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; border-radius:10px; color:#ffffff;"
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px; font-weight:600;"
        " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #3b8bf2,stop:1 #2f80ed); }"
        "QPushButton:hover:enabled { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #2f80ed,stop:1 #2872d6); }"
        "QPushButton:pressed:enabled { background:#2465b8; }"
        "QPushButton:focus { border:2px solid #a8c8f5; }"
        "QPushButton:disabled { background:#dde8f4; color:#7e93a6; }");
}

inline QString outlineButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:1px solid #d7e3ec; border-radius:10px;"
        " background:rgba(255,255,255,148); color:#2c4356;"
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px; font-weight:600;"
        " padding:0 6px; }"
        "QPushButton:hover:enabled { background:rgba(47,128,237,26); border-color:rgba(47,128,237,97); color:#1f63c7; }"
        "QPushButton:pressed:enabled { background:rgba(47,128,237,44); }"
        "QPushButton:focus { border-color:rgba(47,128,237,133); }"
        "QPushButton:disabled { background:#f3f6f9; border-color:#e4ebf1; color:#8fa0ae; }");
}

inline QString ghostButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; background:transparent; padding:0; color:#647585;"
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:11px; font-weight:600;"
        " text-align:left; }"
        "QPushButton:hover:enabled { color:#1f63c7; }"
        "QPushButton:disabled { color:#8fa0ae; }");
}

inline QString sheetCloseStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; border-radius:9px; background:rgba(146,166,181,36); color:#647585; padding:0; }"
        "QPushButton:hover { background:rgba(47,128,237,31); color:#1f63c7; }"
        "QPushButton:pressed { background:rgba(47,128,237,51); }"
        "QPushButton:focus { background:rgba(47,128,237,26); color:#1f63c7; }");
}

enum UiState {
    StateDisconnected,
    StateAdb,
    StateFastboot,
    StateTransfer,
    StateOperation
};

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
    QColor m_textColor = kGreenInk;
    QColor m_dotColor = kGreen;
    QColor m_fillColor = kGreenBg;
    QColor m_borderColor = withAlpha(kGreen, 36);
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
        glow.setColorAt(0, withAlpha(kAccent, m_hover ? 36 : 26));
        glow.setColorAt(1, withAlpha(kAccent, 0));
        painter.fillPath(path, glow);

        painter.setClipping(false);
        painter.setPen(QPen(m_hover && m_interactive ? withAlpha(kAccent, 77) : withAlpha(QColor(108, 147, 173), 56),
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
    }

    QSize sizeHint() const override
    {
        return QSize(QFontMetrics(font()).horizontalAdvance(text()) + 22, 20);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool active = underMouse() || hasFocus();
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(withAlpha(kAccent, isDown() ? 36 : 26));
            painter.drawRoundedRect(QRectF(rect()), 6, 6);
        }
        painter.setPen(active ? kAccentStrong : kSub);
        painter.setFont(font());
        painter.drawText(QRectF(4, 0, width() - 18, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text());
        const qreal x = width() - 12;
        const qreal y = height() / 2.0;
        painter.setPen(QPen(active ? kAccentStrong : kSub, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF chevron[] = {QPointF(x - 2.5, y - 4.5), QPointF(x + 2.5, y), QPointF(x - 2.5, y + 4.5)};
        painter.drawPolyline(chevron, 3);
        if (hasFocus()) {
            painter.setPen(QPen(withAlpha(kAccent, 56), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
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
        QColor fill = kField;
        QColor border = kFieldBorder;
        if (!isEnabled()) {
            fill = kDisabledField;
            border = kDisabledBorder;
        } else if (m_expanded) {
            fill = Qt::white;
            border = withAlpha(kAccent, 115);
        } else if (underMouse()) {
            fill = Qt::white;
            border = withAlpha(kAccent, 102);
        }
        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        if (hasFocus()) {
            painter.setPen(QPen(withAlpha(kAccent, 133), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 9, 9);
        }

        const QColor content = isEnabled() ? kSub : kDisabledText;
        if (!m_powerIcon.isNull()) {
            m_powerIcon.paint(&painter, QRect(10, (height() - 13) / 2, 13, 13),
                              Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
        const int textLeft = 30;
        const int textRight = width() - 26;
        painter.setPen(isEnabled() ? kInk : kDisabledText);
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
            painter.setBrush(withAlpha(kAccent, m_selected ? 14 : 26));
            painter.drawRoundedRect(QRectF(rect()), 7, 7);
        }
        if (hasFocus()) {
            painter.setPen(QPen(withAlpha(kAccent, 102), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
        }
        if (!m_icon.isNull()) {
            m_icon.paint(&painter, QRect(9, (height() - 13) / 2, 13, 13),
                         Qt::AlignCenter, QIcon::Normal);
        }
        painter.setPen(m_selected ? kAccentStrong : kInk);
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
        painter.setPen(QPen(withAlpha(QColor(111, 144, 166), 77), 1));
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
        painter.setBrush(withAlpha(m_tone, 38));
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
    QColor m_tone = kAccent;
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
        QColor fill = withAlpha(Qt::white, m_tone == kAmber ? 170 : 210);
        QColor border = withAlpha(m_tone, 51);
        if (m_muted) {
            fill = Qt::transparent;
            border = withAlpha(QColor(120, 150, 170), 41);
        }
        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(rect, 9, 9);

        if (m_spinner) {
            painter.save();
            painter.translate(width() / 2.0, height() / 2.0);
            painter.rotate(m_angle);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(withAlpha(m_tone, 56), 2, Qt::SolidLine, Qt::RoundCap));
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
    QColor m_tone = kAccent;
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
    QColor m_color = kGreen;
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
        m_icon = toneIcon(QStringLiteral("smartphone"), kAccent, this);
        m_timer = new QTimer(this);
        m_timer->setInterval(33);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_phase = (m_phase + 33) % 2600;
            update();
        });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal progress = (m_phase % 2600) / 2600.0;
        const qreal pulse = qMin<qreal>(1.0, progress / 0.7);
        if (pulse < 1.0) {
            const qreal radius = 19 + 5 * pulse;
            painter.setPen(QPen(withAlpha(kAccent, int(41 * (1.0 - pulse))), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(QPointF(24, 24), radius, radius);
        }
        painter.setPen(QPen(withAlpha(kAccent, 71), 1, Qt::DashLine, Qt::RoundCap));
        painter.setBrush(withAlpha(kAccent, 26));
        painter.drawEllipse(QRectF(5, 5, 38, 38));
        if (!m_icon.isNull())
            m_icon.paint(&painter, QRect(16, 16, 16, 16), Qt::AlignCenter, QIcon::Normal);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        m_timer->start();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        m_timer->stop();
    }

private:
    QTimer *m_timer = nullptr;
    QIcon m_icon;
    int m_phase = 0;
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
        painter.fillRect(rect(), withAlpha(QColor(120, 150, 170), 41));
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
        gradient.setColorAt(m_top ? 1.0 : 0.0, withAlpha(base, 0));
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
        const QColor border = m_active ? withAlpha(kAccent, lit ? 148 : 77)
                                       : withAlpha(QColor(120, 150, 170), 41);
        const QColor fill = m_active ? withAlpha(kAccent, lit ? 26 : 11)
                                     : withAlpha(QColor(120, 150, 170), 11);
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
        const bool amber = m_tone == kAmber;
        painter.setPen(QPen(withAlpha(m_tone, amber ? 56 : 46), 1));
        painter.setBrush(amber ? kAmberBg : withAlpha(kAccent, 26));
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
