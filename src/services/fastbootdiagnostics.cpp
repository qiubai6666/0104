#include "fastbootdiagnostics.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace FastbootDiagnostics {
namespace {
struct LogEntry {
    CommandTrace trace;
    QDateTime time;
    QString path;
};

QStringList displayArguments(const QStringList &arguments)
{
    QStringList safe;
    for (const QString &argument : arguments) {
        const QFileInfo file(argument);
        // Local image and script locations are unnecessary for diagnosing transport.
        safe.append(file.isAbsolute() ? file.fileName() : argument);
    }
    return safe;
}

void append(const LogEntry &event)
{
    const QString path = event.path.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
            + QStringLiteral("/logs/device-channel.log")
        : event.path;
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return;
    const CommandTrace &trace = event.trace;
    constexpr qint64 limit = 2 * 1024 * 1024;
    QByteArray output = trace.output.toUtf8();
    if (output.size() > 16384)
        output = output.left(8192) + "\n[output truncated]\n" + output.right(8192);
    QJsonObject entry;
    entry.insert(QStringLiteral("time"), event.time.toString(Qt::ISODateWithMs));
    entry.insert(QStringLiteral("source"), trace.source);
    entry.insert(QStringLiteral("serial"), trace.serial);
    entry.insert(QStringLiteral("command"), displayArguments(trace.arguments).join(QLatin1Char(' ')));
    entry.insert(QStringLiteral("pid"), double(trace.pid));
    entry.insert(QStringLiteral("elapsedMs"), double(trace.elapsedMs));
    entry.insert(QStringLiteral("exitCode"), trace.exitCode);
    entry.insert(QStringLiteral("reason"), trace.reason);
    entry.insert(QStringLiteral("output"), QString::fromUtf8(output));
    const QByteArray line = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
    if (QFileInfo(path).size() + line.size() > limit) {
        const QString previous = path + QStringLiteral(".1");
        if (QFile::exists(previous) && !QFile::remove(previous)) return;
        if (QFile::exists(path) && !QFile::rename(path, previous)) return;
    }
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) file.write(line);
}

class LogWriter {
public:
    void start()
    {
        std::lock_guard lock(m_mutex);
        m_stopping = false;
    }

    void stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
        }
        m_workAvailable.notify_one();
        if (m_thread.joinable()) m_thread.join();
    }

    void enqueue(LogEntry entry)
    {
        {
            std::unique_lock lock(m_mutex);
            if (m_stopping) {
                // QObject teardown can still emit a final trace after the post routine.
                waitForWrites(lock);
                append(entry);
                return;
            }
            if (!m_thread.joinable()) m_thread = std::thread([this] { writeEntries(); });
            m_pending.push_back(std::move(entry));
        }
        m_workAvailable.notify_one();
    }

    void flush()
    {
        std::unique_lock lock(m_mutex);
        waitForWrites(lock);
    }

private:
    void waitForWrites(std::unique_lock<std::mutex> &lock)
    {
        m_idle.wait(lock, [this] { return m_pending.empty() && !m_writing; });
    }

    void writeEntries()
    {
        std::deque<LogEntry> entries;
        std::unique_lock lock(m_mutex);
        while (true) {
            m_workAvailable.wait(lock, [this] { return m_stopping || !m_pending.empty(); });
            if (m_pending.empty()) return;
            entries.swap(m_pending);
            m_writing = true;
            lock.unlock();
            for (const LogEntry &entry : entries) append(entry);
            entries.clear();
            lock.lock();
            m_writing = false;
            m_idle.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_workAvailable, m_idle;
    std::deque<LogEntry> m_pending;
    bool m_writing = false;
    bool m_stopping = true;
    std::thread m_thread;
};

LogWriter &writer()
{
    static LogWriter instance;
    return instance;
}

void startLogWriter()
{
    writer().start();
    // Join while Qt is still alive, before Windows process teardown takes the loader lock.
    qAddPostRoutine([] { writer().stop(); });
}
Q_COREAPP_STARTUP_FUNCTION(startLogWriter)
}

void record(const CommandTrace &trace)
{
    const QDateTime time = QDateTime::currentDateTimeUtc();
    QString path = qEnvironmentVariable("ORANGE_DEVICE_CHANNEL_LOG_PATH");
    if (!path.isEmpty() && QDir::isRelativePath(path)) path = QDir::current().absoluteFilePath(path);
    writer().enqueue({trace, time, std::move(path)});
}

void flush()
{
    writer().flush();
}
} // namespace FastbootDiagnostics
