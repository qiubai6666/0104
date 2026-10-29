#include "ougaziparchive.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSet>
#include <QThread>
#include <QtEndian>
#include <limits>
#include <zlib.h>

namespace {
quint16 le16(const QByteArray &b, qsizetype at) {
  return qFromLittleEndian<quint16>(
      reinterpret_cast<const uchar *>(b.constData() + at));
}
quint32 le32(const QByteArray &b, qsizetype at) {
  return qFromLittleEndian<quint32>(
      reinterpret_cast<const uchar *>(b.constData() + at));
}
quint64 le64(const QByteArray &b, qsizetype at) {
  return qFromLittleEndian<quint64>(
      reinterpret_cast<const uchar *>(b.constData() + at));
}
constexpr quint64 maxDirectoryBytes = 64ull * 1024 * 1024;
// One chunk per Range request; large enough to keep a multi-GB archive to a
// few hundred requests, small enough to keep memory flat while inflating.
constexpr quint64 streamChunk = 4ull * 1024 * 1024;
constexpr int inflateChunk = 1024 * 1024;

// The central directory is remote input: never let a name escape the output
// directory or hit a Windows device/stream path.
QString safeRelativeName(const OugaZipEntry &entry) {
  const QString name = entry.name;
  if (name.isEmpty() || name.startsWith('/') || name.contains(':'))
    return {};
  if (name.endsWith('/'))
    return {};
  const QStringList parts = name.split('/', Qt::SkipEmptyParts);
  if (parts.isEmpty())
    return {};
  static const QSet<QString> reserved = {
      "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5",
      "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5",
      "LPT6", "LPT7", "LPT8", "LPT9"};
  for (const QString &part : parts) {
    if (part == "." || part == "..")
      return {};
    // Windows strips these, so the written name would differ from the archive.
    if (part.endsWith('.') || part.endsWith(' '))
      return {};
    for (const QChar c : part)
      if (c.unicode() < 0x20)
        return {};
    if (reserved.contains(part.section('.', 0, 0).trimmed().toUpper()))
      return {};
  }
  return parts.join('/');
}
} // namespace

OugaZipArchive::List OugaZipArchive::list(const OugaRandomAccessReader &reader,
                                          QVector<OugaZipEntry> *entries,
                                          quint64 *cdOffset, QString *error) {
  entries->clear();
  if (cdOffset)
    *cdOffset = 0;
  bool readFailed = false;
  auto readAt = [&](quint64 position, quint64 length) {
    if (length > quint64(std::numeric_limits<qsizetype>::max())) {
      readFailed = true;
      return QByteArray();
    }
    QString readError;
    const QByteArray data = reader.read(position, length, &readError);
    if (data.size() != qsizetype(length)) {
      readFailed = true;
      if (error && !readError.isEmpty())
        *error = readError;
      return QByteArray();
    }
    return data;
  };
  const quint64 total = reader.size();
  const QByteArray prefix = readAt(0, qMin<quint64>(2, total));
  if (readFailed)
    return List::Other;
  if (prefix != "PK")
    return List::NotZip;
  if (total < 22)
    return List::Other;

  // End of central directory: 22 bytes plus a comment of at most 65535.
  const quint64 tailSize = qMin<quint64>(total, 22 + 65535);
  const QByteArray tail = readAt(total - tailSize, tailSize);
  if (readFailed)
    return List::Other;
  qsizetype eocd = -1;
  if (tail.size() >= 22) {
    for (qsizetype i = tail.size() - 22; i >= 0; --i) {
      if (le32(tail, i) == 0x06054b50 &&
          quint64(i) + 22 + le16(tail, i + 20) == tailSize) {
        eocd = i;
        break;
      }
    }
  }
  if (eocd < 0)
    return List::Other;

  if (le16(tail, eocd + 4) != 0 || le16(tail, eocd + 6) != 0 ||
      le16(tail, eocd + 8) != le16(tail, eocd + 10))
    return List::Other; // Multi-volume ZIP is not a contiguous Range source.
  quint64 count = le16(tail, eocd + 10), cdSize = le32(tail, eocd + 12),
          cdStart = le32(tail, eocd + 16);
  if (count == 0xffff || cdSize == 0xffffffff || cdStart == 0xffffffff) {
    if (eocd < 20 || le32(tail, eocd - 20) != 0x07064b50 ||
        le32(tail, eocd - 16) != 0 || le32(tail, eocd - 4) != 1)
      return List::Other;
    const quint64 record = le64(tail, eocd - 20 + 8);
    const quint64 locator = total - tailSize + quint64(eocd) - 20;
    if (record > locator || locator - record < 56)
      return List::Other;
    const QByteArray z = readAt(record, 56);
    if (readFailed || z.size() != 56 || le32(z, 0) != 0x06064b50 ||
        le64(z, 4) < 44 || le64(z, 4) > locator - record - 12 ||
        le32(z, 16) != 0 || le32(z, 20) != 0 ||
        le64(z, 24) != le64(z, 32))
      return List::Other;
    count = le64(z, 32);
    cdSize = le64(z, 40);
    cdStart = le64(z, 48);
  }
  const quint64 directoryEnd = total - tailSize + quint64(eocd);
  if (cdStart > directoryEnd || cdSize > directoryEnd - cdStart ||
      cdSize > maxDirectoryBytes || count > (cdSize / 46) + 1)
    return List::Other;
  const QByteArray cd = readAt(cdStart, cdSize);
  if (readFailed || quint64(cd.size()) != cdSize)
    return List::Other;

  qsizetype p = 0;
  for (quint64 n = 0; n < count; ++n) {
    if (cd.size() - p < 46 || le32(cd, p) != 0x02014b50)
      return List::Other;
    const quint16 nameLength = le16(cd, p + 28),
                  extraLength = le16(cd, p + 30),
                  commentLength = le16(cd, p + 32);
    const qsizetype next = p + 46 + nameLength + extraLength + commentLength;
    if (next < p || next > cd.size() || le16(cd, p + 34) != 0)
      return List::Other;
    OugaZipEntry entry;
    entry.nameBytes = cd.mid(p + 46, nameLength);
    entry.name = QString::fromUtf8(entry.nameBytes);
    entry.name.replace('\\', '/');
    entry.flags = le16(cd, p + 8);
    entry.method = le16(cd, p + 10);
    entry.crc32 = le32(cd, p + 16);
    entry.compressed = le32(cd, p + 20);
    entry.uncompressed = le32(cd, p + 24);
    entry.localHeader = le32(cd, p + 42);
    // ZIP64 extended information replaces only the saturated fields, in
    // central-directory order: uncompressed, compressed, local offset.
    qsizetype x = p + 46 + nameLength;
    const qsizetype extraEnd = x + extraLength;
    while (extraEnd - x >= 4) {
      const quint16 id = le16(cd, x), length = le16(cd, x + 2);
      if (x + 4 + length > extraEnd)
        return List::Other;
      if (id == 0x0001) {
        qsizetype v = x + 4;
        auto take = [&](quint64 *field) {
          if (*field != 0xffffffff)
            return true;
          if (v + 8 > x + 4 + length)
            return false;
          *field = le64(cd, v);
          v += 8;
          return true;
        };
        if (!take(&entry.uncompressed) || !take(&entry.compressed) ||
            !take(&entry.localHeader))
          return List::Other;
      }
      x += 4 + length;
    }
    if (!entry.name.endsWith('/'))
      entries->append(entry);
    p = next;
  }
  if (p != cd.size())
    return List::Other;
  if (cdOffset)
    *cdOffset = cdStart;
  return List::Ok;
}

bool OugaZipArchive::dataOffset(const OugaRandomAccessReader &reader,
                                const OugaZipEntry &entry, quint64 cdOffset,
                                quint64 *offset, QString *error) {
  if (!offset)
    return false;
  *offset = 0;
  if (entry.localHeader > cdOffset || cdOffset - entry.localHeader < 30)
    return false;
  QString readError;
  const QByteArray header = reader.read(entry.localHeader, 30, &readError);
  if (header.size() != 30) {
    if (error && !readError.isEmpty())
      *error = readError;
    return false;
  }
  if (le32(header, 0) != 0x04034b50 || le16(header, 6) != entry.flags ||
      le16(header, 8) != entry.method)
    return false;
  const quint64 nameLength = le16(header, 26),
                extraLength = le16(header, 28);
  if (nameLength + extraLength > cdOffset - entry.localHeader - 30)
    return false;
  const quint64 nameStart = entry.localHeader + 30;
  const QByteArray name = reader.read(nameStart, nameLength, &readError);
  if (name != entry.nameBytes) {
    if (error && !readError.isEmpty())
      *error = readError;
    return false;
  }
  const quint64 data = nameStart + nameLength + extraLength;
  if (data > cdOffset || entry.compressed > cdOffset - data)
    return false;
  *offset = data;
  return true;
}

QString OugaZipArchive::extract(
    const QSharedPointer<OugaRandomAccessReader> &reader,
    const QVector<OugaZipEntry> &entries, quint64 cdOffset,
    const QString &output, const std::atomic_bool &cancel,
    const Callbacks &callbacks) {
  if (reader.isNull())
    return "ZIP 读取器不可用";
  quint64 total = 0;
  for (const auto &entry : entries) {
    if (entry.uncompressed > std::numeric_limits<quint64>::max() - total)
      return "ZIP 条目总大小溢出";
    total += entry.uncompressed;
  }
  std::atomic<quint64> done{0};
  auto report = [&](quint64 bytes) {
    const quint64 value = done.fetch_add(bytes) + bytes;
    if (callbacks.progress)
      callbacks.progress(qMin(value, total), total);
  };
  if (callbacks.progress)
    callbacks.progress(0, total);
  QSet<QString> targets;
  for (const auto &entry : entries) {
    if (cancel)
      return "下载已取消；已完成的文件保留";
    const QString relative = safeRelativeName(entry);
    if (relative.isEmpty())
      return "ZIP 条目名不安全，拒绝写入：" + entry.name;
    if (targets.contains(relative))
      return "ZIP 中存在重复条目，拒绝覆盖：" + relative;
    targets.insert(relative);
    if (entry.flags & 0x0041)
      return "ZIP 条目已加密，无法下载：" + relative;
    const QString target = QDir(output).filePath(relative);
    const QString partial = target + ".partial";
    if (QFileInfo::exists(target) || QFileInfo::exists(partial))
      return "输出已存在，拒绝覆盖：" + relative;
    const QString parent = QFileInfo(target).absolutePath();
    if (!QDir().mkpath(parent))
      return "无法创建输出目录：" + parent;
    quint64 dataStart = 0;
    QString error;
    if (!dataOffset(*reader, entry, cdOffset, &dataStart, &error))
      return (error.isEmpty() ? "ZIP 条目头无效：" : error + "：") + relative;
    if (entry.method != 0 && entry.method != 8)
      return QString("ZIP 条目使用了不支持的压缩方式（method %1）：%2")
          .arg(entry.method)
          .arg(relative);
    if (entry.method == 0 && entry.compressed != entry.uncompressed)
      return "ZIP 条目大小信息无效：" + relative;

    if (callbacks.started)
      callbacks.started(relative);
    QFile out(partial);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
      return "无法创建输出文件：" + partial + "（" + out.errorString() + "）";
    bool ownsPartial = true;
    const auto cleanup = qScopeGuard([&] {
      if (ownsPartial) {
        out.close();
        QFile::remove(partial);
      }
    });
    uLong crc = crc32(0L, Z_NULL, 0);
    quint64 written = 0;
    auto write = [&](const char *bytes, qsizetype length) -> QString {
      if (length <= 0)
        return {};
      if (out.write(bytes, length) != length)
        return "ZIP 条目写入失败：" + partial + "（" + out.errorString() + "）";
      crc = crc32(crc, reinterpret_cast<const Bytef *>(bytes), uInt(length));
      written += quint64(length);
      report(quint64(length));
      if (callbacks.entryProgress)
        callbacks.entryProgress(relative, written, entry.uncompressed);
      return {};
    };

    if (entry.uncompressed == 0 && entry.compressed == 0) {
      // Empty entry (for example *.patch.dat): publish the empty file below.
    } else if (entry.method == 0) {
      quint64 copied = 0;
      while (copied < entry.uncompressed) {
        if (cancel)
          return "下载已取消；已完成的文件保留";
        const quint64 chunk =
            qMin(streamChunk, entry.uncompressed - copied);
        QString readError;
        const QByteArray chunkBytes =
            reader->read(dataStart + copied, chunk, &readError);
        if (chunkBytes.size() != qsizetype(chunk))
          return readError.isEmpty() ? "ZIP 条目读取失败：" + relative
                                     : readError + "：" + relative;
        const QString writeError =
            write(chunkBytes.constData(), chunkBytes.size());
        if (!writeError.isEmpty())
          return writeError;
        copied += chunk;
      }
    } else {
      z_stream stream{};
      if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        return "ZIP 条目解压器初始化失败：" + relative;
      const auto endStream = qScopeGuard([&] { inflateEnd(&stream); });
      quint64 consumed = 0;
      QByteArray input, outputBuffer(inflateChunk, Qt::Uninitialized);
      bool ended = false;
      int stalled = 0;
      while (!ended) {
        if (cancel)
          return "下载已取消；已完成的文件保留";
        if (stream.avail_in == 0 && consumed < entry.compressed) {
          const quint64 chunk =
              qMin<quint64>(inflateChunk, entry.compressed - consumed);
          QString readError;
          input = reader->read(dataStart + consumed, chunk, &readError);
          if (input.size() != qsizetype(chunk))
            return readError.isEmpty() ? "ZIP 条目读取失败：" + relative
                                       : readError + "：" + relative;
          consumed += chunk;
          stream.next_in = reinterpret_cast<Bytef *>(input.data());
          stream.avail_in = uInt(input.size());
        }
        if (stream.avail_in == 0)
          return "ZIP 条目压缩数据不完整：" + relative;
        stream.next_out =
            reinterpret_cast<Bytef *>(outputBuffer.data());
        stream.avail_out = uInt(outputBuffer.size());
        const uInt before = stream.avail_in;
        const int result = inflate(&stream, Z_NO_FLUSH);
        const qsizetype produced =
            outputBuffer.size() - qsizetype(stream.avail_out);
        if (produced > 0 || stream.avail_in < before)
          stalled = 0;
        else if (++stalled > 3)
          return "ZIP 条目解压停滞：" + relative;
        if (produced > 0) {
          if (written + quint64(produced) > entry.uncompressed)
            return "ZIP 条目解压后超出声明大小：" + relative;
          const QString writeError =
              write(outputBuffer.constData(), produced);
          if (!writeError.isEmpty())
            return writeError;
        }
        if (result == Z_STREAM_END) {
          ended = true;
        } else if (result == Z_BUF_ERROR) {
          // No progress with input left would loop forever; no input left
          // continues at the read above.
          if (stream.avail_in != 0 && produced == 0)
            return "ZIP 条目解压失败：" + relative;
        } else if (result != Z_OK) {
          return QString("ZIP 条目解压失败（zlib %1）：%2")
              .arg(result)
              .arg(relative);
        }
      }
      if (stream.avail_in != 0 || consumed != entry.compressed)
        return "ZIP 条目压缩数据尾部有多余内容：" + relative;
    }

    if (written != entry.uncompressed)
      return "ZIP 条目写出大小不符：" + relative;
    if (crc != uLong(entry.crc32))
      return "ZIP 条目 CRC-32 校验失败：" + relative;
    if (!out.flush()) {
      const QString reason = out.errorString();
      return "ZIP 条目写入失败：" + partial + "（" + reason + "）";
    }
    out.close();
    // A scanner that opened the fresh file can hold it for a moment.
    bool renamed = false;
    for (int attempt = 0; attempt < 5 && !renamed; ++attempt) {
      if (attempt)
        QThread::msleep(static_cast<unsigned long>(100 * attempt));
      renamed = QFile::rename(partial, target);
    }
    if (!renamed)
      return "ZIP 条目重命名失败：" + relative;
    ownsPartial = false;
    if (callbacks.finished)
      callbacks.finished(relative);
  }
  return {};
}
