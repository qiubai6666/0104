#ifndef FASTBOOT_PROCESS_TRACE_H
#define FASTBOOT_PROCESS_TRACE_H

#include <QString>
#include <QStringList>
class QProcess;

namespace FastbootProcessTrace {
void begin(QProcess *process, const QString &source, const QString &serial,
           const QStringList &arguments);
void finish(QProcess *process, const QString &output, const QString &reason = QString());
bool isOpen(QProcess *process);
}

#endif
