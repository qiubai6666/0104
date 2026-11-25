#include "openlist-files-model.h"
#include "../app/apptheme.h"
#include <QColor>
#include <QDateTime>

namespace {
using Status = OpenListQueueModel::Status;

QString installStatusText(Status status) {
    switch (status) {
    case Status::Pending: return QStringLiteral("已排队");
    case Status::Active: return QStringLiteral("下载中");
    case Status::Downloaded: return QStringLiteral("已下载");
    case Status::Installing: return QStringLiteral("安装中");
    case Status::Done: return QStringLiteral("已安装");
    case Status::Failed: return QStringLiteral("失败");
    }
    return {};
}
}

OpenListFilesModel::OpenListFilesModel(QObject *parent) : QAbstractTableModel(parent) {}

int OpenListFilesModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_visibleEntries.size();
}

int OpenListFilesModel::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : 4;
}

const OpenListFilesModel::DisplayEntry &OpenListFilesModel::displayEntry(int index) const {
    auto cached = m_displayEntries.constFind(index);
    if (cached != m_displayEntries.cend()) return cached.value();
    const auto &entry = m_entries.at(index);
    DisplayEntry display;
    const int slash = entry.relativePath.lastIndexOf('/');
    display.parent = slash < 0 ? QStringLiteral("根目录") : entry.relativePath.left(slash);
    if (entry.directory) {
        const int count = m_children.value(entry.relativePath).size();
        display.size = !m_listingComplete && count == 0 ? QStringLiteral("—") : QStringLiteral("%1 项").arg(count);
    } else {
        display.size = entry.size < 0 ? QStringLiteral("未知") : m_locale.formattedDataSize(entry.size);
    }
    const auto date = QDateTime::fromString(entry.modified, Qt::ISODateWithMs).toLocalTime();
    display.date = date.isValid() ? date.toString(QStringLiteral("MM-dd HH:mm")) : QStringLiteral("—");
    if (date.isValid()) display.dateTooltip = date.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    return m_displayEntries.insert(index, display).value();
}

QVariant OpenListFilesModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()
        || index.column() < 0 || index.column() >= 4) return {};
    const int entryIndex = m_visibleEntries.at(index.row());
    const auto &entry = m_entries.at(entryIndex);
    const int column = index.column();
    if (role == EntryIndexRole) return entryIndex;
    if (role == DirectoryRole) return entry.directory;
    if (role == Qt::CheckStateRole && column == 0 && !m_installStatuses.contains(entry.remotePath))
        return isChecked(index.row()) ? Qt::Checked : Qt::Unchecked;
    if (role == Qt::TextAlignmentRole && column >= 2) return int(Qt::AlignRight | Qt::AlignVCenter);
    if (column == 3 && (role == Qt::DisplayRole || role == Qt::ToolTipRole || role == Qt::ForegroundRole)) {
        const auto status = m_installStatuses.constFind(entry.remotePath);
        if (status != m_installStatuses.cend()) {
            if (role != Qt::ForegroundRole) return installStatusText(*status);
            if (*status == Status::Done) return QColor("#2D8055");
            if (*status == Status::Failed) return QColor("#B34F4F");
            return AppTheme::Accent;
        }
    }
    if (role == Qt::ForegroundRole) {
        static const QColor faint(0x9B, 0xAB, 0xBB);
        if (column == 1 || column == 2) return AppTheme::SecondaryText;
        if (column == 3) return faint;
    }
    if (role == Qt::DecorationRole && column == 0 && iconForEntry)
        return iconForEntry(entry.directory, entry.name);
    if (role == Qt::DisplayRole) {
        if (column == 0) return entry.name;
        const auto &display = displayEntry(entryIndex);
        if (column == 1) return display.parent;
        if (column == 2) return display.size;
        return display.date;
    }
    if (role == Qt::ToolTipRole) {
        if (column == 0) return entry.relativePath;
        const auto &display = displayEntry(entryIndex);
        if (column == 1) return display.parent;
        if (column == 2) return display.size;
        return display.dateTooltip;
    }
    return {};
}

QVariant OpenListFilesModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole || section < 0 || section >= 4) return {};
    static const QStringList labels{QStringLiteral("名称"), QStringLiteral("目录"), QStringLiteral("大小"), QStringLiteral("更新")};
    return labels[section];
}

Qt::ItemFlags OpenListFilesModel::flags(const QModelIndex &index) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()
        || index.column() < 0 || index.column() >= 4) return Qt::NoItemFlags;
    if (m_installStatuses.contains(m_entries.at(m_visibleEntries.at(index.row())).remotePath))
        return Qt::ItemIsEnabled;
    auto result = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == 0) result |= Qt::ItemIsUserCheckable;
    return result;
}

bool OpenListFilesModel::setData(const QModelIndex &index, const QVariant &value, int role) {
    if (!index.isValid() || index.column() != 0 || index.row() < 0 || index.row() >= rowCount()
        || role != Qt::CheckStateRole || !flags(index).testFlag(Qt::ItemIsUserCheckable)) return false;
    const bool checked = value.toInt() == Qt::Checked;
    if (isChecked(index.row()) == checked) return false;
    setChecked(index.row(), checked);
    if (checkStateChanged) checkStateChanged(index.row(), checked);
    return true;
}

void OpenListFilesModel::setRows(const QList<OpenList::Entry> &entries, const QList<int> &visibleEntries,
                               const QHash<QString, QList<int>> &children, const QSet<QString> &selectedPaths,
                               bool listingComplete, quint64 revision) {
    beginResetModel();
    const QLocale locale;
    if (!m_hasSnapshot || revision != m_revision || m_listingComplete != listingComplete || m_locale != locale) {
        m_displayEntries.clear();
        m_entries = entries;
        m_children = children;
    }
    m_revision = revision;
    m_hasSnapshot = true;
    m_locale = locale;
    m_listingComplete = listingComplete;
    m_visibleEntries = visibleEntries;
    m_checkedRows.clear();
    m_queuedRows.clear();
    for (int row = 0; row < m_visibleEntries.size(); ++row) {
        const auto &path = m_entries.at(m_visibleEntries.at(row)).remotePath;
        if (m_installStatuses.contains(path)) m_queuedRows.insert(path, row);
        else if (selectedPaths.contains(path)) m_checkedRows.insert(row);
    }
    endResetModel();
}

void OpenListFilesModel::appendQueuedFiles(const QList<OpenList::Entry> &entries, qsizetype first) {
    for (qsizetype i = first; i < entries.size(); ++i)
        m_installStatuses.insert(entries.at(i).remotePath, Status::Pending);
}

void OpenListFilesModel::setInstallStatus(const QString &path, Status status) {
    auto current = m_installStatuses.find(path);
    if (current == m_installStatuses.end() || *current == status) return;
    *current = status;
    const auto [first, last] = m_queuedRows.equal_range(path);
    for (auto row = first; row != last; ++row) {
        const auto item = index(*row, 3);
        emit dataChanged(item, item, {Qt::DisplayRole, Qt::ToolTipRole, Qt::ForegroundRole});
    }
}

void OpenListFilesModel::clearInstallStatuses() {
    m_installStatuses.clear();
    m_queuedRows.clear();
}

void OpenListFilesModel::setChecked(int row, bool checked) {
    setCheckedRange(row, row, checked);
}

void OpenListFilesModel::setCheckedRange(int first, int last, bool checked) {
    first = qMax(0, first);
    last = qMin(last, rowCount() - 1);
    int firstChanged = -1, lastChanged = -1;
    for (int row = first; row <= last; ++row) {
        if (isChecked(row) == checked) continue;
        if (checked && !flags(index(row, 0)).testFlag(Qt::ItemIsSelectable)) continue;
        if (checked) m_checkedRows.insert(row); else m_checkedRows.remove(row);
        if (firstChanged < 0) firstChanged = row;
        lastChanged = row;
    }
    if (firstChanged >= 0)
        emit dataChanged(index(firstChanged, 0), index(lastChanged, 0), {Qt::CheckStateRole});
}
