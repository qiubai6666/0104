#ifndef OPENLIST_FILES_MODEL_H
#define OPENLIST_FILES_MODEL_H

#include "openlist-queue-model.h"
#include <QAbstractTableModel>
#include <QHash>
#include <QLocale>
#include <QPixmap>
#include <QSet>
#include <functional>

class OpenListFilesModel final : public QAbstractTableModel {
public:
    enum Role { EntryIndexRole = Qt::UserRole, DirectoryRole };
    explicit OpenListFilesModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    void setRows(const QList<OpenList::Entry> &entries, const QList<int> &visibleEntries,
                 const QHash<QString, QList<int>> &children, const QSet<QString> &selectedPaths,
                 bool listingComplete, quint64 revision);
    void setChecked(int row, bool checked);
    void setCheckedRange(int first, int last, bool checked);
    bool isChecked(int row) const { return m_checkedRows.contains(row); }
    int checkedRowCount() const { return m_checkedRows.size(); }
    int selectableRowCount() const { return rowCount() - m_queuedRows.size(); }
    void appendQueuedFiles(const QList<OpenList::Entry> &entries, qsizetype first, bool transfer);
    void setQueueStatus(const QString &path, OpenListQueueModel::Status status);
    void clearQueueStatuses();
    std::function<void(int, bool)> checkStateChanged;
    std::function<QPixmap(bool, const QString &)> iconForEntry;
private:
    struct DisplayEntry { QString parent, size, date, dateTooltip; };
    const DisplayEntry &displayEntry(int index) const;
    QList<OpenList::Entry> m_entries;
    QList<int> m_visibleEntries;
    QHash<QString, QList<int>> m_children;
    QSet<int> m_checkedRows;
    QHash<QString, OpenListQueueModel::Status> m_queueStatuses;
    QMultiHash<QString, int> m_queuedRows;
    bool m_transferQueue = false;
    mutable QHash<int, DisplayEntry> m_displayEntries;
    QLocale m_locale;
    bool m_hasSnapshot = false;
    bool m_listingComplete = false;
    quint64 m_revision = 0;
};

#endif
