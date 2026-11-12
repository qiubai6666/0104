#ifndef PAYLOAD_ZIP_MODEL_H
#define PAYLOAD_ZIP_MODEL_H

#include "ougaziparchive.h"
#include <QAbstractListModel>
#include <QFontMetrics>
#include <QStyledItemDelegate>

class PayloadZipModel final : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role { DirectoryRole = Qt::UserRole, FileRole, SizeTextRole };
    explicit PayloadZipModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    void setEntries(const QVector<OugaZipEntry> &entries);
    void setAllChecked(bool checked);
    int checkedCount() const { return m_checkedCount; }
    quint64 checkedBytes() const { return m_checkedBytes; }
    QStringList checkedNames() const;
    static QString formatSize(quint64 bytes);
signals:
    void selectionChanged();
private:
    struct Row {
        QString name, directory, file, sizeText;
        quint64 bytes = 0;
        bool checked = false;
    };
    QVector<Row> m_rows;
    int m_checkedCount = 0;
    quint64 m_checkedBytes = 0, m_totalBytes = 0;
};

class PayloadZipDelegate final : public QStyledItemDelegate {
public:
    explicit PayloadZipDelegate(QObject *parent = nullptr);
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override;
protected:
    bool editorEvent(QEvent *event, QAbstractItemModel *model,
                     const QStyleOptionViewItem &option, const QModelIndex &index) override;
private:
    mutable QFont m_sourceFont, m_nameFont, m_sizeFont;
    mutable QFontMetrics m_nameMetrics{QFont()}, m_sizeMetrics{QFont()};
    mutable int m_logicalDpi = 0;
};

#endif
