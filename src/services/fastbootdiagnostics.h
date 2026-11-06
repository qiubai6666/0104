#ifndef FASTBOOTDIAGNOSTICS_H
#define FASTBOOTDIAGNOSTICS_H

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

// Shared by polling and every flash entry point; no USB operations are performed here.
namespace FastbootDiagnostics {
enum class FailureKind { None, UsbTimeout121, TransportFailure, AppTimeout, StartFailure, CommandFailure };

inline FailureKind classify(const QString &output, bool applicationTimeout = false,
                            bool startFailed = false, int exitCode = 0, bool normalExit = true)
{
    if (startFailed) return FailureKind::StartFailure;
    if (applicationTimeout) return FailureKind::AppTimeout;
    // Ignore the bootloader's rejection line, but retain a separate USB error.
    QStringList transportLines;
    for (const QString &line : output.split(QLatin1Char('\n')))
        if (!line.contains(QStringLiteral("FAILED (remote:"), Qt::CaseInsensitive))
            transportLines.append(line);
    const QString transportOutput = transportLines.join(QLatin1Char('\n'));
    static const QRegularExpression timeoutCode(QStringLiteral(R"(\(\s*121\s*\)|\bERROR_SEM_TIMEOUT\b)"),
                                               QRegularExpression::CaseInsensitiveOption);
    if (timeoutCode.match(transportOutput).hasMatch()
        || transportOutput.contains(QStringLiteral("信号灯超时时间已到"))
        || transportOutput.contains(QStringLiteral("semaphore timeout"), Qt::CaseInsensitive))
        return FailureKind::UsbTimeout121;

    // A bootloader rejection is a completed protocol response, not a broken USB pipe.
    static const QStringList transportPatterns = {
        QStringLiteral("AdbWriteEndpointSync"), QStringLiteral("AdbReadEndpointSync"),
        QStringLiteral("Write to device failed"), QStringLiteral("no link"),
        QStringLiteral("Too many links"), QStringLiteral("USB Error"),
        QStringLiteral("status read failed"), QStringLiteral("device disconnected"),
        QStringLiteral("failed to write"), QStringLiteral("failed to read"),
        QStringLiteral("device not found"), QStringLiteral("no devices/emulators found")
    };
    for (const QString &pattern : transportPatterns)
        if (transportOutput.contains(pattern, Qt::CaseInsensitive)) return FailureKind::TransportFailure;
    // Waiting can precede a recovered connection. Only a later completed command
    // clears it; an OKAY for an intermediate transfer alone is not sufficient.
    const auto waiting = transportOutput.lastIndexOf(QStringLiteral("< waiting for"), -1, Qt::CaseInsensitive);
    static const QRegularExpression finished(QStringLiteral(R"((?:^|[\r\n])\s*Finished\.[^\r\n]*\s*$)"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (waiting >= 0 && !finished.match(transportOutput, waiting).hasMatch())
        return FailureKind::TransportFailure;
    static const QRegularExpression failureText(QStringLiteral(R"(\bFAILED\b|\berror:)"),
                                               QRegularExpression::CaseInsensitiveOption);
    if (!normalExit || exitCode != 0 || failureText.match(output).hasMatch())
        return FailureKind::CommandFailure;
    return FailureKind::None;
}

inline bool isTransportFailure(const QString &output)
{
    const FailureKind kind = classify(output);
    return kind == FailureKind::UsbTimeout121 || kind == FailureKind::TransportFailure;
}

inline QString failureName(FailureKind kind)
{
    switch (kind) {
    case FailureKind::None: return QStringLiteral("none");
    case FailureKind::UsbTimeout121: return QStringLiteral("usb-timeout-121");
    case FailureKind::TransportFailure: return QStringLiteral("transport-failure");
    case FailureKind::AppTimeout: return QStringLiteral("application-timeout");
    case FailureKind::StartFailure: return QStringLiteral("start-failure");
    case FailureKind::CommandFailure: return QStringLiteral("command-failure");
    }
    return QStringLiteral("unknown");
}

struct CommandTrace {
    QString source, serial;
    QStringList arguments;
    qint64 pid = 0, elapsedMs = 0;
    int exitCode = -1;
    QString reason, output;
};

inline QString logPath()
{
    const QString overridePath = qEnvironmentVariable("ORANGE_DEVICE_CHANNEL_LOG_PATH");
    if (!overridePath.isEmpty()) return overridePath;
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        + QStringLiteral("/logs/device-channel.log");
}

inline QStringList displayArguments(const QStringList &arguments)
{
    QStringList safe;
    for (const QString &argument : arguments) {
        // Local image and script locations are unnecessary for diagnosing transport.
        safe.append(QFileInfo(argument).isAbsolute() ? QFileInfo(argument).fileName() : argument);
    }
    return safe;
}

inline void record(const CommandTrace &trace)
{
    static QMutex mutex;
    QMutexLocker<QMutex> guard(&mutex);
    const QString path = logPath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return;
    const qint64 limit = 2 * 1024 * 1024;
    QByteArray output = trace.output.toUtf8();
    if (output.size() > 16384)
        output = output.left(8192) + "\n[output truncated]\n" + output.right(8192);
    QJsonObject entry;
    entry.insert(QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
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

inline void recordEvent(const QString &source, const QString &serial, const QString &reason)
{
    CommandTrace trace;
    trace.source = source;
    trace.serial = serial;
    trace.reason = reason;
    record(trace);
}
} // namespace FastbootDiagnostics
#endif
