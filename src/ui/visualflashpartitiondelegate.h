#ifndef VISUALFLASHPARTITIONDELEGATE_H
#define VISUALFLASHPARTITIONDELEGATE_H

#include "partitiontablemodel.h"
#include "uihelper.h"
#include "../app/apptheme.h"

#include <QAbstractItemView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>

#include <functional>
#include <utility>

class VisualFlashPartitionDelegate final : public QStyledItemDelegate
{
public:
    explicit VisualFlashPartitionDelegate(std::function<void(const QModelIndex &)> selectImage,
                                         QAbstractItemView *view)
        : QStyledItemDelegate(view), m_selectImage(std::move(selectImage))
    {
        view->installEventFilter(this);
    }

    static void paintCheckBox(QPainter *painter, const QRect &cell, Qt::CheckState state, bool enabled)
    {
        constexpr int side = 18;
        const QRect box(cell.x() + (cell.width() - side) / 2,
                        cell.y() + (cell.height() - side) / 2, side, side);
        const bool marked = state != Qt::Unchecked;
        const QColor accent = enabled ? AppTheme::AccentStrong : AppTheme::DisabledText;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(marked ? accent : QColor(143, 164, 186), 1.25));
        painter->setBrush(marked ? accent : QColor(Qt::white));
        painter->drawRoundedRect(QRectF(box).adjusted(0.65, 0.65, -0.65, -0.65), 4, 4);
        painter->setPen(QPen(Qt::white, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (state == Qt::Checked) {
            QPainterPath check;
            check.moveTo(box.x() + 5, box.y() + 9);
            check.lineTo(box.x() + 8, box.y() + 12);
            check.lineTo(box.x() + 13, box.y() + 6);
            painter->drawPath(check);
        } else if (state == Qt::PartiallyChecked) {
            painter->drawLine(box.x() + 5, box.y() + 9, box.x() + 13, box.y() + 9);
        }
        painter->restore();
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        const auto state = checkState(index);
        const bool enabled = item.state.testFlag(QStyle::State_Enabled);
        const bool hovered = enabled && item.state.testFlag(QStyle::State_MouseOver);
        const auto group = enabled ? QPalette::Normal : QPalette::Disabled;
        const QColor foreground = item.palette.color(group, QPalette::Text);
        const QRect cell = item.rect;
        const QRect content = cell.adjusted(8, 0, -8, 0);

        painter->save();
        painter->setClipRect(cell, Qt::IntersectClip);
        if (state == Qt::Checked) {
            painter->fillRect(cell, hovered ? QColor(224, 237, 253) : AppTheme::BlueBackground);
            if (index.column() == PartitionTableModel::SelectColumn)
                painter->fillRect(QRect(cell.topLeft(), QSize(3, cell.height())), AppTheme::Accent);
        } else if (hovered || item.state.testFlag(QStyle::State_Selected)) {
            painter->fillRect(cell, AppTheme::Field);
        } else {
            const auto role = item.features.testFlag(QStyleOptionViewItem::Alternate)
                                  ? QPalette::AlternateBase : QPalette::Base;
            painter->fillRect(cell, item.palette.color(group, role));
        }
        painter->setFont(item.font);
        painter->setPen(foreground);

        switch (index.column()) {
        case PartitionTableModel::SelectColumn:
            paintCheckBox(painter, cell, state, enabled);
            break;
        case PartitionTableModel::ImageColumn:
            paintImageButton(painter, item, index, foreground, enabled, hovered);
            break;
        case PartitionTableModel::StatusColumn: {
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(foreground);
            painter->drawEllipse(QPointF(content.left() + 3, content.center().y()), 2.75, 2.75);
            painter->setPen(foreground);
            drawText(painter, content.adjusted(11, 0, 0, 0), item.text, Qt::AlignLeft);
            break;
        }
        default:
            drawText(painter, content, item.text, item.displayAlignment);
            break;
        }

        if (enabled && item.state.testFlag(QStyle::State_HasFocus)) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(AppTheme::Accent, 1, Qt::DotLine));
            painter->drawRect(cell.adjusted(2, 2, -3, -3));
        }
        painter->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option,
                     const QModelIndex &index) override
    {
        if (!index.isValid() || !index.flags().testFlag(Qt::ItemIsEnabled)
            || (option.widget && !option.widget->isEnabled())) return false;

        const bool imageColumn = index.column() == PartitionTableModel::ImageColumn;
        if (event->type() == QEvent::MouseButtonRelease) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton) return false;
            const auto position = mouse->position().toPoint();
            if (imageColumn && imageButtonRect(option.rect).contains(position)) {
                m_selectImage(index);
                return true;
            }
            const bool selectionCell = index.column() == PartitionTableModel::SelectColumn
                                       || index.column() == PartitionTableModel::NameColumn;
            if (selectionCell && option.rect.contains(position)) return toggleCheck(model, index);
        } else if (event->type() == QEvent::KeyPress) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Space || key->key() == Qt::Key_Select)
                return key->isAutoRepeat() || toggleCheck(model, index);
        }
        return false;
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != parent()) return QStyledItemDelegate::eventFilter(watched, event);

        if (event->type() == QEvent::KeyPress) {
            const auto *key = static_cast<QKeyEvent *>(event);
            auto *view = static_cast<QAbstractItemView *>(watched);
            const QModelIndex index = view->currentIndex();
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
                && index.column() == PartitionTableModel::ImageColumn
                && view->isEnabled() && index.flags().testFlag(Qt::ItemIsEnabled)) {
                if (!key->isAutoRepeat()) m_selectImage(index);
                return true;
            }
        }
        return false;
    }

private:
    static Qt::CheckState checkState(const QModelIndex &index)
    {
        return static_cast<Qt::CheckState>(
            index.siblingAtColumn(PartitionTableModel::SelectColumn).data(Qt::CheckStateRole).toInt());
    }

    static bool toggleCheck(QAbstractItemModel *model, const QModelIndex &index)
    {
        const auto checkIndex = index.siblingAtColumn(PartitionTableModel::SelectColumn);
        if (!checkIndex.flags().testFlag(Qt::ItemIsUserCheckable)) return false;
        const auto next = checkState(index) == Qt::Checked ? Qt::Unchecked : Qt::Checked;
        return model->setData(checkIndex, next, Qt::CheckStateRole);
    }

    static QRect imageButtonRect(const QRect &cell)
    {
        return cell.adjusted(6, 5, -6, -5);
    }

    static void drawText(QPainter *painter, const QRect &rect, const QString &text, Qt::Alignment alignment)
    {
        painter->drawText(rect, (alignment & Qt::AlignHorizontal_Mask) | Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(text, Qt::ElideRight, rect.width()));
    }

    static void paintImageButton(QPainter *painter, const QStyleOptionViewItem &item,
                                 const QModelIndex &index, const QColor &foreground,
                                 bool enabled, bool hovered)
    {
        const bool bound = !index.data(Qt::UserRole).toString().isEmpty();
        const QRect button = imageButtonRect(item.rect);
        const QColor ink = enabled && !bound ? AppTheme::AccentStrong : foreground;
        painter->setRenderHint(QPainter::Antialiasing);
        if (!bound || hovered) {
            painter->setPen(QPen(AppTheme::withAlpha(ink, hovered ? 85 : 42)));
            painter->setBrush(AppTheme::withAlpha(ink, hovered ? 17 : 8));
            painter->drawRoundedRect(QRectF(button).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        }
        const QRect iconRect(button.left() + 5, button.y() + (button.height() - 14) / 2, 14, 14);
        UIHelper::menuIcon(bound ? QStringLiteral("file") : QStringLiteral("folder"), ink)
            .paint(painter, iconRect);
        painter->setPen(ink);
        drawText(painter, button.adjusted(23, 0, -4, 0), item.text, Qt::AlignLeft);
    }

    std::function<void(const QModelIndex &)> m_selectImage;
};

#endif  // VISUALFLASHPARTITIONDELEGATE_H
