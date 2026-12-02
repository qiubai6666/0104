#include "devicemanager.h"
#ifndef VISUALFLASHWINDOW_H
#define VISUALFLASHWINDOW_H

#include "visualflashtypes.h"

#include <QHash>
#include <QPointer>
#include <QTextBlock>
#include <QWidget>

class QCheckBox;
class QBoxLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QTableView;
class QTimer;
class PartitionFilterProxy;
class PartitionTableModel;
class VisualFlashService;
class LogUpdateBuffer;

// 「秋白工作室 · 可视刷写」：支持独立窗口或嵌入工具页。
// 分区表按行勾选，写入/擦除/回读共用一条串行设备通道。
class VisualFlashWindow : public QWidget
{
    Q_OBJECT

public:
    explicit VisualFlashWindow(QWidget *launcher = nullptr, QWidget *pageParent = nullptr);
    ~VisualFlashWindow() override;

    bool isBusy() const;

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    friend class DeviceOperationTests;
    void setupUi();
    void setupPartitionTable(QWidget *parent);
    void updateLogLayout();
    void setProgressStatus(const QString &status);
    void resetProgress();
    void updateMonitoringReference();
    void onDeviceChanged();
    void updateDeviceCard();
    void updateSummary();
    void updateActions();
    void scheduleTableRead();
    void autoReadTable();
    void appendLog(const QString &text);
    void beginStep(const QString &partition, const QString &action);
    void endStep(const QString &partition, bool success, const QString &detail);
    void pickImage(int sourceRow);
    void writeSelected();
    void eraseSelected();
    void readbackSelected();
    void backupAllPartitions();
    bool confirmWrite(const QVector<VisualFlash::PartitionEntry> &items);
    bool confirmErase(const QVector<VisualFlash::PartitionEntry> &items);
    bool chooseBackupFormat(const QString &title, QString *extension);
    void applyTable(const VisualFlash::TableSnapshot &table);
    void resetTable(const QString &reason);
    bool validateSnapshot(const VisualFlash::TableSnapshot &snapshot, quint64 generation);
    void onServiceFinished(bool success, const QString &summary);
    QVector<VisualFlash::PartitionEntry> selectedItems() const;
    Qt::CheckState visibleCheckState() const;
    void setVisibleSelection(bool selected);

    VisualFlashService *m_service = nullptr;
    PartitionTableModel *m_model = nullptr;
    PartitionFilterProxy *m_proxy = nullptr;
    QPointer<QWidget> m_launcher;

    QTableView *m_table = nullptr;
    QLineEdit *m_search = nullptr;
    QCheckBox *m_protect = nullptr;
    QCheckBox *m_selectHeader = nullptr;
    QPushButton *m_refresh = nullptr;
    QPushButton *m_selectAll = nullptr;
    QPushButton *m_clearSelection = nullptr;
    QPushButton *m_clearLog = nullptr;
    QPushButton *m_write = nullptr;
    QPushButton *m_erase = nullptr;
    QPushButton *m_readback = nullptr;
    QPushButton *m_backupAll = nullptr;
    QPushButton *m_stop = nullptr;
    QLabel *m_deviceName = nullptr;
    QLabel *m_deviceSerial = nullptr;
    QLabel *m_modeBadge = nullptr;
    QLabel *m_slotLabel = nullptr;
    QLabel *m_unlockLabel = nullptr;
    QLabel *m_summary = nullptr;
    QLabel *m_selectedDetails = nullptr;
    QLabel *m_partitionCount = nullptr;
    QLabel *m_tableHint = nullptr;
    QLabel *m_boundCount = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_progressInfo = nullptr;
    QLabel *m_percent = nullptr;
    QProgressBar *m_progress = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QBoxLayout *m_workspaceLayout = nullptr;
    QBoxLayout *m_footerActions = nullptr;
    QWidget *m_logPanel = nullptr;
    QPushButton *m_logToggle = nullptr;
    bool m_compactLogExpanded = false;
    LogUpdateBuffer *m_logUpdates = nullptr;

    QHash<QString, QTextBlock> m_stepBlocks;
    VisualFlash::TableSnapshot m_snapshot;
    quint64 m_snapshotGeneration = 0;
    QString m_readbackDirectory;
    QString m_backupDirectory;
    DeviceManager::MonitoringLease m_monitoring;
    QTimer *m_tableReadTimer = nullptr;
    QString m_detectedSerial;
    DeviceManager::DeviceMode m_detectedMode = DeviceManager::None;
    bool m_tableReadPending = false;
    bool m_tableRead = false;
    bool m_readTargetChanged = false;
};

#endif  // VISUALFLASHWINDOW_H
