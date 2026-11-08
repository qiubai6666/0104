#ifndef ROOTWORKER_H
#define ROOTWORKER_H
#include "rootplan.h"
#include <QMutex>
#include <QUrl>
#include <atomic>
#include <memory>

namespace Root {
struct TaskState {
    std::atomic_bool cancel{false};
    QMutex mutex;
    QStringList messages;
    QString status;
    int percent = 0;
    void report(int value, const QString &text);
};
struct PrepareOptions {
    QUrl source;
    Device device;
    Manager manager;
    QString directory, sevenZip, cacheDirectory;
    QUrl cloudApi = QUrl("http://62.234.117.45:5244");
};
struct Prepared {
    QString error, directory, partition, original, patched, apk;
    QByteArray originalHash, patchedHash, apkHash;
};
struct PatchTools { QString magiskboot, ksud, kptools; };
// Host-only work. Never opens USB channels or executes scripts from an APK.
Prepared prepare(const PrepareOptions &options, const std::shared_ptr<TaskState> &state);
// Extracts only the requested boot/init_boot image; failures throw QString.
void extractImage(const PrepareOptions &options, const QString &partition,
                  const QString &output, const std::shared_ptr<TaskState> &state);
QString patchImage(const PrepareOptions &options, const PatchTools &tools,
                   const QString &original, const QString &apkDirectory,
                   const QString &work, const std::shared_ptr<TaskState> &state);
}
#endif
