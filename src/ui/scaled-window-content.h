#ifndef SCALED_WINDOW_CONTENT_H
#define SCALED_WINDOW_CONTENT_H

#include <QGraphicsView>
#include <QPointer>
#include <QVector>

class QGraphicsProxyWidget;

// Keeps the original widget coordinates while scaling their complete rendering
// and input surface inside the native host window.
class ScaledWindowContent final : public QGraphicsView
{
public:
    explicit ScaledWindowContent(QWidget *host, qreal scale);

    QWidget *content() const;
    qreal contentScale() const;
    void resizeContent(const QSize &size);
    void updateConstraints();
    QPoint mapFromContent(QWidget *widget, const QPoint &point) const;

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void synchronizeContentSize();
    void updateSceneGeometry();
    void trackPopup(QWidget *widget);
    void schedulePopupConstraints();
    void constrainPopups();

    QPointer<QWidget> m_host;
    QPointer<QWidget> m_content;
    QPointer<QGraphicsProxyWidget> m_proxy;
    QVector<QPointer<QGraphicsProxyWidget>> m_popups;
    qreal m_scale;
    bool m_synchronizing = false;
    bool m_constrainingPopups = false;
    bool m_popupConstraintsPending = false;
};

#endif // SCALED_WINDOW_CONTENT_H
