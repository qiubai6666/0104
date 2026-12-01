#include "partitiontablemodel.h"
#include "../app/apptheme.h"

#include <QBrush>
#include <QColor>
#include <QFileInfo>
#include <QFont>

namespace {

QString typeText(const VisualFlash::PartitionEntry &entry)
{
    if (entry.logical) return QStringLiteral("逻辑");
    if (entry.type.compare(QStringLiteral("raw"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("物理");
    return entry.type;
}

QColor statusColor(VisualFlash::RowStatus status)
{
    switch (status) {
    case VisualFlash::RowStatus::Ok:      return QColor(QStringLiteral("#1C9D5B"));
    case VisualFlash::RowStatus::Failed:  return QColor(QStringLiteral("#D64545"));
    case VisualFlash::RowStatus::Running: return AppTheme::Accent;
    case VisualFlash::RowStatus::Queued:  return QColor(QStringLiteral("#8A6A32"));
    case VisualFlash::RowStatus::Skipped: return QColor(QStringLiteral("#94A3B8"));
    case VisualFlash::RowStatus::Idle:    break;
    }
    return QColor(QStringLiteral("#475569"));
}

QString protectionHint(const VisualFlash::PartitionEntry &entry)
{
    if (entry.hardBlocked) {
        return VisualFlash::frpPartition(entry.name)
                   ? QStringLiteral("该分区不允许写入，仅可回读或擦除（擦除需二次确认）。")
                   : QStringLiteral("该分区受保护，仅允许回读。");
    }
    return QStringLiteral("保护分区：关闭「保护分区」后才能写入或擦除。");
}

}  // namespace

PartitionTableModel::PartitionTableModel(QObject *parent)
    : QAbstractTableModel(parent)
{
}

int PartitionTableModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}

int PartitionTableModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant PartitionTableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return QVariant();
    const VisualFlash::PartitionEntry &entry = m_entries.at(index.row());
    const bool protectedPartition = entry.hardBlocked || (entry.softProtected && m_protectPartitions);

    switch (role) {
    case Qt::CheckStateRole:
        if (index.column() == SelectColumn)
            return entry.selected ? Qt::Checked : Qt::Unchecked;
        return QVariant();
    case Qt::DisplayRole:
        switch (index.column()) {
        case NameColumn:   return entry.name;
        case SizeColumn:   return VisualFlash::formatBytes(entry.bytes);
        case TypeColumn:   return typeText(entry);
        case SlotColumn:   return entry.slot.isEmpty() ? QStringLiteral("-") : entry.slot;
        case ImageColumn:
            return entry.imagePath.isEmpty()
                       ? QStringLiteral("选择镜像")
                       : QFileInfo(entry.imagePath).fileName();
        case StatusColumn:
            return entry.status == VisualFlash::RowStatus::Idle && protectedPartition
                       ? QStringLiteral("受保护") : VisualFlash::rowStatusText(entry.status);
        default: break;
        }
        return QVariant();
    case Qt::AccessibleTextRole:
        if (index.column() == SelectColumn) return QStringLiteral("选择分区 %1").arg(entry.name);
        break;
    case Qt::TextAlignmentRole:
        if (index.column() == SizeColumn)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (index.column() == SelectColumn || index.column() == SlotColumn)
            return int(Qt::AlignHCenter | Qt::AlignVCenter);
        return int(Qt::AlignLeft | Qt::AlignVCenter);
    case Qt::ForegroundRole:
        if (index.column() == StatusColumn) {
            if (entry.status == VisualFlash::RowStatus::Idle && protectedPartition)
                return QBrush(AppTheme::AmberInk);
            return QBrush(statusColor(entry.status));
        }
        return QVariant();
    case Qt::FontRole:
        if (index.column() == NameColumn) {
            QFont font;
            font.setBold(entry.selected);
            return font;
        }
        return QVariant();
    case Qt::ToolTipRole:
        if (index.column() == SelectColumn || index.column() == NameColumn || index.column() == StatusColumn) {
            QString tip = index.column() == NameColumn ? entry.blockPath : QString();
            QString detail = entry.note;
            if (entry.status == VisualFlash::RowStatus::Idle && entry.softProtected && !protectedPartition)
                detail.clear();
            if (detail.isEmpty() && protectedPartition) detail = protectionHint(entry);
            if (!detail.isEmpty()) {
                if (!tip.isEmpty()) tip += QLatin1Char('\n');
                tip += detail;
            }
            return tip.isEmpty() ? QVariant() : QVariant(tip);
        }
        if (index.column() == ImageColumn) {
            return entry.imagePath.isEmpty()
                       ? QStringLiteral("点击为 %1 选择镜像文件。").arg(entry.name)
                       : QStringLiteral("点击更换镜像\n%1").arg(entry.imagePath);
        }
        return QVariant();
    case LogicalRole:
        return entry.logical;
    case Qt::UserRole:
        if (index.column() == SizeColumn) return entry.bytes;
        if (index.column() == StatusColumn) return int(entry.status);
        if (index.column() == ImageColumn) return entry.imagePath;
        return entry.name;
    default:
        break;
    }
    return QVariant();
}

QVariant PartitionTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal) return QVariant();
    switch (section) {
    case SelectColumn: return QStringLiteral("选择");
    case NameColumn:   return QStringLiteral("分区名称");
    case SizeColumn:   return QStringLiteral("大小");
    case TypeColumn:   return QStringLiteral("类型");
    case SlotColumn:   return QStringLiteral("槽位");
    case ImageColumn:  return QStringLiteral("本地镜像");
    case StatusColumn: return QStringLiteral("状态");
    default: break;
    }
    return QVariant();
}

bool PartitionTableModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return false;
    VisualFlash::PartitionEntry &entry = m_entries[index.row()];
    if (role == Qt::CheckStateRole && index.column() == SelectColumn) {
        const bool selected = value.toInt() == Qt::Checked;
        if (entry.selected == selected) return false;
        entry.selected = selected;
        emit dataChanged(this->index(index.row(), SelectColumn),
                         this->index(index.row(), StatusColumn), {Qt::CheckStateRole, Qt::FontRole});
        emit selectionChanged();
        return true;
    }
    if (role == Qt::EditRole && index.column() == ImageColumn) {
        entry.imagePath = value.toString();
        if (entry.status == VisualFlash::RowStatus::Idle) entry.note.clear();
        emit dataChanged(this->index(index.row(), ImageColumn),
                         this->index(index.row(), StatusColumn),
                         {Qt::DisplayRole, Qt::ToolTipRole, Qt::ForegroundRole});
        emit selectionChanged();
        return true;
    }
    return false;
}

Qt::ItemFlags PartitionTableModel::flags(const QModelIndex &index) const
{
    if (!index.isValid()) return Qt::NoItemFlags;
    Qt::ItemFlags result = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
    if (index.column() == SelectColumn) result |= Qt::ItemIsUserCheckable;
    return result;
}

void PartitionTableModel::setEntries(const QVector<VisualFlash::PartitionEntry> &entries)
{
    beginResetModel();
    m_entries = entries;
    endResetModel();
    emit selectionChanged();
}

void PartitionTableModel::clearEntries()
{
    beginResetModel();
    m_entries.clear();
    endResetModel();
    emit selectionChanged();
}

VisualFlash::PartitionEntry PartitionTableModel::entryAt(int row) const
{
    if (row < 0 || row >= m_entries.size()) return VisualFlash::PartitionEntry();
    return m_entries.at(row);
}

int PartitionTableModel::rowOf(const QString &name) const
{
    for (int row = 0; row < m_entries.size(); ++row)
        if (m_entries.at(row).name == name) return row;
    return -1;
}

void PartitionTableModel::setAllSelected(bool selected)
{
    if (m_entries.isEmpty()) return;
    for (VisualFlash::PartitionEntry &entry : m_entries) entry.selected = selected;
    emit dataChanged(index(0, SelectColumn), index(m_entries.size() - 1, StatusColumn),
                     {Qt::CheckStateRole, Qt::FontRole});
    emit selectionChanged();
}

void PartitionTableModel::setRowsSelected(const QVector<int> &sourceRows, bool selected)
{
    int firstChanged = rowCount();
    int lastChanged = -1;
    for (int row : sourceRows) {
        if (row < 0 || row >= rowCount() || m_entries[row].selected == selected) continue;
        m_entries[row].selected = selected;
        firstChanged = qMin(firstChanged, row);
        lastChanged = qMax(lastChanged, row);
    }
    if (lastChanged < 0) return;
    emit dataChanged(index(firstChanged, SelectColumn), index(lastChanged, StatusColumn),
                     {Qt::CheckStateRole, Qt::FontRole});
    emit selectionChanged();
}

void PartitionTableModel::setProtectPartitions(bool protect)
{
    if (m_protectPartitions == protect) return;
    m_protectPartitions = protect;
    if (!m_entries.isEmpty()) {
        emit dataChanged(index(0, SelectColumn), index(m_entries.size() - 1, StatusColumn),
                         {Qt::DisplayRole, Qt::ForegroundRole, Qt::ToolTipRole});
    }
    emit selectionChanged();
}

bool PartitionTableModel::setImage(int row, const QString &path)
{
    return setData(index(row, ImageColumn), path, Qt::EditRole);
}

void PartitionTableModel::setStatus(const QString &name, VisualFlash::RowStatus status,
                                    const QString &note)
{
    const int row = rowOf(name);
    if (row < 0) return;
    VisualFlash::PartitionEntry &entry = m_entries[row];
    entry.status = status;
    if (!note.isEmpty()) entry.note = note;
    emit dataChanged(index(row, NameColumn), index(row, StatusColumn),
                     {Qt::DisplayRole, Qt::ForegroundRole, Qt::ToolTipRole});
}

void PartitionTableModel::resetStatuses()
{
    if (m_entries.isEmpty()) return;
    for (VisualFlash::PartitionEntry &entry : m_entries) {
        entry.status = VisualFlash::RowStatus::Idle;
        entry.note.clear();
        VisualFlash::applyProtection(&entry);
    }
    emit dataChanged(index(0, NameColumn), index(m_entries.size() - 1, StatusColumn),
                     {Qt::DisplayRole, Qt::ForegroundRole, Qt::ToolTipRole});
}

QVector<VisualFlash::PartitionEntry> PartitionTableModel::selectedEntries() const
{
    QVector<VisualFlash::PartitionEntry> result;
    for (const VisualFlash::PartitionEntry &entry : m_entries)
        if (entry.selected) result.append(entry);
    return result;
}

int PartitionTableModel::selectedCount() const
{
    int count = 0;
    for (const VisualFlash::PartitionEntry &entry : m_entries)
        if (entry.selected) ++count;
    return count;
}

int PartitionTableModel::boundCount() const
{
    int count = 0;
    for (const VisualFlash::PartitionEntry &entry : m_entries)
        if (entry.selected && !entry.imagePath.isEmpty()) ++count;
    return count;
}

qint64 PartitionTableModel::selectedBytes() const
{
    qint64 total = 0;
    for (const VisualFlash::PartitionEntry &entry : m_entries)
        if (entry.selected) total += entry.bytes;
    return total;
}

Qt::CheckState PartitionTableModel::overallCheckState() const
{
    const int selected = selectedCount();
    if (selected == 0) return Qt::Unchecked;
    return selected == m_entries.size() ? Qt::Checked : Qt::PartiallyChecked;
}

PartitionFilterProxy::PartitionFilterProxy(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    setDynamicSortFilter(true);
    setSortCaseSensitivity(Qt::CaseInsensitive);
    setFilterCaseSensitivity(Qt::CaseInsensitive);
}

void PartitionFilterProxy::setSearchText(const QString &text)
{
    m_search = text.trimmed();
    refreshFilter();
}

void PartitionFilterProxy::refreshFilter()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
    endFilterChange();
#else
    invalidateFilter();
#endif
}

bool PartitionFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    const QAbstractItemModel *model = sourceModel();
    if (!model) return true;
    if (m_search.isEmpty()) return true;
    for (int column : {int(PartitionTableModel::NameColumn),
                       int(PartitionTableModel::ImageColumn),
                       int(PartitionTableModel::StatusColumn)}) {
        const QModelIndex index = model->index(sourceRow, column, sourceParent);
        if (model->data(index, Qt::DisplayRole).toString().contains(m_search,
                                                                   Qt::CaseInsensitive))
            return true;
    }
    return false;
}
