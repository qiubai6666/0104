#ifndef ELIDEDLABEL_H
#define ELIDEDLABEL_H

#include <QLabel>
#include <QPainter>

// QLabel that clips long device names with an ellipsis while keeping the full
// text for accessibility and tooltips.
class ElidedLabel : public QLabel
{
public:
    explicit ElidedLabel(QWidget *parent = nullptr) : QLabel(parent)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    QSize sizeHint() const override
    {
        QSize size = QLabel::sizeHint();
        if (hasChip())
            size.rwidth() += 14;
        return size;
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor chip = chipBackground();
        const bool chipVisible = hasChip();
        if (chipVisible) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(chip);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        }
        painter.setPen(palette().color(foregroundRole()));
        painter.setFont(font());
        const QRect textRect = chipVisible ? rect().adjusted(7, 0, -7, 0) : contentsRect();
        const QString shown = fontMetrics().elidedText(text(), Qt::ElideRight,
                                                       textRect.width());
        painter.drawText(textRect, alignment(), shown);
    }

private:
    QColor chipBackground() const
    {
        return property("chipBackground").value<QColor>();
    }

    bool hasChip() const
    {
        return chipBackground().isValid() && !text().isEmpty();
    }
};

#endif // ELIDEDLABEL_H
