#ifndef OPENLIST_QUEUE_MODEL_H
#define OPENLIST_QUEUE_MODEL_H

#include "openlistservice.h"
#include <QAbstractListModel>
#include <QLocale>

class OpenListQueueModel final : public QAbstractListModel {
public:
    enum class Status { Pending, Active, Done, Failed, Downloaded, Installing, Transferring };
    enum Role { SizeRole = Qt::UserRole, StatusRole };
    explicit OpenListQueueModel(QObject *parent) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex &parent = {}) const override {
        return parent.isValid() ? 0 : m_entries.size();
    }
    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() >= m_entries.size()) return {};
        const auto &entry = m_entries.at(index.row());
        switch (role) {
        case Qt::DisplayRole:
        case Qt::ToolTipRole: return entry.name;
        case SizeRole: return entry.size >= 0 ? QLocale().formattedDataSize(entry.size) : QStringLiteral("—");
        case StatusRole: return int(m_status.at(index.row()));
        case Qt::AccessibleTextRole: {
            static const QStringList labels{QStringLiteral("等待中"), QStringLiteral("下载中"),
                QStringLiteral("完成"), QStringLiteral("失败"), QStringLiteral("已下载"),
                QStringLiteral("安装中"), QStringLiteral("传输中")};
            return entry.name + QStringLiteral(" · ") + labels.at(int(m_status.at(index.row())));
        }
        default: return {};
        }
    }
    void setEntries(const QList<OpenList::Entry> &entries) {
        beginResetModel();
        m_entries = entries;
        m_status.fill(Status::Pending, entries.size());
        endResetModel();
    }
    void appendEntries(const QList<OpenList::Entry> &entries, qsizetype first) {
        beginInsertRows({}, first, entries.size() - 1);
        for (qsizetype row = first; row < entries.size(); ++row) {
            m_entries.append(entries.at(row));
            m_status.append(Status::Pending);
        }
        endInsertRows();
    }
    void setStatus(int row, Status status) {
        if (m_status.at(row) == status) return;
        m_status[row] = status;
        const auto cell = index(row);
        emit dataChanged(cell, cell, {StatusRole, Qt::AccessibleTextRole});
    }
private:
    QList<OpenList::Entry> m_entries;
    QList<Status> m_status;
};
#endif
