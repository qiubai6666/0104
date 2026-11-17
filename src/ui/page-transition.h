#ifndef PAGE_TRANSITION_H
#define PAGE_TRANSITION_H

#include <QEvent>
#include <QPainter>
#include <QPixmap>
#include <QVariantAnimation>
#include <QWidget>
#include <utility>

// Animate a single outgoing snapshot. The live page switches immediately and
// keeps receiving input; no layout or graphics effect is animated per frame.
class PageTransition final : public QWidget
{
public:
    explicit PageTransition(QWidget *surface) : QWidget(surface), m_animation(this)
    {
        setObjectName(QStringLiteral("menuPageTransition"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        hide();
        surface->installEventFilter(this);
        m_animation.setObjectName(QStringLiteral("pageTransitionAnimation"));
        m_animation.setDuration(140);
        m_animation.setEasingCurve(QEasingCurve::OutCubic);
        m_animation.setStartValue(0.0);
        m_animation.setEndValue(1.0);
        connect(&m_animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            m_progress = value.toReal();
            update();
        });
        connect(&m_animation, &QVariantAnimation::finished, this, [this] { stop(); });
    }

    QPixmap capture() const
    {
        QWidget *surface = parentWidget();
        if (!surface || !surface->isVisible()) return {};
        const qreal ratio = surface->devicePixelRatioF();
        QPixmap frame(qRound(surface->width() * ratio), qRound(surface->height() * ratio));
        frame.setDevicePixelRatio(ratio);
        frame.fill(Qt::transparent);
        QPainter painter(&frame);
        // The fixed translucent panel surface must only be painted once.
        surface->render(&painter, QPoint(), QRegion(), QWidget::DrawChildren);
        return frame;
    }

    void start(QPixmap frame, bool backwards = false)
    {
        m_animation.stop();
        m_frame = std::move(frame);
        if (m_frame.isNull()) { stop(); return; }
        m_progress = 0;
        m_direction = backwards ? 1 : -1;
        setGeometry(parentWidget()->rect());
        show();
        raise();
        m_animation.start();
    }

    void stop()
    {
        m_animation.stop();
        hide();
        m_frame = QPixmap();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setOpacity(1.0 - m_progress);
        painter.drawPixmap(QPointF(m_direction * 8.0 * m_progress, 0), m_frame);
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::Hide:
        case QEvent::Resize:
        case QEvent::PaletteChange:
        case QEvent::DevicePixelRatioChange:
            stop();
            break;
        default:
            break;
        }
        return false;
    }

private:
    QVariantAnimation m_animation;
    QPixmap m_frame;
    qreal m_progress = 0;
    int m_direction = -1;
};

#endif // PAGE_TRANSITION_H
