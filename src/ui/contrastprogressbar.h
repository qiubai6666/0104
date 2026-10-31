#ifndef CONTRASTPROGRESSBAR_H
#define CONTRASTPROGRESSBAR_H

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>

// Draws the progress text with a dark outline so it stays readable on both the
// light track and the filled blue chunk.
class ContrastProgressBar : public QProgressBar
{
public:
    explicit ContrastProgressBar(QWidget *parent = nullptr) : QProgressBar(parent)
    {
        setTextVisible(false);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QProgressBar::paintEvent(event);
        const QString label = text();
        if (label.isEmpty())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QFontMetrics metrics(font());
        const qreal baselineX = (width() - metrics.horizontalAdvance(label)) / 2.0;
        const qreal baselineY = (height() + metrics.ascent() - metrics.descent()) / 2.0;
        QPainterPath path;
        path.addText(QPointF(baselineX, baselineY), font(), label);
        painter.strokePath(path, QPen(QColor(20, 42, 70, 200), 2));
        painter.fillPath(path, Qt::white);
    }
};

#endif // CONTRASTPROGRESSBAR_H
