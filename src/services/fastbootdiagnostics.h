#ifndef FASTBOOTDIAGNOSTICS_H
#define FASTBOOTDIAGNOSTICS_H

#include <QRegularExpression>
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

void record(const CommandTrace &trace);
// Wait for queued writes to finish. Call only when stopping producers or reading test logs.
void flush();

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
