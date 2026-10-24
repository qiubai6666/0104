#ifndef PAYLOADWINDOW_H
#define PAYLOADWINDOW_H

#include <atomic>

#include <QDialog>
#include <QCheckBox>
#include <QFutureWatcher>
#include <QHash>
#include <QLineEdit>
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

struct PayloadExtractionResult {
    QString error;
    QString warning;
    QStringList committed;
    QStringList uncommitted;
    bool cancelled = false;
};

struct PayloadTaskState {
    std::atomic_bool cancel{false};
    std::atomic_bool determinate{false};
    std::atomic_int progress{0};
};

class PayloadWindow : public QDialog
{
    Q_OBJECT

public:
    explicit PayloadWindow(QWidget *parent = nullptr);
    ~PayloadWindow();
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
    static void setOutputRootForTest(const QString &path);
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
    // 远程链接：HTTP Range 流式云提取，不落盘完整文件。
    void startRemoteExtraction(const QString &url, const QStringList &targets);
    // 本地路径：调用 payload-dumper-go 提取到暂存目录后再安全替换。
    void runExtractor(const QString &localPayloadFile, const QStringList &targets);
    void finishLocalProcess(int exitCode, QProcess::ExitStatus exitStatus);
    void startLocalCommit();

    QLineEdit *urlEdit;
    QCheckBox *bootCheck;
    QCheckBox *initBootCheck;
    QLineEdit *customEdit;
    QProgressBar *progressBar;
    QPushButton *extractButton;
    QPushButton *cancelButton;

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
    bool m_localFinishHandled = false;
    QString m_outputPath;
    QStringList m_targets;
};

#endif // PAYLOADWINDOW_H
