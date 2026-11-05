#ifndef VISUALFLASHSERVICE_H
#define VISUALFLASHSERVICE_H

#include "devicemanager.h"
#include "visualflashtypes.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QStringDecoder>
#include <QTimer>
#include <QTemporaryFile>
#include <memory>

class QFile;
class QProcess;

// 「可视刷写」的作业编排：一次只占用一个 QProcess，串行处理每个分区。
// 写入/擦除只在分区边界停止；回读可以立即中止并丢弃半成品。
class VisualFlashService : public QObject
{
    Q_OBJECT

public:
    explicit VisualFlashService(QObject *parent = nullptr);
    ~VisualFlashService() override;

    void configure(const QString &adbPath, const QString &fastbootPath);
    bool isBusy() const { return m_task != Task::Idle; }
    bool readTable(QString *error = nullptr);
    bool start(const VisualFlash::Request &request, QString *error = nullptr);
    void stop();

signals:
    void log(const QString &text);
    void tableReady(const VisualFlash::TableSnapshot &table);
    void itemStarted(const QString &partition, const QString &action);
    void itemFinished(const QString &partition, bool success, const QString &detail);
    void progressChanged(int percent);          // -1 表示无法估算
    void progressInfoChanged(const QString &text);
    void finished(bool success, const QString &summary);

private:
    enum class Task { Idle, ReadTable, Flash, Erase, Readback };
    enum class Role { None, Preflight, Item };
    enum class EraseStage { Probe, Fill };

    struct Job {
        QString name;
        QString imagePath;
        QString blockPath;
        qint64 bytes = 0;
    };

    void resetState();
    bool begin(Task task, const QString &serial, DeviceManager::DeviceMode mode, QString *error);
    void verifyTarget();
    void checkRoot();
    void startTableCommand();
    void startNextItem();
    void startFlashItem(const Job &job);
    void startReadbackItem(const Job &job);
    void startEraseItem(const Job &job);
    void startEraseFill(const Job &job);
    void runAdb(const QStringList &arguments, int timeoutMs);
    void runFastboot(const QStringList &arguments, int timeoutMs);
    void recordFastbootResult(int code, const QString &reason);
    void armWatchdog(int timeoutMs);
    void pumpWrite();
    void onStdout();
    void onStderr();
    void onBytesWritten(qint64 bytes);
    void onProcessFinished(int code, QProcess::ExitStatus status);
    void onProcessError(QProcess::ProcessError error);
    void onWatchdog();
    void onRateTick();
    void handleTableResult(int code, bool normal);
    void handleItemResult(int code, bool normal);
    void completeItem(bool success, const QString &detail);
    void skipRemaining();
    void finish(bool success, const QString &summary);
    void failStart(const QString &message);
    void stopProcessThen(std::function<void()> completed);
    void updateProgress(double fraction);
    void consumeReadback(const QByteArray &data);
    void applyFastbootLine(const QString &line);
    bool openInput(const Job &job);
    bool openOutput(const Job &job);
    void closeStreams();
    QString summaryText(bool success) const;
    QString stamp() const { return QStringLiteral("[%1] ").arg(m_taskName); }

    QProcess *m_process = nullptr;
    QTimer *m_watchdog = nullptr;
    QTimer *m_rateTimer = nullptr;
    QString m_adbPath;
    QString m_fastbootPath;

    Task m_task = Task::Idle;
    Role m_role = Role::None;
    QString m_taskName;
    QString m_serial;
    DeviceManager::DeviceMode m_mode = DeviceManager::None;
    bool m_fastbootMode = false;
    bool m_stopRequested = false;
    bool m_stoppingProcess = false;
    quint64 m_generation = 0;
    bool m_traceActive = false;
    qint64 m_commandPid = 0;
    QStringList m_commandArguments;
    QElapsedTimer m_commandClock;
    bool m_retryWithRoot = false;
    bool m_failSeen = false;
    bool m_writeClosed = false;
    QString m_resultDetail;

    QVector<Job> m_jobs;
    int m_index = -1;
    Job m_current;
    EraseStage m_eraseStage = EraseStage::Probe;
    QFile *m_input = nullptr;
    std::unique_ptr<QTemporaryFile> m_output;
    QString m_outputPath;
    qint64 m_bytesFed = 0;
    qint64 m_currentBytes = 0;
    qint64 m_doneBytes = 0;
    qint64 m_totalBytes = 0;
    qint64 m_transferBytes = 0;
    qint64 m_discardedBytes = 0;
    qint64 m_lastRateBytes = 0;
    qint64 m_lastRateMs = 0;
    QString m_outputDirectory;
    QString m_extension = QStringLiteral(".img");
    bool m_streaming = false;
    int m_successCount = 0;
    int m_failCount = 0;
    int m_skipCount = 0;

    QByteArray m_stdout;
    QByteArray m_stderr;
    QStringDecoder m_decoder{QStringDecoder::Utf8};
    QString m_lineBuffer;
    QElapsedTimer m_clock;
};

#endif  // VISUALFLASHSERVICE_H
