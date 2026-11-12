#include "payload-zip-model.h"
#include "../app/apptheme.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionViewItem>

namespace {
QString elideLeft(const QFontMetrics &metrics, const QString &text, int width)
{
    if (metrics.horizontalAdvance(text) <= width) return text;
    const QString ellipsis = QStringLiteral("…");
    int low = 0, high = text.size();
    while (low < high) {
        const int mid = (low + high + 1) / 2;
        if (metrics.horizontalAdvance(ellipsis + text.right(mid)) <= width) low = mid;
        else high = mid - 1;
    }
    return ellipsis + text.right(low);
}
}

PayloadZipModel::PayloadZipModel(QObject *parent) : QAbstractListModel(parent) {}

int PayloadZipModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant PayloadZipModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.model() != this || index.row() < 0 || index.row() >= m_rows.size()) return {};
    const auto &row = m_rows[index.row()];
    switch (role) {
    case Qt::DisplayRole:
    case Qt::ToolTipRole:
    case Qt::AccessibleTextRole: return row.name;
    case Qt::CheckStateRole: return row.checked ? Qt::Checked : Qt::Unchecked;
    case DirectoryRole: return row.directory;
    case FileRole: return row.file;
    case SizeTextRole: return row.sizeText;
    default: return {};
    }
}

Qt::ItemFlags PayloadZipModel::flags(const QModelIndex &index) const
{
    return index.isValid() && index.model() == this && index.row() >= 0 && index.row() < m_rows.size()
        ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable : Qt::NoItemFlags;
}

bool PayloadZipModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::CheckStateRole || !index.isValid() || index.model() != this
        || index.row() < 0 || index.row() >= m_rows.size()) return false;
    auto &row = m_rows[index.row()];
    const bool checked = value.toInt() == Qt::Checked;
    if (row.checked == checked) return false;
    row.checked = checked;
    m_checkedCount += checked ? 1 : -1;
    if (checked) m_checkedBytes += row.bytes;
    else m_checkedBytes -= row.bytes;
    emit dataChanged(index, index, {Qt::CheckStateRole});
    emit selectionChanged();
    return true;
}

void PayloadZipModel::setEntries(const QVector<OugaZipEntry> &entries)
{
    beginResetModel();
    m_rows.clear(); m_rows.reserve(entries.size());
    m_checkedCount = 0; m_checkedBytes = 0; m_totalBytes = 0;
    for (const auto &entry : entries) {
        const qsizetype slash = entry.name.lastIndexOf(QLatin1Char('/'));
        Row row;
        row.name = entry.name;
        row.directory = slash >= 0 ? entry.name.left(slash + 1) : QString();
        row.file = slash >= 0 ? entry.name.mid(slash + 1) : entry.name;
        row.bytes = entry.uncompressed;
        row.sizeText = formatSize(row.bytes);
        m_totalBytes += row.bytes;
        m_rows.append(std::move(row));
    }
    endResetModel();
    emit selectionChanged();
}

void PayloadZipModel::setAllChecked(bool checked)
{
    if ((checked && m_checkedCount == m_rows.size()) || (!checked && m_checkedCount == 0)) return;
    for (auto &row : m_rows) row.checked = checked;
    m_checkedCount = checked ? m_rows.size() : 0;
    m_checkedBytes = checked ? m_totalBytes : 0;
    emit dataChanged(index(0), index(m_rows.size() - 1), {Qt::CheckStateRole});
    emit selectionChanged();
}

QStringList PayloadZipModel::checkedNames() const
{
    QStringList names;
    names.reserve(m_checkedCount);
    for (const auto &row : m_rows) if (row.checked) names.append(row.name);
    return names;
}

QString PayloadZipModel::formatSize(quint64 bytes)
{
    if (bytes >= 1024ull * 1024 * 1024)
        return QStringLiteral("%1 GB").arg(double(bytes) / (1024.0 * 1024 * 1024), 0, 'f', 1);
    if (bytes >= 1024ull * 1024)
        return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024), 0, 'f', 1);
    if (bytes >= 1024)
        return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 B").arg(bytes);
}

PayloadZipDelegate::PayloadZipDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

QSize PayloadZipDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const
{
    return QSize(1, 30);
}

void PayloadZipDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                               const QModelIndex &index) const
{
    const int dpi = painter->device()->logicalDpiY();
    if (m_logicalDpi != dpi || m_sourceFont != option.font) {
        m_logicalDpi = dpi; m_sourceFont = option.font;
        m_nameFont = option.font; m_nameFont.setPixelSize(12);
        m_sizeFont = option.font; m_sizeFont.setPixelSize(11);
        m_nameMetrics = QFontMetrics(m_nameFont, painter->device());
        m_sizeMetrics = QFontMetrics(m_sizeFont, painter->device());
    }
    static const QColor outline(185, 198, 210), muted(147, 164, 179);
    const bool checked = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
    painter->save();
    painter->translate(option.rect.topLeft());
    const QRect rect(QPoint(), option.rect.size());
    painter->setRenderHint(QPainter::Antialiasing, true);
    if (checked) painter->fillRect(rect, AppTheme::withAlpha(AppTheme::Accent, 26));
    else if (option.state.testFlag(QStyle::State_MouseOver)) painter->fillRect(rect, AppTheme::withAlpha(AppTheme::Accent, 13));
    const QRect box(9, (rect.height() - 16) / 2, 16, 16);
    painter->setPen(QPen(checked ? AppTheme::Accent : outline, 1.5));
    painter->setBrush(checked ? AppTheme::Accent : Qt::white);
    painter->drawRoundedRect(QRectF(box).adjusted(0.75, 0.75, -0.75, -0.75), 4, 4);
    if (checked) {
        QPainterPath check;
        check.moveTo(box.left() + 4.2, box.center().y());
        check.lineTo(box.center().x() - 0.6, box.bottom() - 4.4);
        check.lineTo(box.right() - 3.6, box.top() + 4.6);
        painter->setPen(QPen(Qt::white, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush); painter->drawPath(check);
    }
    const QString sizeText = index.data(PayloadZipModel::SizeTextRole).toString();
    const QString file = index.data(PayloadZipModel::FileRole).toString();
    const QString directory = index.data(PayloadZipModel::DirectoryRole).toString();
    const int sizeWidth = m_sizeMetrics.horizontalAdvance(sizeText);
    const int textLeft = box.right() + 7;
    const int available = qMax(0, rect.width() - 9 - sizeWidth - 6 - textLeft);
    painter->setFont(m_nameFont);
    const QRect textRect(textLeft, 0, available, rect.height());
    const int fileWidth = m_nameMetrics.horizontalAdvance(file);
    if (directory.isEmpty() || fileWidth >= available) {
        painter->setPen(AppTheme::Text);
        painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, m_nameMetrics.elidedText(file, Qt::ElideRight, available));
    } else {
        const int dirWidth = available - fileWidth;
        painter->setPen(muted);
        painter->drawText(QRect(textLeft, 0, dirWidth, rect.height()), Qt::AlignLeft | Qt::AlignVCenter,
                          elideLeft(m_nameMetrics, directory, dirWidth));
        painter->setPen(AppTheme::Text);
        painter->drawText(QRect(textLeft + dirWidth, 0, fileWidth, rect.height()), Qt::AlignLeft | Qt::AlignVCenter, file);
    }
    painter->setFont(m_sizeFont); painter->setPen(AppTheme::Subtle);
    painter->drawText(QRect(rect.width() - 9 - sizeWidth, 0, sizeWidth, rect.height()),
                      Qt::AlignRight | Qt::AlignVCenter, sizeText);
    painter->restore();
}

bool PayloadZipDelegate::editorEvent(QEvent *event, QAbstractItemModel *model,
                                     const QStyleOptionViewItem &option, const QModelIndex &index)
{
    if (!index.isValid() || !option.state.testFlag(QStyle::State_Enabled)) return false;
    if (event->type() == QEvent::MouseButtonPress) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton || !option.rect.contains(mouse->position().toPoint())) return false;
    } else if (event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() != Qt::Key_Space && key->key() != Qt::Key_Select) return false;
    } else {
        return false;
    }
    return model->setData(index, index.data(Qt::CheckStateRole).toInt() == Qt::Checked ? Qt::Unchecked : Qt::Checked,
                          Qt::CheckStateRole);
}
