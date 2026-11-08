#include "rootresourcecache.h"
#include "rootworker.h"
#include "openlistservice.h"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QThread>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
void require(bool condition, const QString &message) { if (!condition) throw message; }
void check(const std::shared_ptr<Root::TaskState> &state) {
    require(state && !state->cancel.load(), QStringLiteral("已取消"));
}
bool regularOrMissing(const QString &path)
{
    const QFileInfo info(path);
    if (info.isSymLink()) return false;
#ifdef Q_OS_WIN
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
    return !info.exists() || info.isFile();
}
bool matches(const QString &path, const Root::CacheSpec &spec,
             const std::shared_ptr<Root::TaskState> &state)
{
    if (!regularOrMissing(path)) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > 128ll * 1024 * 1024 ||
        (spec.size >= 0 && file.size() != spec.size)) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        check(state);
        const QByteArray bytes = file.read(256 * 1024);
        if (bytes.isEmpty() && file.error() != QFile::NoError) return false;
        hash.addData(bytes);
    }
    return hash.result().toHex() == spec.sha256;
}
void copyAtomic(const QString &source, const QString &destination,
                const std::shared_ptr<Root::TaskState> &state)
{
    require(OpenList::safeDirectory(QFileInfo(destination).absolutePath(), true) && regularOrMissing(destination),
            QStringLiteral("资源输出目录或文件包含链接"));
    QFile input(source);
    QSaveFile output(destination);
    output.setDirectWriteFallback(false);
    require(input.open(QIODevice::ReadOnly) && output.open(QIODevice::WriteOnly), QStringLiteral("无法复制已校验资源"));
    while (!input.atEnd()) {
        check(state);
        const QByteArray bytes = input.read(256 * 1024);
        require(input.error() == QFile::NoError && output.write(bytes) == bytes.size(), QStringLiteral("资源复制失败"));
    }
    check(state);
    require(regularOrMissing(destination) && output.commit(), QStringLiteral("无法保存已校验资源"));
}
}

QString Root::cacheResource(const CacheSpec &spec, const QString &cacheDirectory,
                            const QString &destination, const std::shared_ptr<TaskState> &state,
                            const std::function<void(const QString &)> &fetch)
{
    check(state);
    static const QRegularExpression hashFormat(QStringLiteral("^[0-9a-f]{64}$"));
    require(OpenList::safeComponent(spec.name) && hashFormat.match(QString::fromLatin1(spec.sha256)).hasMatch() &&
            (spec.size == -1 || (spec.size > 0 && spec.size <= 128ll * 1024 * 1024)), QStringLiteral("资源缓存描述无效"));
    require(!cacheDirectory.isEmpty() && OpenList::safeDirectory(cacheDirectory, true), QStringLiteral("工具缓存目录不可用或包含链接"));
    const QString cacheFile = QDir(cacheDirectory).filePath(QString::fromLatin1(spec.sha256));
    const QString lockFile = cacheFile + QStringLiteral(".lock");
    require(regularOrMissing(cacheFile) && regularOrMissing(lockFile), QStringLiteral("工具缓存文件包含链接"));
    require(QFileInfo(destination).absoluteFilePath() != QFileInfo(cacheFile).absoluteFilePath(), QStringLiteral("不可直接执行工具缓存原件"));
    QLockFile lock(lockFile);
    lock.setStaleLockTime(300000);
    QElapsedTimer elapsed; elapsed.start();
    while (!lock.tryLock(0)) {
        check(state);
        require(lock.error() == QLockFile::LockFailedError && elapsed.elapsed() < 30000,
                QStringLiteral("工具缓存正被使用或无法加锁"));
        QThread::msleep(100);
    }
    require(OpenList::safeDirectory(cacheDirectory, false) && regularOrMissing(cacheFile), QStringLiteral("工具缓存路径发生变化"));
    if (!matches(cacheFile, spec, state)) {
        if (QFileInfo::exists(cacheFile))
            require(QFile::remove(cacheFile), QStringLiteral("无法移除损坏的工具缓存"));
        QTemporaryFile staging(QDir(cacheDirectory).filePath(QStringLiteral(".download-XXXXXX")));
        require(staging.open(), QStringLiteral("无法创建工具缓存下载文件"));
        const QString temporary = staging.fileName();
        staging.close();
        fetch(temporary);
        check(state);
        require(OpenList::safeDirectory(cacheDirectory, false) && matches(temporary, spec, state), QStringLiteral("下载资源的 SHA-256 或实际大小不符"));
        copyAtomic(temporary, cacheFile, state);
    } else {
        QMutexLocker guard(&state->mutex);
        if (state->messages.size() < 200) state->messages << QStringLiteral("使用已校验缓存：%1").arg(spec.name);
    }
    check(state);
    require(matches(cacheFile, spec, state), QStringLiteral("工具缓存校验失败"));
    copyAtomic(cacheFile, destination, state);
    require(matches(destination, spec, state), QStringLiteral("工具副本校验失败"));
    return destination;
}
