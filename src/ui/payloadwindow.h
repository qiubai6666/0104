#ifndef PAYLOADWINDOW_H
#define PAYLOADWINDOW_H

#include <atomic>
#include <functional>

#include <QDialog>
#include <QCheckBox>
#include <QFutureWatcher>
#include <QHash>
#include <QLineEdit>
#include <QMutex>
#include <QProgressBar>
#include <QPushButton>
#include <QSharedPointer>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QMessageBox>
#include <QStandardPaths>
#include <QDir>
#include "ougaziparchive.h"

class ZipEntryRow;

struct PayloadExtractionResult {
    QString error;
    QString warning;
    QStringList committed;
    QStringList uncommitted;
    bool cancelled = false;
    // The source is a ZIP without a usable payload.bin: show its directory so
    // the user can download individual entries instead of failing.
    bool zipMode = false;
    QVector<OugaZipEntry> zipEntries;
    // Local preflight shares the task watcher with extraction and commit.
    bool manifestParsed = false;
    QHash<QString, QByteArray> expectedHashes;
    QHash<QString, quint64> expectedSizes;
    QStringList missingPartitions;
    quint64 generation = 0;
};

struct PayloadTaskState {
    std::atomic_bool cancel{false};
    std::atomic_bool determinate{false};
    std::atomic_int progress{0};
    // "正在下载：name（x / y）" for the generic ZIP mode; polled by the timer.
    void setLabel(const QString &text) {
        QMutexLocker lock(&labelLock);
        label = text;
    }
    QString currentLabel() {
        QMutexLocker lock(&labelLock);
        return label;
    }

private:
    QMutex labelLock;
    QString label;
};

class PayloadWindow : public QDialog
{
    Q_OBJECT

public:
    explicit PayloadWindow(QWidget *parent = nullptr);
    ~PayloadWindow();
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
    static void setOutputRootForTest(const QString &path);
    static void setLocalProbeHookForTest(std::function<void()> hook);
#endif

protected:
    void reject() override;

private slots:
    void onExtractClicked();
    void onTaskFinished();
    void onProgressTick();

private:
    void setupUI();
    QString getOutputPath();
    void beginTask();
    void completeTask(const PayloadExtractionResult &result);
    void requestCancellation();
    void consumeProgressChunk(const QByteArray &chunk);
    void appendErrorOutput(const QByteArray &chunk);
    // 通用 ZIP 模式：无 payload.bin 的 OTA ZIP（如小米 .new.dat.br 包）。
    void startLocalPreparation(const QString &path, const QStringList &targets);
    void enterZipMode(const QVector<OugaZipEntry> &entries, const QString &source);
    void leaveZipMode();
    void rebuildZipRows();
    void appendZipRows(quint64 generation);
    void clearZipRows();
    void updateZipSelection();
    QStringList selectedZipNames() const;
    void startZipDownload(const QString &source, const QStringList &names);
    // 远程链接：HTTP Range 流式云提取，不落盘完整文件。
    void startRemoteExtraction(const QString &url, const QStringList &targets);
    // 本地路径：调用 payload-dumper-go 提取到暂存目录后再安全替换。
    void runExtractor(const QString &localPayloadFile, const QStringList &targets);
    void finishLocalProcess(int exitCode, QProcess::ExitStatus exitStatus);
    void startLocalCommit();

    QVBoxLayout *mainLayout = nullptr;
    QLineEdit *urlEdit;
    QWidget *payloadSection = nullptr;
    QCheckBox *bootCheck;
    QCheckBox *initBootCheck;
    QLineEdit *customEdit;
    QProgressBar *progressBar;
    QPushButton *extractButton;
    QPushButton *cancelButton;
    QLabel *infoLabel = nullptr;

    QWidget *zipPanel = nullptr;
    QWidget *zipRowsHost = nullptr;
    QVBoxLayout *zipRowsLayout = nullptr;
    QLabel *zipNoticeLabel = nullptr;
    QLabel *zipCountLabel = nullptr;
    QLabel *zipTotalLabel = nullptr;
    QPushButton *zipSelectAllButton = nullptr;
    QPushButton *zipClearButton = nullptr;
    QVector<ZipEntryRow *> m_zipRows;
    QVector<OugaZipEntry> m_zipEntries;
    QString m_zipSource;
    bool m_zipMode = false;
    bool m_zipBuilding = false;
    quint64 m_zipBuildGeneration = 0;
    int m_zipPanelIndex = -1;
    int m_stretchIndex = -1;

    QFutureWatcher<PayloadExtractionResult> *m_watcher = nullptr;
    QTimer *m_progressTimer = nullptr;
    QSharedPointer<PayloadTaskState> m_state;
    QSharedPointer<QTemporaryDir> m_staging;
    QProcess *m_localProcess = nullptr;
    QByteArray m_progressBuffer;
    QByteArray m_stderrTail;
    QHash<QString, QByteArray> m_expectedHashes;
    QHash<QString, quint64> m_expectedSizes;
    bool m_hasExpectedHashes = false;
    bool m_taskRunning = false;
    bool m_preparingLocal = false;
    quint64 m_taskGeneration = 0;
    bool m_localFinishHandled = false;
    QString m_taskSource;
    QString m_outputPath;
    QStringList m_targets;
};

#endif // PAYLOADWINDOW_H
