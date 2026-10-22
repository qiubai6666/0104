#ifndef PARTITIONTABLEMODEL_H
#define PARTITIONTABLEMODEL_H

#include "visualflashtypes.h"

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>

// 可视刷写的分区表模型：勾选、镜像绑定、逐行状态。
class PartitionTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column {
        SelectColumn,
        NameColumn,
        SizeColumn,
        TypeColumn,
        SlotColumn,
        ImageColumn,
        StatusColumn,
        ColumnCount
    };

    enum Role {
        LogicalRole = Qt::UserRole + 1,
        PhysicalRole,
    };

    explicit PartitionTableModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex &index, const QVariant &value,
                 int role = Qt::EditRole) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;

    void setEntries(const QVector<VisualFlash::PartitionEntry> &entries);
    void clearEntries();
    const QVector<VisualFlash::PartitionEntry> &entries() const { return m_entries; }
    VisualFlash::PartitionEntry entryAt(int row) const;
    int rowOf(const QString &name) const;

    void setAllSelected(bool selected);
    void setProtectPartitions(bool protect);
    bool protectPartitions() const { return m_protectPartitions; }
    bool setImage(int row, const QString &path);
    void setStatus(const QString &name, VisualFlash::RowStatus status,
                   const QString &note = QString());
    void resetStatuses();

    QVector<VisualFlash::PartitionEntry> selectedEntries() const;
    int selectedCount() const;
    int boundCount() const;
    qint64 selectedBytes() const;
    Qt::CheckState overallCheckState() const;

signals:
    void selectionChanged();

private:
    QVector<VisualFlash::PartitionEntry> m_entries;
    bool m_protectPartitions = true;
};

// 只做名称/镜像路径过滤，不改变源模型的勾选状态。
class PartitionFilterProxy : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    explicit PartitionFilterProxy(QObject *parent = nullptr);
    void setSearchText(const QString &text);
    // 只显示 GPT 物理分区：隐藏逻辑分区（dm-*）与 sda/mmcblk0 这类整盘节点。
    void setPhysicalOnly(bool physicalOnly);
    bool physicalOnly() const { return m_physicalOnly; }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    void refreshFilter();

    QString m_search;
    bool m_physicalOnly = false;
};

#endif  // PARTITIONTABLEMODEL_H
