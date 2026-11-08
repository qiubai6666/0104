#ifndef ROOTRESOURCECACHE_H
#define ROOTRESOURCECACHE_H

#include <QByteArray>
#include <QString>
#include <functional>
#include <memory>

namespace Root {
struct TaskState;
struct CacheSpec {
    QString name;
    QByteArray sha256;
    qint64 size = -1;
};
// The callback writes the original download bytes to its private staging path.
// Only hash-verified originals enter the cache; callers execute private copies.
QString cacheResource(const CacheSpec &spec, const QString &cacheDirectory,
                      const QString &destination, const std::shared_ptr<TaskState> &state,
                      const std::function<void(const QString &)> &fetch);
}
#endif
