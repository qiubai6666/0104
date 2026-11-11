#include "scaled-window-content.h"

#include <QApplication>
#include <QDragMoveEvent>
#include <QEvent>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QHideEvent>
#include <QLayout>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QtMath>

namespace {
QSize scaledSize(const QSize &size, qreal scale)
{
    return QSize(qMax(0, qRound(size.width() * scale)),
                 qMax(0, qRound(size.height() * scale)));
}

int scaledMaximum(int value, qreal scale)
{
    return value >= QWIDGETSIZE_MAX ? QWIDGETSIZE_MAX
                                  : qMin(QWIDGETSIZE_MAX, qRound(value * scale));
}
}

ScaledWindowContent::ScaledWindowContent(QWidget *host, qreal scale)
    : QGraphicsView(host), m_host(host),
      m_content(new QWidget(host, Qt::Window | Qt::FramelessWindowHint)),
      m_scale(qIsFinite(scale) && scale > 0 ? scale : 1.0)
{
    Q_ASSERT(host);
    Q_ASSERT(!host->layout());
    setObjectName(QStringLiteral("scaledWindowView"));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setAlignment(Qt::AlignLeft | Qt::AlignTop);
    setTransformationAnchor(QGraphicsView::NoAnchor);
    setResizeAnchor(QGraphicsView::NoAnchor);
    setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                   | QPainter::SmoothPixmapTransform);
    setBackgroundBrush(Qt::NoBrush);
    setStyleSheet(QStringLiteral("background:transparent; border:0;"));
    setAutoFillBackground(false);
    viewport()->setAutoFillBackground(false);
    viewport()->setAttribute(Qt::WA_TranslucentBackground);
    viewport()->setAcceptDrops(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    setMinimumSize(0, 0);

    m_content->setObjectName(QStringLiteral("scaledWindowContent"));
    m_content->setAttribute(Qt::WA_DontShowOnScreen);
    m_content->setAttribute(Qt::WA_QuitOnClose, false);
    m_content->setAttribute(Qt::WA_TranslucentBackground);
    m_content->hide();
    auto *graphicsScene = new QGraphicsScene(this);
    setScene(graphicsScene);
    m_proxy = graphicsScene->addWidget(m_content, Qt::FramelessWindowHint);
    // QGraphicsProxyWidget renders the widget tree inside exposedRect. Without
    // this flag even a small hover update exposes the entire embedded window.
    m_proxy->setFlag(QGraphicsItem::ItemUsesExtendedStyleOption);
    m_proxy->setPos(0, 0);
    setTransform(QTransform::fromScale(m_scale, m_scale));

    auto *hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    hostLayout->setSizeConstraint(QLayout::SetNoConstraint);
    hostLayout->addWidget(this);
    qApp->installEventFilter(this);
}

QWidget *ScaledWindowContent::content() const
{
    return m_content;
}

qreal ScaledWindowContent::contentScale() const
{
    return m_scale;
}

void ScaledWindowContent::resizeContent(const QSize &size)
{
    if (!m_host || !m_content) return;
    const QScopedValueRollback<bool> synchronizing(m_synchronizing, true);
    m_content->resize(size);
    updateConstraints();
    m_host->resize(scaledSize(m_content->size(), m_scale));
    if (m_host->layout()) m_host->layout()->activate();
    updateSceneGeometry();
}

void ScaledWindowContent::updateConstraints()
{
    if (!m_host || !m_content) return;
    const QScopedValueRollback<bool> synchronizing(m_synchronizing, true);
    if (m_content->layout()) m_content->layout()->activate();
    const QSize maximum = m_content->maximumSize();
    const QSize minimum = m_content->minimumSize().expandedTo(m_content->minimumSizeHint())
        .expandedTo(QSize(0, 0)).boundedTo(maximum);
    m_host->setMinimumSize(scaledSize(minimum, m_scale));
    m_host->setMaximumSize(scaledMaximum(maximum.width(), m_scale),
                           scaledMaximum(maximum.height(), m_scale));
    updateSceneGeometry();
}

QPoint ScaledWindowContent::mapFromContent(QWidget *widget, const QPoint &point) const
{
    if (!m_host || !m_content || !m_proxy || !widget) return {};
    if (widget != m_content && !m_content->isAncestorOf(widget)) return {};
    const QPoint contentPoint = widget == m_content ? point : widget->mapTo(m_content, point);
    const QPoint viewPoint = mapFromScene(m_proxy->mapToScene(QPointF(contentPoint)));
    return viewport()->mapTo(m_host, viewPoint);
}

bool ScaledWindowContent::eventFilter(QObject *object, QEvent *event)
{
    if (event->type() == QEvent::Show) {
        auto *widget = qobject_cast<QWidget *>(object);
        if (widget && widget->windowType() == Qt::Popup) {
            // The proxy is created while Qt handles Show, after application filters.
            QTimer::singleShot(0, this, [this, popup = QPointer<QWidget>(widget)] {
                if (popup) trackPopup(popup);
            });
        }
    }
    if (event->type() == QEvent::DragMove) {
        auto *widget = qobject_cast<QWidget *>(object);
        if (widget && widget->acceptDrops() && widget->window() == m_content) {
            // A proxy sends moves only after this target accepts dragEnter, but
            // unlike QWidgetWindow it does not preserve that accepted state.
            // Restore the native default before handlers can explicitly ignore it.
            static_cast<QDragMoveEvent *>(event)->acceptProposedAction();
        }
    }
    if (event->type() == QEvent::ParentChange || event->type() == QEvent::Polish) {
        auto *widget = qobject_cast<QWidget *>(object);
        if (widget && widget->isWindow() && m_host) {
            const auto type = widget->windowType();
            if (type == Qt::Dialog || type == Qt::Sheet || type == Qt::Tool) {
                for (QWidget *owner = widget->parentWidget(); owner; owner = owner->parentWidget()) {
                    if (owner != m_content) continue;
                    // ParentChange is delivered before Qt automatically embeds
                    // owned windows. Keep independent dialogs on the real host
                    // so their native transient parent and modality stay valid.
                    // Combo and menu popups still scale inside the view.
                    widget->setParent(m_host, widget->windowFlags() | Qt::BypassGraphicsProxyWidget);
                    break;
                }
            }
        }
    }
    if (object == m_content && event->type() == QEvent::LayoutRequest && !m_synchronizing)
        updateConstraints();
    return QGraphicsView::eventFilter(object, event);
}

void ScaledWindowContent::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    synchronizeContentSize();
}

void ScaledWindowContent::showEvent(QShowEvent *event)
{
    QGraphicsView::showEvent(event);
    if (m_content) m_content->show();
    updateConstraints();
    synchronizeContentSize();
}

void ScaledWindowContent::hideEvent(QHideEvent *event)
{
    if (m_content) m_content->hide();
    QGraphicsView::hideEvent(event);
}

void ScaledWindowContent::synchronizeContentSize()
{
    if (m_synchronizing || !m_content) return;
    const QScopedValueRollback<bool> synchronizing(m_synchronizing, true);
    m_content->resize(qRound(viewport()->width() / m_scale),
                       qRound(viewport()->height() / m_scale));
    if (m_content->layout()) m_content->layout()->activate();
    updateSceneGeometry();
}

void ScaledWindowContent::updateSceneGeometry()
{
    if (!m_content || !m_proxy) return;
    m_proxy->setPos(0, 0);
    setSceneRect(QRectF(QPointF(), QSizeF(m_content->size())));
    constrainPopups();
}

void ScaledWindowContent::constrainPopups()
{
    if (m_constrainingPopups || !m_proxy || !isVisible()) return;
    const QRectF available = mapToScene(viewport()->rect()).boundingRect();
    if (available.isEmpty()) return;
    const QScopedValueRollback<bool> constraining(m_constrainingPopups, true);
    // Qt places embedded combo/menu popups against the native monitor bounds.
    // Keep only their graphics proxies inside this smaller native viewport.
    m_popups.removeIf([](const QPointer<QGraphicsProxyWidget> &popup) { return popup.isNull(); });
    for (const auto &entry : m_popups) {
        auto *popup = entry.data();
        if (!popup || !popup->isVisible() || popup->windowType() != Qt::Popup
            || !m_proxy->isAncestorOf(popup)) continue;
        QRectF bounds = popup->sceneBoundingRect();
        if (bounds.width() > available.width() || bounds.height() > available.height()) {
            // Tall combo lists keep their own item-view scrolling when their
            // popup container is reduced; the window itself never gains bars.
            popup->resize(popup->size().boundedTo(
                QSizeF(qFloor(available.width()), qFloor(available.height()))));
            bounds = popup->sceneBoundingRect();
        }
        const QPointF topLeft(qMax<qreal>(qCeil(available.left()),
                                        qMin<qreal>(bounds.left(), qFloor(available.right() - bounds.width()))),
                              qMax<qreal>(qCeil(available.top()),
                                        qMin<qreal>(bounds.top(), qFloor(available.bottom() - bounds.height()))));
        const QPointF delta = topLeft - bounds.topLeft();
        if (!qFuzzyIsNull(delta.x()) || !qFuzzyIsNull(delta.y())) {
            QGraphicsItem *parent = popup->parentItem();
            popup->setPos(popup->pos() + parent->mapFromScene(topLeft)
                          - parent->mapFromScene(bounds.topLeft()));
        }
    }
}

void ScaledWindowContent::trackPopup(QWidget *widget)
{
    auto *popup = widget->graphicsProxyWidget();
    if (!popup || !m_proxy || !m_proxy->isAncestorOf(popup)) return;
    if (!m_popups.contains(popup)) {
        m_popups.append(popup);
        connect(popup, &QGraphicsWidget::geometryChanged,
                this, &ScaledWindowContent::schedulePopupConstraints);
        connect(popup, &QGraphicsObject::xChanged,
                this, &ScaledWindowContent::schedulePopupConstraints);
        connect(popup, &QGraphicsObject::yChanged,
                this, &ScaledWindowContent::schedulePopupConstraints);
        connect(popup, &QGraphicsObject::visibleChanged,
                this, &ScaledWindowContent::schedulePopupConstraints);
    }
    constrainPopups();
}

void ScaledWindowContent::schedulePopupConstraints()
{
    if (m_constrainingPopups || m_popupConstraintsPending || !isVisible()) return;
    m_popupConstraintsPending = true;
    QTimer::singleShot(0, this, [this] {
        m_popupConstraintsPending = false;
        constrainPopups();
    });
}
