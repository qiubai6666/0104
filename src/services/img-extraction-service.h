#ifndef IMG_EXTRACTION_SERVICE_H
#define IMG_EXTRACTION_SERVICE_H

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>

class ImgExtractionService final : public QObject {
    Q_OBJECT
public:
    explicit ImgExtractionService(QObject *parent = nullptr);
    ~ImgExtractionService() override;
    void start(const QString &serial, const QString &desktop, int timeoutMs = 120000);
    bool running() const { return m_stage != Stage::Idle; }
signals:
    void pulling();
    void finished(const QString &error, const QString &outputDirectory);
private:
    enum class Stage { Idle, VerifyingListing, Listing, VerifyingPull, Pulling, Stopping };
    void startCommand(const QStringList &arguments, bool listing);
    void finish(const QString &error = QString(), const QString &outputDirectory = QString());
    void handleTimeout();
    void listed(int code, QProcess::ExitStatus status);
    void pulled(int code, QProcess::ExitStatus status);
    QPointer<QProcess> m_process;
    QString m_serial, m_desktop, m_outputDirectory;
    QTimer m_watchdog;
    int m_timeoutMs = 120000;
    Stage m_stage = Stage::Idle;
    quint64 m_generation = 0;
};

#endif
