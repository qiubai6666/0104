#include "imagecompare.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cstring>

namespace {

constexpr qint64 ChunkSize = 1024 * 1024;

bool isCancelled(const ImageCompare::Control *control)
{
    return control && control->cancel.load();
}

void reportProgress(ImageCompare::Control *control, qint64 done, qint64 total)
{
    if (!control) return;
    if (total <= 0) {
        control->progress.store(100);
        return;
    }
    const int percent = int(std::min<qint64>(99, done * 100 / total));
    control->progress.store(percent);
}

bool readExact(QFile &file, char *buffer, qint64 length)
{
    qint64 done = 0;
    while (done < length) {
        const qint64 count = file.read(buffer + done, length - done);
        if (count <= 0) return false;
        done += count;
    }
    return true;
}

ImageCompare::Result failure(const QString &message)
{
    ImageCompare::Result result;
    result.status = ImageCompare::Status::Error;
    result.error = message;
    return result;
}

ImageCompare::Result cancelledResult()
{
    ImageCompare::Result result;
    result.status = ImageCompare::Status::Cancelled;
    return result;
}

QString readFailure(const QString &label, const QString &path, const QFile &file)
{
    return QStringLiteral("读取%1失败：%2\n%3").arg(label, path, file.errorString());
}

}  // namespace

ImageCompare::Result ImageCompare::compare(const QString &pathA, const QString &pathB,
                                           Control *control)
{
    if (isCancelled(control)) return cancelledResult();

    const QFileInfo infoA(pathA);
    const QFileInfo infoB(pathB);
    if (!infoA.isFile()) {
        return failure(QStringLiteral("镜像 A 不存在或不是普通文件：%1").arg(pathA));
    }
    if (!infoB.isFile()) {
        return failure(QStringLiteral("镜像 B 不存在或不是普通文件：%1").arg(pathB));
    }

    QFile fileA(pathA);
    QFile fileB(pathB);
    if (!fileA.open(QIODevice::ReadOnly)) {
        return failure(QStringLiteral("无法打开镜像 A：%1\n%2").arg(pathA, fileA.errorString()));
    }
    if (!fileB.open(QIODevice::ReadOnly)) {
        return failure(QStringLiteral("无法打开镜像 B：%1\n%2").arg(pathB, fileB.errorString()));
    }

    Result result;
    result.sizeA = fileA.size();
    result.sizeB = fileB.size();
    if (result.sizeA < 0 || result.sizeB < 0) {
        return failure(QStringLiteral("无法获取镜像大小：%1 / %2").arg(pathA, pathB));
    }

    // 同一文件只读一次，避免无意义的双读和两次读取之间的不一致。
    const QString canonicalA = infoA.canonicalFilePath();
    const QString canonicalB = infoB.canonicalFilePath();
    if (!canonicalA.isEmpty() && canonicalA.compare(canonicalB, Qt::CaseInsensitive) == 0) {
        QCryptographicHash hasher(QCryptographicHash::Sha256);
        QByteArray buffer(int(ChunkSize), Qt::Uninitialized);
        qint64 offset = 0;
        while (offset < result.sizeA) {
            if (isCancelled(control)) return cancelledResult();
            const qint64 length = std::min(ChunkSize, result.sizeA - offset);
            if (!readExact(fileA, buffer.data(), length)) {
                return failure(readFailure(QStringLiteral("镜像 A"), pathA, fileA));
            }
            hasher.addData(QByteArrayView(buffer.constData(), length));
            offset += length;
            reportProgress(control, offset * 2, result.sizeA * 2);
        }
        const QString digest = QString::fromLatin1(hasher.result().toHex());
        if (fileA.size() != result.sizeA) {
            return failure(QStringLiteral("文件在对比过程中被修改，结果不可信，请重新对比。"));
        }
        result.sha256A = digest;
        result.sha256B = digest;
        result.status = Status::Identical;
        if (control) control->progress.store(100);
        return result;
    }

    const qint64 common = std::min(result.sizeA, result.sizeB);
    const qint64 total = result.sizeA + result.sizeB;
    QCryptographicHash hashA(QCryptographicHash::Sha256);
    QCryptographicHash hashB(QCryptographicHash::Sha256);
    QByteArray bufferA(int(ChunkSize), Qt::Uninitialized);
    QByteArray bufferB(int(ChunkSize), Qt::Uninitialized);

    qint64 offset = 0;
    qint64 processed = 0;
    while (offset < common) {
        if (isCancelled(control)) return cancelledResult();
        const qint64 length = std::min(ChunkSize, common - offset);
        if (!readExact(fileA, bufferA.data(), length)) {
            return failure(readFailure(QStringLiteral("镜像 A"), pathA, fileA));
        }
        if (!readExact(fileB, bufferB.data(), length)) {
            return failure(readFailure(QStringLiteral("镜像 B"), pathB, fileB));
        }
        hashA.addData(QByteArrayView(bufferA.constData(), length));
        hashB.addData(QByteArrayView(bufferB.constData(), length));
        if (result.firstDiffOffset < 0
            && std::memcmp(bufferA.constData(), bufferB.constData(), size_t(length)) != 0) {
            const char *left = bufferA.constData();
            const char *right = bufferB.constData();
            qint64 index = 0;
            while (index < length && left[index] == right[index]) ++index;
            result.firstDiffOffset = offset + index;
        }
        offset += length;
        processed += length * 2;
        reportProgress(control, processed, total);
    }

    // 长度不同：公共前缀相同则差异始于较短文件的结尾，剩余部分只补算哈希。
    if (result.sizeA != result.sizeB) {
        if (result.firstDiffOffset < 0) {
            result.firstDiffOffset = common;
            result.diffAtShorterEnd = true;
        }
        const bool aIsLonger = result.sizeA > result.sizeB;
        QFile &longerFile = aIsLonger ? fileA : fileB;
        QCryptographicHash &longerHash = aIsLonger ? hashA : hashB;
        const QString longerLabel = aIsLonger ? QStringLiteral("镜像 A") : QStringLiteral("镜像 B");
        const QString longerPath = aIsLonger ? pathA : pathB;
        qint64 remaining = std::max(result.sizeA, result.sizeB) - common;
        QByteArray buffer(int(ChunkSize), Qt::Uninitialized);
        while (remaining > 0) {
            if (isCancelled(control)) return cancelledResult();
            const qint64 length = std::min(ChunkSize, remaining);
            if (!readExact(longerFile, buffer.data(), length)) {
                return failure(readFailure(longerLabel, longerPath, longerFile));
            }
            longerHash.addData(QByteArrayView(buffer.constData(), length));
            remaining -= length;
            processed += length;
            reportProgress(control, processed, total);
        }
    }

    if (fileA.size() != result.sizeA || fileB.size() != result.sizeB) {
        return failure(QStringLiteral("文件在对比过程中被修改，结果不可信，请重新对比。"));
    }

    result.sha256A = QString::fromLatin1(hashA.result().toHex());
    result.sha256B = QString::fromLatin1(hashB.result().toHex());
    result.status = (result.sizeA != result.sizeB || result.firstDiffOffset >= 0)
        ? Status::Different : Status::Identical;
    if (control) control->progress.store(100);
    return result;
}
