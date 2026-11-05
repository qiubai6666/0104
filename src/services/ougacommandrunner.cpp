#include "ougacommandrunner.h"
#include "fastbootdiagnostics.h"
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringDecoder>
namespace {
QString decodeToolOutput(const QByteArray &bytes) {
  bool ascii = true;
  for (const char c : bytes) {
    if (static_cast<unsigned char>(c) >= 0x80) {
      ascii = false;
      break;
    }
  }
  if (ascii) return QString::fromLatin1(bytes);
  QStringDecoder decoder(QStringDecoder::Utf8);
  const QString text = decoder.decode(bytes);
  return decoder.hasError() ? QString::fromLocal8Bit(bytes) : text;
}
} // namespace
OugaProcessRunner::OugaProcessRunner(QObject *p) : OugaCommandRunner(p) {
  // Not registered with stopAllProcesses: an in-flight flash must never be
  // killed by cleanup.
  m_process.setProcessChannelMode(QProcess::SeparateChannels);
  connect(&m_process, &QProcess::started, this, [this] {
    m_commandPid = m_process.processId();
    FastbootDiagnostics::CommandTrace trace;
    trace.source = QStringLiteral("ouga-runner");
    trace.arguments = m_process.arguments();
    trace.serial = trace.arguments.value(0) == "-s" ? trace.arguments.value(1) : QString();
    trace.pid = m_commandPid;
    trace.reason = QStringLiteral("started");
    FastbootDiagnostics::record(trace);
  });
  m_readDeadline.setSingleShot(true);
  connect(&m_readDeadline, &QTimer::timeout, this, [this] {
    m_timedOut = true;
    if (!m_controlled) m_output += "\nERROR: read-only query timed out\n";
    m_process.kill();
  });
  m_watchdog.setInterval(120000);
  m_watchdog.setSingleShot(true);
  connect(&m_process, &QProcess::readyReadStandardOutput, this, [this] {
    captureOutput(false);
  });
  connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
    captureOutput(true);
  });
  connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
          this, [this](int c, QProcess::ExitStatus s) {
            finish(c, s == QProcess::NormalExit);
          });
  connect(&m_process, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) {
              m_startFailed = true;
              m_output += m_process.errorString();
              finish(-1, false);
            }
          });
  connect(&m_watchdog, &QTimer::timeout, this, &OugaCommandRunner::stalled);
}
void OugaProcessRunner::run(const QString &p, const QStringList &a,
                            int readTimeoutMs) {
  start(p, a, readTimeoutMs, false, false);
}
void OugaProcessRunner::runWithPolicy(const QString &p, const QStringList &a,
                                     int timeoutMs, bool acceptOkay) {
  start(p, a, timeoutMs, true, acceptOkay);
}
void OugaProcessRunner::start(const QString &p, const QStringList &a, int timeoutMs,
                             bool controlled, bool acceptOkay) {
  if (running()) {
    emit completed(-1, false, "执行器忙，拒绝并发命令");
    return;
  }
  m_output.clear();
  m_commandClock.start();
  m_commandPid = 0;
  m_startFailed = false;
  m_stdoutPending.clear();
  m_stderrPending.clear();
  m_done = false;
  m_acceptOkay = acceptOkay;
  m_controlled = controlled;
  m_acknowledged = m_timedOut = false;
  m_process.setWorkingDirectory(QFileInfo(p).absolutePath());
  m_watchdog.start();
  const QString verb = a.value(0) == "-s" ? a.value(2) : a.value(0);
  if (timeoutMs > 0 && (controlled || verb == "getvar" || verb == "devices" || verb == "oem"))
    m_readDeadline.start(timeoutMs);
  m_process.start(p, a);
}
bool OugaProcessRunner::running() const { return !m_done; }
void OugaProcessRunner::captureOutput(bool standardError, bool flush) {
  const QByteArray bytes = standardError ? m_process.readAllStandardError()
                                         : m_process.readAllStandardOutput();
  if (!bytes.isEmpty()) m_watchdog.start();
  QByteArray &pending = standardError ? m_stderrPending : m_stdoutPending;
  pending += bytes;
  // Decode complete lines only: a UTF-8 character may span readyRead chunks.
  while (true) {
    int end = -1;
    for (int i = 0; i < pending.size(); ++i) {
      if (pending.at(i) == '\r' || pending.at(i) == '\n') {
        end = i;
        break;
      }
    }
    if (end < 0) break;
    const QByteArray rawLine = pending.left(end);
    const QChar separator(pending.at(end));
    pending.remove(0, end + 1);
    const QString line = decodeToolOutput(rawLine);
    m_output += line + separator;
    emit output(line + separator);
    if (!line.trimmed().isEmpty()) emit nativeOutputLine(line, standardError);
    if (!m_done && m_acceptOkay && line.contains("OKAY", Qt::CaseInsensitive)) {
      m_acknowledged = true;
      m_readDeadline.stop();
      m_process.kill();
    }
  }
  if (flush && !pending.isEmpty()) {
    const QString line = decodeToolOutput(pending);
    pending.clear();
    m_output += line;
    emit output(line);
    if (!line.trimmed().isEmpty()) emit nativeOutputLine(line, standardError);
  }
}
void OugaProcessRunner::finish(int c, bool normal) {
  if (m_done)
    return;
  captureOutput(false, true);
  captureOutput(true, true);
  m_done = true;
  m_watchdog.stop();
  m_readDeadline.stop();
  if (m_acknowledged && !m_timedOut) {
    c = 0;
    normal = true;
  }
  FastbootDiagnostics::CommandTrace trace;
  trace.source = QStringLiteral("ouga-runner");
  trace.arguments = m_process.arguments();
  trace.serial = trace.arguments.value(0) == "-s" ? trace.arguments.value(1) : QString();
  trace.pid = m_commandPid;
  trace.elapsedMs = m_commandClock.isValid() ? m_commandClock.elapsed() : 0;
  trace.exitCode = c;
  trace.reason = FastbootDiagnostics::failureName(
      FastbootDiagnostics::classify(m_output, m_timedOut, m_startFailed, c, normal));
  if (m_acknowledged && !m_timedOut) trace.reason = QStringLiteral("mode-change-acknowledged");
  trace.output = m_output;
  FastbootDiagnostics::record(trace);
  emit completed(c, normal, m_output);
}
QString OugaProcessRunner::formatToolsError(const QString &fastbootPath) {
  const QDir directory(QFileInfo(fastbootPath).absolutePath());
  for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"}) {
    const QFileInfo file(directory.filePath(name));
    if (!file.isFile() || !file.isReadable() || file.size() == 0)
      return "格式化依赖缺失/不可读：" + name;
  }
  return {};
}

QString OugaProcessRunner::bundledToolPath(const QString &resourceDirectory,
                                           const QString &key,
                                           const QString &fallback) {
  if (resourceDirectory.isEmpty())
    return fallback;
  QString relative;
  if (key == "7z")
    relative = "bin/7zip/7z.exe";
  else if (key == "lpmake")
    relative = "bin/lpmake/lpmake.exe";
  else if (key == "payload")
    relative = "payload-dumper-go.exe";
  else if (key == "fastboot" || key == "adb")
    // Share the root tools with all existing device/package operations.
    relative = key + ".exe";
  else
    return fallback;
  const QFileInfo file(QDir(resourceDirectory).filePath(relative));
  if (!file.isFile() || !file.isReadable() || file.size() == 0)
    return fallback;
  if (key == "7z") {
    // The bundled 7z.exe requires its matching format library beside it.
    const QFileInfo library(file.dir().filePath("7z.dll"));
    if (!library.isFile() || !library.isReadable() || library.size() == 0)
      return fallback;
  }
  return file.absoluteFilePath();
}

QString OugaProcessRunner::resolveToolPath(
    const QString &resourceDirectory, const QString &applicationDirectory,
    const QString &key, const QString &configured, const QString &fallback) {
  auto available = [](const QString &path) {
    const QFileInfo file(path.trimmed());
    return file.isAbsolute() && file.isFile() && file.isReadable() &&
                   file.size() > 0
               ? file.absoluteFilePath()
               : QString();
  };
  const QString selected = available(configured);
  if (!selected.isEmpty())
    return selected;

  QStringList roots;
  if (QFileInfo(resourceDirectory).isAbsolute())
    roots << resourceDirectory;
  if (QFileInfo(applicationDirectory).isAbsolute()) {
    const QDir application(applicationDirectory);
    roots << application.filePath("qiubai") << application.absolutePath()
          << QDir::cleanPath(application.absoluteFilePath("../qiubai"));
  }
  roots.removeDuplicates();
  for (const QString &root : roots) {
    const QString tool = bundledToolPath(root, key);
    if (!tool.isEmpty())
      return tool;
  }
  return available(fallback);
}
