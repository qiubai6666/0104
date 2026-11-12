#include "fixtures/process-test-support.h"
#include <QListWidget>
#include <QPointer>
#include <QHostAddress>
#include "deviceoperationlease.h"
#include "ougaziparchive.h"
#include "ougaflashplanner.h"
#include "ougaflashservice.h"
#include "ougaflashwindow.h"
#include "ougapayloadextractor.h"
#include "ougapreparation.h"
#include "resourceextractor.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QMutex>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTcpServer>
#include <QTcpSocket>
#include <QRegularExpression>
#include <QRadioButton>
#include <QUuid>
#include <QtEndian>
#include <QtTest>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <thread>
using namespace Ouga;
namespace {
QString testRoot, testResourceDirectory;
QByteArray read(const QString &p) {
  QFile f(p);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  return f.readAll();
}
bool put(const QString &p, const QByteArray &b) {
  QFile f(p);
  return f.open(QIODevice::WriteOnly) && f.write(b) == b.size();
}
class AuxiliaryFixture {
public:
  bool install(const QStringList &names) {
    const QString directory = QCoreApplication::applicationDirPath() + "/tmp";
    if (!QDir().mkpath(directory)) return false;
    for (const QString &name : names) {
      const QString file = directory + '/' + name + ".img";
      previous[file] = QFileInfo::exists(file) ? read(file) : QByteArray();
      const QByteArray reference = read(QFINDTESTDATA(qPrintable("../qiubai/tmp/" + name + ".img")));
      if (reference.isEmpty() || !put(file, reference)) return false;
    }
    return true;
  }
  ~AuxiliaryFixture() {
    for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
      if (it.value().isNull()) QFile::remove(it.key());
      else put(it.key(), it.value());
    }
  }
private:
  QMap<QString, QByteArray> previous;
};
void le16(QByteArray &b, int at, quint16 v) {
  qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
void le32(QByteArray &b, int at, quint32 v) {
  qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
void le64(QByteArray &b, int at, quint64 v) {
  qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
QByteArray sparse() {
  QByteArray b(28 + 12 + 512, 0);
  le32(b, 0, 0xed26ff3a);
  le16(b, 4, 1);
  le16(b, 8, 28);
  le16(b, 10, 12);
  le32(b, 12, 512);
  le32(b, 16, 1);
  le32(b, 20, 1);
  le16(b, 28, 0xcac1);
  le32(b, 32, 1);
  le32(b, 36, 524);
  return b;
}
QByteArray arb(quint32 value) {
  QByteArray b(232, 0);
  b.replace(0, 4,
            QByteArray("\x7f"
                       "ELF",
                       4));
  b[4] = 2;
  b[5] = 1;
  le64(b, 32, 64);
  le16(b, 54, 56);
  le16(b, 56, 1);
  le32(b, 64, 0);
  le64(b, 72, 128);
  le64(b, 96, 104);
  le32(b, 128, 1);
  le32(b, 140, 12);
  le32(b, 172, value);
  return b;
}
QByteArray vi(quint64 v) {
  QByteArray b;
  do {
    quint8 c = v & 127;
    v >>= 7;
    b += char(c | (v ? 128 : 0));
  } while (v);
  return b;
}
QByteArray pb(int n, const QByteArray &v) {
  return vi((n << 3) | 2) + vi(v.size()) + v;
}
// Manifest-only fixtures; extraction is performed by this test executable.
QByteArray payloadPartition(const QByteArray &name, int type,
                            bool oldMetadata = false,
                            const QByteArray &operationExtras = {}) {
  const QByteArray contents(512, 'p');
  const QByteArray info =
      vi(8) + vi(contents.size()) +
      pb(2, QCryptographicHash::hash(contents, QCryptographicHash::Sha256));
  QByteArray operation = type < 0 ? QByteArray() : vi(8) + vi(quint64(type));
  operation += operationExtras;
  QByteArray part = pb(1, name) + pb(7, info) + pb(8, operation);
  if (oldMetadata)
    part += pb(6, info);
  return pb(13, part);
}
QByteArray payloadCounterPartition(const QByteArray &name, int operations) {
  const QByteArray info = vi(8) + vi(512) +
      pb(2, QCryptographicHash::hash(QByteArray(512, 'p'), QCryptographicHash::Sha256));
  QByteArray part = pb(1, name) + pb(7, info);
  for (int n = 0; n < operations; ++n) part += pb(8, vi(8) + vi(0));
  return pb(13, part);
}
QByteArray payloadContainer(const QByteArray &manifest) {
  QByteArray h(24, 0);
  h.replace(0, 4, "CrAU");
  qToBigEndian<quint64>(2, reinterpret_cast<uchar *>(h.data() + 4));
  qToBigEndian<quint64>(manifest.size(),
                        reinterpret_cast<uchar *>(h.data() + 12));
  return h + manifest;
}
QByteArray payloadBytes(bool delta = false, quint64 minorVersion = 0,
                        bool oldMetadata = false) {
  return payloadContainer(payloadPartition("boot", delta ? 4 : 0,
                                           delta || oldMetadata) +
                          vi(12 << 3) + vi(minorVersion));
}
QByteArray mixedPayloadBytes() {
  return payloadContainer(payloadPartition("boot", 0) +
                          payloadPartition("system", 4, true) +
                          vi(12 << 3) + vi(9));
}
// Real, decodable full payload for the in-process extractor (block size 4096).
struct NativeOp {
  int type;
  quint64 start, blocks;
  QByteArray data;
};
QByteArray sha(const QByteArray &b) {
  return QCryptographicHash::hash(b, QCryptographicHash::Sha256);
}
// Encoders live in ougapayloadfixtures.cpp: codec headers declare a global
// read() that would shadow this file's ::read helper.
} // namespace
QByteArray xzBytes(const QByteArray &in);
QByteArray bzBytes(const QByteArray &in);
QByteArray zstdCompressedBytes();
QByteArray zstdBytes(const QByteArray &in, bool unknownSize = false,
                     bool rle = false);
namespace {
// image: expected partition contents; ops: data already encoded per type.
QByteArray nativePartition(const QByteArray &name, const QByteArray &image,
                           const QVector<NativeOp> &ops, QByteArray *blob) {
  QByteArray part = pb(1, name) + pb(7, vi(8) + vi(image.size()) + pb(2, sha(image)));
  for (const auto &op : ops) {
    QByteArray o = vi(8) + vi(quint64(op.type));
    if (!op.data.isEmpty())
      o += vi(2 << 3) + vi(quint64(blob->size())) + vi(3 << 3) +
           vi(quint64(op.data.size())) + pb(8, sha(op.data));
    o += pb(6, vi(8) + vi(op.start) + vi(16) + vi(op.blocks));
    *blob += op.data;
    part += pb(8, o);
  }
  return pb(13, part);
}
QByteArray nativeImage(int blocks, char seed) {
  QByteArray b(blocks * 4096, 0);
  for (int i = 0; i < b.size(); ++i)
    b[i] = char(seed + (i / 4096) * 7 + (i % 251));
  return b;
}
// boot: REPLACE + REPLACE_XZ + ZERO; vendor: REPLACE_BZ.
QByteArray nativePayloadBytes(QByteArray *boot, QByteArray *vendor) {
  *boot = nativeImage(4, 'a');
  boot->replace(3 * 4096, 4096, QByteArray(4096, 0));
  *vendor = nativeImage(2, 'v');
  QByteArray blob;
  QByteArray manifest = vi(3 << 3) + vi(4096);
  manifest += nativePartition(
      "boot", *boot,
      {{0, 0, 1, boot->left(4096)},
       {8, 1, 2, xzBytes(boot->mid(4096, 2 * 4096))},
       {6, 3, 1, {}}},
      &blob);
  manifest += nativePartition("vendor", *vendor, {{1, 0, 2, bzBytes(*vendor)}},
                              &blob);
  return payloadContainer(manifest) + blob;
}
// Real ZSTD compressed block + RAW/RLE + unknown-size, multi-block frames.
QByteArray nativeZstdPayloadBytes(QMap<QString, QByteArray> *expected) {
  QByteArray blob, manifest = vi(3 << 3) + vi(4096);
  (*expected)["boot"] = nativeImage(2, 'z');
  manifest += nativePartition("boot", expected->value("boot"),
      {{14, 0, 2, zstdCompressedBytes()}}, &blob);
  const QByteArray a = nativeImage(1, 'a'), b = nativeImage(1, 'b'),
                   c = nativeImage(1, 'c');
  (*expected)["vendor"] = a + b + c + QByteArray(4096, 0);
  manifest += nativePartition("vendor", expected->value("vendor"),
      {{8, 0, 1, xzBytes(a)}, {1, 1, 1, bzBytes(b)},
       {14, 2, 1, zstdBytes(c)}, {6, 3, 1, {}}}, &blob);
  (*expected)["system"] = nativeImage(40, 's');
  manifest += nativePartition("system", expected->value("system"),
      {{14, 0, 40, zstdBytes(expected->value("system"), true)}}, &blob);
  (*expected)["product"] = QByteArray(4 * 4096, 'r');
  manifest += nativePartition("product", expected->value("product"),
      {{14, 0, 4, zstdBytes(expected->value("product"), false, true)}}, &blob);
  return payloadContainer(manifest) + blob;
}
// Minimal single-entry ZIP; method 0 stores, 8 claims deflate.
QByteArray zipBytes(const QByteArray &name, const QByteArray &data,
                    quint16 method = 0, bool duplicate = false) {
  QByteArray out, cd;
  const int count = duplicate ? 2 : 1;
  for (int n = 0; n < count; ++n) {
    const QByteArray entry = n ? "IMAGES/" + name : name;
    QByteArray local(30, 0);
    le32(local, 0, 0x04034b50);
    le16(local, 8, method);
    le32(local, 18, quint32(data.size()));
    le32(local, 22, quint32(data.size()));
    le16(local, 26, quint16(entry.size()));
    QByteArray central(46, 0);
    le32(central, 0, 0x02014b50);
    le16(central, 10, method);
    le32(central, 20, quint32(data.size()));
    le32(central, 24, quint32(data.size()));
    le16(central, 28, quint16(entry.size()));
    le32(central, 42, quint32(out.size()));
    cd += central + entry;
    out += local + entry + data;
  }
  QByteArray end(22, 0);
  le32(end, 0, 0x06054b50);
  le16(end, 8, quint16(count));
  le16(end, 10, quint16(count));
  le32(end, 12, quint32(cd.size()));
  le32(end, 16, quint32(out.size()));
  return out + cd + end;
}
QByteArray zip64PayloadBytes(const QByteArray &payload) {
  const QByteArray name = "payload.bin";
  QByteArray local(30, 0), extra(20, 0);
  le32(local, 0, 0x04034b50); le16(local, 4, 45);
  le32(local, 18, 0xffffffff); le32(local, 22, 0xffffffff);
  le16(local, 26, name.size()); le16(local, 28, extra.size());
  le16(extra, 0, 1); le16(extra, 2, 16);
  le64(extra, 4, payload.size()); le64(extra, 12, payload.size());
  QByteArray data = local + name + extra + payload;
  QByteArray central(46, 0), ce(28, 0);
  le32(central, 0, 0x02014b50); le16(central, 6, 45);
  le32(central, 20, 0xffffffff); le32(central, 24, 0xffffffff);
  le16(central, 28, name.size()); le16(central, 30, ce.size());
  le32(central, 42, 0xffffffff);
  le16(ce, 0, 1); le16(ce, 2, 24);
  le64(ce, 4, payload.size()); le64(ce, 12, payload.size()); le64(ce, 20, 0);
  const QByteArray cd = central + name + ce;
  QByteArray record(56, 0), locator(20, 0), end(22, 0);
  le32(record, 0, 0x06064b50); le64(record, 4, 44);
  le64(record, 24, 1); le64(record, 32, 1);
  le64(record, 40, cd.size()); le64(record, 48, data.size());
  le32(locator, 0, 0x07064b50); le64(locator, 8, data.size() + cd.size());
  le32(locator, 16, 1);
  le32(end, 0, 0x06054b50); le16(end, 8, 0xffff); le16(end, 10, 0xffff);
  le32(end, 12, 0xffffffff); le32(end, 16, 0xffffffff);
  return data + cd + record + locator + end;
}
// Generic OTA ZIP fixtures. zlib.h cannot be included here: its unistd.h
// read() shadows this file's ::read helper. The DEFLATE payload below was
// produced once with raw deflate (level 9) over deflateFixtureData().
quint32 crcOf(const QByteArray &data) {
  quint32 crc = 0xffffffffu;
  for (const char ch : data) {
    crc ^= quint8(ch);
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
QByteArray deflateFixtureData() {
  QByteArray data(256 * 1024, 0);
  for (int i = 0; i < data.size(); ++i)
    data[i] = char(97 + ((i * 7 + i / 4096) % 13));
  return data;
}
QByteArray deflateFixturePayload() {
  return QByteArray::fromHex(
      "edd0b711c0300000a159e528a7fd5beff14749cb98cbb5dedbb3bfc7770e0000000"
      "000000028c200000000000000401f0600000000000000fa3000000000000000d08701"
      "000000000000803e0c00000000000000f46100000000000000a00f030000000000000"
      "07d1800000000000000e8c300000000000000401f0600000000000000fa3000000000"
      "000000d08701000000000000803e0c00000000000000f46100000000000000a00f030"
      "00000000000007d1800000000000000e8c300000000000000401f060000000000000"
      "0fa3000000000000000d08701000000000000803e0c00000000000000f46100000000"
      "000000a00f03000000000000007d1800000000000000e8c300000000000000401f060"
      "0000000000000fa3000000000000000d08701000000000000803e0c0000000000000"
      "0f46100000000000000a00f03000000000000007d1800000000000000e8c300000000"
      "000000401f0600000000000000fa3000000000000000d08701000000000000803e0c0"
      "0000000000000f46100000000000000a00f03000000000000007d1800000000000000"
      "e8c300000000000000401f0600000000000000fa3000000000000000d087010000000"
      "00000803e0c00000000000000f46100000000000000a00f03000000000000007d1800"
      "000000000000e8c300000000000000401f0600000000000000fa3000000000000000d"
      "08701000000000000803e0c00000000000000f46100000000000000a00f0300000000"
      "0000007d1800000000000000e8c300000000000000401f0600000000000000fa30000"
      "00000000000d08701000000000000803e0c00000000000000f46100000000000000a0"
      "0f03000000000000007dfc");
}
struct ZipFixtureEntry {
  QByteArray name;
  QByteArray data;    // Uncompressed bytes, used for the CRC.
  QByteArray stored;  // Bytes placed in the archive.
  quint16 method;
};
QByteArray zipFixture(const QVector<ZipFixtureEntry> &items) {
  QByteArray out, cd;
  for (const auto &item : items) {
    QByteArray local(30, 0);
    le32(local, 0, 0x04034b50);
    le16(local, 4, 20);
    le16(local, 6, 0x800);
    le16(local, 8, item.method);
    le32(local, 14, crcOf(item.data));
    le32(local, 18, quint32(item.stored.size()));
    le32(local, 22, quint32(item.data.size()));
    le16(local, 26, quint16(item.name.size()));
    QByteArray central(46, 0);
    le32(central, 0, 0x02014b50);
    le16(central, 4, 20);
    le16(central, 6, 20);
    le16(central, 8, 0x800);
    le16(central, 10, item.method);
    le32(central, 16, crcOf(item.data));
    le32(central, 20, quint32(item.stored.size()));
    le32(central, 24, quint32(item.data.size()));
    le16(central, 28, quint16(item.name.size()));
    le32(central, 42, quint32(out.size()));
    cd += central + item.name;
    out += local + item.name + item.stored;
  }
  QByteArray end(22, 0);
  le32(end, 0, 0x06054b50);
  le16(end, 8, quint16(items.size()));
  le16(end, 10, quint16(items.size()));
  le32(end, 12, quint32(cd.size()));
  le32(end, 16, quint32(out.size()));
  return out + cd + end;
}
// Local-only Range fixture: records exactly what extraction asked for. No
// production ROM service, adb or fastboot is involved in these tests.
class PayloadRangeServer : public QTcpServer {
public:
  QByteArray source;
  QString fault;
  quint64 bytesSent = 0;
  int requests = 0, missingRange = 0, missingIdentity = 0;
  QList<QPair<quint64, quint64>> ranges;
  PayloadRangeServer(const QByteArray &bytes, const QString &mode = {})
      : source(bytes), fault(mode) {
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (hasPendingConnections()) {
        QTcpSocket *socket = nextPendingConnection();
        auto input = std::make_shared<QByteArray>();
        auto handled = std::make_shared<bool>(false);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, input, handled] {
          *input += socket->readAll();
          if (*handled || !input->contains("\r\n\r\n"))
            return;
          *handled = true;
          ++requests;
          if (!QRegularExpression("(?:^|\\r\\n)Accept-Encoding:\\s*identity\\r\\n",
                  QRegularExpression::CaseInsensitiveOption)
                   .match(QString::fromLatin1(*input)).hasMatch())
            ++missingIdentity;
          const auto match = QRegularExpression("Range: bytes=([0-9]+)-([0-9]+)",
              QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(*input));
          if (!match.hasMatch()) { ++missingRange; socket->disconnectFromHost(); return; }
          quint64 begin = match.captured(1).toULongLong(),
                  end = match.captured(2).toULongLong();
          ranges.append({begin, end});
          if (begin > end || end >= quint64(source.size())) {
            socket->write("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Length: 0\r\n\r\n");
            socket->disconnectFromHost(); return;
          }
          const bool late = requests > 1;
          if (fault == "stall" && late)
            return;
          if (fault == "200" || (fault == "late200" && late)) {
            // Intentionally never send the large body. Client must reject
            // headers immediately, rather than wait for the advertised body.
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: 1000000000\r\n\r\n");
            return;
          }
          if (fault == "redirect") {
            socket->write("HTTP/1.1 302 Found\r\nLocation: /other\r\nContent-Length: 0\r\n\r\n");
            socket->disconnectFromHost(); return;
          }
          if (fault == "short")
            end = qMin(end, begin + 8191);
          if (fault == "segmentLimit")
            end = begin;
          if (fault == "aligned") {
            begin -= begin % 65536;
            end = qMin(quint64(source.size()) - 1, (end / 65536 + 1) * 65536 - 1);
          }
          if (fault == "overexpanded") {
            begin = 0;
            end = quint64(source.size()) - 1;
          }
          QByteArray body = source.mid(qsizetype(begin), qsizetype(end - begin + 1));
          const quint64 total = quint64(source.size()) + (fault == "total" && late ? 1 : 0);
          QByteArray header = "HTTP/1.1 206 Partial Content\r\nConnection: close\r\n";
          if (fault != "missing") {
            const QByteArray unit = fault == "syntax" ? "BYTES\t" : "bytes ";
            const QByteArray slash = fault == "syntax" ? " / " : "/";
            const QByteArray reportedTotal = fault == "unknownProbe" ||
                (fault == "unknown" && late) ? "*" : QByteArray::number(total);
            header += "Content-Range: " + unit +
                QByteArray::number(begin + (fault == "range" ? 1 : 0)) + "-" +
                QByteArray::number(end) + slash + reportedTotal + "\r\n";
          }
          // Metadata-only encoding must not trigger decompression or rejection.
          if (fault == "encoding" || fault == "encodingCorrupt" ||
              (fault == "lateEncoding" && late))
            header += "Content-Encoding: gzip\r\n";
          if (fault == "encodingDeflate" || (fault == "lateEncodingDeflate" && late))
            header += "Content-Encoding: deflate\r\n";
          if (fault == "encodingBrotli" || (fault == "lateEncodingBrotli" && late))
            header += "Content-Encoding: br\r\n";
          if (fault == "encodedBody" || (fault == "lateEncodedBody" && late) ||
              (fault == "lateEncodedBodySameLength" && late)) {
            header += "Content-Encoding: deflate\r\n";
            const qsizetype rawLength = body.size();
            // qCompress prefixes the real zlib stream with a Qt-only length.
            body = qCompress(body).mid(4);
            if (fault == "lateEncodedBodySameLength")
              // A matching length is not evidence that these are Payload bytes.
              body.resize(rawLength, '\0');
          }
          header += "ETag: " + QByteArray(fault == "etag" && late ? "\"v2\"" : "\"v1\"") + "\r\n";
          if (fault != "overlong")
            header += "Content-Length: " + QByteArray::number(body.size() + (fault == "length" ? 1 : 0)) + "\r\n";
          else
            body += 'X';
          if (fault == "truncated") body.chop(1);
          if (fault == "overexpanded") body.clear();
          bytesSent += quint64(body.size());
          socket->write(header + "\r\n" + body);
          socket->disconnectFromHost();
        });
      }
    });
    if (!listen(QHostAddress::LocalHost, 0))
      qFatal("Range test server cannot listen");
  }
  QUrl url() const {
    return QUrl(QString("http://127.0.0.1:%1/ota.zip?token=SECRET").arg(serverPort()));
  }
};
QByteArray superBytes() {
  QByteArray b(2 * 1024 * 1024, 0), g(52, 0);
  le32(g, 0, 0x616c4467);
  le32(g, 4, 52);
  le32(g, 40, 65536);
  le32(g, 44, 2);
  le32(g, 48, 4096);
  g.replace(8, 32, QCryptographicHash::hash(g, QCryptographicHash::Sha256));
  b.replace(4096, g.size(), g);
  b.replace(8192, g.size(), g);
  QByteArray tables(52 + 24 + 48 + 64, 0);
  tables.replace(0, 8, "system_a");
  le32(tables, 36, 1);
  le32(tables, 44, 1);
  le64(tables, 52, 8);
  le64(tables, 64, 2048);
  tables.replace(76, 7, "default");
  le64(tables, 116, 1048576);
  le64(tables, 124, 2048);
  le32(tables, 132, 1048576);
  le64(tables, 140, b.size());
  tables.replace(148, 5, "super");
  QByteArray h(128, 0);
  le32(h, 0, 0x414c5030);
  le16(h, 4, 10);
  le32(h, 8, 128);
  le32(h, 44, tables.size());
  h.replace(48, 32,
            QCryptographicHash::hash(tables, QCryptographicHash::Sha256));
  int offsets[] = {0, 52, 76, 124}, sizes[] = {52, 24, 48, 64};
  for (int i = 0; i < 4; ++i) {
    le32(h, 80 + i * 12, offsets[i]);
    le32(h, 84 + i * 12, 1);
    le32(h, 88 + i * 12, sizes[i]);
  }
  h.replace(12, 32, QCryptographicHash::hash(h, QCryptographicHash::Sha256));
  for (int i = 0; i < 4; ++i) {
    b.replace(12288 + i * 65536, h.size(), h);
    b.replace(12288 + i * 65536 + h.size(), tables.size(), tables);
  }
  return b;
}
Device fixtureDevice(Platform platform = Platform::Qualcomm,
                     const QString &slot = "a", bool userspace = true) {
  Device d;
  d.serial = "TEST-SERIAL";
  d.product = "test-product";
  d.slot = slot;
  d.platform = platform;
  d.userspace = userspace;
  d.modeKnown = d.unlockKnown = d.unlocked = true;
  QStringList names = {
      "boot",          "init_boot",
      "dtbo",          "vbmeta",
      "vendor_boot",   "vbmeta_system",
      "vbmeta_vendor", "modem",
      "recovery",      "system",
      "vendor",        "my_company",
      "my_preload",    platform == Platform::Qualcomm ? "xbl" : "lk"};
  for (const auto &n : names)
    for (const QString s : {"a", "b"}) {
      QString t = n + "_" + s;
      d.partitions.insert(t);
      d.sizes[t] = 1024 * 1024;
      if (logicalName(n))
        d.logical.insert(t);
    }
  for (const QString n :
       {"persist", "userdata", "metadata", "frp", "super", "system_a-cow"}) {
    d.partitions.insert(n);
    d.sizes[n] = n == "super" ? 64 * 1024 * 1024 : 1024 * 1024;
  }
  d.logical.insert("system_a-cow");
  return d;
}
Device cowCapacityDevice(Platform platform, const QString &slot) {
  Device d = fixtureDevice(platform, slot);
  // 10 MiB Super - 4 MiB reserve - 2 MiB retained vendor = 4 MiB available
  // after COW cleanup. Before cleanup the 1 MiB snapshot is still occupied.
  d.sizes["super"] = 10 * 1024 * 1024;
  for (const QString name : {"system", "my_company", "my_preload"})
    for (const QString suffix : {"a", "b"})
      d.sizes[name + "_" + suffix] = 512 * 1024;
  return d;
}
QString dump(const Device &d) {
  QString out = "(bootloader) serialno: " + d.serial +
                "\n(bootloader) product: " + d.product +
                "\n(bootloader) current-slot: " + d.slot +
                "\n(bootloader) is-userspace: " + (d.userspace ? "yes" : "no") +
                "\n";
  if (d.unlockKnown)
    out +=
        "(bootloader) unlocked: " + QString(d.unlocked ? "yes" : "no") + "\n";
  for (auto i = d.sizes.cbegin(); i != d.sizes.cend(); ++i)
    out += "(bootloader) partition-size:" + i.key() + ": 0x" +
           QString::number(i.value(), 16) + "\n";
  for (const auto &n : d.logical)
    out += "(bootloader) is-logical:" + n + ": yes\n";
  for (auto i = d.variables.cbegin(); i != d.variables.cend(); ++i)
    if (i.key().startsWith("has-slot:"))
      out += "(bootloader) " + i.key() + ": " + i.value() + "\n";
  return out + "Finished. Total time: 0.001s\n";
}
QStringList commands(const Plan &p) {
  QStringList out;
  for (const auto &s : p.steps) {
    if (s.kind == Step::CowCleanup) {
      // Plan display predicts the initial table only; service tests independently
      // verify the fresh getvar query, output order and dynamic additions.
      for (auto i = p.device.sizes.cbegin(); i != p.device.sizes.cend(); ++i)
        if (i.key().contains("cow", Qt::CaseInsensitive))
          out << "delete-logical-partition " + i.key();
    } else if (s.kind == Step::ClearData) {
      out << "erase userdata" << "erase metadata";
      const bool sale = p.options.mode == FlashMode::AfterSalesBootloader ||
                        p.options.mode == FlashMode::AfterSalesFastbootd;
      if (sale || p.device.platform == Platform::Qualcomm) {
        out << "-w";
        if (!p.options.miscImage.path.isEmpty()) out << "flash misc";
      }
    } else if (!s.arguments.isEmpty()) {
      out << s.arguments.mid(0, s.arguments[0] == "flash" ? 2 : -1).join(' ');
    }
  }
  return out;
}
class FakeRunner final : public OugaCommandRunner {
public:
  Device device = fixtureDevice();
  QStringList trace, boundTrace;
  QList<int> readTimeouts;
  QList<QPair<int, bool>> controlledPolicies;
  QString failAt, failOutput = "FAILED (remote: test failure)";
  int failCode = 1;
  bool normal = true, holdFlash = false, stuckMode = false, failOnce = false,
       disconnected = false, multipleDevices = true;
  std::function<void(const QStringList &)> after;
  std::function<void(Device &, int)> beforeProbe;
  std::function<QString(int)> deviceList;
  std::function<QString()> userspaceOutput;
  std::function<QString()> allOutput;
  std::function<QString()> unlockedOutput, oemOutput;
  std::function<QString(int)> slotOutput;
  std::function<QString()> hasSlotOutput;
  int slotQueries = 0, slotExitCode = 0;
  bool slotNormal = true, holdSlot = false;
  int deviceLists = 0;
  int probes = 0, outputStyle = 0;
  bool markedOutput = false;
  bool active = false;
  void runWithPolicy(const QString &program, const QStringList &args, int timeoutMs, bool acceptOkay) override {
    controlledPolicies << qMakePair(timeoutMs, acceptOkay);
    run(program, args, timeoutMs);
  }
  void run(const QString &, const QStringList &args, int readTimeoutMs) override {
    Q_ASSERT(!active);
    active = true;
    QStringList a = args.value(0) == "-s" ? args.mid(2) : args;
    trace << a.join(' ');
    boundTrace << args.join(' ');
    readTimeouts << readTimeoutMs;
    if (args.value(0) == "-s" && args.value(1) != device.serial) {
      complete(-1, false, "ERROR: wrong device");
      return;
    }
    if (holdFlash && a.value(0) == "flash")
      return;
    if (holdSlot && a == QStringList{"getvar", "current-slot"}) return;
    QTimer::singleShot(0, this, [this, a] {
      QString line = a.join(' ');
      if (!failAt.isEmpty() && line.startsWith(failAt)) {
        if (failOnce) failAt.clear();
        complete(failCode, normal, failOutput);
        return;
      }
      if (a.value(0) == "getvar") {
        ++probes;
        if (beforeProbe)
          beforeProbe(device, probes);
        if (a.value(1) == "current-slot") {
          ++slotQueries;
          if (slotOutput) {
            const QString result = slotOutput(slotQueries);
            complete(slotExitCode, slotNormal, result);
            return;
          }
        }
        if (a.value(1) == "has-slot:boot" && hasSlotOutput) {
          complete(0, true, hasSlotOutput());
          return;
        }
        if (a.value(1) == "is-userspace" && userspaceOutput) {
          complete(0, true, userspaceOutput());
          return;
        }
        if (a.value(1) == "all" && allOutput) {
          complete(0, true, allOutput());
          return;
        }
        if (a.value(1) == "unlocked" && unlockedOutput) {
          complete(0, true, unlockedOutput());
          return;
        }
        complete(disconnected ? 1 : 0, true,
                 disconnected ? "FAILED transport disconnected" : dump(device));
        return;
      }
      if (a.value(0) == "devices") {
        ++deviceLists;
        complete(0, true,
                 deviceList ? deviceList(deviceLists) :
                 (disconnected ? QString() : device.serial + "\tfastboot\n") +
                     (multipleDevices ? "SECOND\tfastboot\n" : ""));
        return;
      }
      if (a == QStringList{"oem", "device-info"} && oemOutput) {
        complete(0, true, oemOutput());
        return;
      }
      if (a.value(0) == "reboot" && !stuckMode)
        device.userspace = a.value(1) == "fastboot";
      if (a.value(0) == "set_active")
        device.slot = a.value(1);
      if (a.value(0) == "delete-logical-partition") {
        device.partitions.remove(a.value(1));
        device.sizes.remove(a.value(1));
        device.logical.remove(a.value(1));
      }
      if (a.value(0) == "create-logical-partition") {
        device.partitions.insert(a.value(1));
        device.logical.insert(a.value(1));
        device.sizes[a.value(1)] = a.value(2).toULongLong();
      }
      if (after)
        after(a);
      complete(0, true, "OKAY\nFinished. Total time: 0.001s");
    });
  }
  void complete(int c, bool n, const QString &out) {
    active = false;
    const QString prefix = "OUTPUT-ONE\nOUTPUT-TWO\n";
    const QString text = markedOutput ? prefix + out + "\nOUTPUT-TAIL\n" : out;
    if (outputStyle == 1)
      emit output(text);
    else if (outputStyle == 2) {
      emit output("OUTPUT-ONE\n");
      emit output("OUTPUT-TWO\n");
    }
    emit completed(c, n, text);
  }
  bool running() const override { return active; }
};
} // namespace
QString ResourceExtractor::getResourcePath() {
  return testResourceDirectory;
}
QString ResourceExtractor::getAdbPath() {
  return getResourcePath() + "/adb.exe";
}
QString ResourceExtractor::getFastbootPath() {
  return getResourcePath() + "/fastboot.exe";
}
QString ResourceExtractor::getNeilImagePath() { return {}; }
class OugaTests : public QObject {
  Q_OBJECT
  QString dir;
  Partition image(const QString &name,
                  const QByteArray &bytes = QByteArray(512, 'p')) {
    QString f = dir + "/" + name + ".img";
    put(f, bytes);
    Partition p;
    QString e;
    if (!OugaPackage::inspect(name, f, &p, &e))
      qFatal("Fixture error: %s", qPrintable(e));
    return p;
  }
  Partition miscImage() {
    Partition p;
    p.name = "misc";
    p.path = dir + "/misc.img";
    const QByteArray bytes(512, 'm');
    if (!put(p.path, bytes)) qFatal("Unable to create misc fixture");
    p.bytes = p.expandedBytes = bytes.size();
    p.sha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    return p;
  }
  QVector<Partition> images() {
    QVector<Partition> ps;
    for (const QString n :
         {"boot", "system", "my_company", "my_preload", "modem", "persist"})
      ps << image(n);
    return ps;
  }
  QVector<Partition> cowCapacityImages() {
    return {image("system", QByteArray(2 * 1024 * 1024, 's')),
            image("my_company", QByteArray(1024 * 1024, 'c')),
            image("my_preload", QByteArray(1024 * 1024, 'p')),
            image("boot")};
  }
  Options options(FlashMode mode = FlashMode::Normal,
                  Platform platform = Platform::Qualcomm) {
    Options o;
    o.mode = mode;
    o.packagePlatform = platform;
    o.clearData = false;
    o.autoReboot = false;
    return o;
  }
  Device standardFbdDevice(Platform platform, const QString &slot,
                           int modemLayout) {
    // 0: no selected modem; 1: physical A/B modem; 2: slotless modem.
    Device device = fixtureDevice(platform, slot);
    for (const QString suffix : {"a", "b"}) {
      device.partitions.insert("modem_backup_" + suffix);
      device.sizes["modem_backup_" + suffix] = 1024 * 1024;
      if (modemLayout != 1) {
        device.partitions.remove("modem_" + suffix);
        device.sizes.remove("modem_" + suffix);
      }
    }
    if (modemLayout == 2) {
      device.partitions.insert("modem");
      device.sizes["modem"] = 1024 * 1024;
    }
    return device;
  }
  QVector<Partition> standardFbdImages(const QString &slot, int modemLayout) {
    // Sale FBD uses literal table names; full-package suffixes have separate routing tests.
    Q_UNUSED(slot);
    QVector<Partition> ps = {image("system", QByteArray(128, 's')),
                             image("modem_backup", QByteArray(96, 'r')),
                             image("boot", QByteArray(64, 'b')),
                             image("persist", QByteArray(32, 'p'))};
    if (modemLayout)
      ps << image("modem", QByteArray(48, 'm'));
    return ps;
  }
  QStringList standardFbdCommands(FlashMode mode, Platform platform,
                                  const QString &slot, int modemLayout,
                                  bool clearData, bool autoReboot) {
    // oujiaflash.cs: full packages resolve slotless targets; sale FBD only
    // matches suffixed ordinary partitions and defers every modem-like image.
    const bool sale = mode == FlashMode::AfterSalesFastbootd;
    const bool deferred = modemLayout && platform == Platform::Qualcomm && modemLayout == 1;
    QStringList expected = {"delete-logical-partition system_a-cow"};
    if (sale) {
      expected << "flash boot_" + slot << "flash system_" + slot << "reboot bootloader";
      // modem_backup occurs first in the selected list, before modem.
      expected << "flash modem_a" << "flash modem_b";
      if (modemLayout) expected << "flash modem_a" << "flash modem_b";
      if (clearData || autoReboot) expected << "reboot fastboot";
    } else {
      expected << "flash persist";
      if (modemLayout && !deferred)
        expected << (modemLayout == 2 ? "flash modem" : "flash modem_" + slot);
      expected << "flash boot_" + slot << "flash modem_backup_" + slot
               << "flash system_" + slot;
      if (deferred)
        expected << "reboot bootloader" << "flash modem_a" << "flash modem_b"
                 << "reboot fastboot";
    }
    if (mode == FlashMode::Normal)
      expected << "erase frp";
    if (clearData) {
      expected << "erase userdata" << "erase metadata";
      if (platform == Platform::Qualcomm || mode == FlashMode::AfterSalesFastbootd)
        expected << "-w";
      if (mode == FlashMode::AfterSalesFastbootd)
        expected << "erase frp";
    }
    if (autoReboot)
      expected << "reboot";
    return expected;
  }
  void configure(OugaFlashService &s) {
    OugaFlashService::Timing t;
    t.pollMs = 1;
    // Leave room for Windows scheduler jitter while keeping waits injected.
    t.modeTimeoutMs = 1500;
    t.stableWindowMs = 1000;
    t.waitScale = 0;
    t.readTimeoutMs = 10;
    s.setTiming(t);
    s.configure(dir + "/fake-fastboot.exe", dir + "/logs");
  }
private slots:
  void widgetRescueSelectionLifetime_data() {
    QTest::addColumn<QString>("action");
    QTest::addColumn<QString>("stage");
    for (const auto &stage : {"model", "version", "save"}) {
      QTest::newRow(qPrintable(QStringLiteral("destroy-") + stage))
          << QStringLiteral("destroy") << QString::fromLatin1(stage);
      QTest::newRow(qPrintable(QStringLiteral("stop-restart-") + stage))
          << QStringLiteral("restart") << QString::fromLatin1(stage);
    }
  }

  void widgetRescueSelectionLifetime() {
    QFETCH(QString, action);
    QFETCH(QString, stage);
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QStringList requests;
    connect(&server, &QTcpServer::newConnection, this, [&] {
      while (server.hasPendingConnections()) {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
          QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
          socket->setProperty("buffer", buffer);
          if (!buffer.contains("\r\n\r\n") || socket->property("handled").toBool()) return;
          socket->setProperty("handled", true);
          const QString target = QString::fromLatin1(buffer.split(' ').value(1));
          requests << target;
          const QByteArray body = target.startsWith("/versions")
              ? QByteArrayLiteral("{\"items\":[\"v1\"]}")
              : QByteArrayLiteral("{\"links\":[\"https://example.invalid/rom.zip\"]}");
          socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
          socket->disconnectFromHost();
        });
      }
    });
    QSettings().setValue("Ouga/rom", "http://127.0.0.1:" + QString::number(server.serverPort()));
    FakeRunner runner;
    QPointer<OugaFlashWindow> window = new OugaFlashWindow(nullptr, &runner, dir + "/logs");
    const auto cleanup = qScopeGuard([&] { delete window; });
    window->show();
    window->findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->click();
    window->findChild<QCheckBox *>("AfterSalesAutoBrickRecoveryModeToggle")->setChecked(true);
    bool acted = false, replacementPrompt = false;
    QTimer answer;
    connect(&answer, &QTimer::timeout, this, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      const QString current = dialog->windowTitle().contains("设备机型") ? "model"
          : dialog->windowTitle().contains("售后包版本") ? "version" : "save";
      if (acted) {
        replacementPrompt |= current == "model";
        dialog->reject();
        return;
      }
      if (current != stage) {
        if (auto *list = dialog->findChild<QListWidget *>()) list->setCurrentRow(0);
        dialog->accept();
        return;
      }
      acted = true;
      if (action == "destroy") {
        delete window;
        return;
      }
      window->findChild<QPushButton *>("OugaFlashStopPanel")->click();
      // Completing the old modal after stopping must not continue its task.
      if (auto *list = dialog->findChild<QListWidget *>()) list->setCurrentRow(0);
      dialog->accept();
      QTimer::singleShot(0, this, [&] {
        if (window) window->findChild<QPushButton *>("AfterSalesStartFlashButton")->click();
      });
    });
    answer.start(5);
    window->findChild<QPushButton *>("AfterSalesStartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(acted, 5000);
    if (action == "destroy") QVERIFY(!window);
    else {
      QTRY_VERIFY_WITH_TIMEOUT(replacementPrompt, 5000);
      QTRY_VERIFY_WITH_TIMEOUT(!window->isBusy(), 5000);
    }
    answer.stop();
    const int expected = stage == "model" ? 0 : stage == "version" ? 1 : 2;
    QCOMPARE(requests.size(), expected);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void decorativeTimersFollowVisibility() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto marquee = window.findChild<QTimer *>("ougaMarqueeTimer");
    auto overlayTimer = window.findChild<QTimer *>("ougaOverlayTimer");
    auto overlay = window.findChild<QWidget *>("OugaFlashOverlay");
    QVERIFY(marquee && overlayTimer && overlay);
    QVERIFY(!marquee->isActive());
    QVERIFY(!overlayTimer->isActive());
    QSignalSpy marqueeTicks(marquee, &QTimer::timeout);
    QSignalSpy overlayTicks(overlayTimer, &QTimer::timeout);
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    for (int i = 0; i < 3; ++i) {
      window.show();
      QVERIFY(marquee->isActive());
      overlay->show();
      QVERIFY(overlayTimer->isActive());
      window.hide();
      QVERIFY(!marquee->isActive());
      QVERIFY(!overlayTimer->isActive());
    }
    marqueeTicks.clear();
    overlayTicks.clear();
    QTest::qWait(100);
    QCOMPARE(marqueeTicks.count(), 0);
    QCOMPARE(overlayTicks.count(), 0);
    QVERIFY(runner.trace.isEmpty());
  }
  void referenceFullSlotResolution_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("normalMode");
    for (const QString scenario : {"a", "b", "underscores", "non-ab-no", "non-ab-false", "non-ab-zero",
                                   "unknown-ab", "unknown-support", "unknown-timeout", "changed", "no-return", "timeout", "exception", "stop"})
      for (bool normalMode : {false, true})
        QTest::newRow(qPrintable(scenario + (normalMode ? "-normal" : "-single"))) << scenario << normalMode;
  }
  void referenceFullSlotResolution() {
    QFETCH(QString, scenario); QFETCH(bool, normalMode);
    FakeRunner runner;
    runner.slotOutput = [&](int query) {
      if (scenario == "unknown-timeout") return QString("current-slot: b\nERROR: read-only query timed out");
      if (scenario.startsWith("non-ab") || scenario.startsWith("unknown")) return QString("no slot variable");
      if (query == 2) {
        if (scenario == "changed") return QString("(bootloader) current-slot: b");
        if (scenario == "no-return") return QString("OKAY");
        if (scenario == "timeout") return QString("ERROR: read-only query timed out");
        if (scenario == "exception") { runner.slotNormal = false; runner.slotExitCode = -1; return QString("cannot start process"); }
      }
      return QString("(bootloader) current-slot: ") +
          (scenario == "b" ? "b" : scenario == "underscores" ? "__B" : "a");
    };
    runner.hasSlotOutput = [&] {
      return QString("has-slot:boot: ") + (scenario.startsWith("non-ab-") ?
                                               (scenario == "non-ab-zero" ? "0" : scenario.mid(7))
                                               : scenario == "unknown-ab" ? "yes" : "unknown");
    };
    runner.holdSlot = scenario == "stop";
    OugaFlashService service(&runner); configure(service);
    service.beginFlashSession(normalMode ? FlashMode::Normal : FlashMode::Force, dir);
    QSignalSpy done(&service, &OugaFlashService::finished), ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy logs(&service, &OugaFlashService::log);
    service.resolveFullSlot(runner.device, normalMode);
    if (scenario == "stop") {
      QVERIFY(runner.running());
      service.requestStop();
      runner.complete(0, true, "current-slot: a");
    }
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    const bool success = !scenario.startsWith("non-ab") && !scenario.startsWith("unknown") && scenario != "stop";
    QCOMPARE(done[0][0].toBool(), success);
    QCOMPARE(ready.count(), int(success));
    const bool unsupported = scenario.startsWith("non-ab") || scenario.startsWith("unknown");
    const QStringList expected = unsupported ? QStringList{"getvar current-slot", "getvar has-slot:boot"}
        : normalMode && scenario != "stop" ? QStringList{"getvar current-slot", "getvar current-slot"}
                                           : QStringList{"getvar current-slot"};
    QCOMPARE(runner.trace, expected);
    QList<int> expectedTimeouts;
    if (expected.size() == 1) expectedTimeouts = {15000};
    else if (unsupported) expectedTimeouts = {15000, 15000};
    else expectedTimeouts = {15000, 10000};
    QCOMPARE(runner.readTimeouts, expectedTimeouts);
    if (success) {
      const QString expectedSlot = scenario == "b" || scenario == "underscores" ||
          (normalMode && scenario == "changed") ? "b" : "a";
      QCOMPARE(qvariant_cast<Device>(ready[0][0]).slot, expectedSlot);
    }
    QString text;
    for (const auto &line : logs) text += line[0].toString() + '\n';
    if (unsupported) QVERIFY(text.contains(scenario.startsWith("non-ab")
        ? "当前全量包线刷流程仅支持A/B槽设备，已安全终止任务."
        : "无法可靠读取设备当前启动槽位，已安全终止任务."));
    if (normalMode && scenario == "no-return") QVERIFY(text.contains("本次槽位查询无返回，继续使用任务已确认槽位."));
    if (normalMode && scenario == "timeout") QVERIFY(text.contains("获取槽位信息超时，继续使用任务已确认槽位."));
    if (normalMode && scenario == "exception") QVERIFY(text.contains("槽位查询异常，继续使用任务已确认槽位."));
    service.completeFlashSession(scenario == "stop", false);
    DeviceOperationLease::release(&service);
    service.saveFlashSession(text);
    const auto files = QDir(dir + "/logs").entryList({"*.txt"}, QDir::Files);
    QCOMPARE(files.size(), 1);
    const QString content = QString::fromUtf8(read(dir + "/logs/" + files.first()));
    QVERIFY(!content.contains("[FASTBOOT CMD] getvar current-slot"));
    QVERIFY(!content.contains("[FASTBOOT CMD] -s TEST-SERIAL getvar current-slot"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceWidgetSlotRefresh_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<int>("mode");
    for (FlashMode mode : {FlashMode::Normal, FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
      for (const QString scenario : {"changed", "fallback", "non-ab", "unknown", "incompatible"})
        QTest::newRow(qPrintable(QString::number(int(mode)) + '-' + scenario)) << scenario << int(mode);
  }
  void referenceWidgetSlotRefresh() {
    QFETCH(QString, scenario);
    QFETCH(int, mode);
    AuxiliaryFixture auxiliary;
    QVERIFY(auxiliary.install({"my_company", "my_preload"}));
    FakeRunner runner;
    runner.multipleDevices = false;
    runner.slotOutput = [&](int query) {
      if (query == 1) return QString("current-slot: a");
      if (scenario == "non-ab" || scenario == "unknown") return QString("no slot");
      if (scenario == "fallback" && query == 3) return QString("no slot");
      return QString("current-slot: b");
    };
    runner.hasSlotOutput = [&] { return scenario == "non-ab" ? QString("has-slot:boot: no") : QString("has-slot:boot: yes"); };
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    if (scenario == "incompatible") QVERIFY(put(dir + "/missing_physical.img", QByteArray(512, 'm')));
    const QString tool = dir + "/fake-fastboot.exe";
    QVERIFY(put(tool, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", tool);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show(); configure(*window.findChild<OugaFlashService *>());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    if (FlashMode(mode) == FlashMode::BothSlots) window.findChild<QCheckBox *>("FlashABCheckBox")->setChecked(true);
    if (FlashMode(mode) == FlashMode::Force) window.findChild<QCheckBox *>("FixSuperCheckBox")->setChecked(true);
    if (FlashMode(mode) == FlashMode::OnlyFastbootd) window.findChild<QCheckBox *>("PureFBDCheckBox")->setChecked(true);
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        QCOMPARE(dialog->objectName(), QString("OugaTargetSlotDialog"));
        dialog->accept();
      }
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 5000);
    answer.stop();
    const bool writes = scenario == "changed" || scenario == "fallback";
    const bool normalMode = FlashMode(mode) == FlashMode::Normal;
    QCOMPARE(runner.trace.filter("flash boot_b ").size(), int(writes && (normalMode || FlashMode(mode) == FlashMode::BothSlots)));
    QCOMPARE(runner.trace.filter("flash boot_a ").size(), int(writes && !normalMode));
    QCOMPARE(runner.slotQueries, scenario == "incompatible" ? 1 : writes && normalMode ? 3 : 2);
    const int table = runner.trace.indexOf("getvar all");
    QVERIFY(table >= 0);
    if (scenario != "incompatible") QVERIFY(runner.trace.indexOf("getvar current-slot", table) > table);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY(log.contains(scenario == "incompatible" ? "分区表效验失败，" : "分区表效验通过，"));
    if (scenario == "fallback" && normalMode) QVERIFY(log.contains("本次槽位查询无返回，继续使用任务已确认槽位."));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void referenceSaleSlotRefresh_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<QString>("scenario");
    for (FlashMode mode : {FlashMode::AfterSalesBootloader, FlashMode::AfterSalesFastbootd})
      for (const QString scenario : {"changed", "missing", "timeout", "exception", "stop"})
        QTest::newRow(qPrintable(QString::number(int(mode)) + '-' + scenario)) << int(mode) << scenario;
  }
  void referenceSaleSlotRefresh() {
    QFETCH(int, mode); QFETCH(QString, scenario);
    FakeRunner runner;
    runner.device.partitions.insert("abl_b");
    runner.device.sizes["abl_b"] = 4096;
    runner.device.slot = "a";
    runner.device.userspace = FlashMode(mode) == FlashMode::AfterSalesFastbootd;
    runner.slotOutput = [&](int) {
      if (scenario == "timeout") return QString("ERROR: read-only query timed out");
      if (scenario == "exception") { runner.slotNormal = false; runner.slotExitCode = -1; return QString("cannot start process"); }
      return scenario == "changed" ? QString("current-slot: __B") : QString("no slot");
    };
    auto opts = options(FlashMode(mode));
    opts.afterSuper = FlashMode(mode) == FlashMode::AfterSalesBootloader;
    opts.clearData = opts.autoReboot = false;
    const QVector<Partition> images = {image("abl"), image("xbl")};
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(images, runner.device, opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished), logs(&service, &OugaFlashService::log);
    runner.holdSlot = scenario == "stop";
    service.execute(plan);
    if (scenario == "stop") {
      QTRY_VERIFY_WITH_TIMEOUT(runner.running() && runner.trace.last() == "getvar current-slot", 2000);
      service.requestStop(); runner.complete(0, true, "current-slot: b");
    }
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), scenario != "stop");
    QCOMPARE(runner.trace.count("getvar current-slot"), 1);
    const int query = runner.trace.indexOf("getvar current-slot");
    QCOMPARE(runner.readTimeouts[query], 10000);
    if (scenario != "stop") {
      QVERIFY(runner.trace.indexOf("getvar all") > query);
      if (FlashMode(mode) == FlashMode::AfterSalesBootloader)
        QVERIFY(runner.trace.indexOf("reboot fastboot") < query);
    }
    const int writes = scenario == "changed" ? (FlashMode(mode) == FlashMode::AfterSalesBootloader ? 2 : 1) : 0;
    QCOMPARE(runner.trace.filter("flash abl_").size(), writes);
    QString text;
    for (const auto &line : logs) text += line[0].toString() + '\n';
    QVERIFY(text.contains("正在获取设备槽位信息..."));
    if (scenario == "changed") QVERIFY(text.contains("设备当前启动槽位：B槽"));
    else if (scenario != "stop") QVERIFY(text.contains("无法获取设备槽位，默认使用槽位a"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceSparseTransfer() {
    FakeRunner runner;
    runner.holdFlash = true;
    OugaFlashService service(&runner); configure(service);
    Plan plan; QString error;
    auto boot = image("boot", QByteArray(1024, 'b'));
    boot.sha256.clear();
    QVERIFY2(OugaFlashPlanner::build({boot}, runner.device, options(), &plan, &error), qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::transferProgress);
    service.execute(plan);
    QTRY_VERIFY(runner.trace.join('\n').contains("flash boot_a"));
    const int start = progress.size();
    emit runner.output("Send");
    emit runner.output("ing sparse 'boot_a' 1/2 (512 B)\rboot_a: 128 B/512 B\r");
    QCOMPARE(progress.last()[0].toLongLong(), qint64(128));
    emit runner.output("boot_a: 256 B/512 B\rboot_a: 256 B/512 B\rWriting 'boot_a' OKAY\n");
    QCOMPARE(progress.last()[0].toLongLong(), qint64(512));
    emit runner.output("Sending sparse 'boot_a' 2/2 (512 B)\nboot_a: 128 B/512 B\r");
    QCOMPARE(progress.last()[0].toLongLong(), qint64(640));
    emit runner.output("Writing 'boot_a' OKAY\nFinished. Total time: 1s\n");
    QCOMPARE(progress.last()[0].toLongLong(), qint64(1024));
    for (int i = start + 1; i < progress.size(); ++i)
      QVERIFY(progress[i][0].toLongLong() >= progress[i - 1][0].toLongLong());
    runner.complete(0, true, "OKAY\nFinished. Total time: 1s\n");
    QTRY_COMPARE(done.size(), 1);
    QVERIFY(done.first()[0].toBool());
  }
  void referenceAbMissingSide() {
    FakeRunner runner;
    runner.device.partitions.remove("boot_b");
    runner.device.sizes.remove("boot_b");
    auto opts = options(FlashMode::BothSlots); opts.targetSlot = "a";
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build({image("boot"), image("my_company"), image("my_preload")},
                                     runner.device, opts, &plan, &error), qPrintable(error));
    QVERIFY(commands(plan).contains("flash boot_a"));
    QVERIFY(commands(plan).contains("flash boot_b"));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan); QTRY_COMPARE(done.size(), 1);
    QVERIFY(!done.first()[0].toBool());
    QVERIFY(runner.trace.join('\n').contains("flash boot_a"));
    QVERIFY(!runner.trace.join('\n').contains("flash boot_b"));
    QVERIFY(!runner.trace.join('\n').contains("create-logical-partition"));
  }
  void referenceSaleLiteralNamesAndRescan() {
    QVERIFY(QDir().mkpath(dir + "/IMAGES/my_company"));
    QVERIFY(QDir().mkpath(dir + "/RADIO"));
    for (const QString file : {"IMAGES/boot.img", "IMAGES/super.img", "IMAGES/abl.img", "RADIO/abl.img",
                               "IMAGES/abl_b.img", "IMAGES/my_company/chunk.img", "IMAGES/extra.iso"})
      QVERIFY(put(dir + '/' + file, QByteArray(512, 'p')));
    auto device = fixtureDevice(Platform::Qualcomm, "a", false);
    device.partitions.insert("abl_a"); device.partitions.insert("abl_b");
    device.partitions.insert("abl_b_a"); device.partitions.insert("extra_a");
    auto opts = options(FlashMode::AfterSalesBootloader);
    opts.packageDirectory = dir; opts.afterSuper = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build({}, device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(commands(plan).count("flash abl_a"), 2);
    QCOMPARE(commands(plan).count("flash abl_b"), 2);
    QVERIFY(commands(plan).contains("flash abl_b_a"));
    QVERIFY(commands(plan).contains("flash abl_b_b"));
    QVERIFY(!commands(plan).contains("flash extra_a"));
    QVERIFY(!commands(plan).join('\n').contains("chunk"));
    QVERIFY(put(dir + "/RADIO/new.img", QByteArray(64, 'n')));
    device.partitions.insert("new_a");
    Plan updated;
    QVERIFY2(OugaFlashPlanner::build(plan.images, device, opts, &updated, &error), qPrintable(error));
    QVERIFY(commands(updated).contains("flash new_a"));
    opts = options(FlashMode::AfterSalesFastbootd);
    device.userspace = true;
    Partition a = image("boot_b"), b = a;
    device.partitions.insert("boot_b_a");
    QVERIFY2(OugaFlashPlanner::build({a, b}, device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(commands(plan).count("flash boot_b_a"), 2);
    QVERIFY(!commands(plan).contains("flash boot_a"));
  }
  void referencePostActions_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("clear");
    QTest::addColumn<bool>("reboot");
    QTest::addColumn<bool>("misc");
    for (int mode = 0; mode < 7; ++mode)
      for (int pf : {1, 2})
        for (int flags = 0; flags < 8; ++flags)
          QTest::newRow(qPrintable(QString("m%1-p%2-f%3").arg(mode).arg(pf).arg(flags)))
              << mode << pf << bool(flags & 1) << bool(flags & 2) << bool(flags & 4);
  }
  void referencePostActions() {
    QFETCH(int, mode); QFETCH(int, platform);
    QFETCH(bool, clear); QFETCH(bool, reboot); QFETCH(bool, misc);
    const auto fm = FlashMode(mode);
    const auto pf = Platform(platform);
    const bool sale = fm == FlashMode::AfterSalesBootloader || fm == FlashMode::AfterSalesFastbootd;
    auto opts = options(fm, pf);
    opts.clearData = clear; opts.autoReboot = reboot;
    if (misc) opts.miscImage = miscImage();
    Plan tail;
    tail.device = fixtureDevice(pf);
    tail.options = opts;
    tail.steps = OugaFlashPlanner::postActions(tail.device, opts);
    QStringList expected;
    // oujiaflash.cs: full-package FRP precedes wipe; sale FRP follows wipe.
    if (fm != FlashMode::RepairFastbootd) {
      if (!sale) expected << "erase frp";
      if (clear) {
        expected << "erase userdata" << "erase metadata";
        if (sale || pf == Platform::Qualcomm) {
          expected << "-w";
          if (misc) expected << "flash misc";
        }
        if (sale) expected << "erase frp";
      }
      if (reboot) expected << "reboot";
    }
    QCOMPARE(commands(tail), expected);
    tail.device.userspace = false;
    tail.steps = OugaFlashPlanner::postActions(tail.device, opts);
    if (!expected.isEmpty()) expected.prepend("reboot fastboot");
    QCOMPARE(commands(tail), expected);
  }
  void referenceLogicalCreateSize_data() {
    QTest::addColumn<int>("mode");
    for (auto mode : {FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
      QTest::newRow(qPrintable(QString::number(int(mode)))) << int(mode);
  }
  void referenceLogicalCreateSize() {
    QFETCH(int, mode);
    auto opts = options(FlashMode(mode)); opts.targetSlot = "a";
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), fixtureDevice(Platform::Qualcomm, "b"),
                                     opts, &plan, &error), qPrintable(error));
    int creates = 0;
    for (const Step &step : plan.steps) {
      if (step.arguments.value(0) != "create-logical-partition") continue;
      ++creates;
      QCOMPARE(step.arguments.value(2), QString(FlashMode(mode) == FlashMode::BothSlots ? "0" : "40"));
      QVERIFY(step.target.endsWith("_a"));
    }
    QVERIFY(creates > 0);
  }
  void referencePostActionsExecution_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("clear"); QTest::addColumn<bool>("reboot");
    QTest::addColumn<bool>("initial");
    for (auto mode : {FlashMode::Normal, FlashMode::AfterSalesFastbootd})
      for (int pf : {1, 2})
        for (int flags = 0; flags < 8; ++flags)
          QTest::newRow(qPrintable(QString("m%1-p%2-f%3").arg(int(mode)).arg(pf).arg(flags)))
              << int(mode) << pf << bool(flags & 1) << bool(flags & 2) << bool(flags & 4);
  }
  void referencePostActionsExecution() {
    QFETCH(int, mode); QFETCH(int, platform);
    QFETCH(bool, clear); QFETCH(bool, reboot); QFETCH(bool, initial);
    const auto fm = FlashMode(mode); const auto pf = Platform(platform);
    const bool sale = fm == FlashMode::AfterSalesFastbootd;
    FakeRunner runner; runner.device = fixtureDevice(pf);
    OugaFlashService service(&runner); configure(service);
    auto opts = options(fm, pf);
    opts.clearData = opts.autoReboot = initial;
    opts.miscImage = miscImage();
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build({image("boot")}, runner.device, opts, &plan, &error), qPrintable(error));
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "flash" && args.value(1) == "boot_a")
        service.setPostActions(clear, reboot);
    };
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy logs(&service, &OugaFlashService::log);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual;
    for (const QString &line : runner.trace) {
      if (line.startsWith("getvar ") || line == "devices") continue;
      actual << (line.startsWith("flash ") ? line.section(' ', 0, 1) : line);
    }
    QStringList expected = {"delete-logical-partition system_a-cow", "flash boot_a"};
    // Independent expected commands, not expanded from the plan/service.
    if (!sale) expected << "erase frp";
    if (clear) {
      expected << "erase userdata" << "erase metadata";
      if (sale || pf == Platform::Qualcomm) expected << "-w" << "flash misc";
      if (sale) expected << "erase frp";
    }
    if (reboot) expected << "reboot";
    QCOMPARE(actual, expected);
    QString text;
    for (const auto &line : logs) text += line[0].toString() + "\n";
    QCOMPARE(text.count("用户已取消清除数据，本次任务将跳过该步骤."), int(!sale && initial && !clear));
    QCOMPARE(text.count("用户已取消自动重启，本次任务将保留当前设备模式."), int(!sale && initial && !reboot));
    for (const QString &line : runner.boundTrace) QVERIFY(line == "devices" || line.startsWith("-s TEST-SERIAL "));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceLatePostActions_data() {
    QTest::addColumn<bool>("sale"); QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("clear"); QTest::addColumn<bool>("reboot");
    for (bool sale : {false, true})
      for (int platform : {1, 2})
        for (int flags = 0; flags < 4; ++flags)
          QTest::newRow(qPrintable(QString("sale%1-p%2-f%3").arg(sale).arg(platform).arg(flags)))
              << sale << platform << bool(flags & 1) << bool(flags & 2);
  }
  void referenceLatePostActions() {
    QFETCH(bool, sale); QFETCH(int, platform);
    QFETCH(bool, clear); QFETCH(bool, reboot);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = fixtureDevice(pf);
    OugaFlashService service(&runner); configure(service);
    auto opts = options(sale ? FlashMode::AfterSalesFastbootd : FlashMode::Normal, pf);
    opts.clearData = opts.autoReboot = sale;
    opts.miscImage = miscImage();
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build({image("boot")}, runner.device, opts, &plan, &error), qPrintable(error));
    bool changed = false;
    runner.after = [&](const QStringList &args) {
      // Full packages read the checkboxes after FRP, while a started sale
      // wipe includes its FRP even if the wipe checkbox is then unchecked.
      if (args == QStringList{"erase", sale ? "userdata" : "frp"}) {
        service.setPostActions(clear, reboot);
        changed = true;
      }
    };
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(changed);
    QStringList actual;
    for (const auto &line : runner.trace) {
      if (line.startsWith("getvar ") || line == "devices") continue;
      actual << (line.startsWith("flash ") ? line.section(' ', 0, 1) : line);
    }
    QStringList expected = {"delete-logical-partition system_a-cow", "flash boot_a"};
    if (!sale) expected << "erase frp";
    if (sale || clear) {
      expected << "erase userdata" << "erase metadata";
      if (sale || pf == Platform::Qualcomm) expected << "-w" << "flash misc";
      if (sale) expected << "erase frp";
    }
    if (reboot) expected << "reboot";
    QCOMPARE(actual, expected);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceCowCleanup_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("scenario");
    for (auto mode : {FlashMode::Normal, FlashMode::Force, FlashMode::OnlyFastbootd,
                      FlashMode::AfterSalesBootloader, FlashMode::AfterSalesFastbootd})
      for (int platform : {1, 2}) {
        if (mode == FlashMode::OnlyFastbootd && platform == 2) continue;
        for (const QString scenario : {"success", "empty", "missing-not-found", "missing-does-not-exist", "missing-no-such-partition", "missing-unknown-partition", "delete-failure", "query-failure"})
          QTest::newRow(qPrintable(QString("m%1-p%2-%3").arg(int(mode)).arg(platform).arg(scenario)))
              << int(mode) << platform << scenario;
      }
  }
  void referenceCowCleanup() {
    QFETCH(int, mode); QFETCH(int, platform); QFETCH(QString, scenario);
    const auto fm = FlashMode(mode); const auto pf = Platform(platform);
    const bool sales = fm == FlashMode::AfterSalesBootloader || fm == FlashMode::AfterSalesFastbootd;
    FakeRunner runner; runner.device = fixtureDevice(pf, "a", fm != FlashMode::AfterSalesBootloader);
    OugaFlashService service(&runner); configure(service);
    auto opts = options(fm, pf); opts.afterSuper = fm == FlashMode::AfterSalesBootloader;
    auto ps = images();
    ps << image("spare");
    for (const QString suffix : {"a", "b"}) {
      runner.device.partitions.insert("spare_" + suffix);
      runner.device.sizes["spare_" + suffix] = 4096;
    }
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    bool inCleanup = false, observed = false, result = false;
    int freshQueries = 0, cleanupIndex = -1;
    connect(&service, &OugaFlashService::stepStarted, this, [&](const QString &title) {
      if (title != "解析COW快照分区") return;
      observed = inCleanup = true; cleanupIndex = runner.trace.size();
      // Snapshot changed since plan construction: reference queries at cleanup.
      runner.device.partitions.remove("system_a-cow"); runner.device.sizes.remove("system_a-cow");
      if (scenario != "empty")
        for (const QString name : {"cow_extra", "vendor_b-cow"}) {
          runner.device.partitions.insert(name); runner.device.sizes[name] = 4096;
        }
      if (scenario == "query-failure") runner.failAt = "getvar all";
      else if (scenario == "delete-failure" || scenario.startsWith("missing-")) runner.failAt = "delete-logical-partition cow_extra";
      if (scenario.startsWith("missing-"))
        runner.failOutput = "FAILED (remote: " + scenario.mid(8).replace('-', ' ') + ")";
    });
    connect(&service, &OugaFlashService::stepFinished, this, [&](bool success) {
      if (!inCleanup) return;
      result = success; inCleanup = false;
      runner.failAt.clear();
    });
    runner.beforeProbe = [&](Device &, int) { if (inCleanup) ++freshQueries; };
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    const bool failed = scenario.endsWith("failure");
    QVERIFY(observed); QCOMPARE(result, !failed);
    QCOMPARE(freshQueries, scenario == "query-failure" ? 0 : 1);
    QCOMPARE(done[0][0].toBool(), sales || !failed);
    QStringList deleted;
    for (const QString &line : runner.trace)
      if (line.startsWith("delete-logical-partition ") && line.contains("cow", Qt::CaseInsensitive))
        deleted << line.section(' ', 1);
    QStringList expected;
    if (scenario != "empty" && scenario != "query-failure") expected << "cow_extra";
    if (scenario == "success" || scenario.startsWith("missing-")) expected << "vendor_b-cow";
    QCOMPARE(deleted, expected);
    // Full packages stop at this boundary, but sale loops continue after Error.
    QCOMPARE(runner.trace.value(cleanupIndex), QString("getvar all"));
    bool flashedAfterCleanup = false;
    for (int i = cleanupIndex + 1; i < runner.trace.size(); ++i)
      flashedAfterCleanup |= runner.trace[i].startsWith("flash ");
    QCOMPARE(flashedAfterCleanup, sales || !failed);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceRebuildCowOrder_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform"); QTest::addColumn<QString>("slot");
    for (auto mode : {FlashMode::Force, FlashMode::OnlyFastbootd})
      for (int platform : {1, 2}) {
        if (mode == FlashMode::OnlyFastbootd && platform == 2) continue;
        for (const QString slot : {"a", "b"})
          QTest::newRow(qPrintable(QString("m%1-p%2-%3").arg(int(mode)).arg(platform).arg(slot)))
              << int(mode) << platform << slot;
      }
  }
  void referenceRebuildCowOrder() {
    QFETCH(int, mode); QFETCH(int, platform); QFETCH(QString, slot);
    const auto fm = FlashMode(mode); const auto pf = Platform(platform);
    auto opts = options(fm, pf);
    const auto ps = images(); auto device = fixtureDevice(pf, slot);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    // CreateOujiaFlashPlan: selected sources plus required my images, once each.
    QCOMPARE(plan.totalBytes, qint64(6 * 512));
    const QString target = fm == FlashMode::Force ? "a" : slot == "a" ? "b" : "a";
    QStringList rebuild;
    for (const QString suffix : {"a", "b"})
      for (const QString name : {"system", "my_company", "my_preload"})
        rebuild << "delete-logical-partition " + name + "_" + suffix;
    for (const QString name : {"system", "my_company", "my_preload"})
      rebuild << "create-logical-partition " + name + "_" + target + " 40";
    QStringList expected;
    const bool preSwitch = fm == FlashMode::Force && slot == "b";
    if (preSwitch) expected << "delete-logical-partition system_a-cow" << "flash boot_a" << "flash persist";
    if (target != slot) expected << "set_active " + target;
    expected += rebuild;
    if (!preSwitch) expected << "delete-logical-partition system_a-cow";
    expected << "flash my_company_" + target << "flash my_preload_" + target;
    if (!preSwitch) expected << "flash boot_" + target;
    expected << "flash system_" + target;
    if (!preSwitch) {
      if (pf == Platform::MediaTek || fm == FlashMode::OnlyFastbootd)
        expected << "flash modem_" + target;
      expected << "flash persist";
    }
    if (fm == FlashMode::Force && (preSwitch || pf == Platform::Qualcomm)) {
      if (pf == Platform::Qualcomm)
        expected << "reboot bootloader" << "flash modem_a" << "flash modem_b" << "reboot fastboot";
      else expected << "flash modem_a";
    }
    expected << "erase frp";
    QCOMPARE(commands(plan), expected);
    FakeRunner runner; runner.device = device;
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy transfer(&service, &OugaFlashService::transferProgress);
    service.execute(plan); QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual;
    for (const QString &line : runner.trace)
      if (!line.startsWith("getvar ") && line != "devices") actual << (line.startsWith("flash ") ? line.section(' ', 0, 1) : line);
    QCOMPARE(actual, expected);
    QVERIFY(!transfer.isEmpty()); QCOMPARE(transfer.last()[0].toLongLong(), qint64(6 * 512));
    QCOMPARE(transfer.last()[1].toLongLong(), qint64(6 * 512));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceSaleWidgetSources_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<bool>("fb");
    for (int platform : {1, 2})
      for (bool fb : {false, true})
        QTest::newRow(qPrintable(QString("p%1-fb%2").arg(platform).arg(fb))) << platform << fb;
  }
  void referenceSaleWidgetSources() {
    QFETCH(int, platform); QFETCH(bool, fb);
    // This test binary deliberately has no production qrc. Supply the exact
    // reference auxiliary image in its TEMP-isolated application directory.
    const QString miscFile = QCoreApplication::applicationDirPath() + "/tmp/misc.img";
    const bool existed = QFileInfo::exists(miscFile);
    const QByteArray previousMisc = existed ? read(miscFile) : QByteArray();
    QVERIFY(QDir().mkpath(QFileInfo(miscFile).absolutePath()));
    const QByteArray referenceMisc = read(QFINDTESTDATA("../qiubai/tmp/misc.img"));
    QVERIFY(!referenceMisc.isEmpty());
    const auto restoreMisc = qScopeGuard([&] {
      if (existed) put(miscFile, previousMisc);
      else QFile::remove(miscFile);
    });
    QVERIFY(put(miscFile, referenceMisc));
    const auto pf = Platform(platform);
    FakeRunner runner; runner.multipleDevices = false;
    runner.device = fixtureDevice(pf, "a", !fb);
    const QString pack = dir + "/pack", imagesDir = pack + "/IMAGES";
    QVERIFY(QDir().mkpath(imagesDir));
    QVERIFY(put(imagesDir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(imagesDir + (pf == Platform::Qualcomm ? "/xbl.img" : "/lk.img"), QByteArray(512, 'p')));
    if (fb) {
      QVERIFY(put(imagesDir + "/super.img", superBytes()));
      QVERIFY(put(pack + "/violet", ""));
    }
    const QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "TEST: injected runner only"));
    QSettings().setValue("Ouga/fastboot", fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs"); window.show();
    auto service = window.findChild<OugaFlashService *>(); QVERIFY(service); configure(*service);
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    auto folder = window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox"); QVERIFY(folder);
    folder->setText(pack); QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 5000);
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid"); QVERIFY(table);
    QVERIFY(table->rowCount() >= 2);
    if (fb) {
      window.findChild<QCheckBox *>("AfterSalesBootloaderModeToggle")->setChecked(true);
      bool found = false;
      for (int row = 0; row < table->rowCount(); ++row)
        if (table->item(row, 1)->text() == "super") {
          table->item(row, 0)->setCheckState(Qt::Unchecked); found = true;
        }
      QVERIFY(found);
    }
    window.findChild<QCheckBox *>("AfterSalesClearDataCheckBox")->setChecked(true);
    window.findChild<QCheckBox *>("AfterSalesAutoRebootCheckBox")->setChecked(false);
    window.findChild<QPushButton *>("AfterSalesStartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 8000);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY2(runner.trace.contains("erase userdata"), qPrintable(log));
    QVERIFY(runner.trace.contains("erase metadata")); QVERIFY(runner.trace.contains("-w"));
    QVERIFY(runner.trace.contains("erase frp")); QVERIFY(!runner.trace.contains("reboot"));
    QStringList miscWrites;
    for (const auto &line : runner.trace) if (line.startsWith("flash misc ")) miscWrites << line;
    QCOMPARE(miscWrites.size(), 1);
    if (fb) {
      QCOMPARE(runner.trace.count("flash super " + QFileInfo(imagesDir + "/super.img").canonicalFilePath()), 1);
      QVERIFY(!log.contains("Super缺少经过校验的合并清单"));
    }
    QVERIFY(!DeviceOperationLease::owner()); QVERIFY(window.close());
  }
  void referenceUncheckedSuper_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<QString>("slot");
    QTest::addColumn<bool>("checked");
    for (int platform : {1, 2})
      for (const QString slot : {"a", "b"})
        for (bool checked : {false, true})
          QTest::newRow(qPrintable(QString("p%1-%2-super%3").arg(platform).arg(slot).arg(checked)))
              << platform << slot << checked;
  }
  void referenceUncheckedSuper() {
    QFETCH(int, platform); QFETCH(QString, slot); QFETCH(bool, checked);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = fixtureDevice(pf, slot, false);
    auto super = image("super", superBytes()); super.selected = checked;
    const QVector<Partition> ps = {image("boot"), super};
    auto opts = options(FlashMode::AfterSalesBootloader, pf);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(commands(plan), QStringList({"erase super", "flash super"}));
    QCOMPARE(plan.flashCount, 1); QCOMPARE(plan.totalBytes, super.bytes);
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual;
    for (const auto &line : runner.trace)
      if (!line.startsWith("getvar ") && line != "devices")
        actual << (line.startsWith("flash ") ? line.section(' ', 0, 1) : line);
    QCOMPARE(actual, QStringList({"erase super", "flash super", "flash boot_a", "flash boot_b",
                                 "reboot fastboot", "delete-logical-partition system_a-cow", "set_active a"}));
    QVERIFY(!runner.trace.contains("erase userdata"));
    QVERIFY(!runner.trace.contains("reboot"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceSaleCleanupFailures_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("failure"); QTest::addColumn<bool>("misc");
    for (auto mode : {FlashMode::AfterSalesBootloader, FlashMode::AfterSalesFastbootd})
      for (int platform : {1, 2})
        for (bool misc : {false, true})
          for (const QString failure : {"erase userdata", "erase metadata", "-w", "erase frp", "reboot", "flash misc"}) {
            if (!misc && failure == "flash misc") continue;
            QTest::newRow(qPrintable(QString("m%1-p%2-misc%3-%4").arg(int(mode)).arg(platform).arg(misc).arg(failure)))
                << int(mode) << platform << failure << misc;
          }
  }
  void referenceSaleCleanupFailures() {
    QFETCH(int, mode); QFETCH(int, platform); QFETCH(QString, failure); QFETCH(bool, misc);
    const auto pf = Platform(platform); const auto fm = FlashMode(mode);
    FakeRunner runner;
    runner.device = fm == FlashMode::AfterSalesBootloader ? repairDevice(pf, "a", 0) : fixtureDevice(pf);
    OugaFlashService service(&runner); configure(service);
    auto opts = options(fm, pf); opts.afterSuper = fm == FlashMode::AfterSalesBootloader;
    opts.clearData = opts.autoReboot = true;
    if (misc) opts.miscImage = miscImage();
    Plan plan; QString error;
    const auto ps = fm == FlashMode::AfterSalesBootloader ? repairImages(pf) : QVector<Partition>{image("boot")};
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    QMap<QString, bool> labels; QString current;
    connect(&service, &OugaFlashService::stepStarted, this, [&](const QString &title) { current = title; });
    connect(&service, &OugaFlashService::stepFinished, this, [&](bool success) { labels[current] = success; });
    // Change failAt only after reaching cleanup, so FB->FBD still succeeds.
    connect(&service, &OugaFlashService::stepStarted, this, [&](const QString &title) {
      if (title == "清除手机数据") runner.failAt = failure;
    });
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy diagnostics(&service, &OugaFlashService::nativeLog);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual;
    for (const auto &line : runner.trace)
      if (line == "erase userdata" || line == "erase metadata" || line == "-w" ||
          line.startsWith("flash misc ") || line == "erase frp" || line == "reboot")
        actual << (line.startsWith("flash misc ") ? "flash misc" : line);
    QStringList expected = {"erase userdata", "erase metadata", "-w"};
    if (misc) expected << "flash misc";
    expected << "erase frp" << "reboot";
    QCOMPARE(actual, expected);
    for (const QString title : {"清除手机数据", "擦除FRP", "自动重启设备"}) {
      QVERIFY(labels.contains(title)); QVERIFY(labels[title]);
    }
    bool errorShown = false;
    for (const auto &line : diagnostics)
      errorShown |= line[1].toBool() && line[0].toString().contains("FAILED");
    QVERIFY(errorShown); // LogStepEndOk must not silently suppress the command diagnostic.
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceSalePostModeFailure_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure"); QTest::addColumn<int>("flags");
    for (int platform : {1, 2})
      for (int failure : {0, 1, 3})
        for (int flags = 1; flags <= 3; ++flags)
          QTest::newRow(qPrintable(QString("p%1-failure%2-flags%3").arg(platform).arg(failure).arg(flags)))
              << platform << failure << flags;
  }
  void referenceSalePostModeFailure() {
    QFETCH(int, platform); QFETCH(int, failure); QFETCH(int, flags);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = standardFbdDevice(pf, "a", 1);
    OugaFlashService service(&runner); configure(service);
    OugaFlashService::Timing timing;
    timing.pollMs = 1; timing.modeTimeoutMs = timing.stableWindowMs = 250; timing.stableSamples = 1;
    timing.readTimeoutMs = 20; timing.waitScale = 0;
    service.setTiming(timing);
    service.setManualWaitResume(true);
    auto opts = options(FlashMode::AfterSalesFastbootd, pf);
    opts.clearData = flags & 1; opts.autoReboot = flags & 2; opts.miscImage = miscImage();
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build({image("boot"), image("modem")}, runner.device, opts, &plan, &error), qPrintable(error));
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "flash" && args.value(1) == "modem_b") {
        if (failure == 0) runner.failAt = "reboot fastboot";
        if (failure == 1) runner.stuckMode = true;
      }
    };
    runner.beforeProbe = [&](Device &device, int) {
      if (!runner.trace.contains("reboot fastboot")) return;
      if (failure == 2) device.product = "OTHER-PRODUCT";
      if (failure == 3) device.serial = "OTHER-SERIAL";
    };
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy logs(&service, &OugaFlashService::log);
    QSignalSpy paused(&service, &OugaFlashService::deviceWaitTimedOut);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(paused.count(), 0);
    QVERIFY(runner.trace.contains("flash modem_b " + dir + "/modem.img"));
    QVERIFY(runner.trace.contains("reboot fastboot"));
    for (const QString command : {"erase userdata", "erase metadata", "-w", "erase frp", "reboot"})
      QVERIFY(!runner.trace.contains(command));
    QString text;
    for (const auto &line : logs) text += line[0].toString() + "\n";
    QCOMPARE(text.count("无法确认设备已进入FastbootD模式，跳过清除数据和自动重启操作"), 1);
    QVERIFY(!text.contains("步骤失败："));
    QVERIFY(!text.contains("等待原设备模式超时"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceWriteProgress_data() {
    QTest::addColumn<bool>("sale"); QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("failed");
    for (bool sale : {false, true})
      for (int platform : {1, 2})
        for (bool failed : {false, true})
          QTest::newRow(qPrintable(QString("sale%1-p%2-fail%3").arg(sale).arg(platform).arg(failed)))
              << sale << platform << failed;
  }
  void referenceWriteProgress() {
    QFETCH(bool, sale); QFETCH(int, platform); QFETCH(bool, failed);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = standardFbdDevice(pf, "a", 1);
    if (failed) runner.failAt = "flash boot_a";
    OugaFlashService service(&runner); configure(service);
    auto opts = options(sale ? FlashMode::AfterSalesFastbootd : FlashMode::Normal, pf);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(standardFbdImages("a", 1), runner.device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(plan.totalBytes, qint64(368));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::transferProgress);
    int scaledSamples = 0;
    runner.after = [&](const QStringList &args) {
      if (args.value(0) != "flash" || !args.value(1).startsWith("modem_")) return;
      const QString target = args.value(1);
      const auto step = std::find_if(plan.steps.cbegin(), plan.steps.cend(), [&](const Step &step) {
        return step.arguments == args;
      });
      QVERIFY(step != plan.steps.cend());
      const qint64 bytes = QFileInfo(args.value(2)).size();
      const qint64 before = progress.isEmpty() ? 0 : progress.last()[0].toLongLong();
      const int count = progress.count();
      emit runner.output(QString("Sending '%1' (%2 B)\n%1: %3 B/%2 B\n").arg(target).arg(bytes).arg(bytes / 2));
      QCOMPARE(progress.count(), count + 1);
      QCOMPARE(progress.last()[0].toLongLong(), before + step->bytes / 2);
      ++scaledSamples;
    };
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), !failed);
    QVERIFY(scaledSamples > 0);
    QVERIFY(!progress.isEmpty());
    // Sale skips slotless persist but keeps it in the selected-file total.
    QCOMPARE(progress.last()[0].toLongLong(), qint64(sale ? 336 : 368));
    QCOMPARE(progress.last()[1].toLongLong(), qint64(368));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceCriticalTargets_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform");
    QTest::addColumn<int>("layout");
    for (auto mode : {FlashMode::RepairFastbootd, FlashMode::AfterSalesBootloader})
      for (int platform : {1, 2})
        for (int layout = 0; layout < 3; ++layout)
          QTest::newRow(qPrintable(QString("m%1-p%2-layout%3").arg(int(mode)).arg(platform).arg(layout)))
              << int(mode) << platform << layout;
  }
  void referenceCriticalTargets() {
    QFETCH(int, mode); QFETCH(int, platform); QFETCH(int, layout);
    const auto pf = Platform(platform);
    auto device = repairDevice(pf, "a", layout);
    // Layout 2 explicitly omits a counterpart, rather than collapsing it.
    if (layout == 2) {
      device.partitions.remove("boot_b");
      device.sizes.remove("boot_b");
    }
    auto opts = options(FlashMode(mode), pf);
    opts.afterSuper = FlashMode(mode) == FlashMode::AfterSalesBootloader;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(repairImages(pf), device, opts, &plan, &error), qPrintable(error));
    QStringList writes;
    for (const auto &step : plan.steps)
      if (step.arguments.value(0) == "flash") {
        writes << step.arguments.value(1);
        QVERIFY(!step.targetMissing);
        QVERIFY(step.continueOnFailure);
      }
    QStringList expected;
    // Explicit reference lists, independent of planner target routing.
    const QStringList names = pf == Platform::Qualcomm
        ? QStringList{"boot", "dtbo", "init_boot", "modem", "recovery", "vbmeta", "vbmeta_system", "vbmeta_vendor", "vendor_boot"}
        : QStringList{"boot", "dtbo", "init_boot", "lk", "vbmeta", "vbmeta_system", "vbmeta_vendor", "vendor_boot"};
    for (const auto &name : names) expected << name + "_a" << name + "_b";
    QCOMPARE(writes, expected);
  }
  void referenceCriticalExecution_data() { referenceCriticalTargets_data(); }
  void referenceCriticalExecution() {
    QFETCH(int, mode); QFETCH(int, platform); QFETCH(int, layout);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = repairDevice(pf, "a", layout);
    if (layout == 2) {
      runner.device.partitions.remove("boot_b");
      runner.device.sizes.remove("boot_b");
      runner.failAt = "flash boot_b";
    }
    auto opts = options(FlashMode(mode), pf);
    opts.afterSuper = FlashMode(mode) == FlashMode::AfterSalesBootloader;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(repairImages(pf), runner.device, opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), layout != 2);
    QStringList actual;
    for (const auto &line : runner.trace)
      if (line.startsWith("flash ")) actual << line.section(' ', 1, 1);
    QStringList expected;
    const QStringList names = pf == Platform::Qualcomm
        ? QStringList{"boot", "dtbo", "init_boot", "modem", "recovery", "vbmeta", "vbmeta_system", "vbmeta_vendor", "vendor_boot"}
        : QStringList{"boot", "dtbo", "init_boot", "lk", "vbmeta", "vbmeta_system", "vbmeta_vendor", "vendor_boot"};
    for (const auto &name : names) expected << name + "_a" << name + "_b";
    QCOMPARE(actual, expected);
    QVERIFY(runner.trace.contains("reboot fastboot"));
    QVERIFY(!runner.trace.contains("erase frp"));
    QVERIFY(!runner.trace.contains("erase userdata"));
    QVERIFY(!runner.trace.contains("reboot"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceSaleFreshTable_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("add");
    QTest::addColumn<bool>("tableFailure");
    for (int mode : {5, 6})
      for (bool add : {false, true})
        for (bool failed : {false, true})
          QTest::newRow(qPrintable(QString("m%1-add%2-queryfail%3").arg(mode).arg(add).arg(failed)))
              << mode << add << failed;
  }
  void referenceSaleFreshTable() {
    QFETCH(int, mode); QFETCH(bool, add); QFETCH(bool, tableFailure);
    const FlashMode fm = FlashMode(mode);
    FakeRunner runner;
    runner.device = fixtureDevice(Platform::Qualcomm, "a", fm == FlashMode::AfterSalesFastbootd);
    const QString target = "abl";
    if (!add)
      for (const QString slot : {"a", "b"}) {
        runner.device.partitions.insert(target + "_" + slot);
        runner.device.sizes[target + "_" + slot] = 4096;
      }
    auto ps = repairImages(Platform::Qualcomm);
    ps << image(target);
    auto opts = options(fm);
    opts.afterSuper = fm == FlashMode::AfterSalesBootloader;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    bool refreshed = false;
    runner.after = [&](const QStringList &args) {
      if (args.value(0) != "delete-logical-partition") return;
      refreshed = true;
      for (const QString slot : {"a", "b"}) {
        if (add) {
          runner.device.partitions.insert(target + "_" + slot);
          runner.device.sizes[target + "_" + slot] = 4096;
        } else {
          runner.device.partitions.remove(target + "_" + slot);
          runner.device.sizes.remove(target + "_" + slot);
        }
      }
      if (tableFailure) {
        runner.failAt = "getvar all";
        runner.failOnce = true;
      }
    };
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(refreshed);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(runner.trace.contains("flash abl_a " + ps.last().path), add && !tableFailure);
    QCOMPARE(runner.trace.contains("flash abl_b " + ps.last().path),
             add && !tableFailure && fm == FlashMode::AfterSalesBootloader);
    if (fm == FlashMode::AfterSalesBootloader)
      QVERIFY(runner.trace.contains(tableFailure ? "set_active a" : "set_active " + runner.device.slot));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceSaleSlotFailureContinues() {
    FakeRunner runner;
    runner.device = repairDevice(Platform::Qualcomm, "b", 0);
    runner.failAt = "set_active a";
    auto opts = options(FlashMode::AfterSalesBootloader);
    opts.afterSuper = true;
    opts.clearData = opts.autoReboot = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(repairImages(Platform::Qualcomm), runner.device,
                                    opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(runner.device.slot, QString("b"));
    QVERIFY(runner.trace.contains("set_active a"));
    QVERIFY(runner.trace.contains("erase userdata"));
    QVERIFY(runner.trace.contains("erase frp"));
    QVERIFY(runner.trace.contains("reboot"));
  }
  void referenceSaleSlotNames() {
    Device device;
    device.partitions = {"system_a", "system_b", "custom_b"};
    device.sizes = {{"system_a", 100}, {"system_b", 99}, {"custom_b", 100000}};
    device.logical.insert("custom_b");
    QCOMPARE(afterSalesSlot(device), QString("a"));
    device.sizes["system_b"] = 101;
    QCOMPARE(afterSalesSlot(device), QString("b"));
  }
  void referenceSaleMissingCritical() {
    FakeRunner runner;
    runner.device = afterSalesDevice(Platform::Qualcomm, "a", 2, false);
    const auto ps = QVector<Partition>{image("abl")};
    auto opts = options(FlashMode::AfterSalesBootloader);
    opts.afterSuper = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(runner.trace.contains("reboot fastboot"));
    QVERIFY(runner.trace.contains("flash abl_a " + ps.first().path));
    QVERIFY(runner.trace.contains("flash abl_b " + ps.first().path));
    QCOMPARE(runner.device.slot, QString("b"));
  }
  void referenceSaleModemFailure_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("failure");
    for (int platform : {1, 2})
      for (const QString failure : {"none", "slot-a", "slot-b", "reboot", "wait"})
        QTest::newRow(qPrintable(QString("p%1-%2").arg(platform).arg(failure)))
            << platform << failure;
  }
  void referenceSaleModemFailure() {
    QFETCH(int, platform); QFETCH(QString, failure);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = fixtureDevice(pf);
    const auto ps = QVector<Partition>{image("boot"), image("modem", QByteArray(513, 'm'))};
    auto opts = options(FlashMode::AfterSalesFastbootd, pf);
    opts.clearData = opts.autoReboot = true;
    if (failure == "slot-a") runner.failAt = "flash modem_a";
    if (failure == "slot-b") runner.failAt = "flash modem_b";
    if (failure == "reboot") runner.failAt = "reboot bootloader";
    if (failure == "wait") runner.stuckMode = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    service.setTiming({1, 80, 100, 3, 0});
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy transfer(&service, &OugaFlashService::transferProgress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), failure != "slot-a" && failure != "slot-b");
    const bool skipModem = failure == "reboot" || failure == "wait";
    QCOMPARE(runner.trace.contains("flash modem_a " + ps.last().path), !skipModem);
    QCOMPARE(runner.trace.contains("flash modem_b " + ps.last().path), !skipModem);
    QVERIFY(runner.trace.contains("erase userdata"));
    QVERIFY(runner.trace.contains("erase frp"));
    QVERIFY(runner.trace.contains("reboot"));
    QVERIFY(!transfer.isEmpty());
    const qint64 modemBytes = skipModem ? 0 : failure == "none" ? 512 : 256;
    QCOMPARE(transfer.last()[0].toLongLong(), 512 + modemBytes);
    QCOMPARE(transfer.last()[1].toLongLong(), 1025);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void frpReferencePolicy_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<bool>("clear");
    for (int mode = 0; mode < 7; ++mode)
      for (int platform : {1, 2})
        for (const QString slot : {"a", "b"})
          for (bool clear : {false, true}) {
            if (FlashMode(mode) == FlashMode::OnlyFastbootd && platform == 2)
              continue;
            QTest::newRow(qPrintable(QString("mode%1-pf%2-%3-clear%4")
                .arg(mode).arg(platform).arg(slot).arg(clear)))
                << mode << platform << slot << clear;
          }
  }
  void frpReferencePolicy() {
    QFETCH(int, mode); QFETCH(int, platform); QFETCH(QString, slot);
    QFETCH(bool, clear);
    const auto fm = FlashMode(mode);
    const auto pf = Platform(platform);
    const bool repair = fm == FlashMode::RepairFastbootd;
    const bool afterSales = fm == FlashMode::AfterSalesBootloader ||
                            fm == FlashMode::AfterSalesFastbootd;
    Device device = fixtureDevice(pf, slot, !repair && fm != FlashMode::AfterSalesBootloader);
    auto ps = images();
    auto opts = options(fm, pf);
    opts.targetSlot = slot == "a" ? "b" : "a";
    opts.clearData = clear; opts.autoReboot = opts.formatToolsReady = true;
    if (repair || fm == FlashMode::AfterSalesBootloader) {
      ps.clear();
      for (const QString &name : criticalImages(pf)) ps << image(name);
      if (fm == FlashMode::AfterSalesBootloader) {
        auto super = image("super", superBytes());
        super.merged = {"system"}; ps << super;
      }
    }
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    if (fm == FlashMode::AfterSalesBootloader) {
      opts.afterSuper = true;
      QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    }
    const QStringList cmds = commands(plan);
    const bool eraseFrp = !repair && (!afterSales || clear);
    QCOMPARE(cmds.count("erase frp"), eraseFrp ? 1 : 0);
    QCOMPARE(planText(plan).contains("擦除FRP"), eraseFrp);
    if (!eraseFrp) return;
    const int frp = cmds.indexOf("erase frp");
    for (const Step &step : plan.steps) {
      if (step.arguments == QStringList({"erase", "frp"})) {
        QVERIFY(step.userspace); QVERIFY(!step.allowMissing);
        QVERIFY(step.image.isEmpty()); QCOMPARE(step.target, QString("frp"));
      }
    }
    if (clear) {
      if (afterSales) {
        QVERIFY(frp > cmds.indexOf("erase metadata"));
        if (pf == Platform::Qualcomm) QVERIFY(frp > cmds.indexOf("-w"));
      } else {
        QVERIFY(frp < cmds.indexOf("erase userdata"));
      }
    }
    QVERIFY(frp < cmds.indexOf("reboot"));
    QVERIFY(!cmds.join('\n').contains("flash frp"));
    QVERIFY(!cmds.join('\n').contains("flash misc"));
  }
  void frpPreflight_data() {
    QTest::addColumn<int>("failure");
    for (int failure = 0; failure < 5; ++failure)
      QTest::newRow(qPrintable(QString::number(failure))) << failure;
  }
  void frpPreflight() {
    QFETCH(int, failure);
    Device device = fixtureDevice();
    if (failure == 0) device.partitions.remove("frp");
    if (failure == 1) device.sizes.remove("frp");
    if (failure == 2) device.sizes["frp"] = 0;
    if (failure == 3) device.unlocked = false;
    if (failure == 4) device.unlockKnown = false;
    Plan plan; QString error;
    const bool accepted = failure < 3;
    QCOMPARE(OugaFlashPlanner::build(images(), device, options(), &plan, &error), accepted);
    if (!accepted) {
      QVERIFY(plan.steps.isEmpty()); QVERIFY(!error.isEmpty());
      return;
    }
    QVERIFY(error.isEmpty());
    QVERIFY(commands(plan).contains("erase frp"));
    // Unchecked after-sales wipe and repair must not depend on FRP availability.
    QVERIFY2(OugaFlashPlanner::build(images(), device,
        options(FlashMode::AfterSalesFastbootd), &plan, &error), qPrintable(error));
    QVERIFY(!commands(plan).contains("erase frp"));
    auto opts = options(FlashMode::AfterSalesFastbootd);
    opts.clearData = opts.formatToolsReady = true;
    QVERIFY2(OugaFlashPlanner::build(images(), device, opts, &plan, &error), qPrintable(error));
    QVERIFY(commands(plan).contains("erase frp"));
    device.userspace = false;
    QVector<Partition> ps;
    for (const QString &name : criticalImages(device.platform)) ps << image(name);
    QVERIFY2(OugaFlashPlanner::build(ps, device,
        options(FlashMode::RepairFastbootd), &plan, &error), qPrintable(error));
  }
  void frpFailureStops_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("outcome");
    for (auto mode : {FlashMode::Normal, FlashMode::AfterSalesFastbootd})
      for (int outcome = 0; outcome < 6; ++outcome)
        QTest::newRow(qPrintable(QString("mode%1-outcome%2").arg(int(mode)).arg(outcome)))
            << int(mode) << outcome;
  }
  void frpFailureStops() {
    QFETCH(int, mode); QFETCH(int, outcome);
    FakeRunner runner;
    OugaFlashService service(&runner); configure(service);
    auto opts = options(FlashMode(mode));
    opts.clearData = opts.autoReboot = opts.formatToolsReady = true;
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"})
      QVERIFY(put(dir + "/" + name, "fixture-only: never executed"));
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, opts, &plan, &error), qPrintable(error));
    if (outcome == 4) {
      runner.after = [&](const QStringList &args) {
        if (args.value(0) == "flash" && args.value(1) == "modem_b") service.requestStop();
      };
    } else if (outcome == 5) {
      runner.after = [&](const QStringList &args) {
        if (args == QStringList({"erase", "frp"})) service.requestStop();
      };
    } else {
      runner.failAt = "erase frp";
      runner.failCode = outcome == 0 ? 0 : (outcome == 2 ? -1 : 1);
      runner.normal = outcome != 2;
      runner.failOutput = outcome == 3 ? "FAILED (remote: partition does not exist)"
                                     : "FAILED (remote: denied)";
    }
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    const bool sale = FlashMode(mode) == FlashMode::AfterSalesFastbootd;
    const bool stopped = outcome >= 4;
    QCOMPARE(done[0][0].toBool(), sale && !stopped);
    QCOMPARE(runner.trace.contains("reboot"), !stopped);
    if (outcome == 4) QVERIFY(!runner.trace.contains("erase frp"));
    else QVERIFY(runner.trace.contains("erase frp"));
    const bool wipe = !stopped || (sale && outcome == 5);
    QCOMPARE(runner.trace.contains("erase userdata"), wipe);
    QCOMPARE(runner.trace.contains("erase metadata"), wipe);
    QCOMPARE(runner.trace.contains("-w"), wipe);
    QVERIFY(!DeviceOperationLease::owner());
    for (const QString &line : runner.boundTrace)
      QVERIFY(line == "devices" || line.startsWith("-s TEST-SERIAL "));
  }
  void initTestCase() {
    testRoot = qEnvironmentVariable("ORANGE_TEST_ARTIFACTS");
    QVERIFY2(!testRoot.isEmpty(),
             "Run only with an isolated TEMP artifact directory");
    testRoot = QDir::fromNativeSeparators(testRoot);
    QVERIFY(QDir().mkpath(testRoot));
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("OrangeToolsTest");
    QCoreApplication::setApplicationName("OugaTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       testRoot + "/settings");
  }
  void init() {
    dir = testRoot + "/" + QString::fromLatin1(QTest::currentTestFunction()) +
          "-" + QUuid::createUuid().toString(QUuid::Id128);
    QVERIFY(QDir().mkpath(dir));
    testResourceDirectory = dir + "/nonexistent-tools";
    DeviceOperationLease::setIdleCheck({});
    DeviceOperationLease::setCommandCheck({});
    DeviceOperationLease::setReadyCheck({});
  }
  void cleanup() {
    DeviceOperationLease::setCommandCheck({});
    DeviceOperationLease::setReadyCheck({});
    QVERIFY2(!DeviceOperationLease::owner(), "Leaked device lease");
  }
  void fastbootLeaseRejectsUnsafeHandoff() {
    FakeRunner runner;
    OugaFlashService service(&runner); configure(service);
    DeviceOperationLease::ReadyCallback release;
    DeviceOperationLease::setReadyCheck([&release](QObject *, DeviceOperationLease::ReadyCallback done) {
      release = std::move(done);
    });
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.readPartitionTable(runner.device);
    QCOMPARE(DeviceOperationLease::activeKind(), DeviceOperationLease::OperationKind::Fastboot);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(bool(release));
    release(false);
    QCOMPARE(done.size(), 1);
    QVERIFY(!done.first()[0].toBool());
    QVERIFY(runner.trace.isEmpty());
  }
  void lateExternalCommandStopsNextFastboot() {
    FakeRunner runner;
    OugaFlashService service(&runner); configure(service);
    int checks = 0;
    DeviceOperationLease::setCommandCheck([&checks](DeviceOperationLease::OperationKind kind) {
      if (kind != DeviceOperationLease::OperationKind::Fastboot) return QString();
      return ++checks > 1 ? QStringLiteral("test-external-fastboot") : QString();
    });
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.probe(runner.device.serial);
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
    QVERIFY(!done.first()[0].toBool());
    QVERIFY(done.first()[1].toString().contains("test-external-fastboot"));
    QCOMPARE(runner.trace.size(), 1);
  }
  void nativeTransportStopsQueryChain_data() {
    QTest::addColumn<QString>("query");
    for (const QString query : {"mode", "mode-fallback", "unlock", "slot-probe", "slot-resolve", "slot-cached"})
      QTest::newRow(qPrintable(query)) << query;
  }
  void nativeTransportStopsQueryChain() {
    QFETCH(QString, query);
    FakeRunner runner;
    const QString fault = "AdbWriteEndpointSync failed: semaphore timeout (121)";
    QString failedCommand;
    if (query == "mode" || query == "mode-fallback") {
      failedCommand = query == "mode" ? "getvar is-userspace" : "getvar all";
      if (query == "mode-fallback") runner.userspaceOutput = [] { return QString("FAILED (remote: unsupported variable)"); };
      runner.failOutput = "is-userspace: yes\n" + fault;
    } else if (query == "unlock") {
      failedCommand = "getvar unlocked";
      runner.failOutput = "unlocked: yes\n" + fault;
    } else {
      failedCommand = "getvar current-slot";
      runner.failOutput = "current-slot: a\n" + fault;
    }
    runner.failCode = 0;
    if (query == "slot-cached") {
      runner.slotOutput = [fault](int count) { return count == 1 ? QString("current-slot: a") : "current-slot: a\n" + fault; };
    } else {
      runner.failAt = failedCommand;
    }
    OugaFlashService service(&runner); configure(service);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy done(&service, &OugaFlashService::finished);
    if (query == "slot-resolve" || query == "slot-cached")
      service.resolveFullSlot(runner.device, true);
    else
      service.probe(runner.device.serial, query != "mode" && query != "mode-fallback");
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
    QVERIFY(!done.first()[0].toBool());
    QVERIFY(ready.isEmpty());
    QCOMPARE(runner.trace.last(), failedCommand);
    if (query == "slot-cached") QCOMPARE(runner.trace, QStringList({failedCommand, failedCommand}));
    QVERIFY(!runner.trace.contains("getvar has-slot:boot"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void nativeTransportStopsContinueOnFailure_data() {
    QTest::addColumn<QString>("output");
    QTest::newRow("usb-timeout") << QString("AdbWriteEndpointSync failed: semaphore timeout (121)");
    QTest::newRow("usb-after-finished") << QString("< waiting for any device >\nOKAY\nFinished.\nFAILED (status read failed)");
    QTest::newRow("incomplete-wait") << QString("< waiting for any device >\nSending 'boot_a' OKAY\n");
  }
  void nativeTransportStopsContinueOnFailure() {
    QFETCH(QString, output);
    FakeRunner runner;
    OugaFlashService service(&runner); configure(service);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, options(FlashMode::OnlyFastbootd), &plan, &error), qPrintable(error));
    auto step = std::find_if(plan.steps.cbegin(), plan.steps.cend(), [](const Step &item) {
      return item.arguments.value(0) == "flash" && item.continueOnFailure;
    });
    QVERIFY(step != plan.steps.cend());
    runner.failAt = step->arguments.mid(0, 2).join(' ');
    runner.failOutput = output;
    runner.failCode = 0;
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
    QVERIFY(!done.first()[0].toBool());
    QVERIFY(runner.trace.last().startsWith(runner.failAt + ' '));
    QVERIFY(!runner.trace.contains("reboot"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void payloadDeviceModel_data() {
    QTest::addColumn<QByteArray>("properties");
    QTest::addColumn<QString>("expected");
    QTest::newRow("PLZ110") << QByteArray("ota_target_version=PLZ110_14.0.0.101\n") << QString("一加15T");
    QTest::newRow("PLQ110") << QByteArray("ota_target_version=PLQ110_14.0.0.101\n") << QString("一加 ACE 6");
    QTest::newRow("PLR110") << QByteArray("ota_target_version=PLR110_14.0.0.101\n") << QString("一加 ACE 6T");
    QTest::newRow("PLK110") << QByteArray("ota_target_version=PLK110_14.0.0.101\n") << QString("一加15");
    QTest::newRow("PLC110") << QByteArray("ota_target_version=PLC110_14.0.0.101\n") << QString("一加ACE5至尊版");
    QTest::newRow("PMB110") << QByteArray("ota_target_version=PMB110_14.0.0.101\n") << QString("一加ACE6至尊版");
    QTest::newRow("OPD2513") << QByteArray("ota_target_version=OPD2513_14.0.0.101\n") << QString("一加Pad3 Pro");
    QTest::newRow("OPD2413") << QByteArray("ota_target_version=OPD2413_14.0.0.101\n") << QString("一加Pad2 Pro");
    QTest::newRow("PKX110") << QByteArray("ota_target_version=PKX110_14.0.0.101\n") << QString("一加13T");
    QTest::newRow("OPD2508") << QByteArray("ota_target_version=OPD2508_14.0.0.101\n") << QString("一加平板 2");
    QTest::newRow("OPD2407") << QByteArray("ota_target_version=OPD2407_14.0.0.101\n") << QString("一加平板");
    QTest::newRow("PKR110") << QByteArray("ota_target_version=PKR110_14.0.0.101\n") << QString("一加ACE5 Pro");
    QTest::newRow("PKG110") << QByteArray("ota_target_version=PKG110_14.0.0.101\n") << QString("一加ACE5");
    QTest::newRow("PJZ110") << QByteArray("ota_target_version=PJZ110_14.0.0.101\n") << QString("一加13");
    QTest::newRow("OPD2404") << QByteArray("ota_target_version=OPD2404_14.0.0.101\n") << QString("一加Pad Pro");
    QTest::newRow("OPD2417") << QByteArray("ota_target_version=OPD2417_14.0.0.101\n") << QString("OPPO Pad SE");
    QTest::newRow("OPD2515") << QByteArray("ota_target_version=OPD2515_14.0.0.101\n") << QString("OPPO Pad Mini");
    QTest::newRow("OPD2102") << QByteArray("ota_target_version=OPD2102_14.0.0.101\n") << QString("OPPO Pad Air");
    QTest::newRow("OPD2301") << QByteArray("ota_target_version=OPD2301_14.0.0.101\n") << QString("OPPO Pad Air2");
    QTest::newRow("OPD2405") << QByteArray("ota_target_version=OPD2405_14.0.0.101\n") << QString("OPPO Pad 3");
    QTest::newRow("OPD2401") << QByteArray("ota_target_version=OPD2401_14.0.0.101\n") << QString("OPPO Pad 3 Pro");
    QTest::newRow("OPD2409") << QByteArray("ota_target_version=OPD2409_14.0.0.101\n") << QString("OPPO Pad 4 Pro");
    QTest::newRow("OPD2501") << QByteArray("ota_target_version=OPD2501_14.0.0.101\n") << QString("OPPO Pad Air5");
    QTest::newRow("OPD2506") << QByteArray("ota_target_version=OPD2506_14.0.0.101\n") << QString("OPPO Pad 5");
    QTest::newRow("OPD2511") << QByteArray("ota_target_version=OPD2511_14.0.0.101\n") << QString("OPPO Pad 5 Pro");
    QTest::newRow("OPD2601") << QByteArray("ota_target_version=OPD2601_14.0.0.101\n") << QString("OPPO Pad 6");
    QTest::newRow("PJX110") << QByteArray("ota_target_version=PJX110_14.0.0.101\n") << QString("一加ACE3 Pro");
    QTest::newRow("PJF110") << QByteArray("ota_target_version=PJF110_14.0.0.101\n") << QString("一加ACE3V");
    QTest::newRow("PJE110") << QByteArray("ota_target_version=PJE110_14.0.0.101\n") << QString("一加ACE3");
    QTest::newRow("PJD110") << QByteArray("ota_target_version=PJD110_14.0.0.101\n") << QString("一加12");
    QTest::newRow("PJA110") << QByteArray("ota_target_version=PJA110_14.0.0.101\n") << QString("一加ACE2 Pro");
    QTest::newRow("PHP110") << QByteArray("ota_target_version=PHP110_14.0.0.101\n") << QString("一加ACE2v");
    QTest::newRow("PHK110") << QByteArray("ota_target_version=PHK110_14.0.0.101\n") << QString("一加ACE2");
    QTest::newRow("PHB110") << QByteArray("ota_target_version=PHB110_14.0.0.101\n") << QString("一加11");
    QTest::newRow("PGP110") << QByteArray("ota_target_version=PGP110_14.0.0.101\n") << QString("一加ACE Pro");
    QTest::newRow("PGZ110") << QByteArray("ota_target_version=PGZ110_14.0.0.101\n") << QString("一加ACE竞速版");
    QTest::newRow("PKGM10") << QByteArray("ota_target_version=PKGM10_14.0.0.101\n") << QString("一加ACE");
    QTest::newRow("NE2210") << QByteArray("ota_target_version=NE2210_14.0.0.101\n") << QString("一加10Pro");
    QTest::newRow("martini") << QByteArray("ota_target_version=martini_14.0.0.101\n") << QString("一加 9RT");
    QTest::newRow("lemonades") << QByteArray("ota_target_version=lemonades_14.0.0.101\n") << QString("一加 9R");
    QTest::newRow("lemonadep") << QByteArray("ota_target_version=lemonadep_14.0.0.101\n") << QString("一加 9 Pro");
    QTest::newRow("lemonade") << QByteArray("ota_target_version=lemonade_14.0.0.101\n") << QString("一加 9");
    QTest::newRow("kebab") << QByteArray("ota_target_version=kebab_14.0.0.101\n") << QString("一加 8T");
    QTest::newRow("instantnoodlep") << QByteArray("ota_target_version=instantnoodlep_14.0.0.101\n") << QString("一加 8 Pro");
    QTest::newRow("instantnoodle") << QByteArray("ota_target_version=instantnoodle_14.0.0.101\n") << QString("一加 8");
    QTest::newRow("hotdogg") << QByteArray("ota_target_version=hotdogg_14.0.0.101\n") << QString("一加 7T Pro");
    QTest::newRow("RMX3370") << QByteArray("ota_target_version=RMX3370_14.0.0.101\n") << QString("真我GT Neo2");
    QTest::newRow("RMX3357") << QByteArray("ota_target_version=RMX3357_14.0.0.101\n") << QString("真我GT neo2T");
    QTest::newRow("RMX3562") << QByteArray("ota_target_version=RMX3562_14.0.0.101\n") << QString("真我GT neo3 150w");
    QTest::newRow("RMX3560") << QByteArray("ota_target_version=RMX3560_14.0.0.101\n") << QString("真我GT neo3 80w");
    QTest::newRow("RMX3706") << QByteArray("ota_target_version=RMX3706_14.0.0.101\n") << QString("真我GT neo5 150w");
    QTest::newRow("RMX3708") << QByteArray("ota_target_version=RMX3708_14.0.0.101\n") << QString("真我GT neo5 240w");
    QTest::newRow("RMX3700") << QByteArray("ota_target_version=RMX3700_14.0.0.101\n") << QString("真我GT neo5 SE");
    QTest::newRow("RMX3850") << QByteArray("ota_target_version=RMX3850_14.0.0.101\n") << QString("真我GT neo6 SE");
    QTest::newRow("RMX3852") << QByteArray("ota_target_version=RMX3852_14.0.0.101\n") << QString("真我GT neo6");
    QTest::newRow("RMX3366") << QByteArray("ota_target_version=RMX3366_14.0.0.101\n") << QString("真我GT大师探索版");
    QTest::newRow("RMX3300") << QByteArray("ota_target_version=RMX3300_14.0.0.101\n") << QString("真我GT2 Pro");
    QTest::newRow("RMX3551") << QByteArray("ota_target_version=RMX3551_14.0.0.101\n") << QString("真我GT2大师探索版");
    QTest::newRow("RMX3310") << QByteArray("ota_target_version=RMX3310_14.0.0.101\n") << QString("真我GT2");
    QTest::newRow("RMX3820") << QByteArray("ota_target_version=RMX3820_14.0.0.101\n") << QString("真我GT5 150w");
    QTest::newRow("RMX3823") << QByteArray("ota_target_version=RMX3823_14.0.0.101\n") << QString("真我GT5 240w");
    QTest::newRow("RMX3888") << QByteArray("ota_target_version=RMX3888_14.0.0.101\n") << QString("真我GT5 Pro");
    QTest::newRow("RMX3800") << QByteArray("ota_target_version=RMX3800_14.0.0.101\n") << QString("真我GT6");
    QTest::newRow("RMX5090") << QByteArray("ota_target_version=RMX5090_14.0.0.101\n") << QString("真我GT7 Pro竞速版");
    QTest::newRow("RMX5010") << QByteArray("ota_target_version=RMX5010_14.0.0.101\n") << QString("真我GT7 Pro");
    QTest::newRow("RMX6688") << QByteArray("ota_target_version=RMX6688_14.0.0.101\n") << QString("真我GT7");
    QTest::newRow("RMX5200") << QByteArray("ota_target_version=RMX5200_14.0.0.101\n") << QString("真我GT8 Pro");
    QTest::newRow("RMX6699") << QByteArray("ota_target_version=RMX6699_14.0.0.101\n") << QString("真我GT8");
    QTest::newRow("RMX8899") << QByteArray("ota_target_version=RMX8899_14.0.0.101\n") << QString("真我Neo8");
    QTest::newRow("RMX5080") << QByteArray("ota_target_version=RMX5080_14.0.0.101\n") << QString("真我GT neo7 SE");
    QTest::newRow("RMX5062") << QByteArray("ota_target_version=RMX5062_14.0.0.101\n") << QString("真我GT neo7 Turbo");
    QTest::newRow("RMX5060") << QByteArray("ota_target_version=RMX5060_14.0.0.101\n") << QString("真我GT neo7");
    QTest::newRow("RMX5071") << QByteArray("ota_target_version=RMX5071_14.0.0.101\n") << QString("真我GT neo7X");
    QTest::newRow("no-metadata") << QByteArray() << QString();
    QTest::newRow("missing-version") << QByteArray("FILE_HASH=xyz\nFILE_SIZE=512\n") << QString();
    QTest::newRow("empty-version") << QByteArray("ota_target_version=  \r\n") << QString();
    QTest::newRow("short-version") << QByteArray("ota_target_version=abc\n") << QString();
    QTest::newRow("unknown-model") << QByteArray("ota_target_version=ABC123_14.0\n") << QString("未知机型");
    QTest::newRow("prefix-is-not-model") << QByteArray("ota_target_version=PLZ1100_14.0\n") << QString("未知机型");
    QTest::newRow("longest-model") << QByteArray("ota_target_version=lemonadep_14.0\n") << QString("一加 9 Pro");
    QTest::newRow("longest-noodles") << QByteArray("ota_target_version=instantnoodlep_14.0\n") << QString("一加 8 Pro");
    QTest::newRow("bom-crlf") << (QByteArray::fromHex("efbbbf") + "ota_target_version=  PJZ110_15.0 \r\n") << QString("一加13");
    QTest::newRow("exact-code") << QByteArray("ota_target_version=kebab\n") << QString("一加 8T");
    QTest::newRow("first-version-only") << QByteArray("ota_target_version=PJD110_14.0\nota_target_version=PJZ110_15.0\n") << QString("一加12");
    QTest::newRow("oversized-metadata") << (QByteArray("ota_target_version=PJZ110_15.0\n") + QByteArray(1024 * 1024, 'x')) << QString();
  }
  void payloadDeviceModel() {
    QFETCH(QByteArray, properties);
    QFETCH(QString, expected);
    const QString sourceDir = dir + "/中文 空格 输入";
    QVERIFY(QDir().mkpath(sourceDir));
    const QString source = sourceDir + "/payload.bin";
    QVERIFY(put(source, "unchanged source"));
    const QString sidecar = sourceDir + "/payload_properties.txt";
    if (!properties.isNull())
      QVERIFY(put(sidecar, properties));
    // A metadata file elsewhere must not be used as a fallback.
    QVERIFY(put(dir + "/payload_properties.txt", "ota_target_version=PLZ110_15.0\n"));
    for (const QString &name : {source, sourceDir + "/ota.zip"})
      QCOMPARE(OugaPackage::payloadDeviceModel(name), expected);
    QCOMPARE(read(source), QByteArray("unchanged source"));
    if (!properties.isNull())
      QCOMPARE(read(sidecar), properties);
  }
  void payloadDeviceModelDoesNotReadDirectory() {
    const QString sidecar = dir + "/payload_properties.txt";
    QVERIFY(QDir().mkpath(sidecar));
    QCOMPARE(OugaPackage::payloadDeviceModel(dir + "/payload.bin"), QString());
  }
  void widgetPayloadModelWarning_data() {
    QTest::addColumn<bool>("cancel");
    QTest::newRow("warning-before-unpack") << false;
    QTest::newRow("cancel-does-not-restart") << true;
  }
  void widgetPayloadModelWarning() {
    QFETCH(bool, cancel);
    QByteArray boot, vendor;
    const QString sourceDir = dir + "/input";
    QVERIFY(QDir().mkpath(sourceDir));
    const QString source = sourceDir + "/payload.bin", output = dir + "/output";
    QVERIFY(put(source, nativePayloadBytes(&boot, &vendor)));
    QVERIFY(put(sourceDir + "/payload_properties.txt", cancel
        ? "ota_target_version=ABC123_15.0\n"
        : "ota_target_version=PJZ110_15.0\n"));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    auto preparation = window.findChild<OugaPreparation *>();
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    auto button = window.findChild<QPushButton *>("UnpackPayloadButton");
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QSignalSpy ready(preparation, &OugaPreparation::prepared);
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    int beats = 0;
    ready.clear();
    QTimer heartbeat;
    heartbeat.setInterval(20);
    connect(&heartbeat, &QTimer::timeout, &window, [&] { ++beats; });
    heartbeat.start();
    QElapsedTimer clock;
    clock.start();
    button->click();
    QTRY_VERIFY_WITH_TIMEOUT(log->toPlainText().contains("5秒后开始解包..."), 2000);
    QVERIFY(window.isBusy());
    QVERIFY(!preparation->busy());
    QVERIFY(!log->toPlainText().contains("开始解包，"));
    QCOMPARE(progress->property("rate").toString(), QString("5秒后开始解包..."));
    QVERIFY(!QFileInfo::exists(output + "/images/boot.img"));
    if (cancel) {
      window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      QVERIFY(!window.isBusy());
      QCOMPARE(ready.count(), 0);
      // A new task completes before the cancelled warning's timer expires.
      QVERIFY(put(sourceDir + "/payload_properties.txt", "FILE_HASH=no-model\n"));
      button->click();
      QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 3000);
      QCOMPARE(ready.count(), 1);
      QTest::qWait(qMax<qint64>(0, 5300 - clock.elapsed()));
      QCOMPARE(ready.count(), 1);
      QVERIFY(!window.isBusy());
      QVERIFY(log->toPlainText().contains("解析刷机包对应机型失败，跳过解析步骤..."));
    } else {
      QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 15000);
      QVERIFY(clock.elapsed() >= 5000);
      QCOMPARE(ready.count(), 1);
    }
    QVERIFY(beats >= 20); // event loop stays alive throughout the warning
    const QString text = log->toPlainText();
    const QString modelMessage = cancel ? "刷机包对应的机型为未知机型..."
                                        : "刷机包对应的机型为一加13...";
    const auto checking = text.indexOf("正在判断刷机包对应的机型...");
    const auto identified = text.indexOf(modelMessage);
    const auto unpacking = text.indexOf("开始解包，");
    QVERIFY(checking >= 0);
    QVERIFY(identified > checking);
    QVERIFY(unpacking > identified);
    QVERIFY(text.contains("Payload解包成功！"));
    QCOMPARE(read(output + "/images/boot.img"), boot);
    QCOMPARE(read(output + "/images/vendor.img"), vendor);
    QCOMPARE(read(source), nativePayloadBytes(&boot, &vendor));
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }
  void sparse_data() {
    QTest::addColumn<int>("fault");
    for (int i = 0; i < 11; ++i)
      QTest::newRow(qPrintable(QString::number(i))) << i;
  }
  void sparse() {
    QFETCH(int, fault);
    auto b = ::sparse();
    switch (fault) {
    case 1:
      b.chop(1);
      break;
    case 2:
      le16(b, 4, 2);
      break;
    case 3:
      le16(b, 8, 27);
      break;
    case 4:
      le16(b, 10, 11);
      break;
    case 5:
      le32(b, 12, 0);
      break;
    case 6:
      le32(b, 16, 2);
      break;
    case 7:
      le16(b, 28, 0xbeef);
      break;
    case 8:
      le32(b, 36, 99);
      break;
    case 9:
      b += 'x';
      break;
    case 10:
      le32(b, 20, 10000001);
      break;
    }
    QString f = dir + "/稀疏 中文.img";
    QVERIFY(put(f, b));
    QString e;
    auto n = OugaPackage::expandedSize(f, &e);
    if (!fault)
      QCOMPARE(n, 512);
    else
      QVERIFY2(n < 0, qPrintable(e));
  }
  void imageCandidates_data() {
    QTest::addColumn<QString>("subdirectory");
    QTest::addColumn<QString>("file");
    QTest::addColumn<bool>("candidate");
    QTest::newRow("empty") << "" << "" << false;
    QTest::newRow("empty-images") << "images" << "" << false;
    QTest::newRow("payload-bin-enumerated") << "" << "payload.bin" << true;
    QTest::newRow("arbitrary-bin-enumerated") << "" << "script.bin" << true;
    QTest::newRow("root-image") << "" << "boot.img" << true;
    QTest::newRow("root-raw") << "" << "boot.raw" << true;
    QTest::newRow("radio-iso") << "RADIO" << "modem.ISO" << false;
    QTest::newRow("radio-sparse") << "RADIO" << "modem.sparse" << false;
    QTest::newRow("uppercase-sparse") << "" << "vendor.SPARSE" << true;
    QTest::newRow("images") << "images" << "boot.img" << false;
    QTest::newRow("IMAGES") << "IMAGES" << "boot.img" << false;
    QTest::newRow("RADIO") << "RADIO" << "modem.img" << false;
    QTest::newRow("rawprogram-needs-validation")
        << "RADIO" << "rawprogram0.xml" << false;
    QTest::newRow("empty-after-sales-needs-validation")
        << "IMAGES/my_company" << "" << false;
    QTest::newRow("after-sales-image")
        << "my_preload" << "candidate.img" << false;
    QTest::newRow("unsupported-nesting") << "unknown" << "boot.img" << false;
  }
  void imageCandidates() {
    QFETCH(QString, subdirectory);
    QFETCH(QString, file);
    QFETCH(bool, candidate);
    const QString directory = QDir(dir).filePath(subdirectory);
    QVERIFY(QDir().mkpath(directory));
    if (!file.isEmpty())
      QVERIFY(put(QDir(directory).filePath(file), "candidate, not validated"));
    QCOMPARE(OugaPackage::hasImageCandidates(dir), candidate);
    QVERIFY(!OugaPackage::hasImageCandidates(dir + "/missing"));
  }
  void scanBoundaries() {
    QString e;
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/payload.bin", "not an image"));
    QVERIFY(put(dir + "/script.bin", "no"));
    QVERIFY(put(dir + "/misc.img", "no"));
    auto p = OugaPackage::scan(dir, &e);
    QCOMPARE(p.size(), 4);
    QCOMPARE(p[0].name, "boot");
    QVERIFY(put(dir + "/boot_b.img", "duplicate"));
    const auto updated = OugaPackage::scan(dir, &e);
    QVERIFY(e.isEmpty());
    QCOMPARE(updated.size(), 5);
    QCOMPARE(updated[1].name, QString("boot_b"));
  }
  void scanWithoutHashThenHashSelected() {
    const QByteArray a(512, 'a'), b(1024, 'b');
    QVERIFY(put(dir + "/boot.img", a));
    QVERIFY(put(dir + "/dtbo.img", b));
    QString e;
    auto images = OugaPackage::scan(dir, &e, {}, false);
    QVERIFY2(e.isEmpty(), qPrintable(e));
    QCOMPARE(images.size(), 2);
    for (auto &i : images) {
      QVERIFY(i.sha256.isEmpty());
      QVERIFY(i.expandedBytes > 0);
      i.selected = i.name == "boot";
    }
    QVERIFY2(OugaPackage::hashImages(&images, &e), qPrintable(e));
    for (const auto &i : images)
      if (i.name == "boot")
        QCOMPARE(i.sha256, QCryptographicHash::hash(a, QCryptographicHash::Sha256));
      else
        QVERIFY(i.sha256.isEmpty());
    for (auto &i : images) {
      i.selected = true;
      i.sha256.clear();
    }
    QVERIFY(put(dir + "/dtbo.img", QByteArray(2048, 'c')));
    QVERIFY(!OugaPackage::hashImages(&images, &e));
    QVERIFY2(e.contains("已变更"), qPrintable(e));
  }
  void referenceImageFormats_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("subdirectory");
    QTest::addColumn<QString>("filename");
    QTest::addColumn<bool>("accepted");
    for (int mode : {0, 1, 2})
      for (const QString folder : {"", "IMAGES", "RADIO", "IMAGES/my_company", "my_company"})
        for (const QString extension : {"img", "bin", "raw", "sparse", "iso"}) {
          const bool sale = mode == 1;
          const bool root = folder.isEmpty();
          const bool accepted = sale
              ? ((folder == "IMAGES" || folder == "RADIO") && (extension == "img" || extension == "iso")) ||
                (folder == "IMAGES/my_company" && extension == "img")
              : root && (mode == 2 ? extension == "img" : extension != "iso");
          QTest::newRow(qPrintable(QString("m%1-%2-%3").arg(mode).arg(folder, extension)))
              << mode << folder << "Boot_B." + extension.toUpper() << accepted;
        }
  }
  void referenceImageFormats() {
    QFETCH(int, mode); QFETCH(QString, subdirectory); QFETCH(QString, filename); QFETCH(bool, accepted);
    const QString folder = QDir(dir).filePath(subdirectory);
    QVERIFY(QDir().mkpath(folder));
    const QString file = QDir(folder).filePath(filename);
    const QByteArray bytes = ::sparse().left(40); // Enumeration never parses image structure.
    QVERIFY(put(file, bytes));
    QString error;
    const auto images = OugaPackage::scan(dir, &error, {}, false, OugaPackage::LoadMode(mode));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(images.size(), accepted ? 1 : 0);
    if (!accepted) return;
    const QString name = mode == 1 ? subdirectory == "IMAGES/my_company" ? "my_company" : "boot_b" : "Boot_B";
    QCOMPARE(images[0].name, name);
    QCOMPARE(images[0].path.toCaseFolded(), QFileInfo(file).absoluteFilePath().toCaseFolded());
    QCOMPARE(images[0].bytes, bytes.size());
    QVERIFY(images[0].sha256.isEmpty());
    QCOMPARE(images[0].selected, mode != 2);
  }
  void referenceHiddenImages_data() {
    QTest::addColumn<int>("mode");
    for (int mode : {0, 1, 2})
      QTest::newRow(qPrintable(QString::number(mode))) << mode;
  }
  void referenceHiddenImages() {
#ifdef Q_OS_WIN
    QFETCH(int, mode);
    const QString folder = mode == 1 ? dir + "/IMAGES" : dir;
    QVERIFY(QDir().mkpath(folder));
    const QString file = folder + "/boot.img";
    QVERIFY(put(file, "boot"));
    const auto native = QDir::toNativeSeparators(file).toStdWString();
    QVERIFY(SetFileAttributesW(native.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
    const auto restore = qScopeGuard([&] { SetFileAttributesW(native.c_str(), FILE_ATTRIBUTE_NORMAL); });
    QString error;
    const auto images = OugaPackage::scan(dir, &error, {}, false, OugaPackage::LoadMode(mode));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(images.size(), 1);
    QCOMPARE(images.first().name, QString("boot"));
    QCOMPARE(images.first().path, file);
    if (mode != 1) QVERIFY(OugaPackage::hasImageCandidates(dir));
#else
    QSKIP("Native Windows file attributes");
#endif
  }
  void referenceImageFormatBoundaries() {
    QString error;
    for (const QString name : {"boot.raw", "boot.sparse", "boot_b.img", "misc.img", "frp.raw", "metadata.bin", "payload.bin"})
      QVERIFY(put(dir + "/" + name, name == "boot.raw" ? QByteArray() : ::sparse().left(40)));
    const auto images = OugaPackage::scan(dir, &error, {}, false);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(images.size(), 7);
    QStringList names;
    for (const auto &image : images) names << image.name;
    QCOMPARE(names.count("boot"), 2);
    QVERIFY(names.contains("boot_b"));
    QVERIFY(names.contains("misc"));
    QVERIFY(names.contains("frp"));
    QVERIFY(names.contains("metadata"));
    QVERIFY(names.contains("payload"));
  }
  void referenceSaleLoaderPriority() {
    for (const QString folder : {"IMAGES/my_company", "IMAGES/my_preload", "IMAGES/my_stock", "IMAGES/unknown", "RADIO/my_stock"})
      QVERIFY(QDir().mkpath(dir + "/" + folder));
    for (const QString file : {"boot.img", "IMAGES/my_company/z.img", "IMAGES/my_company/a.img",
          "IMAGES/my_company/candidate.raw", "IMAGES/my_company.img", "IMAGES/my_company_extra.iso",
          "IMAGES/my_preload.raw", "IMAGES/boot.img", "IMAGES/userdata.img", "IMAGES/metadata.iso",
          "IMAGES/misc.img", "IMAGES/unknown/ignored.img", "RADIO/my_company.img", "RADIO/boot.img",
          "RADIO/modem.iso", "RADIO/my_stock/ignored.img"})
      QVERIFY(put(dir + "/" + file, "image"));
    QVERIFY(put(dir + "/IMAGES/rawprogram0.xml", "malformed XML is ignored"));
    QString error;
    const auto images = OugaPackage::scan(dir, &error, {}, false, OugaPackage::LoadMode::AfterSales);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QStringList names;
    for (const auto &image : images) { names << image.name; QVERIFY(image.selected); }
    QCOMPARE(names, QStringList({"my_company", "boot", "misc", "boot", "modem", "my_company"}));
    const auto first = QDir(dir + "/IMAGES/my_company").entryInfoList({"*.img"}, QDir::Files, QDir::NoSort).first();
    QCOMPARE(images.first().path, first.absoluteFilePath());
    // Same target names in RADIO are retained even when IMAGES has a preferred subfolder.
    QCOMPARE(names.count("my_company"), 2);
    QCOMPARE(names.count("boot"), 2);
  }
  void parallelScanKeepsHashesAndOrder() {
    const QStringList names = {"boot", "vendor", "system"};
    for (const QString &name : names)
      QVERIFY(put(dir + "/" + name + ".img", QByteArray(1024 * 1024, name.at(0).toLatin1())));
    QString error;
    const auto images = OugaPackage::scan(dir, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(images.size(), 3);
    QStringList sorted = names;
    sorted.sort();
    for (int i = 0; i < images.size(); ++i) {
      QCOMPARE(images[i].name, sorted[i]);
      QCOMPARE(images[i].sha256, QCryptographicHash::hash(
          QByteArray(1024 * 1024, sorted[i].at(0).toLatin1()), QCryptographicHash::Sha256));
    }
    QVERIFY(put(dir + "/vendor.img", QByteArray()));
    const auto emptyImage = OugaPackage::scan(dir, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(emptyImage.size(), 3);
    QCOMPARE(emptyImage.last().bytes, 0);
  }
  void payloadExcludedImageStillVerified_data() {
    QTest::addColumn<bool>("corrupt");
    QTest::newRow("excluded-valid") << false;
    QTest::newRow("excluded-corrupt") << true;
  }
  void payloadExcludedImageStillVerified() {
    QFETCH(bool, corrupt);
    const QString file = dir + "/payload.bin";
    const QString output = dir + (corrupt ? "-excluded-corrupt" : "-excluded-ok");
    QVERIFY(put(file, payloadContainer(payloadPartition("boot", 0) + payloadPartition("misc", 0))));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished), ready(&prep, &OugaPreparation::prepared);
    prep.payload(QCoreApplication::applicationFilePath(), file, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
    QCOMPARE(done[0][0].toBool(), !corrupt);
    QCOMPARE(ready.size(), corrupt ? 0 : 1);
    if (!corrupt) {
      const auto images = qvariant_cast<QVector<Ouga::Partition>>(ready[0][0]);
      QCOMPARE(images.size(), 2);
      QCOMPARE(images[0].name, "boot");
      QCOMPARE(images[0].sha256, QCryptographicHash::hash(QByteArray(512, 'p'), QCryptographicHash::Sha256));
      QCOMPARE(images[1].name, "misc");
      QVERIFY(!images[0].selected && !images[1].selected);
    } else
      QVERIFY(done[0][1].toString().contains("SHA-256"));
  }
  void rawprogram_data() {
    QTest::addColumn<QString>("extra");
    QTest::addColumn<bool>("valid");
    QTest::newRow("whole") << "file_sector_offset=\"0\"" << true;
    QTest::newRow("offset") << "file_sector_offset=\"1\"" << false;
    QTest::newRow("garbage-offset") << "file_sector_offset=\"oops\"" << false;
    QTest::newRow("partial")
        << "num_partition_sectors=\"2\" SECTOR_SIZE_IN_BYTES=\"512\"" << false;
  }
  void rawprogram() {
    QFETCH(QString, extra);
    QFETCH(bool, valid);
    Q_UNUSED(valid);
    QVERIFY(put(dir + "/known.bin", QByteArray(512, 0)));
    const QString xml = "<data><program label=\"boot\" filename=\"known.bin\" " + extra + "/></data>";
    QVERIFY(put(dir + "/rawprogram0.xml", xml.toUtf8()));
    QString error;
    const auto images = OugaPackage::scan(dir, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(images.size(), 1);
    QCOMPARE(images.first().name, QString("known"));
    QCOMPARE(images.first().path, dir + "/known.bin");
  }
  void traversalAndAmbiguity() {
    QString error;
    QVERIFY(put(dir + "/rawprogram0.xml", "<data><program label=\"boot\" filename=\"../outside.bin\"/></data>"));
    QVERIFY(OugaPackage::scan(dir, &error).isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(QDir().mkpath(dir + "/IMAGES/my_company"));
    QVERIFY(put(dir + "/IMAGES/my_company/first.img", "1"));
    QVERIFY(put(dir + "/IMAGES/my_company/second.img", "2"));
    const auto images = OugaPackage::scan(dir, &error, {}, false, OugaPackage::LoadMode::AfterSales);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(images.size(), 1);
    QCOMPARE(images.first().name, QString("my_company"));
  }
  void archive_data() {
    QTest::addColumn<QString>("entry");
    QTest::addColumn<bool>("ok");
    QTest::newRow("safe") << "Path = IMAGES/boot.img\nAttributes = A\n" << true;
    for (const QString p : {"../escape", "C:/boot.img", "/root", "dir/NUL.img",
                            "boot.img:stream", "dir/file. ", "dir/../boot.img"})
      QTest::newRow(qPrintable(p)) << "Path = " + p + "\n" << false;
    QTest::newRow("symlink") << "Path = alias\nSymbolic Link = ../elsewhere\n"
                             << false;
    QTest::newRow("case-alias") << "Path = boot.img\n\nPath = BOOT.IMG\n"
                                << false;
    QTest::newRow("file-parent")
        << "Path = folder\nAttributes = A\n\nPath = folder/boot.img\n"
        << false;
    QTest::newRow("directory-parent")
        << "Path = folder\nFolder = +\n\nPath = folder/boot.img\n"
        << true;
    QTest::newRow("dot-alias") << "Path = folder/./boot.img\n" << false;
    QTest::newRow("control") << QString("Path = boot") + QChar(1) + ".img\n"
                             << false;
    QTest::newRow("unix-link") << "Path = alias\nMode = lrwxrwxrwx\n" << false;
  }
  void archive() {
    QFETCH(QString, entry);
    QFETCH(bool, ok);
    QString e;
    QCOMPARE(OugaPackage::safeArchiveListing(entry, &e), ok);
  }
  void independentSparseConversion() {
    QString source = dir + "/source.img", dest = dir + "/copy.img", e;
    auto b = ::sparse();
    QVERIFY(put(source, b));
    QVERIFY2(OugaPackage::toRaw(source, dest, 4096, &e), qPrintable(e));
    QCOMPARE(read(source), b);
    QCOMPARE(QFileInfo(dest).size(), 4096);
    QVERIFY(!OugaPackage::toRaw(source, dest, 4096, &e));
  }
  void payloadAndArb() {
    QString f = dir + "/payload.bin", e;
    QVERIFY(put(f, payloadBytes()));
    QVector<OugaPayloadEntry> ps;
    bool delta;
    QVERIFY(OugaPackage::payloadManifest(f, &ps, &delta, &e));
    QVERIFY(!delta);
    QCOMPARE(ps[0].name, "boot");
    QVERIFY(put(f, payloadBytes(true)));
    QVERIFY(OugaPackage::payloadManifest(f, &ps, &delta, &e));
    QVERIFY(delta);
    QCOMPARE(ps[0].oldSize, quint64(512));
    QVERIFY(put(f, arb(9)));
    quint32 v = 0;
    QVERIFY2(OugaPackage::readArb(f, &v, &e), qPrintable(e));
    QCOMPARE(v, quint32(9));
    QVERIFY(put(f, QByteArray(64, 0)));
    QVERIFY(!OugaPackage::readArb(f, &v, &e));
  }
  void payloadClassification_data() {
    QTest::addColumn<int>("type");
    QTest::addColumn<quint64>("minorVersion");
    QTest::addColumn<bool>("oldMetadata");
    QTest::addColumn<QByteArray>("operationExtras");
    QTest::addColumn<bool>("requiresOldImage");
    QTest::addColumn<bool>("valid");
    for (int type : {0, 1, 6, 7, 8, 14})
      QTest::newRow(qPrintable(QString("full-type-%1-minor9").arg(type)))
          << type << quint64(9) << false << QByteArray() << false << true;
    QTest::newRow("full-with-old-metadata")
        << 8 << quint64(9) << true << QByteArray() << false << true;
    for (int type : {2, 3, 4, 5, 9, 10, 11, 12, 13})
      QTest::newRow(qPrintable(QString("source-type-%1-minor0").arg(type)))
          << type << quint64(0) << true << QByteArray() << true << true;
    QTest::newRow("source-without-old-metadata")
        << 4 << quint64(0) << false << QByteArray() << true << true;
    QTest::newRow("source-hash")
        << 0 << quint64(0) << true << pb(9, QByteArray(32, 's')) << true << true;
    QTest::newRow("source-extents")
        << 0 << quint64(0) << true << pb(4, vi(8) + vi(0) + vi(16) + vi(1))
        << true << true;
    QTest::newRow("source-length")
        << 0 << quint64(0) << true << (vi(5 << 3) + vi(512)) << true << true;
    QTest::newRow("empty-source-metadata")
        << 0 << quint64(9) << true << (pb(9, {}) + vi(5 << 3) + vi(0))
        << false << true;
    QTest::newRow("unknown-operation")
        << 15 << quint64(9) << false << QByteArray() << false << false;
    QTest::newRow("missing-operation-type")
        << -1 << quint64(9) << false << QByteArray() << false << false;
    QTest::newRow("wrong-type-wire")
        << -1 << quint64(9) << false << pb(1, "not-an-enum") << false << false;
    QTest::newRow("truncated-operation")
        << 0 << quint64(9) << false << QByteArray(1, char(0x80)) << false << false;
  }
  void payloadClassification() {
    QFETCH(int, type);
    QFETCH(quint64, minorVersion);
    QFETCH(bool, oldMetadata);
    QFETCH(QByteArray, operationExtras);
    QFETCH(bool, requiresOldImage);
    QFETCH(bool, valid);
    const QByteArray bytes = payloadContainer(
        payloadPartition("boot", type, oldMetadata, operationExtras) +
        vi(12 << 3) + vi(minorVersion));
    const QString file = dir + "/payload.bin";
    QVERIFY(put(file, bytes));
    QVector<OugaPayloadEntry> entries;
    bool delta = false;
    QString error;
    QCOMPARE(OugaPackage::payloadManifest(file, &entries, &delta, &error), valid);
    if (valid) {
      QCOMPARE(entries.size(), 1);
      QCOMPARE(delta, requiresOldImage);
      QCOMPARE(entries[0].requiresOldImage, requiresOldImage);
      QCOMPARE(entries[0].oldSize, oldMetadata ? quint64(512) : quint64(0));
    } else {
      QVERIFY(!error.isEmpty());
    }
    QCOMPARE(read(file), bytes);
  }
  void superDefinition() {
    auto im = image("system");
    QJsonObject def{
        {"block_devices",
         QJsonArray{QJsonObject{
             {"name", "super"}, {"size", "8388608"}, {"alignment", "4096"}}}},
        {"groups",
         QJsonArray{QJsonObject{{"name", "g"}, {"maximum_size", "4194304"}}}},
        {"partitions", QJsonArray{QJsonObject{{"name", "system_a"},
                                              {"size", "4096"},
                                              {"group_name", "g"},
                                              {"path", "system.img"}}}}};
    QString file = dir + "/super_def.json";
    QVERIFY(put(file, QJsonDocument(def).toJson()));
    QStringList args;
    QSet<QString> merged;
    QString e;
    QVERIFY2(
        OugaPackage::lpmakeArguments(dir, dir + "/out.img", &args, &merged, &e),
        qPrintable(e));
    QVERIFY(args.contains("system_a:readonly:4096:g"));
    QVERIFY(merged.contains("system"));
    auto hash = OugaPackage::digest(im.path, &e);
    def["groups"] =
        QJsonArray{QJsonObject{{"name", "g"}, {"maximum_size", "512"}}};
    QVERIFY(put(file, QJsonDocument(def).toJson()));
    QVERIFY(!OugaPackage::lpmakeArguments(dir, dir + "/out.img", &args, &merged,
                                          &e));
    QCOMPARE(hash, OugaPackage::digest(im.path, &e));
  }
  // Independent oracle: SMT/Violet SuperMaker skips the implicit default
  // group, resolves group_name -> group -> default, and strips IMAGES only
  // when the normal image path is missing.
  void referenceSuperGroups_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("accepted");
    for (const QString value : {"implicit-default", "explicit-default",
                               "default-without-size", "legacy-default",
                               "named-unlimited", "named-bounded",
                               "group-name-precedence", "mixed-default"})
      QTest::newRow(qPrintable(value)) << value << true;
    for (const QString value : {"duplicate-default", "duplicate-named",
                               "unknown-group", "bad-group-size",
                               "oversized-group", "insufficient-group"})
      QTest::newRow(qPrintable(value)) << value << false;
  }
  void referenceSuperGroups() {
    QFETCH(QString, scenario);
    QFETCH(bool, accepted);
    QVERIFY(put(dir + "/system.img", QByteArray(512, 's')));
    QJsonArray groups;
    QJsonObject part{{"name", "system_a"}, {"size", "4096"},
                     {"path", "system.img"}};
    if (scenario.contains("default") && scenario != "implicit-default") {
      QJsonObject group{{"name", "default"}, {"maximum_size", "0"}};
      if (scenario == "default-without-size") group.remove("maximum_size");
      groups.append(group);
      if (scenario == "duplicate-default") groups.append(group);
      if (scenario == "legacy-default") part["group"] = "default";
      else part["group_name"] = "default";
    }
    const bool named = scenario.startsWith("named-") ||
        scenario == "group-name-precedence" || scenario == "mixed-default" ||
        scenario == "duplicate-named" || scenario == "bad-group-size" ||
        scenario == "oversized-group" || scenario == "insufficient-group";
    QString maximum = scenario == "named-unlimited" ? "0" : "4194304";
    if (scenario == "bad-group-size") maximum = "bad";
    if (scenario == "oversized-group") maximum = "8388609";
    if (scenario == "insufficient-group") maximum = "512";
    if (named) {
      QJsonObject group{{"name", "g"}, {"maximum_size", maximum}};
      groups.append(group);
      if (scenario == "duplicate-named") groups.append(group);
      if (scenario != "mixed-default") part["group_name"] = "g";
      if (scenario == "group-name-precedence") part["group"] = "default";
    }
    if (scenario == "unknown-group") part["group_name"] = "missing";
    QJsonObject def{
        {"block_devices", QJsonArray{QJsonObject{{"name", "super"},
            {"size", "8388608"}, {"alignment", "4096"}}}},
        {"groups", groups}, {"partitions", QJsonArray{part}}};
    const QByteArray original = QJsonDocument(def).toJson();
    const QString path = dir + "/super_def.json";
    QVERIFY(put(path, original));
    QStringList args;
    QSet<QString> merged;
    QString error;
    QCOMPARE(OugaPackage::lpmakeArguments(dir, dir + "/out.img", &args,
                                         &merged, &error), accepted);
    QCOMPARE(read(path), original);
    QCOMPARE(read(dir + "/system.img"), QByteArray(512, 's'));
    if (!accepted) {
      QVERIFY2(!error.isEmpty(), qPrintable(scenario));
      return;
    }
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QStringList expected{"--metadata-size", "65536", "--metadata-slots", "2",
        "--block-size", "4096", "--super-name", "super", "--device",
        "super:8388608:4096:0", "--sparse", "--output", dir + "/out.img"};
    if (named) expected << "--group" << "g:" + maximum;
    const QString group = named && scenario != "mixed-default" ? "g" : "default";
    expected << "--partition" << "system_a:readonly:4096:" + group
             << "--image" << "system_a=" + QFileInfo(dir + "/system.img").canonicalFilePath();
    QCOMPARE(args, expected);
    QCOMPARE(merged, QSet<QString>{"system"});
  }
  void referenceSuperPaths_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("accepted");
    for (const QString value : {"normal", "windows-separators", "flattened",
                               "normal-wins", "meta-relative"})
      QTest::newRow(qPrintable(value)) << value << true;
    for (const QString value : {"missing", "outside", "duplicate-defs",
                               "ambiguous-relative", "oversized-image"})
      QTest::newRow(qPrintable(value)) << value << false;
  }
  void referenceSuperPaths() {
    QFETCH(QString, scenario);
    QFETCH(bool, accepted);
    const QString root = dir + "/售后 包";
    QVERIFY(QDir().mkpath(root + "/IMAGES"));
    QVERIFY(QDir().mkpath(root + "/META"));
    QString source = root + "/IMAGES/system.img";
    QString relative = "IMAGES/system.img";
    QString json = root + "/super_def.json";
    if (scenario == "windows-separators") relative = "IMAGES\\system.img";
    if (scenario == "flattened") source = root + "/system.img";
    if (scenario == "meta-relative" || scenario == "ambiguous-relative") {
      relative = "system.img";
      json = root + "/META/super_def.json";
      source = root + "/META/system.img";
      if (scenario == "ambiguous-relative")
        QVERIFY(put(root + "/system.img", QByteArray(512, 'a')));
    }
    if (scenario == "outside") {
      relative = "../outside.img";
      source = dir + "/outside.img";
    }
    if (scenario != "missing")
      QVERIFY(put(source, QByteArray(scenario == "oversized-image" ? 8192 : 512, 's')));
    if (scenario == "normal-wins")
      QVERIFY(put(root + "/system.img", QByteArray(512, 'f')));
    QJsonObject def{
        {"block_devices", QJsonArray{QJsonObject{{"name", "super"},
            {"size", "8388608"}, {"alignment", "4096"}}}},
        {"groups", QJsonArray{QJsonObject{{"name", "g"}, {"maximum_size", "4194304"}}}},
        {"partitions", QJsonArray{QJsonObject{{"name", "system_a"},
            {"size", "4096"}, {"group_name", "g"}, {"path", relative}}}}};
    const QByteArray bytes = QJsonDocument(def).toJson();
    QVERIFY(put(json, bytes));
    if (scenario == "duplicate-defs")
      QVERIFY(put(root + "/META/super_def.json", bytes));
    QStringList args;
    QSet<QString> merged;
    QString error;
    QCOMPARE(OugaPackage::lpmakeArguments(root, dir + "/out.img", &args,
                                         &merged, &error), accepted);
    QCOMPARE(read(json), bytes);
    if (!accepted) {
      QVERIFY(!error.isEmpty());
      return;
    }
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(args.value(args.indexOf("--image") + 1),
             "system_a=" + QFileInfo(source).canonicalFilePath());
    QCOMPARE(merged, QSet<QString>{"system"});
    QCOMPARE(read(source), QByteArray(512, 's'));
  }
  void referenceSuperNative_data() {
    QTest::addColumn<QString>("group");
    QTest::addColumn<bool>("flattened");
    QTest::addColumn<bool>("afterSales");
    for (const QString group : {"implicit", "default", "bounded", "unlimited"})
      for (bool flattened : {false, true})
        for (bool afterSales : {false, true})
          QTest::newRow(qPrintable(group + (flattened ? "-flat" : "-images") +
                                    (afterSales ? "-sale" : "-isolated")))
              << group << flattened << afterSales;
  }
  void referenceSuperNative() {
    // Opt-in local image construction only. Never substitute a device tool.
    const QString tool = qEnvironmentVariable("ORANGE_TEST_LPMAKE");
    if (tool.isEmpty()) QSKIP("Set ORANGE_TEST_LPMAKE for local Super tool validation");
    QVERIFY(QFileInfo(tool).isExecutable());
    QFETCH(QString, group);
    QFETCH(bool, flattened);
    QFETCH(bool, afterSales);
    const QString root = dir + "/售后 包";
    const QString output = afterSales ? root + "/IMAGES" : dir + "/output";
    QVERIFY(QDir().mkpath(root + "/IMAGES"));
    const QString source = root + (flattened ? "/system.img" : "/IMAGES/system.img");
    const QByteArray content(512, 's');
    QVERIFY(put(source, content));
    QJsonArray groups;
    if (group != "implicit")
      groups.append(QJsonObject{{"name", group == "default" ? "default" : "g"},
          {"maximum_size", group == "bounded" ? "4194304" : "0"}});
    QJsonObject part{{"name", "system_a"}, {"size", "4096"},
                     {"path", "IMAGES/system.img"}};
    if (group != "implicit") part["group_name"] = group == "default" ? "default" : "g";
    QJsonObject def{
        {"block_devices", QJsonArray{QJsonObject{{"name", "super"},
            {"size", "8388608"}, {"alignment", "4096"}}}},
        {"groups", groups}, {"partitions", QJsonArray{part}}};
    const QByteArray original = QJsonDocument(def).toJson();
    QVERIFY(put(root + "/super_def.json", original));
    if (afterSales) {
      QVERIFY(put(output + "/super.img", superBytes()));
      QVERIFY(put(output + "/system_a.img", "processed"));
      QVERIFY(put(output + "/my_company.img", "my"));
      QVERIFY(QDir().mkpath(output + "/my_preload"));
      QVERIFY(put(output + "/my_preload/file", "my"));
      QVERIFY(QDir().mkpath(output + "/system_a"));
      QVERIFY(put(output + "/system_a/file", "processed"));
      QVERIFY(put(output + "/rawprogram0_BLANK_GPT.xml", "xml"));
      QVERIFY(put(output + "/rawprogram1_WIPE_PARTITIONS.xml", "xml"));
      QVERIFY(put(output + "/rawprogram0.xml", "<data/>"));
      QVERIFY(put(output + "/boot.img", QByteArray(512, 'b')));
    }
    OugaPreparation preparation;
    QSignalSpy done(&preparation, &OugaPreparation::finished);
    QSignalSpy ready(&preparation, &OugaPreparation::prepared);
    QString logs;
    connect(&preparation, &OugaPreparation::log, this,
            [&logs](const QString &message) { logs += message + '\n'; });
    preparation.makeSuper(tool, root, output, afterSales);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY2(done[0][0].toBool(), qPrintable(logs + done[0][1].toString()));
    QCOMPARE(ready.count(), 1);
    QCOMPARE(read(source), content);
    QCOMPARE(read(root + "/super_def.json"), original);
    Partition super;
    QString error;
    QVERIFY2(OugaPackage::inspect("super", output + "/super.img", &super, &error),
             qPrintable(error));
    QCOMPARE(super.merged, QSet<QString>{"system"});
    QVERIFY(super.expandedBytes > 4096);
    const auto prepared = qvariant_cast<QVector<Partition>>(ready[0][0]);
    QCOMPARE(prepared.size(), afterSales ? (flattened ? 2 : 3) : (flattened ? 2 : 1));
    QCOMPARE(std::any_of(prepared.cbegin(), prepared.cend(),
                       [](const Partition &image) { return image.name == "system"; }),
             afterSales ? !flattened : flattened);
    QVERIFY(std::any_of(prepared.cbegin(), prepared.cend(),
                       [](const Partition &image) { return image.name == "super"; }));
    QVERIFY(QDir(output).entryList({".violet-super-*"}, QDir::Dirs | QDir::Hidden).isEmpty());
    if (afterSales) {
      QVERIFY(QFileInfo(root + "/violet").isFile());
      QCOMPARE(read(root + "/violet"), QByteArray());
      for (const QString name : {"system_a.img", "system_a", "my_company.img", "my_preload",
                                 "rawprogram0_BLANK_GPT.xml", "rawprogram1_WIPE_PARTITIONS.xml"})
        QVERIFY2(!QFileInfo::exists(output + '/' + name), qPrintable(name));
      QCOMPARE(read(output + "/rawprogram0.xml"), QByteArray("<data/>"));
      QCOMPARE(read(output + "/boot.img"), QByteArray(512, 'b'));
    }
  }
  void sequences_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<QString>("target");
    for (int mode = 0; mode <= 6; ++mode)
      for (int platform = 1; platform <= 2; ++platform)
        for (QString slot : {"a", "b"})
          for (QString target :
               (mode == 1 ? QStringList{"a", "b"} : QStringList{""})) {
            if (mode == 3 && platform == 2)
              continue;
            QString label = QString("mode%1-p%2-%3-to%4")
                                .arg(mode)
                                .arg(platform)
                                .arg(slot, target);
            QTest::newRow(qPrintable(label))
                << mode << platform << slot << target;
          }
  }
  void sequences() {
    QFETCH(int, mode);
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(QString, target);
    auto m = FlashMode(mode);
    auto pf = Platform(platform);
    Device d = fixtureDevice(pf, slot,
                             m != FlashMode::RepairFastbootd &&
                                 m != FlashMode::AfterSalesBootloader);
    Options o = options(m, pf);
    o.targetSlot = target;
    auto ps = images();
    if (m == FlashMode::RepairFastbootd ||
        m == FlashMode::AfterSalesBootloader) {
      ps.clear();
      for (const auto &n : criticalImages(pf))
        ps << image(n);
      if (m == FlashMode::AfterSalesBootloader) {
        ps << image("system");
        ps << image("super", superBytes());
      }
    }
    Plan p;
    QString e;
    QVERIFY2(OugaFlashPlanner::build(ps, d, o, &p, &e), qPrintable(e));
    auto cmds = commands(p);
    int writes = 0;
    QSet<QString> targets;
    for (const auto &s : p.steps) {
      if (!s.image.isEmpty()) {
        ++writes;
        QVERIFY(!targets.contains(s.target));
        targets.insert(s.target);
      }
      if (s.arguments.contains("frp")) {
        QCOMPARE(s.arguments, QStringList({"erase", "frp"}));
        QVERIFY(s.userspace);
        QVERIFY(m != FlashMode::RepairFastbootd);
      }
      QVERIFY(!s.arguments.contains("misc"));
      QVERIFY(!s.arguments.contains("flashing"));
    }
    QCOMPARE(p.flashCount, writes);
    QCOMPARE(
        m == FlashMode::AfterSalesFastbootd ? p.totalBytes - 512 : p.totalBytes,
        std::accumulate(p.steps.cbegin(), p.steps.cend(), qint64(0),
                        [](qint64 v, const Step &s) { return v + s.bytes; }));
    if (m == FlashMode::RepairFastbootd) {
      QCOMPARE(writes, criticalImages(pf).size() * 2);
      QVERIFY(!p.options.clearData);
      QVERIFY(!p.options.autoReboot);
      QVERIFY(p.steps.last().kind == Step::ModeSwitch);
      return;
    }
    if (m == FlashMode::AfterSalesBootloader) {
      QCOMPARE(cmds.first(), "erase super");
      QCOMPARE(cmds[1], "flash super");
      QCOMPARE(p.steps[2].waitMs, 120000);
      QVERIFY(p.steps[3].kind == Step::Checkpoint);
      QVERIFY(!targets.contains("system_a"));
      return;
    }
    const QString finalSlot = m == FlashMode::Force       ? "a"
                              : m == FlashMode::BothSlots ? target
                              : m == FlashMode::OnlyFastbootd
                                  ? (slot == "a" ? "b" : "a")
                                  : slot;
    QCOMPARE(p.options.targetSlot, finalSlot);
    QVERIFY(targets.contains("system_" + finalSlot));
    QVERIFY(!targets.contains(
        "system_" + (finalSlot == "a" ? QString("b") : QString("a"))));
    QCOMPARE(targets.contains("persist"), m != FlashMode::AfterSalesFastbootd);
    if (m == FlashMode::BothSlots) {
      QVERIFY(targets.contains("boot_a"));
      QVERIFY(targets.contains("boot_b"));
    }
    if (m == FlashMode::OnlyFastbootd) {
      for (const auto &s : p.steps)
        QVERIFY(s.userspace);
      QCOMPARE(p.steps[0].waitMs, 5000);
      QVERIFY(!cmds.contains("reboot bootloader"));
      QVERIFY(targets.contains("modem_" + finalSlot));
    } else if (pf == Platform::Qualcomm || m == FlashMode::BothSlots ||
               m == FlashMode::AfterSalesFastbootd) {
      QVERIFY(targets.contains("modem_a"));
      QVERIFY(targets.contains("modem_b"));
      if (pf == Platform::Qualcomm)
        QVERIFY(cmds.indexOf("reboot bootloader") <
                cmds.indexOf("flash modem_a"));
    }
    if (m == FlashMode::Force && slot == "b") {
      QVERIFY(cmds.indexOf("flash boot_a") < cmds.indexOf("set_active a"));
      QVERIFY(cmds.indexOf("set_active a") <
              cmds.indexOf("delete-logical-partition system_a"));
    }
    if (m == FlashMode::BothSlots && slot == target)
      for (const auto &c : cmds)
        QVERIFY(!c.startsWith("set_active") &&
                !c.startsWith("create-logical-partition"));
  }
  void targetRouting_data() {
    QTest::addColumn<QStringList>("partitions");
    QTest::addColumn<QString>("hasSlot");
    QTest::addColumn<QString>("source");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<QString>("target");
    const QStringList dual = {"boot_a", "boot_b"};
    QTest::newRow("source-b-to-a")
        << dual << "yes" << "BOOT_B.IMG" << "a" << "boot_a";
    QTest::newRow("source-a-to-b")
        << dual << "" << "boot_a.bin" << "b" << "boot_b";
    QTest::newRow("slotless-once") << QStringList{"persist"} << "no"
                                   << "persist_b.img" << "b" << "persist";
    QTest::newRow("one-present-slot")
        << QStringList{"boot_a"} << "yes" << "boot" << "a" << "boot_a";
    QTest::newRow("missing-other-slot")
        << QStringList{"boot_a"} << "yes" << "boot" << "b" << "";
    QTest::newRow("mixed-table")
        << QStringList{"boot", "boot_a", "boot_b"} << "" << "boot" << "a" << "boot_a";
    QTest::newRow("slotless-with-yes")
        << QStringList{"boot"} << "yes" << "boot" << "a" << "boot";
    QTest::newRow("slotted-with-no") << dual << "no" << "boot" << "a" << "boot_a";
    QTest::newRow("unknown-has-slot")
        << dual << "unknown" << "boot" << "a" << "boot_a";
    QTest::newRow("plain-fallback-with-other-slot")
        << QStringList{"boot", "boot_a"} << "yes" << "boot" << "b" << "boot";
    QTest::newRow("missing-target")
        << QStringList{} << "" << "boot" << "a" << "";
    QTest::newRow("invalid-slot") << dual << "yes" << "boot" << "c" << "";
    QTest::newRow("unsafe-name") << dual << "yes" << "../boot.img" << "a" << "";
  }
  void targetRouting() {
    QFETCH(QStringList, partitions);
    QFETCH(QString, hasSlot);
    QFETCH(QString, source);
    QFETCH(QString, slot);
    QFETCH(QString, target);
    Device device;
    for (const QString &name : partitions)
      device.partitions.insert(name);
    if (!hasSlot.isEmpty())
      device.variables["has-slot:" + baseName(source)] = hasSlot;
    QString error = "stale";
    QCOMPARE(device.targetPartition(source, slot, &error), target);
    QCOMPARE(error.isEmpty(), !target.isEmpty());
  }
  void sharedRules() {
    QCOMPARE(Ouga::criticalImages(Platform::Qualcomm), criticalImages(Platform::Qualcomm));
    QCOMPARE(Ouga::criticalImages(Platform::MediaTek), criticalImages(Platform::MediaTek));
    QCOMPARE(criticalExtractionImages(Platform::Qualcomm),
             QStringList({"boot", "recovery", "dtbo", "modem", "vbmeta", "vendor_boot",
                          "init_boot", "vbmeta_system", "vbmeta_vendor"}));
    QCOMPARE(criticalExtractionImages(Platform::MediaTek),
             QStringList({"boot", "init_boot", "dtbo", "lk", "vbmeta", "vendor_boot",
                          "vbmeta_system", "vbmeta_vendor"}));
    QVERIFY(criticalExtractionImages(Platform::Unknown).isEmpty());
    QVERIFY(criticalExtractionImages(Platform(99)).isEmpty());
    QVERIFY(Ouga::criticalImages(Platform::Unknown).isEmpty());
    QVERIFY(Ouga::criticalImages(Platform(99)).isEmpty());
    for (int i = 0; i <= 6; ++i) {
      const FlashMode mode = FlashMode(i);
      QCOMPARE(needsAdditionalImages(mode), i == 1 || i == 2 || i == 3);
      QCOMPARE(startsInFastbootd(mode), i != 4 && i != 5);
    }
    for (const QString name :
         {"frp.img", "misc_b.img", "USERDATA_A", "metadata", "super_empty",
          "payload.bin", "gpt_backup", "prog_firehose"})
      QVERIFY2(blockedImageName(name), qPrintable(name));
    for (const QString name : {"boot", "modem", "modem_backup", "my_custom"})
      QVERIFY2(!blockedImageName(name), qPrintable(name));
  }
  void snapshotRules() {
    const Device original = fixtureDevice();
    Device changed = original;
    QVERIFY(original.sameLayout(changed));
    QVERIFY(original.sameSnapshot(changed));
    changed.variables["version-bootloader"] = "transient-version";
    QVERIFY(original.sameSnapshot(changed));
    changed.variables["has-slot:boot"] = "yes";
    QVERIFY(!original.sameLayout(changed));
    QVERIFY(!original.sameSnapshot(changed));
    changed = original;
    changed.sizes["boot_a"] += 512;
    QVERIFY(!original.sameLayout(changed));
    changed = original;
    changed.logical.insert("my_custom_a");
    QVERIFY(!original.sameLayout(changed));
    QVERIFY(changed.isLogical("my_custom"));
    QVERIFY(!original.isLogical("my_custom"));
    QVERIFY(original.isLogical("system_a.img"));
    changed = original;
    changed.partitions.remove("persist");
    QVERIFY(!original.sameLayout(changed));
    changed = original;
    changed.slot = "b";
    QVERIFY(original.sameLayout(changed));
    QVERIFY(!original.sameSnapshot(changed));
    changed = original;
    changed.variables["serialno"] = "OTHER";
    QVERIFY(!original.sameSnapshot(changed));
    changed = original;
    changed.unlockKnown = false;
    QVERIFY(!original.sameSnapshot(changed));
  }
  void deterministicOrderAndProgress() {
    QVector<Partition> ps = {image("boot", QByteArray(4096, 'b')),
                             image("system", QByteArray(1024, 's')),
                             image("persist", QByteArray(512, 'p')),
                             image("modem", QByteArray(256, 'm')),
                             image("vbmeta", QByteArray(128, 'v'))};
    Plan first, second;
    QString error;
    const auto device = fixtureDevice();
    QVERIFY2(OugaFlashPlanner::build(ps, device, options(), &first, &error),
             qPrintable(error));
    std::reverse(ps.begin(), ps.end());
    QVERIFY2(OugaFlashPlanner::build(ps, device, options(), &second, &error),
             qPrintable(error));
    QCOMPARE(planText(first), planText(second));
    QStringList writes;
    for (const QString &cmd : commands(first))
      if (cmd.startsWith("flash "))
        writes << cmd;
    QCOMPARE(writes,
             QStringList({"flash vbmeta_a", "flash persist", "flash system_a",
                          "flash boot_a", "flash modem_a", "flash modem_b"}));
    QCOMPARE(first.flashCount, 6);
    QCOMPARE(first.totalBytes, qint64(128 + 512 + 1024 + 4096 + 256));
    ps = {image("boot", QByteArray(1024, 'b')),
          image("system", QByteArray(1536, 's')),
          image("persist", QByteArray(512, 'p')),
          image("my_company"),
          image("my_preload"),
          image("modem", QByteArray(256, 'm'))};
    auto opts = options(FlashMode::BothSlots);
    opts.targetSlot = "a";
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &second, &error),
             qPrintable(error));
    QCOMPARE(second.flashCount, 8);
    QCOMPARE(second.totalBytes, qint64(5632));
    QCOMPARE(commands(second).count("flash persist"), 1);
  }
  void abStagedSequence_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<QString>("target");
    QTest::addColumn<bool>("slotlessModem");
    for (int platform : {1, 2})
      for (const QString slot : {"a", "b"})
        for (const QString target : {"a", "b"})
          for (bool slotless : {false, true})
            QTest::newRow(qPrintable(QString("p%1-%2-to%3-modem-%4")
                                         .arg(platform).arg(slot, target)
                                         .arg(slotless ? "slotless" : "dual")))
                << platform << slot << target << slotless;
  }
  void abStagedSequence() {
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(QString, target);
    QFETCH(bool, slotlessModem);
    const auto pf = Platform(platform);
    auto device = fixtureDevice(pf, slot);
    if (slotlessModem) {
      for (const QString suffix : {"a", "b"}) {
        device.partitions.remove("modem_" + suffix);
        device.sizes.remove("modem_" + suffix);
      }
      device.partitions.insert("modem");
      device.sizes["modem"] = 1024 * 1024;
    }
    QVector<Partition> ps = {image("system", QByteArray(1536, 's')),
                             image("my_preload"), image("boot", QByteArray(1024, 'b')),
                             image("my_company"), image("vbmeta", QByteArray(256, 'v')),
                             image("persist", QByteArray(128, 'p')),
                             image("modem", QByteArray(64, 'm'))};
    auto opts = options(FlashMode::BothSlots, pf);
    opts.targetSlot = target;
    Plan plan, reordered;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    QStringList expected{"delete-logical-partition system_a-cow"};
    if (slotlessModem)
      expected << "flash modem";
    expected << "flash persist" << "flash vbmeta_a" << "flash vbmeta_b"
             << "flash boot_a" << "flash boot_b";
    if (slot != target) {
      expected << "set_active " + target;
      for (const QString name : {"system", "my_company", "my_preload"})
        for (const QString suffix : {"a", "b"})
          expected << "delete-logical-partition " + name + "_" + suffix;
      expected << "create-logical-partition system_" + target + " 0"
               << "create-logical-partition my_company_" + target + " 0"
               << "create-logical-partition my_preload_" + target + " 0";
    }
    expected << "flash my_company_" + target << "flash my_preload_" + target
             << "flash system_" + target;
    if (!slotlessModem) {
      if (pf == Platform::Qualcomm)
        expected << "reboot bootloader";
      expected << "flash modem_a" << "flash modem_b";
      if (pf == Platform::Qualcomm)
        expected << "reboot fastboot";
    }
    expected << "erase frp";
    QCOMPARE(commands(plan), expected);
    QCOMPARE(plan.flashCount, slotlessModem ? 9 : 10);
    QCOMPARE(plan.totalBytes, qint64(slotlessModem ? 5312 : 5376));
    for (const auto &step : plan.steps)
      if (step.arguments.value(0) == "flash")
        QCOMPARE(step.userspace, pf != Platform::Qualcomm ||
                                    !step.target.startsWith("modem_"));
    std::reverse(ps.begin(), ps.end());
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &reordered, &error), qPrintable(error));
    QCOMPARE(planText(plan), planText(reordered));
  }
  void referenceAbRebuildOrder_data() {
    QTest::addColumn<int>("platform");
    QTest::newRow("qualcomm") << 1;
    QTest::newRow("mediatek") << 2;
  }
  void referenceAbRebuildOrder() {
    QFETCH(int, platform);
    const auto pf = Platform(platform);
    FakeRunner runner; runner.device = fixtureDevice(pf);
    runner.device.partitions.remove("vendor_b");
    runner.device.sizes.remove("vendor_b");
    runner.failAt = "delete-logical-partition vendor_b";
    runner.failOutput = "FAILED (remote: partition does not exist)";
    // Rebuild order follows selected bases, not the file-size flash order.
    const auto ps = QVector<Partition>{image("system", QByteArray(513, 's')),
        image("vendor", QByteArray(128, 'v')), image("my_preload"), image("my_company")};
    auto opts = options(FlashMode::BothSlots, pf);
    opts.targetSlot = "b";
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual, expected;
    for (const QString &line : runner.trace)
      if (line.startsWith("create-logical-partition ") ||
          (line.startsWith("delete-logical-partition ") && !line.endsWith("-cow")))
        actual << line;
    for (const QString name : {"system", "vendor", "my_company", "my_preload"})
      expected << "delete-logical-partition " + name + "_a"
               << "delete-logical-partition " + name + "_b";
    for (const QString name : {"system", "vendor", "my_company", "my_preload"})
      expected << "create-logical-partition " + name + "_b 0";
    QCOMPARE(actual, expected);
    QVERIFY(runner.trace.indexOf("set_active b") < runner.trace.indexOf(expected.first()));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void abPrewriteBoundary_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<QString>("boundary");
    QTest::addColumn<int>("outcome");
    for (int platform : {1, 2})
      for (const QString slot : {"a", "b"})
        for (const QString boundary : {"persist", "boot_a", "boot_b"})
          for (int outcome : {0, 1, 2, 3})
            QTest::newRow(qPrintable(QString("p%1-%2-%3-outcome%4")
                                         .arg(platform).arg(slot, boundary).arg(outcome)))
                << platform << slot << boundary << outcome;
  }
  void abPrewriteBoundary() {
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(QString, boundary);
    QFETCH(int, outcome);
    FakeRunner runner;
    runner.device = fixtureDevice(Platform(platform), slot);
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(FlashMode::BothSlots, Platform(platform));
    opts.targetSlot = slot == "a" ? "b" : "a";
    opts.clearData = opts.autoReboot = opts.formatToolsReady = true;
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"})
      QVERIFY(put(dir + "/" + name, "fixture-only: never executed"));
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, opts, &plan, &error),
             qPrintable(error));
    if (outcome == 3) {
      runner.after = [&](const QStringList &args) {
        if (args.value(0) == "flash" && args.value(1) == boundary)
          service.requestStop();
      };
    } else {
      runner.failAt = "flash " + boundary + " ";
      runner.failCode = outcome == 0 ? 0 : (outcome == 1 ? 2 : -1);
      runner.normal = outcome != 2;
      runner.failOutput = outcome == 0 ? "FAILED (remote: denied)" : "test failure";
    }
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY2(runner.trace.join('\n').contains("flash " + boundary + " "),
             qPrintable(runner.trace.join('\n')));
    QCOMPARE(runner.device.slot, slot);
    for (const QString &cmd : runner.trace) {
      QVERIFY2(!cmd.startsWith("set_active"), qPrintable(cmd));
      QVERIFY2(!cmd.startsWith("create-logical-partition"), qPrintable(cmd));
      QVERIFY2(!cmd.startsWith("delete-logical-partition") || cmd.endsWith("-cow"), qPrintable(cmd));
      QVERIFY2(!cmd.startsWith("erase ") && cmd != "-w" && !cmd.startsWith("reboot"), qPrintable(cmd));
      QVERIFY2(!cmd.startsWith("flash my_") && !cmd.startsWith("flash system_") &&
                   !cmd.startsWith("flash modem_"), qPrintable(cmd));
    }
    for (const auto &row : progress)
      QVERIFY(row[2].toString() != "全部步骤成功");
    QVERIFY(!service.busy());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void abSuccessfulExecution_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<QString>("target");
    for (int platform : {1, 2})
      for (const QString slot : {"a", "b"})
        for (const QString target : {"a", "b"})
          QTest::newRow(qPrintable(QString("p%1-%2-to%3")
                                       .arg(platform).arg(slot, target)))
              << platform << slot << target;
  }
  void abSuccessfulExecution() {
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(QString, target);
    FakeRunner runner;
    runner.device = fixtureDevice(Platform(platform), slot);
    QMap<QString, QString> slotsAtWrite;
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "flash")
        slotsAtWrite[args.value(1)] = runner.device.slot;
    };
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(FlashMode::BothSlots, Platform(platform));
    opts.targetSlot = target;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, opts, &plan, &error),
             qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(runner.device.slot, target);
    QCOMPARE(runner.device.userspace, true);
    for (const QString physical : {"boot_a", "boot_b", "persist"})
      QCOMPARE(slotsAtWrite.value(physical), slot);
    for (const QString logical : {"system", "my_company", "my_preload"})
      QCOMPARE(slotsAtWrite.value(logical + "_" + target), target);
    QCOMPARE(slotsAtWrite.value("modem_a"), target);
    QCOMPARE(slotsAtWrite.value("modem_b"), target);
    QStringList executed;
    for (const QString &cmd : runner.trace) {
      if (cmd.startsWith("getvar ") || cmd == "devices")
        continue;
      executed << (cmd.startsWith("flash ") ? cmd.section(' ', 0, 1) : cmd);
    }
    QCOMPARE(executed, commands(plan));
    QVERIFY(!service.busy());
    QVERIFY(!DeviceOperationLease::owner());
    const QDir logs(dir + "/logs");
    const auto files = logs.entryList({"*.txt"}, QDir::Files);
    QCOMPARE(files.size(), 1);
    const QByteArray content = read(logs.filePath(files.first()));
    QVERIFY(content.contains("SHA-256:"));
    QVERIFY(content.contains("modem_b"));
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last()[0].toInt(), plan.flashCount);
    QCOMPARE(progress.last()[1].toInt(), plan.flashCount);
  }
  void forceMtkModemLast() {
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(
                 images(), fixtureDevice(Platform::MediaTek, "b"),
                 options(FlashMode::Force, Platform::MediaTek), &plan, &error),
             qPrintable(error));
    const QStringList cmds = commands(plan);
    QCOMPARE(cmds.count("flash boot_a"), 1);
    QCOMPARE(cmds.count("flash persist"), 1);
    QVERIFY(cmds.indexOf("flash boot_a") < cmds.indexOf("set_active a"));
    QVERIFY(cmds.indexOf("flash persist") < cmds.indexOf("set_active a"));
    QCOMPARE(cmds.last(), QString("erase frp"));
    QVERIFY(cmds.indexOf("flash modem_a") < cmds.indexOf("erase frp"));
    QCOMPARE(cmds.count("flash modem_a"), 1);
    QVERIFY(!cmds.contains("flash modem_b"));
    for (const auto &step : plan.steps)
      QVERIFY(step.userspace);
  }
  void cowCapacitySequence_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<bool>("cleanedBeforeRebuild");
    for (int platform : {1, 2}) {
      for (const QString slot : {"a", "b"}) {
        QTest::newRow(qPrintable(QString("ab-p%1-%2").arg(platform).arg(slot)))
            << platform << int(FlashMode::BothSlots) << slot << true;
        QTest::newRow(qPrintable(QString("force-p%1-%2").arg(platform).arg(slot)))
            << platform << int(FlashMode::Force) << slot << (slot == "b");
        if (platform == 1)
          QTest::newRow(qPrintable(QString("only-fbd-%1").arg(slot)))
              << platform << int(FlashMode::OnlyFastbootd) << slot << false;
      }
    }
  }
  void cowCapacitySequence() {
    QFETCH(int, platform);
    QFETCH(int, mode);
    QFETCH(QString, slot);
    QFETCH(bool, cleanedBeforeRebuild);
    const auto device = cowCapacityDevice(Platform(platform), slot);
    const auto ps = cowCapacityImages();
    auto opts = options(FlashMode(mode), Platform(platform));
    opts.targetSlot = slot == "a" ? "b" : "a";
    Plan plan;
    QString error;
    const bool ok = OugaFlashPlanner::build(ps, device, opts, &plan, &error);
    QVERIFY2(ok, qPrintable(error));
    if (!ok) {
      QVERIFY2(error.contains("容量不足/未知"), qPrintable(error));
      QVERIFY(plan.steps.isEmpty());
      return;
    }
    QVERIFY(plan.device.sameLayout(device));
    QCOMPARE(plan.device.sizes["system_a-cow"], quint64(1024 * 1024));
    const auto cmds = commands(plan);
    int cow = -1;
    for (int i = 0; i < plan.steps.size(); ++i)
      if (plan.steps[i].kind == Step::CowCleanup) cow = i;
    int create = -1;
    const QString size = FlashMode(mode) == FlashMode::BothSlots ? "0" : "40";
    for (int i = 0; i < plan.steps.size(); ++i)
      if (plan.steps[i].arguments == QStringList{"create-logical-partition", "system_" + plan.options.targetSlot, size}) create = i;
    QVERIFY(cow >= 0 && create >= 0);
    QCOMPARE(cow < create, cleanedBeforeRebuild);
    for (const QString suffix : {"a", "b"})
      QVERIFY(!cmds.contains("delete-logical-partition vendor_" + suffix));
    Plan regenerated;
    QVERIFY2(OugaFlashPlanner::build(ps, plan.device, plan.options, &regenerated,
                                    &error), qPrintable(error));
    QCOMPARE(planText(regenerated), planText(plan));
    QCOMPARE(regenerated.totalBytes, plan.totalBytes);
  }
  void cowCapacityGuards_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("force");
    QTest::addColumn<QString>("condition");
    QTest::addColumn<QString>("reason");
    const QMap<QString, QString> conditions = {
        {"missing-super", "容量不足/未知"},
        {"small-super", "容量不足/未知"},
        {"oversize-image", "容量不足/未知"},
        {"retained-vendor", "容量不足/未知"},
        {"used-overflow", "占用容量溢出"},
        {"freed-overflow", "释放容量溢出"},
        {"needed-overflow", "镜像总大小溢出"}};
    for (int platform : {1, 2})
      for (bool force : {false, true})
        for (auto it = conditions.cbegin(); it != conditions.cend(); ++it)
          QTest::newRow(qPrintable(QString("p%1-%2-%3").arg(platform)
                                       .arg(force ? "force" : "ab", it.key())))
              << platform << force << it.key() << it.value();
  }
  void cowCapacityGuards() {
    QFETCH(int, platform);
    QFETCH(bool, force);
    QFETCH(QString, condition);

    auto device = cowCapacityDevice(Platform(platform), "b");
    auto ps = cowCapacityImages();
    if (condition == "missing-super")
      device.sizes.remove("super");
    else if (condition == "small-super")
      device.sizes["super"] -= 512;
    else if (condition == "oversize-image")
      ++ps[0].expandedBytes; // Rounded to another sector, not rounded down.
    else if (condition == "retained-vendor")
      device.sizes["vendor_b"] += 512;
    else if (condition == "used-overflow")
      device.sizes["vendor_a"] = quint64(LLONG_MAX);
    else if (condition == "freed-overflow")
      device.sizes["system_a"] = quint64(LLONG_MAX);
    else if (condition == "needed-overflow")
      ps[0].expandedBytes = LLONG_MAX;
    auto opts = options(force ? FlashMode::Force : FlashMode::BothSlots,
                        Platform(platform));
    opts.targetSlot = "a";
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    // The reference does not reject on reported capacity or expanded size.
    QVERIFY(commands(plan).contains("create-logical-partition system_a " + QString(force ? "40" : "0")));
    QVERIFY(error.isEmpty());
  }
  void cowCapacityExecution_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("branch");
    QTest::addColumn<int>("outcome");
    for (int platform : {1, 2})
      for (const QString branch : {"ab-a", "ab-b", "force-b"})
        for (int outcome = 0; outcome < 6; ++outcome)
          QTest::newRow(qPrintable(QString("p%1-%2-result%3").arg(platform)
                                       .arg(branch).arg(outcome)))
              << platform << branch << outcome;
  }
  void cowCapacityExecution() {
    QFETCH(int, platform);
    QFETCH(QString, branch);
    QFETCH(int, outcome);
    const QString initialSlot = branch == "ab-a" ? "a" : "b";
    FakeRunner runner;
    runner.device = cowCapacityDevice(Platform(platform), initialSlot);
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(branch.startsWith("ab") ? FlashMode::BothSlots
                                                : FlashMode::Force,
                        Platform(platform));
    opts.targetSlot = initialSlot == "a" ? "b" : "a";
    opts.clearData = opts.autoReboot = opts.formatToolsReady = true;
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"})
      QVERIFY(put(dir + "/" + name, "fixture-only: never executed"));
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(cowCapacityImages(), runner.device, opts,
                                    &plan, &error), qPrintable(error));
    if (outcome == 5) {
      runner.after = [&](const QStringList &args) {
        if (args == QStringList{"delete-logical-partition", "system_a-cow"})
          service.requestStop();
      };
    } else if (outcome != 0) {
      runner.failAt = "delete-logical-partition system_a-cow";
      runner.failCode = outcome == 1 ? 0 : (outcome == 3 ? -1 : 2);
      runner.normal = outcome != 3;
      runner.failOutput = outcome == 4
          ? "FAILED (remote: transport disconnected)"
          : "FAILED (remote: deletion denied)";
    }
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    const QString trace = runner.trace.join('\n');
    QVERIFY2(trace.contains("delete-logical-partition system_a-cow"), qPrintable(trace));
    QCOMPARE(done[0][0].toBool(), outcome == 0);
    if (outcome == 0) {
      QCOMPARE(runner.device.slot, plan.options.targetSlot);
      QVERIFY(!runner.device.sizes.contains("system_a-cow"));
      QCOMPARE(runner.device.sizes["system_" + plan.options.targetSlot],
               quint64(branch.startsWith("ab") ? 0 : 40));
      QCOMPARE(runner.device.sizes["vendor_a"], quint64(1024 * 1024));
      QCOMPARE(runner.device.sizes["vendor_b"], quint64(1024 * 1024));
      QVERIFY(trace.contains("erase userdata"));
      QVERIFY(trace.contains("erase metadata"));
      QCOMPARE(runner.trace.contains("-w"), platform == 1);
      QVERIFY(runner.trace.contains("reboot"));
      QCOMPARE(progress.last()[0].toInt(), plan.flashCount);
      QCOMPARE(progress.last()[1].toInt(), plan.flashCount);
      QCOMPARE(progress.last()[2].toString(), QString("所有任务执行成功！"));
    } else {
      QCOMPARE(runner.device.slot, initialSlot);
      for (const QString &cmd : runner.trace) {
        QVERIFY2(!cmd.startsWith("set_active") && !cmd.startsWith("flash ") &&
                 !cmd.startsWith("create-logical-partition") &&
                 !cmd.startsWith("erase ") && cmd != "-w" &&
                 !cmd.startsWith("reboot"), qPrintable(cmd));
        QVERIFY2(!cmd.startsWith("delete-logical-partition") ||
                 cmd == "delete-logical-partition system_a-cow", qPrintable(cmd));
      }
      for (const auto &row : progress)
        QVERIFY(row[2].toString() != "全部步骤成功");
    }
    QVERIFY(plan.device.sizes.contains("system_a-cow"));
    QVERIFY(!service.busy());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void planOverflow_data() {
    QTest::addColumn<bool>("dual");
    QTest::newRow("single-slot-sum") << false;
    QTest::newRow("dual-slot-write-count") << true;
  }
  void planOverflow() {
    QFETCH(bool, dual);
    auto device = fixtureDevice();
    auto opts = options(dual ? FlashMode::BothSlots : FlashMode::Normal);
    opts.targetSlot = "a";
    auto boot = image("boot");
    boot.bytes = std::numeric_limits<qint64>::max() / 2 + 1;
    device.sizes["boot_a"] = device.sizes["boot_b"] =
        quint64(std::numeric_limits<qint64>::max());
    QVector<Partition> ps{boot};
    if (dual)
      ps << image("my_company") << image("my_preload");
    else {
      auto persist = image("persist");
      persist.bytes = boot.bytes;
      device.sizes["persist"] = quint64(std::numeric_limits<qint64>::max());
      ps << persist;
    }
    Plan plan;
    QString error;
    QVERIFY(!OugaFlashPlanner::build(ps, device, opts, &plan, &error));
    QVERIFY2(error.contains("总大小溢出"), qPrintable(error));
    QVERIFY(plan.steps.isEmpty());
    QCOMPARE(plan.flashCount, 0);
  }
  void internalModeGuards() {
    auto opts = options(FlashMode(99));
    Plan plan;
    QString error;
    QVERIFY(!OugaFlashPlanner::build(images(), fixtureDevice(), opts, &plan,
                                     &error));
    QVERIFY(error.contains("未知刷写模式"));
    opts = options();
    opts.afterSuper = true;
    QVERIFY(!OugaFlashPlanner::build(images(), fixtureDevice(), opts, &plan,
                                     &error));
    QVERIFY(error.contains("Super续刷"));
    opts = options(FlashMode::AfterSalesBootloader);
    opts.afterSuper = true;
    QVERIFY(!OugaFlashPlanner::build(images(), fixtureDevice(), opts, &plan,
                                     &error));
    QVERIFY(error.contains("所需的刷写模式"));
  }
  void guardrails() {
    auto d = fixtureDevice();
    auto ps = images();
    auto o = options();
    Plan p;
    QString e;
    auto reject = [&] { return !OugaFlashPlanner::build(ps, d, o, &p, &e); };
    d.unlockKnown = false;
    QVERIFY(reject());
    d = fixtureDevice();
    d.unlocked = false;
    QVERIFY(reject());
    d = fixtureDevice();
    o.packagePlatform = Platform::MediaTek;
    QVERIFY(!reject());
    o = options();
    d.sizes["boot_a"] = 1;
    QVERIFY(!reject());
    o.validateTable = false;
    QVERIFY(!reject());
    d = fixtureDevice();
    ps << ps[0];
    QVERIFY(reject());
    ps = images();
    o = options(FlashMode::BothSlots);
    o.targetSlot = "b";
    ps.removeAt(2);
    QVERIFY(reject());
    ps = images();
    o = options();
    o.arbDowngrade = true;
    QVERIFY(!reject());
    o = options();
    o.clearData = true;
    QVERIFY(!reject());
    o.formatToolsReady = true;
    QVERIFY2(!reject(), qPrintable(e));
    QVERIFY(commands(p).contains("-w"));
  }
  void slotlessModem() {
    auto d = fixtureDevice();
    d.partitions.remove("modem_a");
    d.partitions.remove("modem_b");
    d.sizes.remove("modem_a");
    d.sizes.remove("modem_b");
    d.partitions.insert("modem");
    d.sizes["modem"] = 1024 * 1024;
    Plan p;
    QString e;
    QVERIFY2(OugaFlashPlanner::build(images(), d, options(), &p, &e),
             qPrintable(e));
    auto c = commands(p);
    QCOMPARE(c.count("flash modem"), 1);
    QVERIFY(!c.contains("reboot bootloader"));
  }
  void safeDeleteFailure_data() {
    QTest::addColumn<QString>("output");
    QTest::addColumn<bool>("missing");
    QTest::newRow("absent")
        << "FAILED (remote: partition does not exist)" << true;
    QTest::newRow("transport")
        << "FAILED transport read failed: partition does not exist" << false;
    QTest::newRow("denied") << "FAILED (remote: permission denied)" << false;
    QTest::newRow("timeout") << "ERROR timeout partition not found" << false;
  }
  void safeDeleteFailure() {
    QFETCH(QString, output);
    QFETCH(bool, missing);
    QCOMPARE(partitionMissing(output), missing);
    QVERIFY(!commandSucceeded(0, true, output));
  }
  void executionFailure_data() {
    QTest::addColumn<int>("kind");
    for (int i = 0; i < 6; ++i)
      QTest::newRow(qPrintable(QString::number(i))) << i;
  }
  void executionFailure() {
    QFETCH(int, kind);
    FakeRunner r;
    OugaFlashService s(&r);
    configure(s);
    auto o = options();
    o.autoReboot = true;
    Plan p;
    QString e;
    QVERIFY(OugaFlashPlanner::build(images(), r.device, o, &p, &e));
    QSignalSpy done(&s, &OugaFlashService::finished);
    QSignalSpy prog(&s, &OugaFlashService::progress);
    if (kind == 0) {
      r.failAt = "flash boot_a";
      r.failCode = 0;
    }
    if (kind == 1) {
      r.failAt = "flash boot_a";
      r.failOutput = "unknown";
      r.failCode = 2;
    }
    if (kind == 2) {
      r.failAt = "getvar";
      r.normal = false;
      r.failCode = -1;
    }
    if (kind == 3)
      r.device.product = "replacement";
    if (kind == 4)
      put(p.images[0].path, "changed");
    if (kind == 5)
      r.stuckMode = true;
    s.execute(p);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), kind == 3 || kind == 4);
    QCOMPARE(r.trace.contains("reboot"), kind == 0 || kind == 1 || kind == 3 || kind == 4);
    for (const auto &row : prog)
      QVERIFY(kind == 3 || kind == 4 || row[2].toString() != "所有任务执行成功！");
  }
  void formatDependencies_data() {
    QTest::addColumn<QString>("missing");
    QTest::addColumn<bool>("empty");
    QTest::newRow("complete") << QString() << false;
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"}) {
      QTest::newRow(qPrintable(name + "-missing")) << name << false;
      QTest::newRow(qPrintable(name + "-empty")) << name << true;
    }
  }
  void formatDependencies() {
    QFETCH(QString, missing);
    QFETCH(bool, empty);
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"}) {
      if (name == missing && !empty)
        continue;
      QVERIFY(put(dir + "/" + name,
                  name == missing ? QByteArray() : QByteArray("fixture-only")));
    }
    const QString error =
        OugaProcessRunner::formatToolsError(dir + "/fake-fastboot.exe");
    QCOMPARE(error.isEmpty(), missing.isEmpty());
    if (!missing.isEmpty())
      QVERIFY2(error.contains(missing), qPrintable(error));
    FakeRunner runner;
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options();
    opts.clearData = true;
    // The reference does not preflight the standalone formatting executables;
    // fastboot's -w command supplies the execution-time result.
    opts.formatToolsReady = true;
    Plan plan;
    QString buildError;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, opts, &plan,
                                     &buildError),
             qPrintable(buildError));
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(runner.trace.contains("-w"));
  }
  void streamedOutput_data() {
    QTest::addColumn<int>("style");
    QTest::newRow("completion-only") << 0;
    QTest::newRow("all-streamed") << 1;
    QTest::newRow("streamed-prefix-final-tail") << 2;
  }
  void streamedOutput() {
    QFETCH(int, style);
    FakeRunner runner;
    runner.outputStyle = style;
    runner.markedOutput = true;
    OugaFlashService service(&runner);
    configure(service);
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, options(), &plan,
                                     &error),
             qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    const auto files = QDir(dir + "/logs").entryList({"*.txt"}, QDir::Files);
    QCOMPARE(files.size(), 1);
    const QByteArray content = read(dir + "/logs/" + files.first());
    const QByteArray log = content.mid(content.indexOf("=== 完整Fastboot输出 ==="));
    for (const QByteArray &marker :
         {QByteArray("OUTPUT-ONE"), QByteArray("OUTPUT-TWO"),
          QByteArray("OUTPUT-TAIL")})
      QCOMPARE(log.count(marker), runner.trace.size());
  }
  void stableProbeIgnoresTableChanges() {
    FakeRunner runner;
    runner.device.variables["has-slot:boot"] = "yes";
    runner.deviceList = [&](int count) {
      runner.device.variables["has-slot:boot"] = count % 2 ? "no" : "yes";
      runner.device.sizes["super"] += 4096;
      return runner.device.serial + "\tfastboot\n";
    };
    OugaFlashService service(&runner);
    configure(service);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.probe(runner.device.serial);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(ready.count(), 1);
    QCOMPARE(runner.deviceLists, 3);
    QCOMPARE(runner.trace.count("getvar all"), 0);
    QCOMPARE(runner.trace.count("getvar is-userspace"), 1);
    QVERIFY(qvariant_cast<Device>(ready[0][0]).partitions.isEmpty());
    for (const QString &cmd : runner.trace)
      QVERIFY(cmd.startsWith("getvar ") || cmd == "devices");
  }
  void referenceInitialDeviceWait_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"single", "delayed", "multiple-then-single", "multiple-timeout", "preferred",
                                   "preferred-missing", "empty-timeout", "invalid-list", "mode-delayed", "mode-timeout", "stop"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }
  void referenceInitialDeviceWait() {
    QFETCH(QString, scenario);
    FakeRunner runner;
    OugaFlashService service(&runner); configure(service);
    OugaFlashService::Timing timing;
    timing.modeTimeoutMs = 250; timing.pollMs = 1;
    service.setTiming(timing);
    runner.deviceList = [&](int count) {
      if (scenario == "stop" && count == 2) service.requestStop();
      if (scenario == "stop") return QString();
      if (scenario == "empty-timeout" || (scenario == "delayed" && count < 3)) return QString();
      if (scenario == "preferred-missing") return QString("OTHER\tfastboot\n");
      if (scenario == "invalid-list") return QString("TEST-SERIAL fastboot trailing\n");
      if (scenario == "multiple-timeout" || scenario == "preferred" || (scenario == "multiple-then-single" && count < 3))
        return QString("TEST-SERIAL\tfastboot\nSECOND\tfastboot\n");
      return QString("TEST-SERIAL\tfastboot\n");
    };
    runner.userspaceOutput = [&] {
      return QString("is-userspace: ") + (scenario == "mode-timeout" || runner.deviceLists < 3 ? "no" : "yes");
    };
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy found(&service, &OugaFlashService::devicesFound);
    QSignalSpy waits(&service, &OugaFlashService::deviceWaitStarted);
    QSignalSpy updates(&service, &OugaFlashService::deviceWaitUpdated);
    const bool preferred = scenario.startsWith("preferred");
    std::optional<bool> mode;
    if (scenario.startsWith("mode")) mode = true;
    service.discover(preferred ? "TEST-SERIAL" : QString(), mode);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    const bool success = !scenario.endsWith("timeout") && scenario != "preferred-missing" &&
                         scenario != "invalid-list" && scenario != "stop";
    QCOMPARE(done[0][0].toBool(), success);
    QCOMPARE(found.count(), int(success));
    QCOMPARE(waits.count(), 1);
    QVERIFY(waits[0][0].toString().startsWith(mode.has_value() ? "等待FastbootD设备连接..." : "等待Fastboot设备连接..."));
    QCOMPARE(updates.last()[0].toString(), success ? QString("[TEST-SERIAL]")
                                                : scenario == "stop" ? QString("已停止.") : QString("等待超时."));
    QCOMPARE(updates.last()[1].toInt(), success ? 1 : -1);
    for (const auto &command : runner.boundTrace)
      QVERIFY(command == "devices" || command == "-s TEST-SERIAL getvar is-userspace");
    if (success) QCOMPARE(found[0][0].toStringList(), QStringList{"TEST-SERIAL"});
    if (scenario == "delayed" || scenario == "multiple-then-single" || scenario == "mode-delayed")
      QCOMPARE(runner.deviceLists, 3);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void manualWaitResumeDevice() {
    FakeRunner runner;
    runner.multipleDevices = false;
    bool visible = false;
    runner.deviceList = [&](int) {
      return visible ? runner.device.serial + "\tfastboot\n" : QString();
    };
    OugaFlashService service(&runner);
    configure(service);
    OugaFlashService::Timing timing;
    timing.pollMs = 1;
    timing.modeTimeoutMs = timing.stableWindowMs = 200;
    timing.waitScale = 0;
    timing.readTimeoutMs = 10;
    service.setTiming(timing);
    service.setManualWaitResume(true);
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy found(&service, &OugaFlashService::devicesFound);
    QSignalSpy paused(&service, &OugaFlashService::deviceWaitTimedOut);
    QSignalSpy waits(&service, &OugaFlashService::deviceWaitStarted);
    service.discover();
    QTRY_COMPARE_WITH_TIMEOUT(paused.count(), 1, 2000);
    QVERIFY(service.busy());
    QVERIFY(service.waitPaused());
    QCOMPARE(done.count(), 0);
    const int pausedLists = runner.deviceLists;
    QTest::qWait(300);
    QCOMPARE(runner.deviceLists, pausedLists);
    QCOMPARE(done.count(), 0);
    service.resumeDeviceWait();
    QTRY_COMPARE_WITH_TIMEOUT(paused.count(), 2, 2000);
    QVERIFY(service.waitPaused());
    QCOMPARE(done.count(), 0);
    visible = true;
    service.resumeDeviceWait();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(found.count(), 1);
    QCOMPARE(found[0][0].toStringList(), QStringList{"TEST-SERIAL"});
    QCOMPARE(waits.count(), 3);
    QVERIFY(!service.waitPaused());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void manualWaitResumeStable() {
    FakeRunner runner;
    runner.multipleDevices = false;
    runner.device.userspace = true;
    bool visible = false;
    runner.deviceList = [&](int) {
      return visible ? runner.device.serial + "\tfastboot\n" : QString();
    };
    OugaFlashService service(&runner);
    configure(service);
    OugaFlashService::Timing timing;
    timing.pollMs = 1;
    timing.modeTimeoutMs = timing.stableWindowMs = 200;
    timing.stableSamples = 2;
    timing.waitScale = 0;
    timing.readTimeoutMs = 10;
    service.setTiming(timing);
    service.setManualWaitResume(true);
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy paused(&service, &OugaFlashService::deviceWaitTimedOut);
    service.probe(runner.device.serial, false, true);
    QTRY_COMPARE_WITH_TIMEOUT(paused.count(), 1, 2000);
    QVERIFY(service.waitPaused());
    QCOMPARE(paused[0][0].toString(), QString("等待设备连接稳定..."));
    QCOMPARE(ready.count(), 0);
    QCOMPARE(done.count(), 0);
    visible = true;
    service.resumeDeviceWait();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 1);
    QVERIFY(!service.waitPaused());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void manualWaitStopWhilePaused() {
    FakeRunner runner;
    runner.multipleDevices = false;
    runner.deviceList = [](int) { return QString(); };
    OugaFlashService service(&runner);
    configure(service);
    OugaFlashService::Timing timing;
    timing.pollMs = 1;
    timing.modeTimeoutMs = timing.stableWindowMs = 150;
    timing.waitScale = 0;
    timing.readTimeoutMs = 10;
    service.setTiming(timing);
    service.setManualWaitResume(true);
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy paused(&service, &OugaFlashService::deviceWaitTimedOut);
    service.discover();
    QTRY_COMPARE_WITH_TIMEOUT(paused.count(), 1, 2000);
    QVERIFY(service.waitPaused());
    const int pausedLists = runner.deviceLists;
    service.requestStop();
    QCOMPARE(done.count(), 1);
    QVERIFY(!done[0][0].toBool());
    QCOMPARE(done[0][1].toString(), QString("任务已按用户请求停止."));
    QVERIFY(!service.busy());
    QVERIFY(!service.waitPaused());
    QVERIFY(!DeviceOperationLease::owner());
    QTest::qWait(120);
    QCOMPARE(done.count(), 1);
    QCOMPARE(runner.deviceLists, pausedLists);
  }
  void referencePreparationQueries_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"full", "locked", "unknown-unlock", "unknown-slot", "only-fbd",
                                   "sale-fbd", "repair", "full-switch"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }
  void referencePreparationQueries() {
    QFETCH(QString, scenario);
    FakeRunner runner;
    runner.multipleDevices = false;
    runner.device.userspace = scenario != "full-switch" && scenario != "repair";
    if (scenario == "locked") runner.device.unlocked = false;
    if (scenario == "unknown-unlock") runner.unlockedOutput = [] { return QString("USB Error"); };
    if (scenario == "unknown-slot") runner.device.slot.clear();
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    const bool independent = scenario == "sale-fbd" || scenario == "repair";
    const std::optional<bool> required = scenario == "only-fbd" ? std::optional<bool>(true)
        : scenario == "repair" ? std::optional<bool>(false) : std::nullopt;
    service.probe(runner.device.serial, !independent, required, scenario == "sale-fbd", scenario == "repair");
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    QCOMPARE(done[0][0].toBool(), scenario != "unknown-unlock");
    QCOMPARE(ready.count(), int(scenario != "unknown-unlock"));
    QStringList expected = {"devices", "devices", "devices"};
    if (required.has_value()) expected << "getvar is-userspace";
    if (!independent) {
      expected << "getvar unlocked";
      if (scenario != "locked" && scenario != "unknown-unlock") {
        expected << "getvar current-slot";
        if (scenario != "unknown-slot") expected << "getvar is-userspace";
      }
    } else if (scenario != "repair") {
      expected << "getvar is-userspace";
      if (scenario == "sale-fbd") expected << "getvar current-slot";
    }
    QCOMPARE(runner.trace, expected);
    if (scenario == "full-switch") {
      runner.trace.clear();
      service.prepareMode(runner.device.serial, true);
      QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 2000);
      QCOMPARE(runner.trace, (QStringList{"reboot fastboot", "devices", "getvar is-userspace", "devices",
          "devices", "devices", "getvar is-userspace", "getvar unlocked", "getvar current-slot"}));
      QVERIFY(qvariant_cast<Device>(ready.last()[0]).userspace);
    }
    QVERIFY(!runner.trace.contains("getvar all"));
  }
  void referenceTransitionDoesNotRevalidateIdentity() {
    FakeRunner runner;
    runner.device = standardFbdDevice(Platform::Qualcomm, "a", 1);
    const auto ps = standardFbdImages("a", 1);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, options(), &plan, &error), qPrintable(error));
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "reboot") {
        runner.device.product = "CHANGED";
        runner.device.unlocked = false;
        runner.device.unlockKnown = false;
        runner.device.slot = "b";
        runner.device.partitions.remove("xbl_a");
        runner.device.partitions.insert("lk_a");
      }
    };
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(runner.trace.contains("flash modem_a " + dir + "/modem.img"));
    QVERIFY(runner.trace.contains("flash modem_b " + dir + "/modem.img"));
    QVERIFY(runner.trace.contains("erase frp"));
    QVERIFY(!runner.trace.contains("getvar unlocked"));
    QVERIFY(!runner.trace.contains("getvar current-slot"));
    QCOMPARE(runner.trace.first(), QString("getvar all")); // COW inventory, without an extra preparation loop.
  }
  void referenceConnectionStability_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<int>("samples");
    for (const QString scenario : {"steady", "dropout", "other-device", "case",
                                   "invalid-list", "wrong-mode", "fallback", "super-fallback", "true-value"})
      for (int samples : {1, 3})
        QTest::newRow(qPrintable(scenario + QString::number(samples))) << scenario << samples;
  }
  void referenceConnectionStability() {
    QFETCH(QString, scenario); QFETCH(int, samples);
    FakeRunner runner;
    runner.multipleDevices = false;
    runner.device.userspace = true;
    runner.deviceList = [&](int count) {
      if (scenario == "dropout" && count == 3) return QString("OTHER\tfastboot\n");
      if (scenario == "other-device") return QString("OTHER\tfastboot\n");
      if (scenario == "invalid-list") return runner.device.serial + " fastboot trailing\n";
      return (scenario == "case" ? runner.device.serial.toLower() : runner.device.serial) +
          "\tFASTBOOT\nSECOND\tfastboot\n";
    };
    runner.userspaceOutput = [&] {
      if (scenario == "fallback") return QString("FAILED (remote: unknown variable)");
      if (scenario == "super-fallback") {
        return QString("unknown variable");
      }
      if (scenario == "wrong-mode") return QString("(bootloader) is-userspace: no");
      return QString("(bootloader) is-userspace: ") + (scenario == "true-value" ? "true" : "yes");
    };
    if (scenario == "super-fallback") {
      runner.allOutput = [&] {
        return dump(runner.device).replace("(bootloader) is-userspace: yes\n", "") +
            "(bootloader) super-partition-name: super\n";
      };
    }
    OugaFlashService service(&runner);
    configure(service);
    OugaFlashService::Timing timing;
    timing.pollMs = 1; timing.modeTimeoutMs = timing.stableWindowMs = 300;
    timing.stableSamples = samples; timing.waitScale = 0;
    service.setTiming(timing);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.prepareMode(runner.device.serial, true);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    const bool success = scenario != "other-device" && scenario != "invalid-list" && scenario != "wrong-mode";
    QCOMPARE(done[0][0].toBool(), success);
    QCOMPARE(ready.count(), int(success));
    if (success) {
      QVERIFY(qvariant_cast<Device>(ready[0][0]).userspace);
      const int expected = scenario == "dropout" && samples == 3 ? 6 : samples + 1;
      QCOMPARE(runner.deviceLists, expected);
      QCOMPARE(runner.trace.count("getvar is-userspace"), 2);
      for (const auto &command : runner.boundTrace)
        QVERIFY(command == "devices" || command.startsWith("-s TEST-SERIAL "));
    }
    QVERIFY(!DeviceOperationLease::owner());
  }
  void changedSlotPropertyDoesNotStopBeforeWrite() {
    FakeRunner runner;
    runner.device.variables["has-slot:boot"] = "yes";
    Plan plan;
    QString error;
    auto opts = options();
    opts.validateTable = false;
    QVERIFY2(
        OugaFlashPlanner::build(images(), runner.device, opts, &plan, &error),
        qPrintable(error));
    runner.device.variables["has-slot:boot"] = "no";
    OugaFlashService service(&runner);
    configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(std::any_of(runner.trace.cbegin(), runner.trace.cend(),
                       [](const QString &cmd) { return cmd.startsWith("flash boot_a "); }));
  }
  void stopDuringAsyncVerification() {
    FakeRunner runner;
    OugaFlashService service(&runner);
    configure(service);
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, options(), &plan,
                                     &error),
             qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    service.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(!done[0][0].toBool());
    for (const QString &line : runner.trace)
      QVERIFY(line == "devices" || line.startsWith("getvar "));
    QVERIFY(!service.busy());
  }
  void changedImageBetweenWrites() {
    FakeRunner runner;
    runner.device = fixtureDevice(Platform::MediaTek);
    auto ps = images();
    const QString changed = ps[2].path;
    bool mutated = false;
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "flash" && args.value(1) == "boot_a")
        mutated = put(changed, "changed after first write");
    };
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(FlashMode::Normal, Platform::MediaTek);
    opts.clearData = opts.autoReboot = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error),
             qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(mutated);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(runner.trace.join('\n').contains("flash my_company"));
    QVERIFY(runner.trace.contains("erase userdata"));
    QVERIFY(runner.trace.contains("reboot"));
  }
  void logSaveFailurePreservesFlashResult() {
    FakeRunner runner;
    OugaFlashService service(&runner); configure(service);
    QVERIFY(put(dir + "/blocked-logs", "file blocks the log directory"));
    service.configure(dir + "/fake-fastboot.exe", dir + "/blocked-logs");
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, options(), &plan, &error), qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy logs(&service, &OugaFlashService::log);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(done[0][1].toString(), QString("所有任务执行成功！"));
    QVERIFY(logs.last()[0].toString().startsWith("生成日志文件失败:"));
  }

  void successfulExecutionAndLogs() {
    FakeRunner r;
    OugaFlashService s(&r);
    configure(s);
    Plan p;
    QString e;
    auto opts = options();
    opts.autoReboot = true;
    QVERIFY(OugaFlashPlanner::build(images(), r.device, opts, &p, &e));
    QSignalSpy done(&s, &OugaFlashService::finished);
    s.execute(p);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    const auto files = QDir(dir + "/logs").entryList({"*.txt"}, QDir::Files);
    QCOMPARE(files.size(), 1);
    const auto content = read(dir + "/logs/" + files.first());
    QVERIFY(content.contains("TEST-SERIAL"));
    QVERIFY(content.contains("所有任务执行成功！"));
    QVERIFY(content.contains("SHA-256:"));
    QVERIFY(content.contains("[FLASH BEGIN] boot_a <="));
    QVERIFY(content.contains("[FASTBOOT CMD] -s TEST-SERIAL flash boot_a"));
    QVERIFY(content.contains("[FASTBOOT OUTPUT]"));
    QVERIFY(content.contains("[FLASH END] boot_a"));
    QVERIFY(content.indexOf("刷写任务总结") < content.indexOf("擦除FRP"));
    QCOMPARE(content.count("刷写任务总结"), 1);
    QVERIFY(content.contains("结束fastboot.exe进程 ...OK"));
    QVERIFY(QDir(dir + "/logs").entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
  }
  void forcePrewriteFailure() {
    FakeRunner r;
    r.device.slot = "b";
    r.failAt = "flash boot_a";
    OugaFlashService s(&r);
    configure(s);
    Plan p;
    QString e;
    QVERIFY(OugaFlashPlanner::build(images(), r.device,
                                    options(FlashMode::Force), &p, &e));
    QSignalSpy done(&s, &OugaFlashService::finished);
    s.execute(p);
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(!done[0][0].toBool());
    QVERIFY(!r.trace.contains("set_active a"));
  }
  void stopAndLease() {
    QWidget parent;
    FakeRunner r;
    r.holdFlash = true;
    OugaFlashService s(&r, &parent);
    configure(s);
    Plan p;
    QString e;
    QVERIFY(OugaFlashPlanner::build(images(), r.device, options(), &p, &e));
    QSignalSpy done(&s, &OugaFlashService::finished);
    QSignalSpy logs(&s, &OugaFlashService::log);
    parent.show();
    s.execute(p);
    QTRY_VERIFY(r.active && r.trace.last().startsWith("flash "));
    QObject other;
    QVERIFY(!DeviceOperationLease::acquire(&other));
    QVERIFY(!parent.close());
    parent.showMinimized();
    QVERIFY(s.busy());
    s.requestStop();
    QCOMPARE(logs.last()[0].toString(), QString("已请求停止，将在 boot_a 刷入完成后终止后续分区任务"));
    s.requestStop();
    QCOMPARE(logs.last()[0].toString(), QString("已收到停止请求，将在当前分区刷入完成后结束任务"));
    QVERIFY(r.running());
    QCOMPARE(done.count(), 0);
    int count = r.trace.size();
    r.complete(0, true, "OKAY");
    QTRY_COMPARE(done.count(), 1);
    QCOMPARE(r.trace.size(), count);
    QVERIFY(!done[0][0].toBool());
    QCOMPARE(std::count_if(logs.cbegin(), logs.cend(), [](const QList<QVariant> &row) {
      return row.first().toString() == "已停止任务";
    }), 1);
    QVERIFY(parent.close());
  }
  void afterSuperCheckpoint() {
    FakeRunner runner;
    runner.device.userspace = false;
    OugaFlashService service(&runner);
    configure(service);
    QVector<Partition> ps{image("boot"), image("super", superBytes())};
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, options(FlashMode::AfterSalesBootloader), &plan, &error), qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy cooling(&service, &OugaFlashService::coolingProgress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(cooling.size(), 121);
    QCOMPARE(cooling.first()[0].toInt(), 120);
    QCOMPARE(cooling.last()[0].toInt(), 0);
    QVERIFY(runner.trace.join('\n').contains("flash boot_a"));
    QVERIFY(runner.trace.join('\n').contains("flash boot_b"));
  }
  void standardFbdSequence_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<int>("modemLayout");
    QTest::addColumn<bool>("clearData");
    QTest::addColumn<bool>("autoReboot");
    for (FlashMode mode : {FlashMode::Normal, FlashMode::AfterSalesFastbootd})
      for (Platform platform : {Platform::Qualcomm, Platform::MediaTek})
        for (const QString slot : {"a", "b"})
          for (int modemLayout = 0; modemLayout < 3; ++modemLayout)
            for (bool clearData : {false, true})
              for (bool autoReboot : {false, true})
                QTest::newRow(qPrintable(QString("m%1-p%2-%3-modem%4-clear%5-reboot%6")
                    .arg(int(mode)).arg(int(platform)).arg(slot).arg(modemLayout)
                    .arg(clearData).arg(autoReboot)))
                    << int(mode) << int(platform) << slot << modemLayout
                    << clearData << autoReboot;
  }
  void standardFbdSequence() {
    QFETCH(int, mode);
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(int, modemLayout);
    QFETCH(bool, clearData);
    QFETCH(bool, autoReboot);
    const Platform pf = Platform(platform);
    const FlashMode fm = FlashMode(mode);
    const Device device = standardFbdDevice(pf, slot, modemLayout);
    const auto ps = standardFbdImages(slot, modemLayout);
    auto opts = options(fm, pf);
    opts.clearData = clearData;
    opts.autoReboot = autoReboot;
    opts.formatToolsReady = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(commands(plan), standardFbdCommands(fm, pf, slot, modemLayout,
                                                clearData, autoReboot));
    QCOMPARE(plan.device.partitions, device.partitions);
    QCOMPARE(plan.device.sizes, device.sizes);
    QCOMPARE(plan.options.targetSlot, slot);
    const bool sale = fm == FlashMode::AfterSalesFastbootd;
    const bool dual = sale || (modemLayout == 1 && pf == Platform::Qualcomm);
    QCOMPARE(plan.flashCount, 4 + (modemLayout ? (dual ? 2 : 1) : 0));
    QCOMPARE(plan.totalBytes, qint64(320 + (modemLayout ? 48 : 0)));
    for (const auto &step : plan.steps) {
      const bool bootloaderModem = (sale || (pf == Platform::Qualcomm && modemLayout == 1)) &&
                                   step.arguments.value(0) == "flash" &&
                                   (step.target == "modem_a" || step.target == "modem_b");
      if (step.kind != Step::ModeSwitch && step.kind != Step::PostActions)
        QCOMPARE(step.userspace, !bootloaderModem);
    }
  }
  void standardFbdExecution_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<int>("modemLayout");
    for (FlashMode mode : {FlashMode::Normal, FlashMode::AfterSalesFastbootd})
      for (Platform platform : {Platform::Qualcomm, Platform::MediaTek})
        for (const QString slot : {"a", "b"})
          for (int modemLayout : {1, 2})
            QTest::newRow(qPrintable(QString("m%1-p%2-%3-modem%4")
                .arg(int(mode)).arg(int(platform)).arg(slot).arg(modemLayout)))
                << int(mode) << int(platform) << slot << modemLayout;
  }
  void standardFbdExecution() {
    QFETCH(int, mode);
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(int, modemLayout);
    const Platform pf = Platform(platform);
    const FlashMode fm = FlashMode(mode);
    FakeRunner runner;
    runner.device = standardFbdDevice(pf, slot, modemLayout);
    // Readable markers satisfy dependency preflight only. FakeRunner never
    // executes these files or falls back to real platform-tools.
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"})
      QVERIFY(put(dir + "/" + name, "fixture-only"));
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(fm, pf);
    opts.clearData = opts.autoReboot = opts.formatToolsReady = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(standardFbdImages(slot, modemLayout), runner.device,
                                   opts, &plan, &error), qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual;
    for (const QString &line : runner.trace) {
      const QStringList args = line.split(' ');
      if (args.value(0) != "getvar" && args.value(0) != "devices")
        actual << args.mid(0, args.value(0) == "flash" ? 2 : -1).join(' ');
    }
    QCOMPARE(actual, standardFbdCommands(fm, pf, slot, modemLayout, true, true));
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last()[0].toInt(), plan.flashCount);
    QCOMPARE(progress.last()[1].toInt(), plan.flashCount);
    QCOMPARE(runner.device.slot, slot);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void manualWaitResumeMidFlash_data() {
    QTest::addColumn<bool>("recoveredOutput");
    QTest::addColumn<int>("outputStyle");
    QTest::newRow("normal") << false << 0;
    QTest::newRow("waiting-then-success") << true << 0;
    QTest::newRow("streamed-waiting-then-success") << true << 1;
  }
  void manualWaitResumeMidFlash() {
    QFETCH(bool, recoveredOutput);
    QFETCH(int, outputStyle);
    FakeRunner runner;
    if (recoveredOutput) {
      runner.failAt = "flash modem_a ";
      runner.failCode = 0;
      runner.failOnce = true;
      runner.failOutput = "< waiting for any device >\r\n"
          "Sending 'modem_a' (358400 KB) OKAY [ 8.834s]\r\n"
          "Writing 'modem_a' OKAY [ 0.270s]\r\nFinished. Total time: 9.548s\r\n";
      runner.outputStyle = outputStyle;
    }
    runner.device = standardFbdDevice(Platform::Qualcomm, "a", 1);
    runner.multipleDevices = false;
    bool hidden = false;
    runner.after = [&](const QStringList &args) {
      if (args == QStringList{"reboot", "bootloader"}) hidden = true;
      if (args == QStringList{"reboot", "fastboot"}) hidden = false;
    };
    runner.deviceList = [&](int) {
      return hidden ? QString() : runner.device.serial + "\tfastboot\n";
    };
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"})
      QVERIFY(put(dir + "/" + name, "fixture-only"));
    OugaFlashService service(&runner);
    configure(service);
    OugaFlashService::Timing timing;
    timing.pollMs = 1;
    timing.modeTimeoutMs = 250;
    timing.stableWindowMs = 1000;
    timing.stableSamples = 2;
    timing.waitScale = 0;
    timing.readTimeoutMs = 10;
    service.setTiming(timing);
    service.setManualWaitResume(true);
    auto opts = options(FlashMode::Normal, Platform::Qualcomm);
    opts.clearData = opts.autoReboot = opts.formatToolsReady = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(standardFbdImages("a", 1), runner.device, opts, &plan, &error),
             qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy paused(&service, &OugaFlashService::deviceWaitTimedOut);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    QSignalSpy logs(&service, &OugaFlashService::log);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(paused.count(), 1, 3000);
    QVERIFY(service.busy());
    QVERIFY(service.waitPaused());
    QCOMPARE(done.count(), 0);
    QCOMPARE(DeviceOperationLease::owner(), &service);
    QVERIFY(paused[0][0].toString().startsWith("等待Fastboot设备连接..."));
    auto count = [&](const QString &prefix) {
      return int(std::count_if(runner.trace.cbegin(), runner.trace.cend(),
                               [&](const QString &line) { return line.startsWith(prefix); }));
    };
    QCOMPARE(count("reboot bootloader"), 1);
    QCOMPARE(count("flash boot_a "), 1);
    QCOMPARE(count("flash modem_backup_a "), 1);
    QCOMPARE(count("flash system_a "), 1);
    QCOMPARE(count("flash modem_a "), 0);
    const int pausedLists = runner.deviceLists;
    QTest::qWait(300);
    QCOMPARE(runner.deviceLists, pausedLists);
    QCOMPARE(done.count(), 0);
    hidden = false;
    service.resumeDeviceWait();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 6000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(count("flash modem_a "), 1);
    QCOMPARE(count("flash modem_b "), 1);
    QCOMPARE(count("flash boot_a "), 1);
    QCOMPARE(count("reboot bootloader"), 1);
    QCOMPARE(progress.last()[0].toInt(), plan.flashCount);
    QStringList messages;
    for (const auto &entry : logs) messages << entry[0].toString();
    const QString log = messages.join('\n');
    QVERIFY(log.contains(QString("刷写任务总结：成功 %1 个，失败 0 个.").arg(plan.flashCount)));
    QVERIFY(!log.contains("Fastboot 通信失败"));
    QVERIFY(!service.waitPaused());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void standardFbdFailureBoundary_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<int>("failure");
    for (FlashMode mode : {FlashMode::Normal, FlashMode::AfterSalesFastbootd})
      for (Platform platform : {Platform::Qualcomm, Platform::MediaTek})
        for (const QString slot : {"a", "b"})
          for (int failure = 0; failure < 6; ++failure)
            QTest::newRow(qPrintable(QString("m%1-p%2-%3-failure%4")
                .arg(int(mode)).arg(int(platform)).arg(slot).arg(failure)))
                << int(mode) << int(platform) << slot << failure;
  }
  void standardFbdFailureBoundary() {
    QFETCH(int, mode);
    QFETCH(int, platform);
    QFETCH(QString, slot);
    QFETCH(int, failure);
    const Platform pf = Platform(platform);
    const FlashMode fm = FlashMode(mode);
    FakeRunner runner;
    runner.device = standardFbdDevice(pf, slot, 1);
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"})
      QVERIFY(put(dir + "/" + name, "fixture-only"));
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(fm, pf);
    opts.clearData = opts.autoReboot = opts.formatToolsReady = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(standardFbdImages(slot, 1), runner.device,
                                   opts, &plan, &error), qPrintable(error));
    const bool dual = pf == Platform::Qualcomm || fm == FlashMode::AfterSalesFastbootd;
    const QString firstModem = "flash modem_" + (dual ? QString("a") : slot);
    const QString lastModem = "flash modem_" + (dual ? QString("b") : slot);
    if (failure == 0) {
      runner.failAt = firstModem;
      runner.failCode = 0; // FAILED must override a zero exit code.
    } else if (failure == 1) {
      runner.failAt = lastModem;
      runner.failCode = 2;
      runner.failOutput = "unclassified native output";
    } else if (failure == 2) {
      runner.failAt = firstModem;
      runner.normal = false;
      runner.failCode = -1;
    } else if (failure == 3) {
      runner.after = [&](const QStringList &args) {
        if (args.mid(0, 2).join(' ') == firstModem)
          service.requestStop();
      };
    } else if (failure == 4) {
      runner.failAt = "delete-logical-partition system_a-cow";
      runner.failOutput = "FAILED transport read failed: partition does not exist";
    } else {
      runner.failAt = pf == Platform::Qualcomm ? "reboot bootloader" : "flash boot_" + slot;
    }
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    const bool sale = fm == FlashMode::AfterSalesFastbootd;
    const bool stopped = failure == 3;
    const bool fatal = !sale && failure == 5 && pf == Platform::Qualcomm;
    const bool ignored = failure == 4 || (sale && failure == 5 && pf == Platform::Qualcomm);
    QCOMPARE(done[0][0].toBool(), ignored);
    const QString boundary = failure == 3 ? firstModem : runner.failAt;
    QVERIFY(!runner.trace.isEmpty());
    QVERIFY(std::any_of(runner.trace.cbegin(), runner.trace.cend(), [&](const QString &cmd) {
      return cmd.startsWith(boundary);
    }));
    if (stopped || fatal)
      QVERIFY2(runner.trace.last().startsWith(boundary), qPrintable(runner.trace.join('\n')));
    QCOMPARE(runner.trace.contains("erase userdata"), !stopped && !fatal);
    QCOMPARE(runner.trace.contains("erase frp"), !stopped && !fatal);
    QCOMPARE(runner.trace.contains("reboot"), !stopped && !fatal);
    for (const QString &line : runner.trace)
      QVERIFY(!line.startsWith("set_active ") &&
              !line.startsWith("create-logical-partition "));
    for (const auto &row : progress)
      QVERIFY(row[2].toString() != "全部步骤成功");
    QCOMPARE(runner.device.slot, slot);
    QVERIFY(!DeviceOperationLease::owner());
  }
private:
  // Independent reference order: do not derive this oracle from production helpers.
  QStringList criticalImages(Platform platform) {
    return platform == Platform::Qualcomm
        ? QStringList{"boot", "dtbo", "init_boot", "modem", "recovery",
                      "vbmeta", "vbmeta_system", "vbmeta_vendor", "vendor_boot"}
        : QStringList{"boot", "dtbo", "init_boot", "lk", "vbmeta",
                      "vbmeta_system", "vbmeta_vendor", "vendor_boot"};
  }
  QVector<Partition> repairImages(Platform platform) {
    QVector<Partition> ps;
    for (const QString &name : criticalImages(platform)) ps << image(name);
    // Neither source enumeration nor UI selection order should affect writes.
    std::reverse(ps.begin(), ps.end());
    return ps;
  }
  Device repairDevice(Platform platform, const QString &start, int layout) {
    auto device = fixtureDevice(platform, start, false);
    for (const QString &name : criticalImages(platform)) {
      if (layout == 0 || (layout == 2 && name != "boot" && name != "modem" && name != "lk")) continue;
      device.partitions.remove(name + "_a");
      device.partitions.remove(name + "_b");
      device.sizes.remove(name + "_a");
      device.sizes.remove(name + "_b");
      device.partitions.insert(name);
      device.sizes[name] = 1024 * 1024;
      device.variables["has-slot:" + name] = "no";
    }
    return device;
  }
  QStringList repairCommands(Platform platform, int) {
    QStringList cmds;
    for (const QString &name : criticalImages(platform))
      cmds << "flash " + name + "_a" << "flash " + name + "_b";
    return cmds << "reboot fastboot";
  }
  QStringList repairTrace(const FakeRunner &runner) {
    QStringList out;
    for (const QString &cmd : runner.trace)
      if (!cmd.startsWith("getvar ") && cmd != "devices")
        out << (cmd.startsWith("flash ") ? cmd.section(' ', 0, 1) : cmd);
    return out;
  }
  Device afterSalesDevice(Platform platform, const QString &start,
                          int largerSlot, bool slotless) {
    Device device = fixtureDevice(platform, start, false);
    if (largerSlot == 1) device.sizes["system_a"] += 1024;
    if (largerSlot == 2) device.sizes["system_b"] += 1024;
    for (const QString name : {"modem_backup", "abl"})
      for (const QString slot : {"a", "b"}) {
        device.partitions.insert(name + "_" + slot);
        device.sizes[name + "_" + slot] = 1024 * 1024;
      }
    if (slotless)
      for (const QString name : {"boot", "modem", "modem_backup"}) {
        for (const QString slot : {"a", "b"}) {
          device.partitions.remove(name + "_" + slot);
          device.sizes.remove(name + "_" + slot);
        }
        device.partitions.insert(name);
        device.sizes[name] = 1024 * 1024;
        device.variables["has-slot:" + name] = "no";
      }
    return device;
  }
  QVector<Partition> afterSalesImages(Platform platform) {
    QVector<Partition> ps;
    for (const QString &name : criticalImages(platform))
      ps << image(name, QByteArray(64, 'c'));
    if (platform == Platform::MediaTek)
      ps << image("modem", QByteArray(32, 'm'));
    ps << image("modem_backup", QByteArray(96, 'b'))
       << image("abl", QByteArray(128, 'a'))
       << image("system", QByteArray(512, 's'))
       << image("super", superBytes());
    return ps;
  }
  QStringList afterSalesCommands(Platform platform, const QString &finalSlot,
                                 bool slotless, bool clear, bool reboot) {
    QStringList cmds;
    for (const QString &name : criticalImages(platform)) {
      cmds << "flash " + name + "_a" << "flash " + name + "_b";
    }
    cmds << "reboot fastboot" << "delete-logical-partition system_a-cow";
    if (platform == Platform::MediaTek && !slotless)
      cmds << "flash modem_a" << "flash modem_b";
    if (!slotless) cmds << "flash modem_backup_a" << "flash modem_backup_b";
    cmds << "flash abl_a" << "flash abl_b" << "getvar all"
         << "set_active " + finalSlot;
    if (clear) {
      cmds << "erase userdata" << "erase metadata";
      cmds << "-w" << "erase frp";
    }
    if (reboot) cmds << "reboot";
    return cmds;
  }
private slots:
  void referenceRepairSources_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("sale");
    for (const QString scenario : {"root-img", "root-bin", "images", "radio", "root-priority",
                                   "table-priority", "table-missing", "unchecked", "no-source"})
      for (bool sale : {false, true})
        QTest::newRow(qPrintable(scenario + QString::number(sale))) << scenario << sale;
  }
  void referenceRepairSources() {
    QFETCH(QString, scenario); QFETCH(bool, sale);
    QVERIFY(QDir().mkpath(dir + "/IMAGES"));
    QVERIFY(QDir().mkpath(dir + "/RADIO"));
    QVector<Partition> table;
    QString expected;
    if (scenario == "root-img" || scenario == "root-priority" || scenario == "unchecked")
      expected = dir + "/boot.img";
    else if (scenario == "root-bin") expected = dir + "/boot.bin";
    else if (scenario == "images" || scenario == "table-missing") expected = dir + "/IMAGES/boot.bin";
    else if (scenario == "radio") expected = dir + "/RADIO/boot.img";
    else if (scenario == "table-priority") {
      for (const QString name : {"boot_b", "boot_a", "boot"}) {
        Partition image;
        image.name = name;
        image.path = dir + "/RADIO/" + name + ".iso";
        image.bytes = image.expandedBytes = 512;
        image.selected = false;
        QVERIFY(put(image.path, QByteArray(512, 'b')));
        table << image;
      }
      expected = sale ? dir + "/RADIO/boot.iso" : dir + "/IMAGES/boot.img";
      QVERIFY(put(dir + "/IMAGES/boot.img", QByteArray(512, 'i')));
    }
    if (!expected.isEmpty()) QVERIFY(put(expected, QByteArray(512, 'b')));
    if (scenario == "root-priority") {
      QVERIFY(put(dir + "/boot.bin", "bin"));
      QVERIFY(put(dir + "/IMAGES/boot.img", "images"));
    }
    if (scenario == "table-missing") {
      Partition missing; missing.name = "boot"; missing.path = dir + "/boot(缺失).img";
      QVERIFY(put(missing.path, "missing")); table << missing;
    }
    if (scenario == "unchecked") {
      Partition image; image.name = "boot"; image.path = expected; image.selected = false;
      table << image;
    }
    const auto sources = OugaPackage::repairSources(dir, table, sale);
    QCOMPARE(sources.size(), expected.isEmpty() ? 0 : 1);
    if (!sources.isEmpty()) {
      QCOMPARE(sources.first().name, QString("boot"));
      QCOMPARE(sources.first().path, expected);
      QVERIFY(sources.first().selected);
    }
  }
  void referenceIndependentDeviceGates_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("condition");
    for (auto mode : {FlashMode::RepairFastbootd, FlashMode::AfterSalesBootloader, FlashMode::AfterSalesFastbootd})
      for (const QString condition : {"locked", "unlock-unknown", "platform-unknown", "no-slot", "product-changes", "slot-changes"})
        QTest::newRow(qPrintable(QString::number(int(mode)) + condition)) << int(mode) << condition;
  }
  void referenceIndependentDeviceGates() {
    QFETCH(int, mode); QFETCH(QString, condition);
    const auto fm = FlashMode(mode);
    FakeRunner runner; runner.device = fixtureDevice(Platform::Qualcomm, "b", fm == FlashMode::AfterSalesFastbootd);
    if (condition == "locked") runner.device.unlocked = false;
    if (condition == "unlock-unknown") runner.device.unlockKnown = false;
    if (condition == "platform-unknown") runner.device.platform = Platform::Unknown;
    if (condition == "no-slot") runner.device.slot.clear();
    auto ps = repairImages(Platform::Qualcomm);
    for (auto &image : ps) image.selected = fm != FlashMode::RepairFastbootd;
    auto opts = options(fm); opts.afterSuper = fm == FlashMode::AfterSalesBootloader;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    if (condition == "product-changes") runner.device.product = "CHANGED";
    if (condition == "slot-changes") runner.device.slot = "a";
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished), logs(&service, &OugaFlashService::log);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QString text; for (const auto &line : logs) text += line[0].toString() + '\n';
    QVERIFY(!text.contains("刷写任务总结"));
    QVERIFY(!text.contains("线刷流程结束"));
    QVERIFY(!text.contains("请将手机停留"));
    const auto files = QDir(dir + "/logs").entryList({"*.txt"}, QDir::Files);
    QCOMPARE(files.size(), fm == FlashMode::AfterSalesFastbootd ? 1 : 0);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void repairFastbootdSequence_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("start");
    QTest::addColumn<int>("layout");
    for (int pf : {1, 2})
      for (const QString slot : {"a", "b"})
        for (int layout = 0; layout < 3; ++layout)
          QTest::newRow(qPrintable(QString("%1-%2-layout%3").arg(pf).arg(slot).arg(layout)))
              << pf << slot << layout;
  }
  void repairFastbootdSequence() {
    QFETCH(int, platform); QFETCH(QString, start); QFETCH(int, layout);
    const Platform pf = Platform(platform);
    const auto ps = repairImages(pf);
    const auto device = repairDevice(pf, start, layout);
    auto opts = options(FlashMode::RepairFastbootd, pf);
    // A repair must not inherit normal flashing's selected destructive options.
    opts.clearData = opts.autoReboot = true;
    opts.formatToolsReady = false;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    const auto expected = repairCommands(pf, layout);
    QCOMPARE(commands(plan), expected);
    QCOMPARE(plan.options.targetSlot, start);
    QVERIFY(!plan.options.clearData && !plan.options.autoReboot);
    QCOMPARE(plan.flashCount, expected.size() - 1);
    QCOMPARE(plan.totalBytes, qint64(plan.flashCount) * 512);
    QCOMPARE(plan.steps.last().kind, Step::ModeSwitch);
    QVERIFY(plan.steps.last().userspace);
    for (const auto &s : plan.steps)
      if (!s.image.isEmpty()) QVERIFY(!s.userspace);
  }
  void repairFastbootdExecution_data() { repairFastbootdSequence_data(); }
  void repairFastbootdExecution() {
    QFETCH(int, platform); QFETCH(QString, start); QFETCH(int, layout);
    const Platform pf = Platform(platform);
    FakeRunner runner;
    runner.device = repairDevice(pf, start, layout);
    auto opts = options(FlashMode::RepairFastbootd, pf);
    opts.clearData = opts.autoReboot = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(repairImages(pf), runner.device, opts, &plan, &error), qPrintable(error));
    QVERIFY(put(dir + "/fastboot.exe", "fake"));
    OugaFlashService service(&runner);
    service.configure(dir + "/fastboot.exe", dir + "/logs");
    service.setTiming({1, 1500, 1000, 3, 0});
    int fbdProbes = 0;
    runner.beforeProbe = [&](Device &d, int) { if (d.userspace) ++fbdProbes; };
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(repairTrace(runner), repairCommands(pf, layout));
    for (const QString &cmd : runner.boundTrace)
      QVERIFY(cmd == "devices" || cmd.startsWith("-s TEST-SERIAL "));
    QVERIFY(runner.device.userspace);
    QCOMPARE(runner.device.slot, start);
    QCOMPARE(fbdProbes, 2); // Wait mode query, then the final stability mode query.
    QCOMPARE(progress.last()[0].toInt(), plan.flashCount);
    QCOMPARE(progress.last()[1].toInt(), plan.flashCount);
    QVERIFY(QDir(dir + "/logs").entryList({"*.txt"}, QDir::Files).isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void repairFastbootdPreflight_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    for (int pf : {1, 2})
      for (int failure = 0; failure < 10; ++failure)
        QTest::newRow(qPrintable(QString("%1-invalid%2").arg(pf).arg(failure))) << pf << failure;
  }
  void repairFastbootdPreflight() {
    QFETCH(int, platform); QFETCH(int, failure);
    const Platform pf = Platform(platform);
    auto device = repairDevice(pf, "b", 0);
    auto ps = repairImages(pf);
    auto opts = options(FlashMode::RepairFastbootd, pf);
    opts.validateTable = false;
    if (failure == 0) ps.removeLast();
    if (failure == 1) ps.last().selected = false;
    if (failure == 2) ps << ps.first();
    if (failure == 3) device.sizes.remove("vendor_boot_b");
    if (failure == 4) device.sizes["vendor_boot_b"] = 16;
    if (failure == 5) device.partitions.remove("vendor_boot_b");
    if (failure == 6) device.unlocked = false;
    if (failure == 7) device.unlockKnown = false;
    if (failure == 8) device.userspace = true;
    if (failure == 9) opts.packagePlatform = pf == Platform::Qualcomm ? Platform::MediaTek : Platform::Qualcomm;
    Plan plan; QString error;
    const bool rejected = failure == 8;
    QCOMPARE(OugaFlashPlanner::build(ps, device, opts, &plan, &error), !rejected);
    if (rejected) QVERIFY(!error.isEmpty());
    else {
      QVERIFY(error.isEmpty());
      // Missing sources are skipped; unreported or small targets still receive
      // explicit A/B commands and return their result at execution time.
      const bool bootPresent = failure != 0;
      QCOMPARE(commands(plan).contains("flash boot_a"), bootPresent);
      QCOMPARE(commands(plan).contains("flash boot_b"), bootPresent);
    }
  }
  void repairFastbootdFailureBoundary_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    QTest::addColumn<QString>("target");
    for (int pf : {1, 2}) {
      for (int failure = 0; failure < 5; ++failure)
        for (const QString target : {"boot_a", "boot_b", "dtbo_b", "vendor_boot_b"})
          QTest::newRow(qPrintable(QString("%1-failure%2-%3").arg(pf).arg(failure).arg(target))) << pf << failure << target;
      for (int failure = 5; failure <= 10; ++failure)
        QTest::newRow(qPrintable(QString("%1-mode-or-image%2").arg(pf).arg(failure))) << pf << failure << QString("vendor_boot_b");
    }
  }
  void repairFastbootdFailureBoundary() {
    QFETCH(int, platform); QFETCH(int, failure); QFETCH(QString, target);
    const Platform pf = Platform(platform);
    FakeRunner runner;
    runner.device = repairDevice(pf, "b", 0);
    const auto ps = repairImages(pf);
    auto opts = options(FlashMode::RepairFastbootd, pf);
    opts.clearData = opts.autoReboot = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    QVERIFY(put(dir + "/fastboot.exe", "fake"));
    OugaFlashService service(&runner);
    service.configure(dir + "/fastboot.exe", dir + "/logs");
    service.setTiming({1, 200, 100, 3, 0});
    bool injected = false;
    if (failure < 3 || failure == 7) {
      runner.failAt = failure == 7 ? "reboot fastboot" : "flash " + target;
      runner.failCode = failure == 0 ? 0 : 2;
      runner.normal = failure != 2;
      runner.failOutput = failure == 1 ? "OKAY\nFinished" : "FAILED (remote: injected repair failure)";
    } else if (failure == 5) {
      runner.stuckMode = true;
    } else if (failure == 9) {
      runner.beforeProbe = [&](Device &d, int) {
        if (d.userspace) { injected = true; d.sizes["boot_a"] += 1; }
      };
    } else {
      runner.after = [&](const QStringList &args) {
        const QString trigger = failure == 8 ? "boot_a" : target;
        if (args.value(0) != "flash" || args.value(1) != trigger) return;
        injected = true;
        if (failure == 3) service.requestStop();
        if (failure == 4) runner.device.serial = "REPLACEMENT";
        if (failure == 6) runner.disconnected = true;
        if (failure == 8) {
          const auto vendor = std::find_if(ps.cbegin(), ps.cend(), [](const Partition &p) {
            return p.name == "vendor_boot";
          });
          QVERIFY(vendor != ps.cend());
          QVERIFY(put(vendor->path, QByteArray(512, 'x')));
        }
        if (failure == 10) runner.device.slot = "a";
      };
    }
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), failure == 8 || failure == 9 || failure == 10);
    const auto trace = repairTrace(runner);
    if (failure < 3 || failure == 7) {
      QVERIFY(std::any_of(runner.trace.cbegin(), runner.trace.cend(), [&](const QString &cmd) { return cmd.startsWith(runner.failAt); }));
    } else if (failure != 5) {
      QVERIFY(injected);
    }
    if (failure < 3) {
      // A failed critical write does not stop the remaining A/B attempts or
      // prevent reboot when at least one other image succeeded.
      QCOMPARE(trace, repairCommands(pf, 0));
      QCOMPARE(progress.last()[0].toInt(), plan.flashCount);
    }
    if (failure == 3) {
      const int index = repairCommands(pf, 0).indexOf("flash " + target);
      QVERIFY(index >= 0);
      QCOMPARE(trace, repairCommands(pf, 0).mid(0, index + 1));
      QCOMPARE(progress.last()[0].toInt(), index + 1);
    }
    if (failure == 8) QVERIFY(trace.contains("flash vendor_boot_a"));
    if (failure == 8) QVERIFY(trace.contains("reboot fastboot"));
    if (failure == 4) {
      // The old serial remains bound. A replacement must not receive a command;
      // a last-write replacement can be detected by the attempted old-serial reboot.
      for (const QString &cmd : runner.boundTrace) QVERIFY(cmd == "devices" || cmd.startsWith("-s TEST-SERIAL "));
      QVERIFY(trace.contains("reboot fastboot"));
      QVERIFY(!runner.device.userspace);
    }
    for (const QString &cmd : trace)
      QVERIFY(!cmd.startsWith("erase ") && !cmd.startsWith("set_active ") && cmd != "-w" && cmd != "reboot");
    QCOMPARE(runner.device.slot, failure == 10 ? QString("a") : QString("b"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void afterSalesBootloaderSequence_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("start");
    QTest::addColumn<int>("largerSlot");
    QTest::addColumn<bool>("slotless");
    QTest::addColumn<bool>("clear");
    QTest::addColumn<bool>("reboot");
    for (int pf : {1, 2})
      for (const QString slot : {"a", "b"})
        for (int larger : {0, 1, 2})
          for (bool noSlot : {false, true})
            for (int end = 0; end < 4; ++end)
              QTest::newRow(qPrintable(QString("%1-%2-size%3-noslot%4-end%5")
                  .arg(pf).arg(slot).arg(larger).arg(noSlot).arg(end)))
                  << pf << slot << larger << noSlot << bool(end & 1) << bool(end & 2);
  }
  void afterSalesBootloaderSequence() {
    QFETCH(int, platform); QFETCH(QString, start); QFETCH(int, largerSlot);
    QFETCH(bool, slotless); QFETCH(bool, clear); QFETCH(bool, reboot);
    const Platform pf = Platform(platform);
    const Device device = afterSalesDevice(pf, start, largerSlot, slotless);
    auto ps = afterSalesImages(pf);
    auto opts = options(FlashMode::AfterSalesBootloader, pf);
    opts.afterSuper = true;
    opts.clearData = clear; opts.autoReboot = reboot; opts.formatToolsReady = true;
    Plan tail; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &tail, &error), qPrintable(error));
    const QString finalSlot = largerSlot == 2 ? "b" : "a";
    QCOMPARE(tail.options.targetSlot, start);
    QStringList expected = afterSalesCommands(pf, finalSlot, slotless, clear, reboot);
    // Best-slot choice is deferred until its own execution-time getvar read.
    expected.removeAll("getvar all");
    expected.removeAll("set_active " + finalSlot);
    QCOMPARE(commands(tail), expected);
    qint64 bytes = 0; int writes = 0;
    for (const QString &cmd : expected) {
      if (!cmd.startsWith("flash ")) continue;
      ++writes;
      const QString name = baseName(cmd.mid(6));
      const auto found = std::find_if(ps.cbegin(), ps.cend(), [&](const Partition &p) {
        return baseName(p.name) == name;
      });
      QVERIFY(found != ps.cend()); bytes += found->expandedBytes;
    }
    QCOMPARE(tail.flashCount, writes); QCOMPARE(tail.totalBytes, bytes);
    QVERIFY(tail.device.sameSnapshot(device));
    for (const Step &s : tail.steps)
      if (!s.image.isEmpty())
        QCOMPARE(s.userspace, !criticalImages(pf).contains(baseName(s.target)));
    opts.afterSuper = false;
    Plan full;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &full, &error), qPrintable(error));
    QCOMPARE(commands(full), QStringList({"erase super", "flash super"}));
    QCOMPARE(full.steps[2].kind, Step::Wait);
    QCOMPARE(full.steps[2].waitMs, 120000);
    QCOMPARE(full.steps[3].kind, Step::Checkpoint);
    QCOMPARE(full.flashCount, 1);
    QCOMPARE(full.totalBytes, ps.last().bytes);
  }
  void afterSalesBootloaderPreflight_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    for (int pf : {1, 2})
      for (int failure = 0; failure < 6; ++failure)
        QTest::newRow(qPrintable(QString("%1-invalid%2").arg(pf).arg(failure))) << pf << failure;
  }
  void afterSalesBootloaderPreflight() {
    QFETCH(int, platform); QFETCH(int, failure);
    const Platform pf = Platform(platform);
    auto device = afterSalesDevice(pf, "a", 2, false);
    auto ps = afterSalesImages(pf);
    auto opts = options(FlashMode::AfterSalesBootloader, pf);
    if (failure == 0) device.sizes.remove("vendor_b");
    if (failure == 1) device.sizes["system_b"] = quint64(LLONG_MAX);
    if (failure == 2) device.sizes["modem_backup_b"] = 16;
    if (failure == 3) device.sizes.remove("modem_backup_b");
    if (failure == 4) device.partitions.remove("modem_backup_b");
    if (failure == 5) ps.removeFirst();
    QString error; Plan plan;
    // Sale Super preparation does not require complete capacities for the tail.
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(commands(plan), QStringList({"erase super", "flash super"}));
    opts.afterSuper = true;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    QVERIFY(commands(plan).contains("reboot fastboot"));
  }
  void afterSalesBootloaderExecution_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("start");
    QTest::addColumn<int>("largerSlot");
    for (int pf : {1, 2})
      for (const QString slot : {"a", "b"})
        for (int larger : {0, 1, 2})
          QTest::newRow(qPrintable(QString("%1-%2-size%3").arg(pf).arg(slot).arg(larger)))
              << pf << slot << larger;
  }
  void afterSalesBootloaderExecution() {
    QFETCH(int, platform); QFETCH(QString, start); QFETCH(int, largerSlot);
    const Platform pf = Platform(platform);
    FakeRunner runner;
    runner.device = afterSalesDevice(pf, start, largerSlot, false);
    auto ps = afterSalesImages(pf);
    auto opts = options(FlashMode::AfterSalesBootloader, pf);
    opts.clearData = opts.autoReboot = true; opts.formatToolsReady = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    QVERIFY(put(dir + "/fastboot.exe", "fake"));
    QVERIFY(put(dir + "/make_f2fs.exe", "fake"));
    QVERIFY(put(dir + "/mke2fs.exe", "fake"));
    QVERIFY(put(dir + "/mke2fs.conf", "fake"));
    OugaFlashService service(&runner);
    service.setTiming({1, 1500, 1000, 3, 0});
    service.configure(dir + "/fastboot.exe", dir + "/logs");
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy progress(&service, &OugaFlashService::progress);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QStringList actual;
    for (const QString &cmd : runner.trace)
      if (!cmd.startsWith("getvar ") && cmd != "devices")
        actual << (cmd.startsWith("flash ") ? cmd.section(' ', 0, 1) : cmd);
    const QString finalSlot = largerSlot == 2 ? "b" : "a";
    auto expected = afterSalesCommands(pf, finalSlot, false, true, true);
    expected.removeAll("getvar all");
    QCOMPARE(actual, QStringList({"erase super", "flash super"}) + expected);
    QCOMPARE(runner.device.slot, finalSlot);
    QCOMPARE(progress.last()[0].toInt(), expected.filter("flash ").size() + 1);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void afterSalesBootloaderFailureBoundary_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    for (int pf : {1, 2})
      for (int failure = 0; failure < 11; ++failure)
        QTest::newRow(qPrintable(QString("%1-failure%2").arg(pf).arg(failure))) << pf << failure;
  }
  void afterSalesBootloaderFailureBoundary() {
    QFETCH(int, platform); QFETCH(int, failure);
    const Platform pf = Platform(platform);
    FakeRunner runner;
    runner.device = afterSalesDevice(pf, "a", 2, false);
    auto ps = afterSalesImages(pf);
    auto opts = options(FlashMode::AfterSalesBootloader, pf);
    opts.afterSuper = true; opts.clearData = opts.autoReboot = true; opts.formatToolsReady = true;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    QVERIFY(put(dir + "/fastboot.exe", "fake"));
    QVERIFY(put(dir + "/make_f2fs.exe", "fake"));
    QVERIFY(put(dir + "/mke2fs.exe", "fake")); QVERIFY(put(dir + "/mke2fs.conf", "fake"));
    OugaFlashService service(&runner);
    service.setTiming({1, 500, 1000, 3, 0});
    service.configure(dir + "/fastboot.exe", dir + "/logs");
    if (failure < 3) {
      runner.failAt = failure == 0 ? "flash dtbo_b" : "flash modem_backup_b";
      runner.failCode = failure == 0 ? 0 : 2;
      runner.normal = failure != 2;
    } else if (failure == 3) {
      runner.failAt = "reboot fastboot";
    } else if (failure == 4) {
      runner.after = [&](const QStringList &a) {
        if (a.mid(0, 2).join(' ') == "flash abl_b") service.requestStop();
      };
    } else {
      runner.after = [&](const QStringList &a) {
        if (failure == 10 && a == QStringList({"reboot", "fastboot"})) {
          runner.device.sizes["system_a"] += 2 * 1024 * 1024;
          return;
        }
        if (a.mid(0, 2).join(' ') != "flash abl_b") return;
        if (failure == 5) runner.device.sizes["system_a"] += 2 * 1024 * 1024;
        if (failure == 6) runner.device.sizes.remove("system_b");
        if (failure == 7) runner.device.serial = "REPLACEMENT";
        if (failure == 8) runner.device.slot = "b";
        if (failure == 9) runner.disconnected = true;
      };
    }
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), failure >= 5);
    if (failure < 4) {
      QVERIFY(std::any_of(runner.trace.cbegin(), runner.trace.cend(),
                         [&](const QString &cmd) { return cmd.startsWith(runner.failAt); }));
    } else {
      QVERIFY(std::any_of(runner.trace.cbegin(), runner.trace.cend(),
                         [](const QString &cmd) { return cmd.startsWith("flash abl_b "); }));
    }
    // Capacity changes are read at the slot-choice point. Ordinary flash errors
    // still allow slot selection and cleanup; stop and reboot failure do not.
    const bool postActions = failure != 3 && failure != 4;
    QCOMPARE(runner.trace.contains("erase userdata"), postActions);
    QCOMPARE(runner.trace.contains("erase frp"), postActions);
    QCOMPARE(runner.trace.contains("reboot"), postActions);
    for (const QString &cmd : runner.boundTrace)
      QVERIFY(cmd == "devices" || cmd.startsWith("-s TEST-SERIAL "));
    if (failure == 5 || failure == 6 || failure == 10)
      QVERIFY(runner.trace.contains("set_active a"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void afterSalesTailUsesVerifiedTargets_data() {
    QTest::addColumn<int>("platform");
    QTest::newRow("qualcomm") << 1;
    QTest::newRow("mediatek") << 2;
  }
  void afterSalesTailUsesVerifiedTargets() {
    QFETCH(int, platform);
    const Platform pf = Platform(platform);
    auto device = fixtureDevice(pf, "a", false);
    device.sizes["system_b"] += 1024 * 1024;
    for (const QString slot : {"a", "b"}) {
      device.partitions.insert("modem_backup_" + slot);
      device.sizes["modem_backup_" + slot] = 1024 * 1024;
    }
    QVector<Partition> ps;
    for (const QString &name : criticalImages(pf))
      ps << image(name);
    if (pf == Platform::MediaTek)
      ps << image("modem");
    ps << image("system") << image("super", superBytes())
       << image("modem_backup");
    auto opts = options(FlashMode::AfterSalesBootloader, pf);
    opts.afterSuper = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error),
             qPrintable(error));
    QCOMPARE(plan.options.targetSlot, QString("a"));
    const QStringList cmds = commands(plan);
    for (const QString &name : criticalImages(pf)) {
      QCOMPARE(cmds.count("flash " + name + "_a"), 1);
      QCOMPARE(cmds.count("flash " + name + "_b"), 1);
    }
    QVERIFY(!cmds.contains("flash system_a") &&
            !cmds.contains("flash system_b"));
    QCOMPARE(cmds.count("flash modem_backup_b"), 1);
    QCOMPARE(cmds.count("flash modem_backup_a"), 1);
    if (pf == Platform::MediaTek) {
      QCOMPARE(cmds.count("flash modem_b"), 1);
      QCOMPARE(cmds.count("flash modem_a"), 1);
    }
    QCOMPARE(cmds.count("set_active b"), 0);
    QVERIFY(std::any_of(plan.steps.cbegin(), plan.steps.cend(), [](const Step &step) {
      return step.kind == Step::Reprobe;
    }));
    QVERIFY(cmds.indexOf("reboot fastboot") <
            cmds.indexOf("flash modem_backup_b"));
    for (const QString &key : device.sizes.keys())
      if (device.isLogical(key) && key.endsWith("_b"))
        device.sizes.remove(key);
    QVERIFY2(OugaFlashPlanner::build(ps, device, opts, &plan, &error), qPrintable(error));
    QCOMPARE(afterSalesSlot(device), QString("a"));
  }
  void afterSuperReconfirmationAndResume() {
    FakeRunner runner;
    runner.device.userspace = false;
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "flash" && args.value(1) == "super")
        runner.device.sizes["system_b"] += 1024 * 1024;
    };
    QVector<Partition> ps{image("boot"), image("system"), image("super", superBytes())};
    OugaFlashService service(&runner); configure(service);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, options(FlashMode::AfterSalesBootloader), &plan, &error), qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(runner.device.slot, QString("b"));
    QVERIFY(!runner.trace.join('\n').contains("flash system_"));
    QCOMPARE(QDir(dir + "/logs").entryList({"*.txt"}, QDir::Files).size(), 0);
  }
  void payloadFailureNeverPrepared() {
    QString f = dir + "/payload.bin", output = dir + "-out";
    QVERIFY(put(f, payloadBytes(true)));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared);
    prep.payload(dir + "/absent.exe", f, output);
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(!done[0][0].toBool());
    QCOMPARE(ready.count(), 0);
  }
  void payloadPreparationClassification_data() {
    QTest::addColumn<bool>("sourceOperation");
    QTest::addColumn<bool>("oldMetadata");
    QTest::addColumn<bool>("provideOldImages");
    QTest::addColumn<bool>("mixed");
    QTest::addColumn<QStringList>("selected");
    QTest::addColumn<bool>("success");
    QTest::newRow("full-minor9-no-old-images")
        << false << false << false << false << QStringList() << true;
    QTest::newRow("full-old-metadata-no-old-images")
        << false << true << false << false << QStringList() << true;
    QTest::newRow("source-copy-needs-old-images")
        << true << true << false << false << QStringList() << false;
    QTest::newRow("source-copy-missing-baseline-metadata")
        << true << false << true << false << QStringList() << false;
    QTest::newRow("source-copy-matching-old-images")
        << true << true << true << false << QStringList() << true;
    QTest::newRow("selected-full-partition-in-mixed-payload")
        << false << false << false << true << QStringList{"boot"} << true;
    QTest::newRow("selected-source-partition-in-mixed-payload")
        << false << false << false << true << QStringList{"system"} << false;
  }
  void payloadPreparationClassification() {
    QFETCH(bool, sourceOperation);
    QFETCH(bool, oldMetadata);
    QFETCH(bool, provideOldImages);
    QFETCH(bool, mixed);
    QFETCH(QStringList, selected);
    QFETCH(bool, success);
    QByteArray bytes;
    if (mixed)
      bytes = mixedPayloadBytes();
    else if (sourceOperation && !oldMetadata)
      bytes = payloadContainer(payloadPartition("boot", 4) + vi(12 << 3) + vi(9));
    else
      bytes = payloadBytes(sourceOperation, 9, oldMetadata);
    const QString file = dir + "/payload.bin", output = dir + "-out";
    QVERIFY(put(file, bytes));
    const QString oldDirectory = provideOldImages ? dir + "/old" : QString();
    if (provideOldImages) {
      QVERIFY(QDir().mkpath(oldDirectory));
      QVERIFY(put(oldDirectory + "/boot.img", QByteArray(512, 'p')));
    }
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared);
    prep.payload(QCoreApplication::applicationFilePath(), file, output, selected,
                 oldDirectory);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
    QCOMPARE(done[0][0].toBool(), success);
    QCOMPARE(ready.count(), success ? 1 : 0);
    if (success)
      QCOMPARE(read(output + "/boot.img"), QByteArray(512, 'p'));
    else {
      QVERIFY(done[0][1].toString().contains("旧镜像"));
      QVERIFY(!QFileInfo::exists(output + "/boot.img"));
    }
    QCOMPARE(read(file), bytes);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void nativePayloadExtraction_data() {
    QTest::addColumn<bool>("zip");
    QTest::addColumn<QStringList>("selected");
    QTest::newRow("payload-all") << false << QStringList();
    QTest::newRow("stored-zip-all") << true << QStringList();
    QTest::newRow("stored-zip-selected") << true << QStringList{"vendor"};
  }
  void nativePayloadExtraction() {
    QFETCH(bool, zip);
    QFETCH(QStringList, selected);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    QVERIFY(!boot.isEmpty() && !vendor.isEmpty());
    const QByteArray bytes = zip ? zipBytes("payload.bin", payload) : payload;
    const QString file = dir + (zip ? "/ota.zip" : "/payload.bin");
    const QString output = dir + "-native";
    QVERIFY(put(file, bytes));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared),
        progress(&prep, &OugaPreparation::payloadProgress),
        rows(&prep, &OugaPreparation::payloadPartitionFinished);
    // No tool: the in-process path must not depend on payload.exe.
    prep.payload(QString(), file, output, selected);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 1);
    const auto images = qvariant_cast<QVector<Ouga::Partition>>(ready[0][0]);
    QCOMPARE(images.size(), selected.isEmpty() ? 2 : 1);
    for (const auto &image : images) {
      const QByteArray &expected = image.name == "boot" ? boot : vendor;
      QCOMPARE(read(image.path), expected);
      QCOMPARE(image.sha256, sha(expected));
      QCOMPARE(OugaPackage::digest(image.path, nullptr), image.sha256);
    }
    QCOMPARE(QFileInfo::exists(output + "/boot.img"), selected.isEmpty());
    QCOMPARE(rows.count(), images.size());
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last()[0].toInt(), 100);
    for (int i = 1; i < progress.size(); ++i)
      QVERIFY(progress[i][0].toInt() > progress[i - 1][0].toInt());
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
    QCOMPARE(read(file), bytes);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void nativePayloadRejectsTamperedData() {
    QByteArray boot, vendor;
    QByteArray payload = nativePayloadBytes(&boot, &vendor);
    payload[payload.size() - 1] = char(payload.at(payload.size() - 1) ^ 0x55);
    const QString file = dir + "/payload.bin", output = dir + "-tampered";
    QVERIFY(put(file, payload));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared),
        rows(&prep, &OugaPreparation::payloadPartitionFinished);
    prep.payload(QString(), file, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY(done[0][1].toString().contains("sha256"));
    QCOMPARE(ready.count(), 0);
    QVERIFY(!QFileInfo::exists(output + "/vendor.img"));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
    // boot was complete and verified; vendor is reported as failed.
    QCOMPARE(read(output + "/boot.img"), boot);
    QVERIFY(std::any_of(rows.cbegin(), rows.cend(), [](const QList<QVariant> &r) {
      return r[0].toString() == "vendor" && !r[1].toBool();
    }));
  }
  void nativePayloadRepeatedOperations_data() {
    QTest::addColumn<int>("type");
    QTest::addColumn<int>("workers");
    for (int type : {0, 1, 8, 14})
      for (int workers : {1, 4})
        QTest::newRow(qPrintable(QString("type-%1-workers-%2").arg(type).arg(workers)))
            << type << workers;
  }
  void nativePayloadRepeatedOperations() {
    QFETCH(int, type);
    QFETCH(int, workers);
    QByteArray blob, manifest = vi(3 << 3) + vi(4096);
    QMap<QString, QByteArray> expected;
    // Different input/output sizes exercise reused buffers, hashes and XZ state.
    for (const QString &name : {QString("boot"), QString("vendor")}) {
      QByteArray image;
      QVector<NativeOp> operations;
      quint64 block = 0;
      for (int i = 0; i < 48; ++i) {
        const int blocks = 1 + i % 5;
        const QByteArray raw = nativeImage(blocks, char('a' + i));
        const QByteArray encoded = type == 8 ? xzBytes(raw) :
                                   type == 1 ? bzBytes(raw) :
                                   type == 14 ? zstdBytes(raw, i % 2) : raw;
        QVERIFY(!encoded.isEmpty());
        operations << NativeOp{type, block, quint64(blocks), encoded};
        image += raw;
        block += quint64(blocks);
      }
      expected[name] = image;
      manifest += nativePartition(name.toUtf8(), image, operations, &blob);
    }
    const QString file = dir + "/payload.bin", output = dir + "/images";
    const QByteArray bytes = payloadContainer(manifest) + blob;
    QVERIFY(put(file, bytes));
    QVERIFY(QDir().mkpath(output));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    std::atomic_bool cancel{false};
    error = OugaPayloadExtractor::extract(file, layout, entries, output, workers,
                                          cancel, {});
    QVERIFY2(error.isEmpty(), qPrintable(error));
    for (auto i = expected.cbegin(); i != expected.cend(); ++i) {
      const QString target = output + '/' + i.key() + ".img";
      QCOMPARE(read(target), i.value());
      QCOMPARE(OugaPackage::digest(target, nullptr), sha(i.value()));
    }
    QCOMPARE(read(file), bytes);
  }
  void nativePayloadReusesWorkers() {
    QByteArray blob, manifest = vi(3 << 3) + vi(4096);
    const QByteArray image = nativeImage(1, 'x');
    const QStringList names = {"boot", "vendor", "system", "system_ext", "product",
                               "odm", "modem", "tz", "dsp", "abl", "dtbo", "vbmeta"};
    for (const QString &name : names)
      manifest += nativePartition(name.toUtf8(), image, {{0, 0, 1, image}}, &blob);
    const QString file = dir + "/payload.bin", output = dir + "/images";
    QVERIFY(put(file, payloadContainer(manifest) + blob));
    QVERIFY(QDir().mkpath(output));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    QSet<Qt::HANDLE> threads;
    QMutex mutex;
    std::atomic_bool cancel{false};
    OugaPayloadExtractor::Callbacks callbacks;
    callbacks.progress = [&](quint64 done, quint64) {
      if (!done)
        return;
      QMutexLocker lock(&mutex);
      threads.insert(QThread::currentThreadId());
    };
    error = OugaPayloadExtractor::extract(file, layout, entries, output, 1,
                                          cancel, callbacks);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    // QFuture may execute a queued job in the waiting caller as well.
    QVERIFY(!threads.isEmpty());
    QVERIFY2(threads.size() <= 2, "A thread was recreated for every partition");
    for (const QString &name : names)
      QCOMPARE(read(output + '/' + name + ".img"), image);
  }
#ifdef Q_OS_WIN
  // A scanner or filter driver can hold a just-closed source for a moment; the
  // extractor must retry the read-only open instead of failing the partition.
  void nativePayloadRetriesLockedSource() {
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QString file = dir + "/payload.bin", output = dir + "-locked-source";
    QVERIFY(put(file, payload));
    QVERIFY(QDir().mkpath(output));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    const QString native = QDir::toNativeSeparators(file);
    HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                              GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(held != INVALID_HANDLE_VALUE);
    std::thread releaser([held] {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      CloseHandle(held);
    });
    std::atomic_bool cancel{false};
    error = OugaPayloadExtractor::extract(file, layout, entries, output, 1,
                                          cancel, {});
    releaser.join();
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(read(output + "/boot.img"), boot);
    QCOMPARE(read(output + "/vendor.img"), vendor);
  }
  // A permanently locked source is a real failure, reported against the source
  // handle instead of being mistaken for corrupt output or a bad digest.
  void nativePayloadReportsLockedSource() {
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QString file = dir + "/payload.bin", output = dir + "-locked-report";
    QVERIFY(put(file, payload));
    QVERIFY(QDir().mkpath(output));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    const QString native = QDir::toNativeSeparators(file);
    HANDLE held = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                              GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(held != INVALID_HANDLE_VALUE);
    std::atomic_bool cancel{false};
    error = OugaPayloadExtractor::extract(file, layout, entries, output, 1,
                                          cancel, {});
    CloseHandle(held);
    QVERIFY2(!error.isEmpty(), "a locked source must fail");
    QVERIFY2(error.contains("无法打开 Payload 源文件"), qPrintable(error));
    QVERIFY2(error.contains("boot"), qPrintable(error));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
  }
#endif
  void nativePayloadXzBounds_data() {
    QTest::addColumn<int>("fault");
    QTest::newRow("truncated-footer") << 0;
    QTest::newRow("corrupted-stream") << 1;
    QTest::newRow("short-output") << 2;
    QTest::newRow("oversized-output") << 3;
    QTest::newRow("trailing-junk") << 4;
  }
  void nativePayloadXzBounds() {
    QFETCH(int, fault);
    QByteArray image = nativeImage(2, 'q'), encoded = xzBytes(image);
    QVERIFY(!encoded.isEmpty());
    if (fault == 0)
      encoded.chop(1);
    else if (fault == 1)
      encoded[encoded.size() / 2] ^= 0x44;
    else if (fault == 2)
      image += QByteArray(4096, 0);
    else if (fault == 3)
      image.chop(4096);
    else
      encoded += "junk";
    QByteArray blob;
    const QByteArray manifest = vi(3 << 3) + vi(4096) +
        nativePartition("boot", image,
                         {{8, 0, quint64(image.size() / 4096), encoded}}, &blob);
    const QString file = dir + "/payload.bin", output = dir + "-invalid-xz";
    QVERIFY(put(file, payloadContainer(manifest) + blob));
    OugaPreparation preparation;
    QSignalSpy done(&preparation, &OugaPreparation::finished),
               ready(&preparation, &OugaPreparation::prepared);
    preparation.payload({}, file, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY2(done[0][1].toString().contains("解压失败"),
             qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 0);
    QVERIFY(!QFileInfo::exists(output + "/boot.img"));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
  }
  void nativePayloadZstdExtraction_data() {
    QTest::addColumn<bool>("zip");
    QTest::addColumn<QStringList>("selected");
    QTest::newRow("payload-all") << false << QStringList();
    QTest::newRow("stored-zip-all") << true << QStringList();
    QTest::newRow("payload-selected-compressed") << false << QStringList{"boot"};
    QTest::newRow("stored-zip-selected-unknown-size") << true << QStringList{"system"};
  }
  void nativePayloadZstdExtraction() {
    QFETCH(bool, zip);
    QFETCH(QStringList, selected);
    QMap<QString, QByteArray> expected;
    const QByteArray payload = nativeZstdPayloadBytes(&expected);
    const QByteArray bytes = zip ? zipBytes("payload.bin", payload) : payload;
    const QString file = dir + (zip ? "/ota 包.zip" : "/payload.bin"),
                  output = dir + "-zstd 中文 images";
    QVERIFY(put(file, bytes));
    OugaPreparation preparation;
    QSignalSpy done(&preparation, &OugaPreparation::finished),
               ready(&preparation, &OugaPreparation::prepared),
               progress(&preparation, &OugaPreparation::payloadProgress),
               rows(&preparation, &OugaPreparation::payloadPartitionFinished);
    preparation.payload({}, file, output, selected); // No external dumper exists.
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 1);
    const auto images = qvariant_cast<QVector<Ouga::Partition>>(ready[0][0]);
    QCOMPARE(images.size(), selected.isEmpty() ? 4 : selected.size());
    for (const auto &image : images) {
      QCOMPARE(read(image.path), expected.value(image.name));
      QCOMPARE(image.sha256, sha(expected.value(image.name)));
      QCOMPARE(OugaPackage::digest(image.path, nullptr), image.sha256);
    }
    QCOMPARE(rows.count(), images.size());
    for (const auto &row : rows)
      QVERIFY(row[1].toBool());
    QVERIFY(progress.size() >= 2);
    QCOMPARE(progress.last()[0].toInt(), 100);
    for (int i = 1; i < progress.size(); ++i)
      QVERIFY(progress[i][0].toInt() > progress[i - 1][0].toInt());
    for (auto i = expected.cbegin(); i != expected.cend(); ++i)
      QCOMPARE(QFileInfo::exists(output + '/' + i.key() + ".img"),
               selected.isEmpty() || selected.contains(i.key()));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
    QCOMPARE(read(file), bytes);
  }
  void nativePayloadZstdBounds_data() {
    QTest::addColumn<int>("fault");
    const char *names[] = {"truncated-checksum", "invalid-checksum", "short-output",
        "oversized-output", "trailing-junk", "concatenated-frames", "skippable-frame",
        "dictionary-required", "oversized-window", "reserved-block-type",
        "truncated-frame-header", "unknown-size-short-output",
        "unknown-size-oversized-output", "corrupt-compressed-data"};
    for (int i = 0; i < int(sizeof(names) / sizeof(names[0])); ++i)
      QTest::newRow(names[i]) << i;
  }
  void nativePayloadZstdBounds() {
    QFETCH(int, fault);
    const QByteArray original = nativeImage(2, 'z');
    QByteArray image = original, encoded = zstdCompressedBytes();
    QVERIFY(!encoded.isEmpty());
    switch (fault) {
    case 0: encoded.chop(1); break;
    case 1: encoded[encoded.size() - 1] ^= 0x5a; break;
    case 2: image += QByteArray(4096, 0); break;
    case 3: image.chop(4096); break;
    case 4: encoded += "junk"; break;
    case 5: encoded += zstdCompressedBytes(); break;
    case 6: encoded = QByteArray::fromHex("502a4d1800000000"); break;
    case 7:
      encoded = zstdBytes(original);
      encoded[4] = char(0xa1); // 1-byte dictionary ID before the 4-byte FCS
      encoded.insert(5, char(7));
      break;
    case 8:
      encoded = zstdBytes(original, true);
      encoded[5] = char(0x98); // 512 MiB window, above decoder policy
      break;
    case 9:
      encoded = zstdBytes(original);
      encoded[9] = char((quint8(encoded[9]) & ~6u) | 6u);
      break;
    case 10: encoded = QByteArray::fromHex("28b52ffda0"); break;
    case 11:
      encoded = zstdBytes(original, true);
      image += QByteArray(4096, 0);
      break;
    case 12:
      encoded = zstdBytes(original, true);
      image.chop(4096);
      break;
    case 13: encoded[encoded.size() - 7] ^= 0x40; break;
    }
    QByteArray blob, manifest = vi(3 << 3) + vi(4096);
    const QByteArray boot = nativeImage(1, 'a');
    manifest += nativePartition("boot", boot, {{0, 0, 1, boot}}, &blob);
    manifest += nativePartition("vendor", image,
        {{14, 0, quint64(image.size() / 4096), encoded}}, &blob);
    const QString file = dir + "/payload.bin", output = dir + "-invalid-zstd";
    const QByteArray bytes = payloadContainer(manifest) + blob;
    QVERIFY(put(file, bytes));
    OugaPreparation preparation;
    QSignalSpy done(&preparation, &OugaPreparation::finished),
               ready(&preparation, &OugaPreparation::prepared),
               progress(&preparation, &OugaPreparation::payloadProgress);
    preparation.payload({}, file, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY2(done[0][1].toString().contains("解压失败"),
             qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 0);
    for (const auto &row : progress)
      QVERIFY(row[0].toInt() < 100);
    QCOMPARE(read(output + "/boot.img"), boot);
    QVERIFY(!QFileInfo::exists(output + "/vendor.img"));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
    QCOMPARE(read(file), bytes);
  }
  void nativePayloadZstdTamperedData() {
    QMap<QString, QByteArray> expected;
    QByteArray bytes = nativeZstdPayloadBytes(&expected);
    const QString file = dir + "/payload.bin", output = dir + "-bad-zstd-digest";
    QVERIFY(put(file, bytes));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    QCOMPARE(entries[0].ops[0].type, quint32(14));
    bytes[qsizetype(layout.dataOffset)] ^= 0x40; // Manifest hash is unchanged.
    QVERIFY(put(file, bytes));
    OugaPreparation preparation;
    QSignalSpy done(&preparation, &OugaPreparation::finished),
               ready(&preparation, &OugaPreparation::prepared),
               progress(&preparation, &OugaPreparation::payloadProgress);
    preparation.payload({}, file, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY(done[0][1].toString().contains("sha256"));
    QCOMPARE(ready.count(), 0);
    for (const auto &row : progress)
      QVERIFY(row[0].toInt() < 100);
    QVERIFY(!QFileInfo::exists(output + "/boot.img"));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
  }
  void nativePayloadRejectsWrongPartitionHash_data() {
    QTest::addColumn<int>("type");
    QTest::addColumn<QString>("name");
    QTest::newRow("raw") << 0 << QString("vendor");
    QTest::newRow("bz") << 1 << QString("vendor");
    QTest::newRow("xz") << 8 << QString("vendor");
    QTest::newRow("zstd") << 14 << QString("vendor");
    QTest::newRow("zero") << 6 << QString("vendor");
    QTest::newRow("discard") << 7 << QString("vendor");
    QTest::newRow("excluded-misc") << 0 << QString("misc");
  }
  void nativePayloadRejectsWrongPartitionHash() {
    QFETCH(int, type);
    QFETCH(QString, name);
    const QByteArray actual = type == 6 || type == 7
        ? QByteArray(8192, 0) : nativeImage(2, 'z');
    QByteArray declared = actual;
    declared[0] ^= 1; // Only the final image hash is wrong; every operation is valid.
    const QByteArray encoded = type == 0 ? actual : type == 1 ? bzBytes(actual)
        : type == 8 ? xzBytes(actual) : type == 14 ? zstdCompressedBytes()
        : QByteArray();
    const QByteArray boot = nativeImage(1, 'b');
    QByteArray blob, manifest = vi(3 << 3) + vi(4096);
    manifest += nativePartition("boot", boot, {{0, 0, 1, boot}}, &blob);
    manifest += nativePartition(name.toUtf8(), declared, {{type, 0, 2, encoded}}, &blob);
    const QByteArray source = payloadContainer(manifest) + blob;
    const QString file = dir + "/payload.bin", output = dir + "-wrong-partition-hash";
    QVERIFY(put(file, source));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared),
        progress(&prep, &OugaPreparation::payloadProgress),
        rows(&prep, &OugaPreparation::payloadPartitionFinished);
    prep.payload({}, file, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY2(!done[0][0].toBool(), "A wrong partition digest must not report successful extraction");
    QVERIFY(done[0][1].toString().contains("SHA-256"));
    QCOMPARE(ready.count(), 0);
    for (const auto &row : progress) QVERIFY(row[0].toInt() < 100);
    QCOMPARE(read(output + "/boot.img"), boot); // Earlier verified output survives.
    QVERIFY(!QFileInfo::exists(output + '/' + name + ".img"));
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0][0].toString(), QString("boot"));
    QVERIFY(rows[0][1].toBool());
    QCOMPARE(rows[1][0].toString(), name);
    QVERIFY(!rows[1][1].toBool());
    QCOMPARE(read(file), source);
  }
  void nativePayloadValidatesWrittenBytes_data() {
    QTest::addColumn<QString>("mutation");
    QTest::newRow("unchanged-multichunk") << QString();
    QTest::newRow("changed-byte") << QString("byte");
    QTest::newRow("truncated-output") << QString("truncate");
  }
  void nativePayloadValidatesWrittenBytes() {
    QFETCH(QString, mutation);
    const QByteArray image = nativeImage(769, 'a');
    QByteArray blob;
    const QByteArray manifest = vi(3 << 3) + vi(4096) +
        nativePartition("boot", image, {{0, 0, 769, image}}, &blob);
    const QString file = dir + "/payload.bin", output = dir + "/images";
    QVERIFY(put(file, payloadContainer(manifest) + blob));
    QVERIFY(QDir().mkpath(output));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    std::atomic_bool cancel{false};
    bool changed = false;
    int finished = 0;
    OugaPayloadExtractor::Callbacks callbacks;
    callbacks.progress = [&](quint64 done, quint64 total) {
      if (done != total || mutation.isEmpty()) return;
      QFile partial(output + "/boot.img.partial");
      if (!partial.open(QIODevice::ReadWrite | QIODevice::Unbuffered)) return;
      changed = mutation == "truncate" ? partial.resize(4096)
                                       : partial.seek(123) && partial.write("!", 1) == 1;
    };
    callbacks.finished = [&](const QString &) { ++finished; };
    error = OugaPayloadExtractor::extract(file, layout, entries, output, 1, cancel, callbacks);
    if (mutation.isEmpty()) {
      QVERIFY2(error.isEmpty(), qPrintable(error));
      QCOMPARE(finished, 1);
      QCOMPARE(read(output + "/boot.img"), image);
    } else {
      QVERIFY(changed);
      QVERIFY2(!error.isEmpty(), "Final on-disk bytes were modified but extraction reported success");
      QCOMPARE(finished, 0);
      QVERIFY(!QFileInfo::exists(output + "/boot.img"));
    }
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
  }
  void nativePayloadEligibility() {
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QString file = dir + "/payload.bin";
    QVERIFY(put(file, payload));
    QVector<OugaPayloadEntry> entries;
    bool delta = true;
    QString error;
    OugaPayloadLayout layout;
    QVERIFY2(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout),
             qPrintable(error));
    QVERIFY(!delta);
    QCOMPARE(layout.blockSize, quint64(4096));
    QVERIFY(OugaPayloadExtractor::supported(entries, {}, layout));
    QCOMPARE(entries[0].ops.size(), 3);
    auto gap = entries;
    gap[0].ops.removeLast(); // ZERO extent missing: not an exact tiling
    QVERIFY(!OugaPayloadExtractor::supported(gap, {}, layout));
    auto overlap = entries;
    overlap[0].ops[2].destination[0].start = 2;
    QVERIFY(!OugaPayloadExtractor::supported(overlap, {}, layout));
    auto unhashed = entries;
    unhashed[0].ops[1].dataHash.clear();
    QVERIFY(!OugaPayloadExtractor::supported(unhashed, {}, layout));
    auto zstd = entries;
    zstd[1].ops[0].type = 14;
    QVERIFY(OugaPayloadExtractor::supported(zstd, {}, layout));
    QVERIFY(OugaPayloadExtractor::supported(zstd, {"boot"}, layout));
    auto unsupported = entries;
    unsupported[1].ops[0].type = 15;
    QVERIFY(!OugaPayloadExtractor::supported(unsupported, {}, layout));
    auto outside = entries;
    outside[1].ops[0].dataOffset = layout.end;
    QVERIFY(!OugaPayloadExtractor::supported(outside, {}, layout));
    // Manifest-only fixtures (no extents) keep using payload.exe.
    QVERIFY(put(file, payloadBytes()));
    QVERIFY(OugaPackage::payloadManifest(file, &entries, &delta, &error, &layout));
    QVERIFY(!OugaPayloadExtractor::supported(entries, {}, layout));
  }
  void remotePayloadRequestPolicy() {
    // Meizu's firmware CDN answers 403 (X-Error-Info: EmptyReferer) unless the
    // request carries the official firmware page as Referer. The reference
    // implementation also sends SmartTool's User-Agent. Keep the policy scoped
    // to flyme hosts so unrelated downloads never receive extra credentials.
    const QByteArray referer("https://www.flyme.com/firmware.html");
    const QByteArray userAgent(
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) SmartTool");
    const QUrl firmware(
        "https://firmware-res.flyme.com/Firmware/Flyme/x/update.zip?auth_key=1-2-3");
    QVERIFY(OugaHttpRangeReader::isMeizuFirmwareUrl(firmware));
    const auto firmwareHeaders =
        OugaHttpRangeReader::requestHeadersForUrl(firmware);
    QCOMPARE(firmwareHeaders.value("Referer"), referer);
    QCOMPARE(firmwareHeaders.value("User-Agent"), userAgent);

    const QUrl entry("https://www.flyme.com/zh/download?key=abc123");
    QVERIFY(OugaHttpRangeReader::isMeizuDownloadEntry(entry));
    QCOMPARE(OugaHttpRangeReader::requestHeadersForUrl(entry).value("Referer"),
             referer);
    QVERIFY(!OugaHttpRangeReader::isMeizuDownloadEntry(
        QUrl("https://www.flyme.com/firmwarelist-202.html")));
    QVERIFY(!OugaHttpRangeReader::isMeizuDownloadEntry(
        QUrl("https://www.flyme.com/zh/download")));
    QVERIFY(!OugaHttpRangeReader::isMeizuDownloadEntry(
        QUrl("https://www.flyme.com.evil.example/zh/download?key=abc")));

    // OPPO/OnePlus OTA CDN rejects Qt's default/browser UA with HTTP 403.
    // A neutral application UA is accepted; no Referer is required.
    const QUrl oplusOta(
        "https://gauss-compotacostauto-cn.allawnfs.com/remove-x/component-ota/"
        "25/08/14/update.zip");
    const auto oplusHeaders = OugaHttpRangeReader::requestHeadersForUrl(oplusOta);
    QCOMPARE(oplusHeaders.value("User-Agent"), QByteArray("OrangeTools/1.0"));
    QVERIFY(!oplusHeaders.contains("Referer"));
    QCOMPARE(OugaHttpRangeReader::requestHeadersForUrl(
                 QUrl("https://allawnfs.com/update.zip"))
                 .value("User-Agent"),
             QByteArray("OrangeTools/1.0"));
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("https://allawnfs.com.evil.example/update.zip"))
                .isEmpty());
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("https://evil.example/?u=https://allawnfs.com/update.zip"))
                .isEmpty());
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("http://gauss-compotacostauto-cn.allawnfs.com/update.zip"))
                .isEmpty());

    // Do not attach the Meizu Referer/UA to unrelated or lookalike hosts.
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("https://example.com/update.zip")).isEmpty());
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("https://firmware-res.flyme.com.evil.example/x")).isEmpty());
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("https://evil.example/?u=https://firmware-res.flyme.com/x"))
                .isEmpty());
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("https://firmware-res.flyme.com@evil.example/x")).isEmpty());
    QVERIFY(OugaHttpRangeReader::requestHeadersForUrl(
                QUrl("http://firmware-res.flyme.com/x")).isEmpty());
  }

  void remotePayloadRange_data() {
    QTest::addColumn<QString>("kind");
    for (const QString kind : {"raw", "large", "stored", "zip64", "compressed", "duplicate",
         "syntax", "short", "aligned", "unknown", "unknownProbe", "overexpanded",
         "segmentLimit", "200", "late200", "range", "missing", "total", "length", "etag",
         "encoding", "lateEncoding", "encodingDeflate", "lateEncodingDeflate",
         "encodingBrotli", "lateEncodingBrotli", "encodingStored", "encodedBody",
         "lateEncodedBody", "lateEncodedBodySameLength", "encodingCorrupt",
         "truncated", "overlong", "redirect", "cancel", "delta",
         "unsupported", "missingPartition", "existingOutput"})
      QTest::newRow(qPrintable(kind)) << kind;
  }
  void remotePayloadRange() {
    QFETCH(QString, kind);
    QByteArray boot, vendor;
    QByteArray payload = nativePayloadBytes(&boot, &vendor);
    if (kind == "large") {
      // Exercise exact requests beyond the metadata cache and read buffer,
      // including several concurrent workers writing disjoint extents.
      boot = nativeImage(256, 'l');
      QVector<NativeOp> ops;
      for (int i = 0; i < 8; ++i)
        ops << NativeOp{0, quint64(i * 32), 32, boot.mid(i * 128 * 1024, 128 * 1024)};
      QByteArray blob;
      const QByteArray manifest = vi(3 << 3) + vi(4096) +
          nativePartition("boot", boot, ops, &blob);
      payload = payloadContainer(manifest) + blob;
    }
    if (kind == "delta") payload = payloadBytes(true, 9);
    if (kind == "unsupported") payload = payloadBytes(false, 9);
    // A large unselected tail lets us prove Range does not read the whole OTA.
    payload += QByteArray(4 * 1024 * 1024, 't');
    QByteArray source = payload;
    if (kind == "stored" || kind == "compressed" || kind == "duplicate" ||
        kind == "encodingStored")
      source = zipBytes("payload.bin", payload, kind == "compressed" ? 8 : 0,
                        kind == "duplicate");
    if (kind == "zip64") source = zip64PayloadBytes(payload);
    if (kind == "encodingCorrupt") {
      // Keep every Range/length valid but corrupt one REPLACE extent byte.
      // Manifest hashes, not the encoding label, must reject this image.
      const qsizetype position = source.indexOf(boot.left(4096));
      QVERIFY(position >= 0);
      source[position] = char(source.at(position) ^ 1);
    }
    const QString fault = kind == "cancel" ? "stall" :
                          kind == "encodingStored" ? "encoding" : kind;
    PayloadRangeServer server(source, fault);
    OugaPreparation prep;
    QSignalSpy finished(&prep, &OugaPreparation::finished),
               prepared(&prep, &OugaPreparation::prepared),
               progress(&prep, &OugaPreparation::payloadProgress);
    QString logs;
    connect(&prep, &OugaPreparation::log, &prep, [&](const QString &s) { logs += s; });
    const QString output = dir + "/range-images";
    if (kind == "existingOutput") {
      QVERIFY(QDir().mkpath(output));
      QVERIFY(put(output + "/keep.txt", "KEEP"));
    }
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(1);
    connect(&heartbeat, &QTimer::timeout, &prep, [&] { ++ticks; });
    heartbeat.start();
    prep.payloadUrl(server.url(), output,
                    {kind == "missingPartition" ? "not_in_payload" : "boot"});
    if (kind == "cancel") {
      QTRY_VERIFY_WITH_TIMEOUT(server.requests > 1, 3000);
      QVERIFY(prep.busy());
      prep.cancel();
    }
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, kind == "segmentLimit" ? 30000 : 10000);
    const bool success = kind == "raw" || kind == "large" ||
                         kind == "stored" || kind == "zip64" || kind == "syntax" ||
                         kind == "short" || kind == "aligned" || kind == "unknown" ||
                         kind == "encoding" || kind == "lateEncoding" ||
                         kind == "encodingDeflate" || kind == "lateEncodingDeflate" ||
                         kind == "encodingBrotli" || kind == "lateEncodingBrotli" ||
                         kind == "encodingStored";
    QCOMPARE(finished.first()[0].toBool(), success);
    QCOMPARE(prepared.size(), success ? 1 : 0);
    QCOMPARE(server.missingRange, 0);
    QCOMPARE(server.missingIdentity, 0);
    QVERIFY2(!logs.contains("SECRET") && !finished.first()[1].toString().contains("SECRET"),
             "Network credentials leaked in diagnostics");
    QVERIFY2(server.bytesSent < quint64(source.size()) / 2, "Whole OTA was transferred");
    QVERIFY(ticks > 0);
    if (success) {
      QCOMPARE(read(output + "/boot.img"), boot);
      QVERIFY(!QFileInfo::exists(output + "/vendor.img"));
      QCOMPARE(QDir(output).entryList(QDir::Files), QStringList{"boot.img"});
      QCOMPARE(progress.last()[0].toInt(), 100);
      QVERIFY(server.requests >= 2);
    } else {
      QVERIFY(!QFileInfo::exists(output + "/boot.img"));
      if (kind == "encodingCorrupt")
        QVERIFY2(finished.first()[1].toString().contains("operation data sha256"),
                 "Corrupt raw response must reach and fail the operation hash check");
      for (const auto &frame : progress) QVERIFY(frame[0].toInt() < 100);
      if (kind == "existingOutput") {
        QCOMPARE(read(output + "/keep.txt"), QByteArray("KEEP"));
        QCOMPARE(server.requests, 0);
      }
      if (kind == "200" || kind == "redirect" || kind == "range" ||
          kind == "missing" || kind == "unknownProbe" || kind == "overexpanded")
        QCOMPARE(server.requests, 1);
    }
    if (kind == "segmentLimit")
      QCOMPARE(server.requests, 257); // one probe plus the bounded continuation budget
    QVERIFY(!prep.busy());
  }

  void widgetRemoteShortcutPartition_data() {
    QTest::addColumn<bool>("cloudUnpack");
    QTest::newRow("typed-partition") << false;
    QTest::newRow("cloud-scheme-ignores-local-field") << true;
  }
  void widgetRemoteShortcutPartition() {
    QFETCH(bool, cloudUnpack);
    QByteArray boot, vendor;
    PayloadRangeServer server(nativePayloadBytes(&boot, &vendor) +
                               QByteArray(4 * 1024 * 1024, 'x'));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("BinUrlTextBox")->setText(server.url().toString());
    window.findChild<QComboBox *>("PayloadPartitionComboBox")->setCurrentText(
        cloudUnpack ? "云解包方案-从云端提取线刷文件" : "boot");
    if (cloudUnpack)
      window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(
          dir + "/not-a-local-payload.bin");
    const QString output = dir + "/shortcut-images";
    QVERIFY(QDir().mkpath(output));
    int folderDialogs = 0, unexpectedDialogs = 0;
    QTimer guard;
    guard.setInterval(1);
    connect(&guard, &QTimer::timeout, &window, [&] {
      if (auto dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
        if (dialog->fileMode() == QFileDialog::Directory && folderDialogs == 0) {
          ++folderDialogs;
          dialog->setDirectory(output);
          QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        } else {
          ++unexpectedDialogs;
          dialog->reject();
        }
      }
    });
    guard.start();
    window.findChild<QPushButton *>("ExtractPartitionButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 10000);
    QCOMPARE(folderDialogs, 1);
    QCOMPARE(unexpectedDialogs, 0);
    QCOMPARE(read(output + "/boot.img"), boot);
    if (cloudUnpack)
      QCOMPARE(read(output + "/vendor.img"), vendor);
    else
      QVERIFY(!QFileInfo::exists(output + "/vendor.img"));
    const QString logs = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY2(logs.contains(cloudUnpack ? "镜像提取完成！" :
                                       "分区 boot 提取完成！"), qPrintable(logs));
    QVERIFY(!logs.contains("SECRET"));
    QCOMPARE(server.missingRange, 0);
    QVERIFY(server.bytesSent < quint64(server.source.size()) / 2);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

  void payloadZipLateHeaderAndBounds() {
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QByteArray first = zipBytes("padding.dat", QByteArray(128 * 1024, 'p'));
    const QByteArray second = zipBytes("payload.bin", payload);
    const quint32 firstCd = qFromLittleEndian<quint32>(
        reinterpret_cast<const uchar *>(first.constData() + first.size() - 6));
    const quint32 secondCd = qFromLittleEndian<quint32>(
        reinterpret_cast<const uchar *>(second.constData() + second.size() - 6));
    QByteArray cd2 = second.mid(secondCd, second.size() - secondCd - 22);
    le32(cd2, 42, firstCd);
    const QByteArray cd = first.mid(firstCd, first.size() - firstCd - 22) + cd2;
    QByteArray end = second.right(22);
    le16(end, 8, 2); le16(end, 10, 2);
    le32(end, 12, cd.size()); le32(end, 16, firstCd + secondCd);
    const QByteArray valid = first.left(firstCd) + second.left(secondCd) + cd + end;
    const QString file = dir + "/late.zip";
    QVERIFY(put(file, valid));
    quint64 base = 0, size = 0;
    QCOMPARE(OugaPayloadExtractor::locate(file, &base, &size), OugaPayloadExtractor::Zip::Stored);
    QCOMPARE(base, quint64(firstCd + 30 + 11));
    QCOMPARE(size, quint64(payload.size()));
    QVector<OugaPayloadEntry> entries;
    bool delta = false;
    QString error;
    QVERIFY2(OugaPackage::payloadManifest(file, &entries, &delta, &error), qPrintable(error));
    // Local name differs from the central mapping: must not trust its data.
    QByteArray corrupt = valid;
    corrupt[firstCd + 30] = 'X';
    QVERIFY(put(file, corrupt));
    QCOMPARE(OugaPayloadExtractor::locate(file, &base, &size), OugaPayloadExtractor::Zip::Other);
    corrupt = valid;
    le32(corrupt, firstCd + secondCd + 57 + 42, 0xfffffff0);
    QVERIFY(put(file, corrupt));
    QCOMPARE(OugaPayloadExtractor::locate(file, &base, &size), OugaPayloadExtractor::Zip::Other);
  }

  void payloadZipLocation() {
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QString file = dir + "/ota.zip";
    quint64 offset = 0, size = 0;
    QVERIFY(put(file, zipBytes("payload.bin", payload)));
    QCOMPARE(OugaPayloadExtractor::locate(file, &offset, &size),
             OugaPayloadExtractor::Zip::Stored);
    QCOMPARE(offset, quint64(30 + 11));
    QCOMPARE(size, quint64(payload.size()));
    QVERIFY(put(file, zipBytes("payload.bin", payload, 8)));
    QCOMPARE(OugaPayloadExtractor::locate(file, &offset, &size),
             OugaPayloadExtractor::Zip::Other);
    QVector<OugaPayloadEntry> entries;
    bool delta = false;
    QString error;
    QVERIFY(!OugaPackage::payloadManifest(file, &entries, &delta, &error));
    QVERIFY(error.contains("需先解压"));
    QVERIFY(put(file, zipBytes("payload.bin", payload, 0, true)));
    QCOMPARE(OugaPayloadExtractor::locate(file, &offset, &size),
             OugaPayloadExtractor::Zip::Other);
    QVERIFY(put(file, zipBytes("payload.bin", "not a payload")));
    QCOMPARE(OugaPayloadExtractor::locate(file, &offset, &size),
             OugaPayloadExtractor::Zip::Other);
    QVERIFY(put(file, "PK test-only archive"));
    QCOMPARE(OugaPayloadExtractor::locate(file, &offset, &size),
             OugaPayloadExtractor::Zip::Other);
    QVERIFY(put(file, payload));
    QCOMPARE(OugaPayloadExtractor::locate(file, &offset, &size),
             OugaPayloadExtractor::Zip::NotZip);
  }
  void zipArchiveListsAndExtracts() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.path() + "/ota.zip";
    const QString output = temp.path() + "/out";
    const QByteArray boot(96 * 1024, 'b');
    const QByteArray abl = deflateFixtureData();
    const QByteArray deflated = deflateFixturePayload();
    QVERIFY(!deflated.isEmpty());
    QVERIFY(deflated.size() < abl.size());
    QVERIFY(put(file, zipFixture(
        {{"boot.img", boot, boot, 0},
         {"firmware-update/abl.elf", abl, deflated, 8},
         {"firmware-update/empty.bin", QByteArray(), QByteArray(), 0}})));
    QString error;
    OugaLocalFileReader reader(file, &error);
    QVERIFY2(reader.valid(), qPrintable(error));
    QVector<OugaZipEntry> entries;
    quint64 cdOffset = 0;
    QCOMPARE(OugaZipArchive::list(reader, &entries, &cdOffset, &error),
             OugaZipArchive::List::Ok);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(entries.size(), 3);
    QCOMPARE(entries.at(0).name, QStringLiteral("boot.img"));
    QCOMPARE(entries.at(0).method, quint16(0));
    QCOMPARE(entries.at(1).name, QStringLiteral("firmware-update/abl.elf"));
    QCOMPARE(entries.at(1).method, quint16(8));
    QCOMPARE(entries.at(1).uncompressed, quint64(abl.size()));
    QVERIFY(entries.at(1).compressed < entries.at(1).uncompressed);
    QCOMPARE(entries.at(2).uncompressed, quint64(0));

    QVERIFY(QDir().mkpath(output));
    auto shared = QSharedPointer<OugaLocalFileReader>::create(file, &error);
    QVERIFY(shared->valid());
    std::atomic_bool cancel{false};
    quint64 done = 0, total = 0;
    OugaZipArchive::Callbacks callbacks;
    callbacks.progress = [&](quint64 d, quint64 t) {
      done = d;
      total = t;
    };
    const QString extractError = OugaZipArchive::extract(
        shared, entries, cdOffset, output, cancel, callbacks);
    QVERIFY2(extractError.isEmpty(), qPrintable(extractError));
    QCOMPARE(read(output + "/boot.img"), boot);
    QCOMPARE(read(output + "/firmware-update/abl.elf"), abl);
    QFile empty(output + "/firmware-update/empty.bin");
    QVERIFY(empty.open(QIODevice::ReadOnly));
    QCOMPARE(empty.size(), qint64(0));
    empty.close();
    QCOMPARE(total, quint64(boot.size() + abl.size()));
    QCOMPARE(done, total);
    // A second run refuses to overwrite what the first one published.
    const QString again = OugaZipArchive::extract(
        shared, entries, cdOffset, output, cancel, callbacks);
    QVERIFY2(again.contains(QStringLiteral("拒绝覆盖")), qPrintable(again));
  }
  void zipArchiveRejectsUnsafeNames_data() {
    QTest::addColumn<QByteArray>("name");
    QTest::newRow("parent") << QByteArray("../evil.bin");
    QTest::newRow("absolute") << QByteArray("/abs.bin");
    QTest::newRow("drive") << QByteArray("C:/evil.bin");
    QTest::newRow("backslash-parent") << QByteArray("..\\evil.bin");
    QTest::newRow("device") << QByteArray("firmware/NUL");
    QTest::newRow("trailing-space") << QByteArray("dir/file.bin ");
  }
  void zipArchiveRejectsUnsafeNames() {
    QFETCH(QByteArray, name);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.path() + "/ota.zip";
    const QByteArray payload = QByteArrayLiteral("payload");
    QVERIFY(put(file, zipFixture({{name, payload, payload, 0}})));
    OugaLocalFileReader reader(file, nullptr);
    QVERIFY(reader.valid());
    QVector<OugaZipEntry> entries;
    quint64 cdOffset = 0;
    QCOMPARE(OugaZipArchive::list(reader, &entries, &cdOffset),
             OugaZipArchive::List::Ok);
    QCOMPARE(entries.size(), 1);
    const QString output = temp.path() + "/out";
    QVERIFY(QDir().mkpath(output));
    auto shared = QSharedPointer<OugaLocalFileReader>::create(file, nullptr);
    std::atomic_bool cancel{false};
    const QString error = OugaZipArchive::extract(
        shared, entries, cdOffset, output, cancel, {});
    QVERIFY2(error.contains(QStringLiteral("不安全")), qPrintable(error));
    QVERIFY(!QFile::exists(temp.path() + "/evil.bin"));
    QVERIFY(QDir(output).entryList(QDir::Files | QDir::Hidden).isEmpty());
  }
  void zipArchiveRejectsBadCrc() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.path() + "/ota.zip";
    const QByteArray boot = QByteArrayLiteral("boot-data");
    QVERIFY(put(file, zipFixture({{"boot.img", boot, boot, 0}})));
    OugaLocalFileReader reader(file, nullptr);
    QVERIFY(reader.valid());
    QVector<OugaZipEntry> entries;
    quint64 cdOffset = 0;
    QCOMPARE(OugaZipArchive::list(reader, &entries, &cdOffset),
             OugaZipArchive::List::Ok);
    QFile patch(file);
    QVERIFY(patch.open(QIODevice::ReadWrite));
    QVERIFY(patch.seek(qint64(cdOffset + 16)));
    QVERIFY(patch.putChar(char(entries.first().crc32 ^ 0x1u)));
    patch.close();
    QVector<OugaZipEntry> corrupted;
    quint64 corruptedCd = 0;
    QCOMPARE(OugaZipArchive::list(reader, &corrupted, &corruptedCd),
             OugaZipArchive::List::Ok);
    const QString output = temp.path() + "/out";
    QVERIFY(QDir().mkpath(output));
    auto shared = QSharedPointer<OugaLocalFileReader>::create(file, nullptr);
    std::atomic_bool cancel{false};
    const QString error = OugaZipArchive::extract(
        shared, corrupted, corruptedCd, output, cancel, {});
    QVERIFY2(error.contains(QStringLiteral("CRC-32")), qPrintable(error));
    QVERIFY(QDir(output).entryList(QDir::Files | QDir::Hidden).isEmpty());
  }
  void zipArchiveRejectsUnsupportedMethod() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.path() + "/ota.zip";
    const QByteArray raw = QByteArrayLiteral("raw-bzip");
    QVERIFY(put(file, zipFixture({{"boot.img", raw, raw, 12}})));
    OugaLocalFileReader reader(file, nullptr);
    QVERIFY(reader.valid());
    QVector<OugaZipEntry> entries;
    quint64 cdOffset = 0;
    QCOMPARE(OugaZipArchive::list(reader, &entries, &cdOffset),
             OugaZipArchive::List::Ok);
    const QString output = temp.path() + "/out";
    QVERIFY(QDir().mkpath(output));
    auto shared = QSharedPointer<OugaLocalFileReader>::create(file, nullptr);
    std::atomic_bool cancel{false};
    const QString error = OugaZipArchive::extract(
        shared, entries, cdOffset, output, cancel, {});
    QVERIFY2(error.contains(QStringLiteral("不支持的压缩方式")), qPrintable(error));
    QVERIFY(QDir(output).entryList(QDir::Files | QDir::Hidden).isEmpty());
  }
  void zipArchiveListsZip64Entry() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString file = temp.path() + "/ota.zip";
    const QByteArray payload(4096, 'z');
    // Same shape as the MIUI OTA archive: ZIP64 end records plus a comment
    // long enough that the EOCD no longer sits at the end of the file.
    QByteArray archive = zip64PayloadBytes(payload);
    const QByteArray comment(1658, 'c');
    QByteArray eocd = archive.right(22);
    archive.chop(22);
    le16(eocd, 20, quint16(comment.size()));
    archive += eocd + comment;
    QVERIFY(put(file, archive));
    OugaLocalFileReader reader(file, nullptr);
    QVERIFY(reader.valid());
    QVector<OugaZipEntry> entries;
    quint64 cdOffset = 0;
    QCOMPARE(OugaZipArchive::list(reader, &entries, &cdOffset),
             OugaZipArchive::List::Ok);
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.first().name, QStringLiteral("payload.bin"));
    QCOMPARE(entries.first().uncompressed, quint64(payload.size()));
    QVERIFY(cdOffset > 0);
    QVERIFY(put(file, payloadBytes()));
    OugaLocalFileReader raw(file, nullptr);
    QVERIFY(raw.valid());
    QCOMPARE(OugaZipArchive::list(raw, &entries, &cdOffset),
             OugaZipArchive::List::NotZip);
  }
  void nativePayloadCancel() {
    QByteArray boot, vendor;
    const QString file = dir + "/payload.bin", output = dir + "-cancel";
    QVERIFY(put(file, nativePayloadBytes(&boot, &vendor)));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared);
    prep.payload(QString(), file, output);
    prep.cancel();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
    QVERIFY(!done[0][0].toBool());
    QCOMPARE(ready.count(), 0);
    QVERIFY(QDir(output).entryList({"*.partial"}, QDir::Files).isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
  }
  void missingPreparationTools() {
    QString f = dir + "/package.zip";
    QVERIFY(put(f, "placeholder"));
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared);
    prep.extractArchive(dir + "/nonexistent7z.exe", f, dir + "-out");
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(!done[0][0].toBool());
    QCOMPARE(ready.count(), 0);
  }
  void superBoundaries_data() {
    QTest::addColumn<int>("kind");
    for (int i = 0; i < 7; ++i)
      QTest::newRow(qPrintable(QString::number(i))) << i;
  }
  void superBoundaries() {
    QFETCH(int, kind);
    QByteArray bytes = superBytes();
    auto tables = bytes.mid(12416, 188);
    if (kind == 1)
      le64(tables, 64, 5000); // outside physical device
    if (kind == 2)
      le32(tables, 44, 2); // invalid extent count
    if (kind == 3)
      le64(tables, 116, 512); // too-small group
    if (kind == 4)
      le32(tables, 72, 1); // second physical source
    if (kind == 5)
      le32(tables, 36, 2); // unsupported slot-suffixed layout
    bytes.replace(12416, tables.size(), tables);
    QByteArray header = bytes.mid(12288, 128);
    header.replace(
        48, 32, QCryptographicHash::hash(tables, QCryptographicHash::Sha256));
    header.replace(12, 32, QByteArray(32, 0));
    header.replace(
        12, 32, QCryptographicHash::hash(header, QCryptographicHash::Sha256));
    bytes.replace(12288, 128, header);
    if (kind == 6)
      bytes[4096 + 8] ^= 1;
    QString file = dir + "/super.img", error;
    QSet<QString> names;
    QVERIFY(put(file, bytes));
    QCOMPARE(OugaPackage::superContents(file, &names, &error), kind == 0);
    if (kind == 0)
      QVERIFY(names.contains("system"));
  }
  void readOnlyQueryDeadline() {
    OugaProcessRunner runner;
    QSignalSpy done(&runner, &OugaCommandRunner::completed);
    runner.run(QCoreApplication::applicationFilePath(),
               {"getvar", "orange-test-helper"}, 30);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    QVERIFY(!done[0][1].toBool());
    QVERIFY(done[0][2].toString().contains("timed out"));
    QVERIFY(!runner.running());
  }
  void runnerOutputEncoding() {
    OugaProcessRunner runner;
    QSignalSpy done(&runner, &OugaCommandRunner::completed);
    QSignalSpy native(&runner, &OugaCommandRunner::nativeOutputLine);
    runner.run(QCoreApplication::applicationFilePath(),
               {"getvar", "orange-test-encoding"}, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toInt(), 0);
    QVERIFY(done[0][1].toBool());
    const QString text = done[0][2].toString();
    QVERIFY(text.contains(QStringLiteral("连接到系统上的设备没有发挥作用。")));
    QVERIFY(text.contains(QStringLiteral("本地编码中文")));
    QVERIFY(!text.contains(QStringLiteral("杩炲埌")));
    QVERIFY(!text.contains(QChar(0xFFFD)));
    bool utf8Line = false, localLine = false;
    for (const auto &line : native) {
      const QString value = line[0].toString();
      if (value.contains(QStringLiteral("连接到系统上的设备没有发挥作用。"))) {
        utf8Line = true;
        QVERIFY(line[1].toBool());
      }
      if (value.contains(QStringLiteral("本地编码中文"))) {
        localLine = true;
        QVERIFY(!line[1].toBool());
      }
    }
    QVERIFY(utf8Line);
    QVERIFY(localLine);
    QVERIFY(!runner.running());
  }
  void referenceUnlockFallback_data() {
    QTest::addColumn<QString>("direct");
    QTest::addColumn<QString>("oem");
    QTest::addColumn<bool>("known");
    QTest::addColumn<bool>("unlocked");
    QTest::addColumn<bool>("fallback");
    for (const QString value : {"yes", "TRUE", "1", "no", "False", "0"})
      QTest::newRow(qPrintable(value)) << "(bootloader) unlocked: " + value
          << QString() << true << (value == "yes" || value == "TRUE" || value == "1") << false;
    QTest::newRow("oem-unlocked") << QString("FAILED (remote: unsupported variable)")
        << QString("(bootloader) Device unlocked: TRUE") << true << true << true;
    QTest::newRow("oem-locked") << QString("unlocked: unknown")
        << QString("(bootloader) Device unlocked: false") << true << false << true;
    QTest::newRow("oem-unreadable") << QString("unlocked: unknown")
        << QString("unrecognized response") << false << false << true;
    for (const QString error : {"", "Write to device failed", "no link", "Too many links", "USB Error",
                               "device disconnected", "device not found", "status read failed",
                               "failed to read", "failed to write", "< waiting for any device >",
                               "FAILED (AdbWriteEndpointSync failed: semaphore timeout (121))"})
      QTest::newRow(qPrintable("transport-" + error)) << error
          << QString("Device unlocked: true") << false << false << false;
  }
  void referenceUnlockFallback() {
    QFETCH(QString, direct); QFETCH(QString, oem);
    QFETCH(bool, known); QFETCH(bool, unlocked); QFETCH(bool, fallback);
    FakeRunner runner;
    runner.device.unlockKnown = false;
    runner.device.product.clear();
    runner.unlockedOutput = [direct] { return direct; };
    runner.oemOutput = [oem] { return oem; };
    OugaFlashService service(&runner);
    configure(service);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.probe(runner.device.serial);
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
    const bool nativeTransport = !direct.trimmed().isEmpty() && transportFailure(direct);
    QCOMPARE(done.first()[0].toBool(), !nativeTransport);
    QCOMPARE(ready.size(), int(!nativeTransport));
    if (!nativeTransport) {
      const Device state = qvariant_cast<Device>(ready.first()[0]);
      QCOMPARE(state.unlockKnown, known);
      if (known) QCOMPARE(state.unlocked, unlocked);
    }
    QCOMPARE(runner.trace.contains("oem device-info"), fallback);
    QVERIFY(!runner.trace.contains("getvar product"));
    for (const QString &command : runner.trace)
      QVERIFY(command == "devices" || command.startsWith("getvar ") || command == "oem device-info");
  }
  void referenceBooleanAndPlatformParsing() {
    for (const QString value : {"yes", "true", "1", "no", "false", "0"}) {
      const Device parsed = parseDevice("S", "is-userspace: " + value + "\nunlocked: " + value);
      QVERIFY(parsed.modeKnown && parsed.unlockKnown);
      QCOMPARE(parsed.userspace, value == "yes" || value == "true" || value == "1");
      QCOMPARE(parsed.unlocked, parsed.userspace);
    }
    QCOMPARE(parseDevice("S", "partition-size:boot_a: 0x1000").platform, Platform::Qualcomm);
    QCOMPARE(parseDevice("S", "partition-size:lk_b: 0x1000\npartition-size:xbl_a: 0x1000").platform, Platform::MediaTek);
    QCOMPARE(parseDevice("S", {}).platform, Platform::Unknown);
  }
  void referencePartitionTableRead_data() {
    QTest::addColumn<QString>("output"); QTest::addColumn<bool>("success");
    QTest::newRow("lk-and-xbl") << QString("partition-size:lk_b: 0x1000\npartition-size:xbl_a: 0x1000") << true;
    QTest::newRow("no-lk") << QString("partition-type:boot_a: raw") << true;
    QTest::newRow("empty") << QString() << false;
    QTest::newRow("transport") << QString("FAILED (remote: status read failed)") << false;
    QTest::newRow("ordinary-error") << QString("FAILED (remote: unknown command)") << false;
  }
  void referencePartitionTableRead() {
    QFETCH(QString, output); QFETCH(bool, success);
    FakeRunner runner;
    runner.allOutput = [output] { return output; };
    const Device initial = fixtureDevice(Platform::Qualcomm, "b");
    OugaFlashService service(&runner); configure(service);
    QSignalSpy ready(&service, &OugaFlashService::deviceReady);
    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy logs(&service, &OugaFlashService::log);
    QSignalSpy steps(&service, &OugaFlashService::stepFinished);
    service.readPartitionTable(initial);
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
    QCOMPARE(done.first()[0].toBool(), success);
    QCOMPARE(steps.size(), 1);
    QCOMPARE(steps.first()[0].toBool(), success);
    QCOMPARE(runner.trace, QStringList{"getvar all"});
    QCOMPARE(runner.readTimeouts, QList<int>{30000});
    QCOMPARE(ready.size(), int(success));
    if (success) {
      const Device device = qvariant_cast<Device>(ready.first()[0]);
      QCOMPARE(device.slot, initial.slot);
      QCOMPARE(device.unlocked, initial.unlocked);
      QCOMPARE(device.unlockKnown, initial.unlockKnown);
      QCOMPARE(device.platform, output.contains("lk_b") ? Platform::MediaTek : Platform::Qualcomm);
    } else {
      QVERIFY(logs.last()[0].toString().startsWith("无法读取FastbootD分区表，已安全终止任务"));
      QCOMPARE(logs.last()[0].toString().contains("数据线无法瞬时传输较大数据流信息"), transportFailure(output));
    }
  }
  void writeIgnoresReadDeadline() {
    OugaProcessRunner runner;
    QSignalSpy done(&runner, &OugaCommandRunner::completed);
    QSignalSpy native(&runner, &OugaCommandRunner::nativeOutputLine);
    runner.run(QCoreApplication::applicationFilePath(),
               {"flash", "orange-test-helper"}, 10);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toInt(), 0);
    QVERIFY(done[0][1].toBool());
    QVERIFY(done[0][2].toString().contains("FAILED"));
    QCOMPARE(native.size(), 1);
    QVERIFY(native.first()[1].toBool());
    QVERIFY(native.first()[0].toString().contains("FAILED"));
    QVERIFY(!commandSucceeded(done[0][0].toInt(), done[0][1].toBool(),
                              done[0][2].toString()));
  }
  void referenceRebootRunnerPolicy_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("acceptOkay");
    for (const QString scenario : {"okay-stdout", "okay-stderr", "no-okay", "failed-okay", "normal-exit"})
      for (bool accept : {false, true})
        QTest::newRow(qPrintable(scenario + (accept ? "-accept" : "-wait"))) << scenario << accept;
  }
  void referenceRebootRunnerPolicy() {
    QFETCH(QString, scenario); QFETCH(bool, acceptOkay);
    OugaProcessRunner runner;
    QSignalSpy done(&runner, &OugaCommandRunner::completed);
    QSignalSpy native(&runner, &OugaCommandRunner::nativeOutputLine);
    runner.runWithPolicy(QCoreApplication::applicationFilePath(),
        {"reboot", "orange-test-reboot", scenario}, 250, acceptOkay);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    const bool success = scenario == "normal-exit" || (acceptOkay && scenario.startsWith("okay"));
    QCOMPARE(commandSucceeded(done[0][0].toInt(), done[0][1].toBool(), done[0][2].toString()), success);
    if (scenario == "okay-stderr") {
      QVERIFY(!native.isEmpty());
      QVERIFY(native[0][1].toBool());
    }
    QVERIFY(!done[0][2].toString().contains("timed out"));
    if (scenario == "failed-okay") QVERIFY(done[0][2].toString().contains("FAILED"));
    if (acceptOkay && scenario.contains("okay") && scenario != "no-okay") {
      QCOMPARE(done[0][0].toInt(), 0);
      QVERIFY(done[0][1].toBool());
    }
    QVERIFY(!runner.running());
    runner.runWithPolicy(QCoreApplication::applicationFilePath(),
        {"reboot", "orange-test-reboot", "normal-exit"}, 500, false);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 2000);
    QVERIFY(commandSucceeded(done[1][0].toInt(), done[1][1].toBool(), done[1][2].toString()));
  }
  void referenceRebootServicePolicy_data() {
    QTest::addColumn<bool>("repair");
    QTest::newRow("full") << false;
    QTest::newRow("repair") << true;
  }
  void referenceRebootServicePolicy() {
    QFETCH(bool, repair);
    FakeRunner runner;
    runner.device = repair ? repairDevice(Platform::Qualcomm, "a", 0) : standardFbdDevice(Platform::Qualcomm, "a", 1);
    auto opts = options(repair ? FlashMode::RepairFastbootd : FlashMode::Normal);
    opts.autoReboot = !repair;
    const auto ps = repair ? repairImages(Platform::Qualcomm) : standardFbdImages("a", 1);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, opts, &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QVERIFY(done[0][0].toBool());
    QList<QPair<int, bool>> expected;
    if (repair) expected << qMakePair(60000, true);
    else expected << qMakePair(30000, false) << qMakePair(8000, true) << qMakePair(60000, false);
    QCOMPARE(runner.controlledPolicies, expected);
  }
  void noWipeAfterFailure() {
    FakeRunner runner;
    runner.device = fixtureDevice(Platform::MediaTek);
    runner.failAt = "flash boot_a";
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(FlashMode::Normal, Platform::MediaTek);
    opts.clearData = true;
    opts.autoReboot = true;
    Plan plan;
    QString error;
    QVERIFY2(
        OugaFlashPlanner::build(images(), runner.device, opts, &plan, &error),
        qPrintable(error));
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(!done[0][0].toBool());
    QVERIFY(runner.trace.contains("erase frp"));
    QVERIFY(runner.trace.contains("erase userdata"));
    QVERIFY(runner.trace.contains("erase metadata"));
    QVERIFY(runner.trace.contains("reboot"));
  }
  void leaseOwnerLifecycle() {
    auto owner = new QObject;
    QObject stranger;
    QSignalSpy changes(DeviceOperationLease::instance(),
                       &DeviceOperationLease::changed);
    for (int i = 0; i < 3; ++i) {
      QVERIFY(DeviceOperationLease::acquire(owner));
      QVERIFY(DeviceOperationLease::acquire(owner));
      DeviceOperationLease::release(&stranger);
      QVERIFY(DeviceOperationLease::owner() == owner);
      DeviceOperationLease::release(owner);
    }
    QCOMPARE(changes.count(), 6);
    QVERIFY(DeviceOperationLease::acquire(owner));
    delete owner;
    QCOMPARE(changes.count(), 8);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void widgetIndependentTaskbarWindow() {
    FakeRunner runner;
    QWidget launcher;
    launcher.setWindowFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    launcher.show();
    OugaFlashWindow window(&launcher, &runner, dir + "/logs");
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.isWindow());
    QVERIFY(!window.parentWidget());
    QVERIFY(!window.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(window.windowFlags().testFlag(Qt::WindowMinimizeButtonHint));
#ifdef Q_OS_WIN
    const HWND handle = reinterpret_cast<HWND>(window.winId());
    QVERIFY(GetWindow(handle, GW_OWNER) == nullptr);
    const LONG_PTR styles = GetWindowLongPtr(handle, GWL_EXSTYLE);
    QVERIFY(!(styles & WS_EX_TOPMOST));
    QVERIFY(!(styles & WS_EX_TOOLWINDOW));
#endif
    window.showMinimized();
    QTRY_VERIFY(window.isMinimized());
#ifdef Q_OS_WIN
    QVERIFY(IsIconic(handle));
    QVERIFY(GetWindow(handle, GW_OWNER) == nullptr);
#endif
    window.showNormal();
    QTRY_VERIFY(!window.isMinimized());
    QVERIFY(window.isVisible());
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetLauncherLifetime() {
    FakeRunner runner;
    auto launcher = new QWidget;
    QPointer<OugaFlashWindow> window =
        new OugaFlashWindow(launcher, &runner, dir + "/logs");
    window->show();
    delete launcher;
    QTRY_VERIFY(window.isNull());
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetDefaultGeometryAndCentering_data() {
    QTest::addColumn<bool>("withParent");
    QTest::newRow("launcher-screen") << true;
    QTest::newRow("standalone-screen") << false;
  }
  void widgetDefaultGeometryAndCentering() {
    QFETCH(bool, withParent);
    FakeRunner runner;
    QWidget launcher;
    auto targetScreen = QApplication::primaryScreen();
    QVERIFY(targetScreen);
    const QRect available = targetScreen->availableGeometry();
    launcher.resize(200, 100);
    launcher.move(available.topLeft() + QPoint(20, 30));
    if (withParent)
      launcher.show();
    OugaFlashWindow window(withParent ? &launcher : nullptr, &runner,
                           dir + "/logs");
    QCOMPARE(window.minimumSize(), QSize(779, 656));
    window.show();
    QTRY_COMPARE(window.size(), QSize(779, 656));
    auto centered = [&] {
      const QPoint delta = window.frameGeometry().center() -
                           (withParent ? launcher.screen() : window.screen())
                               ->availableGeometry().center();
      return qAbs(delta.x()) <= 1 && qAbs(delta.y()) <= 1;
    };
    QTRY_VERIFY(centered());
    window.hide();
    window.move(available.topLeft() + QPoint(30, 40));
    window.show();
    QTRY_VERIFY(centered());
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
  }
  void widgetCompactLayout_data() {
    QTest::addColumn<bool>("afterSales");
    QTest::addColumn<QSize>("windowSize");
    QTest::newRow("compact-full") << false << QSize(779, 656);
    QTest::newRow("compact-sales") << true << QSize(779, 656);
    QTest::newRow("expanded-full") << false << QSize(866, 729);
    QTest::newRow("expanded-sales") << true << QSize(866, 729);
  }
  void widgetCompactLayout() {
    QFETCH(bool, afterSales);
    QFETCH(QSize, windowSize);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.resize(windowSize);
    window.show();
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")
        ->setChecked(afterSales);
    QCoreApplication::processEvents();
    QCOMPARE(window.size(), windowSize);
    QVERIFY(window.grab().save(dir + "/layout.png"));
    for (auto control : window.findChildren<QWidget *>()) {
      if (!control->isVisible() ||
          !(qobject_cast<QPushButton *>(control) ||
            qobject_cast<QLineEdit *>(control) ||
            qobject_cast<QComboBox *>(control) ||
            qobject_cast<QCheckBox *>(control) ||
            qobject_cast<QProgressBar *>(control) ||
            control->inherits("QGroupBox")))
        continue;
      auto parent = control->parentWidget();
      const QRect geometry = control->geometry();
      const QString message =
          QString("%1 extends beyond %2: child=(%3,%4 %5x%6), parent=%7x%8")
              .arg(control->objectName(),
                   parent ? parent->objectName() : QString())
              .arg(geometry.x()).arg(geometry.y())
              .arg(geometry.width()).arg(geometry.height())
              .arg(parent ? parent->width() : 0)
              .arg(parent ? parent->height() : 0);
      QVERIFY2(parent && parent->rect().contains(control->geometry()),
               qPrintable(message));
    }
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
  }
  void widgetIsInert() {
    auto applicationStyle = QApplication::style();
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    QTest::qWait(30);
    QVERIFY(!window.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(runner.trace.isEmpty());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 0);
    QCOMPARE(table->columnCount(), 4);
    QVERIFY(!table->wordWrap());
    QCOMPARE(QApplication::style(), applicationStyle);
    auto referenceStyle = window.findChild<QStyle *>(
        "OugaReferenceCheckboxStyle", Qt::FindDirectChildrenOnly);
    QVERIFY(referenceStyle);
    QCOMPARE(window.font().family(), QString("Microsoft YaHei UI"));
    for (auto card : window.findChildren<QGroupBox *>())
      QCOMPARE(card->font().family(), QString("Microsoft YaHei UI"));
    for (auto box : window.findChildren<QCheckBox *>()) {
      QCOMPARE(box->font().family(), QString("Microsoft YaHei UI"));
      QCOMPARE(box->style()->pixelMetric(QStyle::PM_IndicatorWidth),
               referenceStyle->pixelMetric(QStyle::PM_IndicatorWidth));
    }
    QCOMPARE(table->horizontalHeaderItem(1)->text(), QString("名称"));
    QCOMPARE(table->horizontalHeaderItem(2)->text(), QString("大小"));
    QCOMPARE(table->horizontalHeaderItem(3)->text(), QString("文件路径"));
    QVERIFY(window.findChildren<QTabWidget *>().isEmpty());
    auto check = [&](const char *name) {
      return window.findChild<QCheckBox *>(name);
    };
    QVERIFY(check("FullPackageModeCheckBox")->isChecked());
    QVERIFY(!check("AfterSalesPackageModeCheckBox")->isChecked());
    QVERIFY(check("PartitionTableValidationEnabledCheckBox")->isChecked());
    QVERIFY(check("ClearDataCheckBox")->isChecked());
    QVERIFY(check("AutoRebootOugaCheckBox")->isChecked());
    QVERIFY(check("AfterSalesClearDataCheckBox")->isChecked());
    QVERIFY(check("AfterSalesAutoRebootCheckBox")->isChecked());
    QVERIFY(check("AfterSalesFastbootDModeToggle")->isChecked());
    QVERIFY(!check("FlashABCheckBox")->isChecked());
    QVERIFY(!check("FixSuperCheckBox")->isChecked());
    QVERIFY(!check("PureFBDCheckBox")->isChecked());
    check("FlashABCheckBox")->setChecked(true);
    check("FixSuperCheckBox")->setChecked(true);
    QVERIFY(!check("FlashABCheckBox")->isChecked());
    check("PureFBDCheckBox")->setChecked(true);
    QVERIFY(!check("FixSuperCheckBox")->isChecked());
    check("PureFBDCheckBox")->setChecked(false);
    QVERIFY(!check("FlashABCheckBox")->isChecked());
    check("PartitionTableValidationDisabledCheckBox")->setChecked(true);
    QVERIFY(!check("PartitionTableValidationEnabledCheckBox")->isChecked());
    check("PartitionTableValidationDisabledCheckBox")->setChecked(false);
    QVERIFY(check("PartitionTableValidationEnabledCheckBox")->isChecked());
    auto preset = window.findChild<QComboBox *>("PayloadPartitionComboBox");
    QVERIFY(preset->isEditable());
    QCOMPARE(preset->count(), 4);
    QCOMPARE(preset->findText("boot"), -1);
    QCOMPARE(preset->findText("init_boot"), -1);
    QCOMPARE(preset->itemText(1), QString("高通修复FastbootD关键分区"));
    QCOMPARE(preset->itemText(2), QString("联发科修复FastbootD关键分区"));
    auto salesPreset = window.findChild<QComboBox *>("AfterSalesPayloadPartitionComboBox");
    QVERIFY(salesPreset);
    QCOMPARE(salesPreset->count(), 4);
    QCOMPARE(salesPreset->findText("boot"), -1);
    QCOMPARE(salesPreset->findText("init_boot"), -1);
    // Clicking the editable text opens the scheme list, as in the reference.
    QVERIFY(window.isVisible() || (window.show(), QTest::qWaitForWindowExposed(&window)));
    QTest::mouseClick(preset->lineEdit(), Qt::LeftButton);
    QTRY_VERIFY(preset->view()->isVisible());
    preset->hidePopup();
    QTRY_VERIFY(!preset->view()->isVisible());
    auto stop = window.findChild<QPushButton *>("OugaFlashStopPanel");
    QVERIFY(stop->isEnabled());
    stop->click();
    QVERIFY(window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                ->toPlainText()
                .contains("当前无可停止的任务"));
    QVERIFY(runner.trace.isEmpty());
    for (auto b : window.findChildren<QPushButton *>()) {
      QVERIFY(b->text() != "确认并执行…");
      QVERIFY(b->text() != "生成计划");
      QVERIFY(b->text() != "读取设备");
      QVERIFY(b->text() != "生成Super");
    }
    QVERIFY(!window.findChild<QPushButton *>("SelectPayloadFileButton")
                 ->icon()
                 .isNull());
    auto clippedControl = [&]() -> QString {
      for (auto control : window.findChildren<QWidget *>()) {
        if (!control->isVisible() || !(qobject_cast<QPushButton *>(control) ||
                                       qobject_cast<QLineEdit *>(control) ||
                                       qobject_cast<QComboBox *>(control)))
          continue;
        auto parent = control->parentWidget();
        if (parent && !parent->rect().contains(control->geometry()))
          return control->objectName() + " extends beyond " +
                 parent->objectName();
      }
      return {};
    };
    QString clipped = clippedControl();
    QVERIFY2(clipped.isEmpty(), qPrintable(clipped));
    QVERIFY(window.grab().save(dir + "/full.png"));
    check("AfterSalesPackageModeCheckBox")->setChecked(true);
    QVERIFY(!check("FullPackageModeCheckBox")->isChecked());
    QVERIFY(!window.findChild<QPushButton *>("AfterSalesUnpackPayloadButton")
                 ->isEnabled());
    QVERIFY(
        !window.findChild<QWidget *>("PartitionTableValidationSettingPanel")
             ->isEnabled());
    QCoreApplication::processEvents();
    clipped = clippedControl();
    QVERIFY2(clipped.isEmpty(), qPrintable(clipped));
    QVERIFY(window.grab().save(dir + "/sales.png"));
    check("AfterSalesBootloaderModeToggle")->setChecked(true);
    QVERIFY(!check("AfterSalesFastbootDModeToggle")->isChecked());
    check("AfterSalesAutoBrickRecoveryModeToggle")->setChecked(true);
    QVERIFY(!check("AfterSalesBootloaderModeToggle")->isChecked());
    check("AfterSalesAutoBrickRecoveryModeToggle")->setChecked(false);
    QVERIFY(!check("AfterSalesFastbootDModeToggle")->isChecked());
    check("AfterSalesPackageModeCheckBox")->setChecked(false);
    QVERIFY(check("FullPackageModeCheckBox")->isChecked());
    QVERIFY(runner.trace.isEmpty());
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
    QVERIFY(window.close());
  }
  void widgetTableAndPageCache() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    QString full = dir + "/全量 包", sales = dir + "/售后 包";
    QVERIFY(QDir().mkpath(full));
    QVERIFY(QDir().mkpath(sales + "/IMAGES"));
    QVERIFY(put(full + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(full + "/xbl.img", QByteArray(512, 'x')));
    QVERIFY(put(sales + "/IMAGES/dtbo.img", QByteArray(512, 'd')));
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(full);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 1)->text(), QString("boot"));
    QVERIFY(!(table->item(0, 1)->flags() & Qt::ItemIsEditable));
    QVERIFY(!(table->item(0, 2)->flags() & Qt::ItemIsEditable));
    QVERIFY(table->item(0, 3)->flags() & Qt::ItemIsEditable);
    auto all = window.findChild<QCheckBox *>("SelectAllCheckBox");
    QCOMPARE(all->checkState(), Qt::Checked);
    all->setCheckState(Qt::Unchecked);
    QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
    table->item(0, 0)->setCheckState(Qt::Checked);
    QCOMPARE(all->checkState(), Qt::PartiallyChecked);
    QString replacement = dir + "/替换 boot.img";
    QVERIFY(put(replacement, QByteArray(1024, 'r')));
    table->item(0, 3)->setText(replacement);
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->item(0, 1)->text(), QString("boot"));
    QCOMPARE(table->item(0, 3)->text(), replacement);
    QCOMPARE(table->item(0, 0)->checkState(), Qt::Checked);
    QCOMPARE(table->item(0, 3)->toolTip(), replacement);
    table->item(0, 3)->setText(dir + "/缺失.img");
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->item(0, 3)->text(), replacement);
    auto salesMode =
        window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox");
    salesMode->setChecked(true);
    QCOMPARE(table->rowCount(), 0);
    auto salesFolder =
        window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox");
    salesFolder->setText(sales);
    QVERIFY(QMetaObject::invokeMethod(salesFolder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 1)->text(), QString("dtbo"));
    window.findChild<QCheckBox *>("FullPackageModeCheckBox")->setChecked(true);
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 3)->text(), replacement);
    QCOMPARE(table->item(1, 0)->checkState(), Qt::Unchecked);
    QCOMPARE(folder->text(), full);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.grab().save(dir + "/loaded-table.png"));
    QVERIFY(window.close());
  }
  void widgetOutputDirectoryWaitsForPayload_data() {
    QTest::addColumn<bool>("drop");
    QTest::addColumn<bool>("imagesDirectory");
    QTest::newRow("typed-output") << false << false;
    QTest::newRow("dropped-output") << true << false;
    QTest::newRow("typed-images") << false << true;
    QTest::newRow("dropped-images") << true << true;
  }
  void widgetOutputDirectoryWaitsForPayload() {
    QFETCH(bool, drop);
    QFETCH(bool, imagesDirectory);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    const QString source = dir + "/OTA.zip";
    const QString output = dir + (imagesDirectory ? "/Images" : "/解包 输出");
    QVERIFY(put(source, "PK test archive"));
    QVERIFY(QDir().mkpath(output));
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    if (drop) {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(output)});
      QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                           Qt::NoModifier);
      QApplication::sendEvent(&window, &drag);
      QVERIFY(!drag.isAccepted());
      QDropEvent event(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                       Qt::NoModifier);
      QApplication::sendEvent(&window, &event);
      QVERIFY(!event.isAccepted());
      QVERIFY(folder->text().isEmpty());
      QVERIFY(!window.isBusy());
      QVERIFY(runner.trace.isEmpty());
      return;
    } else {
      folder->setText(output);
      QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    }
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(folder->text(), output);
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")
                 ->rowCount(), 0);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("成功加载 0 个镜像文件，已自动全选"));
    QVERIFY(!log.contains("没有可确定用途") && !log.contains("已停止/失败"));
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QCOMPARE(progress->value(), 0);
    QVERIFY(QDir(output).entryList(QDir::AllEntries | QDir::NoDotAndDotDot)
                .isEmpty());
    QVERIFY(window.grab().save(dir + "/waiting-for-payload.png"));
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(!window.isBusy());
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void widgetOutputClearsPreviousImages() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    const QString ready = dir + "/ready", output = dir + "/output";
    QVERIFY(QDir().mkpath(ready));
    QVERIFY(QDir().mkpath(output));
    QVERIFY(put(ready + "/boot.img", QByteArray(512, 'b')));
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    folder->setText(ready);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->rowCount(), 1);
    window.findChild<QProgressBar *>("FlashProgressBar")->setValue(100);
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->rowCount(), 0);
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    window.findChild<QCheckBox *>("FullPackageModeCheckBox")->setChecked(true);
    QCOMPARE(table->rowCount(), 0);
    QCOMPARE(folder->text(), output);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
  }
  void widgetOutputStillValidatesCandidates_data() {
    QTest::addColumn<QString>("kind");
    QTest::addColumn<bool>("loaded");
    for (const QString kind : {"root", "bad-sparse"})
      QTest::newRow(qPrintable(kind)) << kind << true;
    for (const QString kind : {"images", "IMAGES", "RADIO", "bad-rawprogram", "ambiguous-sales"})
      QTest::newRow(qPrintable(kind)) << kind << false;
  }
  void widgetOutputStillValidatesCandidates() {
    QFETCH(QString, kind);
    QFETCH(bool, loaded);
    const QString output = dir + "/包 中文路径";
    QString contents = output;
    if (kind == "images" || kind == "IMAGES" || kind == "RADIO")
      contents += "/" + kind;
    if (kind == "ambiguous-sales")
      contents += "/IMAGES/my_company";
    QVERIFY(QDir().mkpath(contents));
    if (kind == "bad-rawprogram")
      QVERIFY(put(contents + "/rawprogram0.xml", "<data><program"));
    else if (kind == "ambiguous-sales") {
      QVERIFY(put(contents + "/first.img", "1"));
      QVERIFY(put(contents + "/second.img", "2"));
    } else {
      auto bytes = kind == "bad-sparse" ? ::sparse() : QByteArray(512, 'b');
      if (kind == "bad-sparse")
        bytes.chop(1);
      QVERIFY(put(contents + "/boot.img", bytes));
    }
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")
                 ->rowCount(), loaded ? 1 : 0);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(!log.contains("已停止/失败"));
    QVERIFY(log.contains(QString("成功加载 %1 个镜像文件，已自动全选").arg(loaded ? 1 : 0)));
    QVERIFY(!log.contains("已选择解包输出目录"));
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetSaleFolderDrop_data() {
    QTest::addColumn<QString>("layout");
    QTest::addColumn<bool>("accepted");
    QTest::newRow("both-folders") << "both" << true;
    QTest::newRow("multiple-folders-first-only") << "both-multiple" << true;
    QTest::newRow("images-only") << "images" << false;
    QTest::newRow("radio-only") << "radio" << false;
    QTest::newRow("file-instead-of-folder") << "file" << false;
  }
  void widgetSaleFolderDrop() {
    QFETCH(QString, layout);
    QFETCH(bool, accepted);
    const QString pack = dir + "/pack";
    QVERIFY(QDir().mkpath(pack));
    if (layout != "radio") {
      QVERIFY(QDir().mkpath(pack + "/IMAGES"));
      QVERIFY(put(pack + "/IMAGES/boot.img", "boot"));
    }
    if (layout.startsWith("both") || layout == "radio")
      QVERIFY(QDir().mkpath(pack + "/RADIO"));
    if (layout == "file") QVERIFY(put(pack + "/RADIO", "file"));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    auto folder = window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox");
    const QString previous = folder->text();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(pack)});
    if (layout == "both-multiple")
      mime.setUrls({QUrl::fromLocalFile(pack), QUrl::fromLocalFile(dir)});
    QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drag);
    QVERIFY(drag.isAccepted());
    QDropEvent drop(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(drop.isAccepted(), accepted);
    QCOMPARE(folder->text(), accepted ? pack : previous);
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), accepted ? 1 : 0);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QCOMPARE(log.contains("蜡笔，这不是一个散包文件夹哦！"), !accepted);
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetSalesEmptyDirectoryLoadsNoImages() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    auto folder = window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("已加载 0 个镜像文件"));
    QVERIFY(!log.contains("已停止/失败"));
    QVERIFY(!log.contains("已选择解包输出目录"));
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetZipPayloadPreparation_data() {
    QTest::addColumn<bool>("imagesDirectory");
    QTest::addColumn<bool>("corruptOutput");
    QTest::addColumn<QString>("toolConfiguration");
    QTest::newRow("zip-output-folder") << false << false << "configured";
    QTest::newRow("zip-existing-images-folder") << true << false << "configured";
    QTest::newRow("zip-corrupt-extracted-image") << false << true << "configured";
    QTest::newRow("zip-bundled-tools-unconfigured") << false << false << "bundled";
    QTest::newRow("zip-bundled-tools-empty-settings") << false << false << "empty";
    QTest::newRow("zip-bundled-tools-stale-settings") << true << false << "stale";
  }
  void widgetZipPayloadPreparation() {
    QFETCH(bool, imagesDirectory);
    QFETCH(bool, corruptOutput);
    QFETCH(QString, toolConfiguration);
    QSettings settings;
    const QVariant old7z = settings.value("Ouga/7z");
    const QVariant oldPayload = settings.value("Ouga/payload");
    const auto restore = qScopeGuard([&] {
      for (const auto &entry : {qMakePair(QString("Ouga/7z"), old7z),
                                qMakePair(QString("Ouga/payload"), oldPayload)}) {
        if (entry.second.isValid())
          settings.setValue(entry.first, entry.second);
        else
          settings.remove(entry.first);
      }
    });
    const QString helper = QCoreApplication::applicationFilePath();
    if (toolConfiguration == "configured") {
      settings.setValue("Ouga/7z", helper);
      settings.setValue("Ouga/payload", helper);
    } else {
      // Only test executables are discoverable here, never installed tools.
      const QString tools = ResourceExtractor::getResourcePath();
      QVERIFY(QDir().mkpath(tools + "/bin/7zip"));
      QVERIFY(QFile::copy(helper, tools + "/bin/7zip/7z.exe"));
      QVERIFY(put(tools + "/bin/7zip/7z.dll", "inert format-library fixture"));
      QVERIFY(QFile::copy(helper, tools + "/payload-dumper-go.exe"));
      for (const QString key : {"7z", "payload"}) {
        if (toolConfiguration == "bundled")
          settings.remove("Ouga/" + key);
        else
          settings.setValue("Ouga/" + key, toolConfiguration == "empty"
              ? QString() : dir + "/removed/" + key + ".exe");
      }
    }
    const QString sourceDirectory = dir + "/输入 ZIP";
    const QString output = dir + (imagesDirectory ? "/Images"
                               : corruptOutput ? "/corrupt-output" : "/解包 输出");
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(output));
    const QString source = sourceDirectory + "/OTA.mock-archive";
    const QByteArray sourceBytes("PK test-only archive");
    QVERIFY(put(source, sourceBytes));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    const bool previousDialogPolicy =
        QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restoreDialogs = qScopeGuard([&] {
      QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousDialogPolicy);
    });
    int unexpectedFileDialogs = 0;
    QTimer dialogGuard;
    dialogGuard.setInterval(1);
    connect(&dialogGuard, &QTimer::timeout, &window, [&] {
      for (QWidget *widget : QApplication::topLevelWidgets())
        if (auto dialog = qobject_cast<QFileDialog *>(widget))
          if (dialog->isVisible()) {
            ++unexpectedFileDialogs;
            dialog->reject();
          }
    });
    dialogGuard.start();
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    auto preparation = window.findChild<OugaPreparation *>();
    QVERIFY(progress && preparation);
    QList<int> archiveValues, payloadValues;
    bool extractionReset = false;
    connect(preparation, &OugaPreparation::archiveProgress, &window,
            [&](int percent) {
              archiveValues << percent;
              QCOMPARE(progress->value(), percent);
              QCOMPARE(progress->property("rate").toString(),
                       QString("解压中 %1%").arg(percent));
              if (percent == 42)
                QVERIFY(window.grab().save(dir + "/archive-progress.png"));
            });
    connect(preparation, &OugaPreparation::busyChanged, &window, [&](bool busy) {
      if (busy && progress->property("rate").toString() == "解包中...") {
        QCOMPARE(progress->value(), 0);
        extractionReset = true;
      }
    });
    connect(preparation, &OugaPreparation::payloadProgress, &window, [&](int percent) {
      payloadValues << percent;
      QCOMPARE(progress->value(), percent);
      QCOMPARE(progress->property("rate").toString(), QString("解包中 %1%").arg(percent));
      if (percent == 99)
        QVERIFY(window.grab().save(dir + "/payload-progress.png"));
    });
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 10000);
    QCOMPARE(unexpectedFileDialogs, 0);
    QCOMPARE(archiveValues, (QList<int>{0, 12, 42, 64, 80, 99, 100}));
    QVERIFY(extractionReset);
    // This helper exits immediately after its single terminal update. The
    // terminal may coalesce that frame; verify monotonic sampled progress and
    // verified completion here. Delayed counter fixtures test each update.
    QVERIFY(!payloadValues.isEmpty());
    QCOMPARE(payloadValues.first(), 0);
    int previous = -1;
    for (int percent : payloadValues) {
      QVERIFY(percent > previous && percent <= (corruptOutput ? 99 : 100));
      previous = percent;
    }
    if (!corruptOutput) QCOMPARE(payloadValues.last(), 100);
    QCOMPARE(progress->value(), payloadValues.last());
    QCOMPARE(progress->property("rate").toString(), corruptOutput ? QString("已停止") : QString("完成"));
    const QString images = imagesDirectory ? output : output + "/images";
    QVERIFY(QFileInfo::exists(images + "/boot.img"));
    QVERIFY(!QFileInfo::exists(images + "/images"));
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QCOMPARE(table->rowCount(), corruptOutput ? 0 : 1);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("正在预解压 payload.bin..."));
    QVERIFY(log.contains("正在从 ZIP 解压 payload.bin ("));
    QVERIFY(log.contains("payload.bin 解压完成"));
    QVERIFY(log.contains("开始解包，输出将实时显示在日志窗口中。"));
    QVERIFY(log.contains("发现 1 个分区: boot"));
    QVERIFY(log.contains("开始解包分区..."));
    QVERIFY(!log.contains("解压及路径校验成功"));
    QVERIFY(!log.contains("Path = "));
    QVERIFY(!log.contains("Everything is Ok"));
    QVERIFY(!log.contains("ops/s"));
    QVERIFY(!log.contains(QChar(0x1b)));
    if (corruptOutput) {
      QVERIFY(log.contains("[提取] boot.img... 失败"));
      QVERIFY(!log.contains("[提取] boot.img... OK"));
      QVERIFY(log.contains("SHA-256 不符"));
      QVERIFY(!log.contains("文件已准备"));
      window.findChild<QPushButton *>("StartFlashButton")->click();
    } else {
      QCOMPARE(folder->text(), images);
      QCOMPARE(table->item(0, 1)->text(), QString("boot"));
      QCOMPARE(QFileInfo(table->item(0, 3)->text()).canonicalFilePath(),
               QFileInfo(images + "/boot.img").canonicalFilePath());
      QCOMPARE(read(images + "/boot.img"), QByteArray(512, 'p'));
      QVERIFY(log.contains("[提取] boot.img... OK"));
      QVERIFY(log.contains("Payload解包成功！"));
      QVERIFY(log.contains("解包完成，文件保存在: " + images));
      QVERIFY(log.contains("正在解析分区文件..."));
      QVERIFY(log.contains("成功加载 1 个分区文件"));
      QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
      QVERIFY(!log.contains("已停止/失败"));
      QVERIFY(window.grab().save(dir + "/payload-loaded.png"));
    }
    QCOMPARE(read(source), sourceBytes);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void widgetRemotePayloadNoFullDownload_data() {
    QTest::addColumn<QString>("kind");
    QTest::newRow("direct") << QString("raw");
    QTest::newRow("stored-zip") << QString("stored");
    QTest::newRow("compressed-zip") << QString("compressed");
  }
  void widgetRemotePayloadNoFullDownload() {
    QFETCH(QString, kind);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor) +
                               QByteArray(4 * 1024 * 1024, 'x');
    PayloadRangeServer server(kind == "raw" ? payload :
        zipBytes("payload.bin", payload, kind == "compressed" ? 8 : 0));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    const QString output = dir + "/output";
    QVERIFY(QDir().mkpath(output));
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(server.url().toString());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 3000);
    int dialogs = 0, ticks = 0;
    QTimer monitor;
    monitor.setInterval(1);
    connect(&monitor, &QTimer::timeout, &window, [&] {
      ++ticks;
      // A full-download save dialog or exe picker is a regression. Reject it
      // so the test fails instead of blocking on a human or downloading.
      if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        ++dialogs;
        dialog->reject();
      }
    });
    monitor.start();
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 10000);
    QCOMPARE(dialogs, 0);
    QVERIFY(ticks > 0);
    QCOMPARE(server.missingRange, 0);
    QVERIFY(server.bytesSent < quint64(server.source.size()) / 2);
    const QString logs = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY2(!logs.contains("SECRET"), logs.toUtf8().constData());
    QVERIFY(logs.contains("HTTP Range"));
    if (kind == "compressed") {
      QVERIFY(logs.contains("不会下载完整 ZIP"));
      QVERIFY(!QFileInfo::exists(output + "/images/boot.img"));
      QVERIFY(window.findChild<QProgressBar *>("FlashProgressBar")->value() < 100);
    } else {
      QVERIFY2(logs.contains("Payload解包成功！"), logs.toUtf8().constData());
      QCOMPARE(read(output + "/images/boot.img"), boot);
      QCOMPARE(read(output + "/images/vendor.img"), vendor);
      QCOMPARE(window.findChild<QProgressBar *>("FlashProgressBar")->value(), 100);
    }
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

  void widgetStoredZipPayloadInPlace() {
    QSettings settings;
    const QVariant old7z = settings.value("Ouga/7z");
    const QVariant oldPayload = settings.value("Ouga/payload");
    const auto restore = qScopeGuard([&] {
      for (const auto &entry : {qMakePair(QString("Ouga/7z"), old7z),
                                qMakePair(QString("Ouga/payload"), oldPayload)}) {
        if (entry.second.isValid())
          settings.setValue(entry.first, entry.second);
        else
          settings.remove(entry.first);
      }
    });
    // Neither tool may run: a configured path that does not exist proves it.
    settings.setValue("Ouga/7z", dir + "/absent/7z.exe");
    settings.setValue("Ouga/payload", dir + "/absent/payload.exe");
    QByteArray boot, vendor;
    const QByteArray bytes = zipBytes("payload.bin", nativePayloadBytes(&boot, &vendor));
    const QString source = dir + "/输入/ota.zip", output = dir + "/输出";
    QVERIFY(QDir().mkpath(dir + "/输入"));
    QVERIFY(put(source, bytes));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY2(log.contains("Payload解包成功！"), log.toUtf8().constData());
    QVERIFY(!log.contains("预解压"));
    QVERIFY(log.contains("发现 2 个分区: boot, vendor"));
    QVERIFY(log.contains("[提取] boot.img... OK"));
    QVERIFY(log.contains("[提取] vendor.img... OK"));
    QCOMPARE(progress->value(), 100);
    QCOMPARE(read(output + "/images/boot.img"), boot);
    QCOMPARE(read(output + "/images/vendor.img"), vendor);
    QVERIFY(QDir(output).entryList({"ouga-payload-source*"}, QDir::Dirs).isEmpty());
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 2);
    QCOMPARE(read(source), bytes);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }
  void widgetNativeZstdUnpackResponsive() {
    QSettings settings;
    const QStringList keys = {"Ouga/7z", "Ouga/payload"};
    QMap<QString, QVariant> previous;
    for (const auto &key : keys) {
      previous.insert(key, settings.value(key));
      settings.setValue(key, dir + "/absent/tool.exe");
    }
    const auto restoreSettings = qScopeGuard([&] {
      for (auto i = previous.cbegin(); i != previous.cend(); ++i)
        if (i.value().isValid()) settings.setValue(i.key(), i.value());
        else settings.remove(i.key());
    });
    const QByteArray part = nativeImage(2, 'z'), encoded = zstdCompressedBytes();
    QByteArray image, blob;
    QVector<NativeOp> operations;
    // Enough actual operations to expose a blocking decode loop in the GUI.
    for (int i = 0; i < 8192; ++i) {
      image += part;
      operations << NativeOp{14, quint64(i * 2), 2, encoded};
    }
    const QByteArray manifest = vi(3 << 3) + vi(4096) +
        nativePartition("system", image, operations, &blob);
    const QByteArray bytes = zipBytes("payload.bin", payloadContainer(manifest) + blob);
    const QString source = dir + "/输入 ZSTD/ota 包.zip", output = dir + "/输出";
    QVERIFY(QDir().mkpath(QFileInfo(source).absolutePath()));
    QVERIFY(put(source, bytes));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    auto preparation = window.findChild<OugaPreparation *>();
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QVERIFY(preparation && progress);
    QSignalSpy values(preparation, &OugaPreparation::payloadProgress);
    int unexpectedDialogs = 0, ticksWhileBusy = 0;
    qint64 maxGap = 0;
    QElapsedTimer clock;
    clock.start();
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, &window, [&] {
      const qint64 gap = clock.restart();
      if (window.isBusy()) {
        ++ticksWhileBusy;
        maxGap = qMax(maxGap, gap);
      }
      for (QWidget *widget : QApplication::topLevelWidgets())
        if (auto dialog = qobject_cast<QFileDialog *>(widget))
          if (dialog->isVisible()) {
            ++unexpectedDialogs;
            dialog->reject();
          }
    });
    bool capturedProgress = false;
    connect(preparation, &OugaPreparation::payloadProgress, &window, [&](int percent) {
      QCOMPARE(progress->value(), percent);
      if (!capturedProgress && percent >= 42 && percent < 100) {
        capturedProgress = true;
        QVERIFY(window.grab().save(dir + "/zstd-unpack-progress.png"));
      }
    });
    heartbeat.start();
    QElapsedTimer elapsed;
    elapsed.start();
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 30000);
    heartbeat.stop();
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY2(log.contains("Payload解包成功！"), qPrintable(log));
    QVERIFY(log.contains("发现 1 个分区: system"));
    QVERIFY(log.contains("[提取] system.img... OK"));
    QVERIFY(!log.contains("预解压"));
    QCOMPARE(unexpectedDialogs, 0);
    QVERIFY2(ticksWhileBusy >= 2, "UI heartbeat did not run during extraction");
    QVERIFY2(maxGap < 1000, qPrintable(QString("UI heartbeat gap: %1 ms").arg(maxGap)));
    QVERIFY(capturedProgress);
    QVERIFY(values.size() >= 3);
    for (int i = 1; i < values.size(); ++i)
      QVERIFY(values[i][0].toInt() > values[i - 1][0].toInt());
    QCOMPARE(progress->value(), 100);
    QCOMPARE(read(output + "/images/system.img"), image);
    QCOMPARE(OugaPackage::digest(output + "/images/system.img", nullptr), sha(image));
    QCOMPARE(read(source), bytes);
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 1);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.grab().save(dir + "/zstd-unpack-complete.png"));
    qInfo("ZSTD GUI fixture: elapsed=%lld ms, busy heartbeats=%d, max gap=%lld ms",
          elapsed.elapsed(), ticksWhileBusy, maxGap);
    QVERIFY(window.close());
  }
  void widgetUnpackPreservesExistingImages_data() {
    QTest::addColumn<bool>("imagesDirectory");
    QTest::addColumn<bool>("zip");
    for (bool imagesDirectory : {false, true})
      for (bool zip : {false, true})
        QTest::newRow(qPrintable(QString("%1-%2")
            .arg(imagesDirectory ? "images" : "parent")
            .arg(zip ? "zip" : "payload"))) << imagesDirectory << zip;
  }
  void widgetUnpackPreservesExistingImages() {
    QFETCH(bool, imagesDirectory);
    QFETCH(bool, zip);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QByteArray sourceBytes = zip ? zipBytes("payload.bin", payload) : payload;
    const QString sourceDirectory = dir + "/输入 包";
    const QString source = sourceDirectory + (zip ? "/ota.zip" : "/payload.bin");
    const QString output = dir + "/解包 输出", existing = output + "/images";
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(existing));
    QVERIFY(put(source, sourceBytes));
    const QByteArray oldImage = nativeImage(1, 's');
    QVERIFY(put(existing + "/system.img", oldImage));
    QVERIFY(put(existing + "/.settings.json", "preserve settings"));
    QVERIFY(put(existing + "/vendor.img.partial", "preserve partial image"));
    const QStringList oldFiles = QDir(existing).entryList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(imagesDirectory ? existing : output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    QString previous = existing;
    // A second click must choose a sibling, not overwrite or nest in the result.
    for (int attempt = 0; attempt < 2; ++attempt) {
      window.findChild<QPushButton *>("UnpackPayloadButton")->click();
      QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
      const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                              ->toPlainText();
      QCOMPARE(log.count("Payload解包成功！"), attempt + 1);
      const QString actual = QDir::cleanPath(folder->text());
      QVERIFY2(actual != previous, qPrintable(actual));
      QCOMPARE(QFileInfo(actual).absolutePath(), QDir(output).absolutePath());
      QVERIFY2(QFileInfo(actual).fileName().startsWith("images-"), qPrintable(actual));
      QCOMPARE(read(actual + "/boot.img"), boot);
      QCOMPARE(read(actual + "/vendor.img"), vendor);
      QCOMPARE(read(existing + "/system.img"), oldImage);
      QCOMPARE(read(existing + "/.settings.json"), QByteArray("preserve settings"));
      QCOMPARE(read(existing + "/vendor.img.partial"), QByteArray("preserve partial image"));
      QCOMPARE(QDir(existing).entryList(
          QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), oldFiles);
      QCOMPARE(window.findChild<QProgressBar *>("FlashProgressBar")->value(), 100);
      QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 2);
      if (attempt)
        QCOMPARE(read(previous + "/boot.img"), boot);
      previous = actual;
    }
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("输出目录已有文件"));
    QCOMPARE(read(source), sourceBytes);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }
  void widgetUnpackInsideSourceDirectory_data() {
    QTest::addColumn<bool>("zip");
    QTest::addColumn<int>("existing");
    QTest::addColumn<bool>("imagesDirectory");
    for (bool zip : {false, true})
      for (int existing : {0, 1, 2})
        for (bool imagesDirectory : {false, true})
          QTest::newRow(qPrintable(QString("%1-%2-%3")
              .arg(zip ? "zip" : "payload").arg(existing)
              .arg(imagesDirectory ? "images" : "parent")))
              << zip << existing << imagesDirectory;
  }
  void widgetUnpackInsideSourceDirectory() {
    QFETCH(bool, zip);
    QFETCH(int, existing);
    QFETCH(bool, imagesDirectory);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QByteArray bytes = zip ? zipBytes("payload.bin", payload) : payload;
    const QString input = dir + "/中文 包目录";
    const QString source = input + (zip ? "/全量 包.zip" : "/payload.bin");
    const QString preferred = input + "/images";
    QVERIFY(QDir().mkpath(input));
    QVERIFY(put(source, bytes));
    if (existing || imagesDirectory)
      QVERIFY(QDir().mkpath(preferred));
    if (existing == 2) {
      QVERIFY(put(preferred + "/system.img", "existing image"));
      QVERIFY(put(preferred + "/vendor.img.partial", "existing partial"));
      QVERIFY(put(preferred + "/.settings.json", "existing settings"));
    }
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(imagesDirectory ? preferred : input);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    QString previous;
    for (int attempt = 0; attempt < 2; ++attempt) {
      window.findChild<QPushButton *>("UnpackPayloadButton")->click();
      QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
      const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                              ->toPlainText();
      QVERIFY2(log.contains("Payload解包成功！"), qPrintable(log));
      const QString actual = folder->text();
      QCOMPARE(QFileInfo(actual).absolutePath(), input);
      if (!attempt && existing != 2)
        QCOMPARE(actual, preferred);
      else
        QVERIFY(QFileInfo(actual).fileName().startsWith("images-"));
      QVERIFY(actual != previous);
      QCOMPARE(read(actual + "/boot.img"), boot);
      QCOMPARE(read(actual + "/vendor.img"), vendor);
      QCOMPARE(window.findChild<QProgressBar *>("FlashProgressBar")->value(), 100);
      QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 2);
      if (attempt) {
        QCOMPARE(read(previous + "/boot.img"), boot);
        QCOMPARE(read(previous + "/vendor.img"), vendor);
      }
      previous = actual;
    }
    QCOMPARE(read(source), bytes);
    if (existing == 2) {
      QCOMPARE(read(preferred + "/system.img"), QByteArray("existing image"));
      QCOMPARE(read(preferred + "/vendor.img.partial"), QByteArray("existing partial"));
      QCOMPARE(read(preferred + "/.settings.json"), QByteArray("existing settings"));
      QVERIFY(!QFileInfo::exists(preferred + "/boot.img"));
    }
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }
  void widgetUnpackKeepsUnsafeOutputBlocked() {
    QByteArray boot, vendor;
    const QByteArray bytes = nativePayloadBytes(&boot, &vendor);
    const QString input = dir + "/input", source = input + "/payload.bin";
    const QString output = input;
    QVERIFY(QDir().mkpath(input));
    QVERIFY(put(source, bytes));
    const QString preferred = output + "/images";
    QVERIFY(put(preferred, "not a directory"));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY2(log.contains("输出") && log.contains("已停止/失败"), qPrintable(log));
    QVERIFY(!log.contains("Payload解包成功！"));
    QCOMPARE(folder->text(), output);
    QCOMPARE(read(source), bytes);
    QCOMPARE(read(preferred), QByteArray("not a directory"));
    QVERIFY(QDir(output).entryList({"images-*"}, QDir::Dirs).isEmpty());
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }
  void preparationOutputGuards_data() {
    QTest::addColumn<int>("kind");
    QTest::newRow("payload-output-is-source-parent") << 0;
    QTest::newRow("payload-output-is-source-file") << 1;
    QTest::newRow("payload-output-occupied") << 2;
    QTest::newRow("super-output-inside-input") << 3;
    QTest::newRow("super-output-is-input") << 4;
  }
  void preparationOutputGuards() {
    QFETCH(int, kind);
    const QString input = dir + "/input";
    const QString source = input + "/payload.bin";
    QByteArray boot, vendor;
    const QByteArray bytes = nativePayloadBytes(&boot, &vendor);
    QVERIFY(QDir().mkpath(input));
    QVERIFY(put(source, bytes));
    const QString output = kind == 0 || kind == 4 ? input
                         : kind == 1 ? source : input + "/images";
    if (kind == 2) {
      QVERIFY(QDir().mkpath(output));
      QVERIFY(put(output + "/.keep", "keep"));
    }
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared);
    if (kind >= 3)
      prep.makeSuper(QString(), input, output);
    else
      prep.payload(QString(), source, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY2(done[0][1].toString().contains("输出"),
             qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 0);
    QCOMPARE(read(source), bytes);
    if (kind == 2)
      QCOMPARE(read(output + "/.keep"), QByteArray("keep"));
    else if (kind == 3)
      QVERIFY(!QFileInfo::exists(output));
    QVERIFY(!QFileInfo::exists(output + "/boot.img"));
  }
  void widgetPayloadInspectionCanBeStopped_data() {
    QTest::addColumn<bool>("manifestStage");
    QTest::newRow("metadata-read") << false;
    QTest::newRow("manifest-read") << true;
  }
  void widgetPayloadInspectionCanBeStopped() {
    QFETCH(bool, manifestStage);
    QByteArray boot, vendor;
    const QString source = dir + "/payload.bin", output = dir + "/output";
    QVERIFY(put(source, nativePayloadBytes(&boot, &vendor)));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    auto preparation = window.findChild<OugaPreparation *>();
    QSignalSpy ready(preparation, &OugaPreparation::prepared);
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    ready.clear();
    bool stopScheduled = false, stopIssued = false;
    auto stopInspection = [&] {
      QVERIFY(window.isBusy());
      QVERIFY(!preparation->busy());
      window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      QVERIFY(window.isBusy()); // keep the worker's owner alive until completion
      stopIssued = true;
    };
    if (manifestStage) {
      auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
      connect(log, &QPlainTextEdit::textChanged, &window, [&, log] {
        if (!stopScheduled && log->toPlainText().contains("输出目录:")) {
          stopScheduled = true;
          // This runs after runPayload has launched manifest inspection but
          // before its completion callback. Preserve coverage of that stage.
          QTimer::singleShot(0, &window, stopInspection);
        }
      });
    }
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QVERIFY(window.isBusy());
    QVERIFY(!preparation->busy());
    if (!manifestStage)
      stopInspection();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    QVERIFY(stopIssued);
    QCOMPARE(ready.count(), 0);
    QVERIFY(!QFileInfo::exists(output + "/images/boot.img"));
    QVERIFY(!QFileInfo::exists(output + "/images/vendor.img"));
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }
  void widgetPayloadPartitionLog() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto preparation = window.findChild<OugaPreparation *>();
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    QVERIFY(preparation && log);
    preparation->payloadPartitionStarted("boot");
    preparation->payloadPartitionStarted("vendor");
    preparation->payloadPartitionStarted("boot"); // repeated terminal frames
    preparation->payloadPartitionFinished("boot", true);
    preparation->payloadPartitionStarted("system");
    preparation->payloadPartitionFinished("system", true);
    preparation->payloadPartitionFinished("vendor", false);
    const QString text = log->toPlainText();
    QCOMPARE(text.count("[提取] boot.img... OK"), 1);
    QCOMPARE(text.count("[提取] vendor.img... 失败"), 1);
    QCOMPARE(text.count("[提取] system.img... OK"), 1);
    QVERIFY(!text.contains("vendor.img... OK"));
    QVERIFY(!text.contains("OK OK"));
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetDropReferenceImage_data() {
    QTest::addColumn<QString>("extension");
    QTest::addColumn<bool>("afterSales");
    QTest::newRow("full-raw") << "raw" << false;
    QTest::newRow("full-iso") << "ISO" << false;
    QTest::newRow("after-sales-iso") << "iso" << true;
    QTest::newRow("full-sparse") << "SPARSE" << false;
    QTest::newRow("after-sales-raw") << "RAW" << true;
    QTest::newRow("after-sales-sparse") << "sparse" << true;
  }
  void widgetDropReferenceImage() {
    QFETCH(QString, extension);
    QFETCH(bool, afterSales);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(afterSales);
    const QString source = dir + "/boot." + extension;
    QVERIFY(put(source, extension.compare("sparse", Qt::CaseInsensitive) == 0
                            ? ::sparse() : QByteArray(512, 'b')));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(source)});
    QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                         Qt::NoModifier);
    QApplication::sendEvent(&window, &drag);
    QCOMPARE(drag.isAccepted(), afterSales);
    QDropEvent drop(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                    Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY(!drop.isAccepted());
    QTRY_VERIFY(!window.isBusy());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QCOMPARE(table->rowCount(), 0);
    QVERIFY(runner.trace.isEmpty());
  }
  void widgetDropOnlyPrepares() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    const QString source = dir + "/payload.bin";
    QVERIFY(put(source, payloadBytes()));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(source)});
    QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                         Qt::NoModifier);
    QApplication::sendEvent(&window, &drag);
    QVERIFY(!drag.isAccepted());
    QDropEvent drop(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                    Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY(!drop.isAccepted());
    QVERIFY(window.findChild<QLineEdit *>("PayloadFilePathTextBox")->text().isEmpty());
    QVERIFY(!window.isBusy());
    QVERIFY(runner.trace.isEmpty());
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")
                 ->rowCount(),
             0);
  }
  void referenceProcessorGate_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<int>("mode");
    for (int platform : {1, 2}) {
      for (const QString scenario : {"matched", "mismatch", "mixed", "unchecked-match", "unchecked-mismatch",
                                     "missing-continue", "missing-cancel", "missing-stop", "removed-feature"})
        QTest::newRow(qPrintable(QString("p%1-%2").arg(platform).arg(scenario)))
            << platform << scenario << int(FlashMode::Normal);
      for (FlashMode mode : {FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
        QTest::newRow(qPrintable(QString("p%1-mode%2-mixed").arg(platform).arg(int(mode))))
            << platform << QString("mixed") << int(mode);
    }
  }
  void referenceEarlyAuxiliaryCheck_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("singleMissing");
    for (FlashMode mode : {FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
      for (bool single : {false, true})
        QTest::newRow(qPrintable(QString::number(int(mode)) + (single ? "-single" : "-both")))
            << int(mode) << single;
  }
  void referenceEarlyAuxiliaryCheck() {
    QFETCH(int, mode); QFETCH(bool, singleMissing);
    AuxiliaryFixture auxiliary;
    QVERIFY(auxiliary.install({"my_company", "my_preload"}));
    const QString tmp = QCoreApplication::applicationDirPath() + "/tmp/";
    QVERIFY(QFile::remove(tmp + "my_preload.img"));
    if (!singleMissing) QVERIFY(QFile::remove(tmp + "my_company.img"));
    FakeRunner runner;
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    const FlashMode fm = FlashMode(mode);
    window.findChild<QCheckBox *>(fm == FlashMode::BothSlots ? "FlashABCheckBox"
        : fm == FlashMode::Force ? "FixSuperCheckBox" : "PureFBDCheckBox")->setChecked(true);
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        QCOMPARE(dialog->objectName(), QString("OugaTargetSlotDialog"));
        QVERIFY(runner.trace.isEmpty());
        dialog->accept();
      }
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_VERIFY(!window.isBusy());
    answer.stop();
    QVERIFY(runner.trace.isEmpty());
    const QString expected = (fm == FlashMode::BothSlots ? QString("AB通刷")
        : fm == FlashMode::Force ? QString("强力线刷") : QString("仅FBD线刷")) +
        "必须额外刷写 " + (singleMissing ? QString() : QString("tmp\\my_company.img、")) +
        "tmp\\my_preload.img，文件缺失，已终止任务.";
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    QVERIFY2(log->toPlainText().contains(expected), qPrintable(log->toPlainText()));
    const auto block = log->document()->find(expected).block();
    QTextCursor color(block);
    color.setPosition(block.position() + block.text().indexOf("tmp\\"));
    color.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
    QCOMPARE(color.charFormat().foreground().color(), QColor("#FF0000"));
    QCOMPARE(log->toPlainText().count("刷写任务总结："), 1);
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceFlashProgressReset_data() {
    QTest::addColumn<bool>("restart");
    QTest::newRow("delayed-reset") << false;
    QTest::newRow("stale-reset-new-task") << true;
  }
  void referenceFlashProgressReset() {
    QFETCH(bool, restart);
    FakeRunner runner; runner.multipleDevices = false;
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    const QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    configure(*window.findChild<OugaFlashService *>());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    runner.unlockedOutput = [&] {
      progress->setValue(42); progress->setProperty("rate", "test-terminal");
      return QString("unlocked: no");
    };
    auto start = window.findChild<QPushButton *>("StartFlashButton");
    start->click();
    QTRY_VERIFY(!window.isBusy());
    QVERIFY(start->isEnabled());
    QCOMPARE(progress->value(), 42);
    QCOMPARE(progress->property("rate").toString(), QString("test-terminal"));
    if (restart) {
      runner.unlockedOutput = {}; runner.holdFlash = true;
      start->click();
      QTRY_VERIFY(runner.active && runner.trace.last().startsWith("flash "));
      progress->setValue(17); progress->setProperty("rate", "new-task");
    }
    QTest::qWait(3200);
    QCOMPARE(progress->value(), restart ? 17 : 0);
    QCOMPARE(progress->property("rate").toString(), restart ? QString("new-task") : QString("0MB/s"));
    if (restart) {
      window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      runner.complete(0, true, "OKAY\nFinished.");
      QTRY_VERIFY(!window.isBusy());
    }
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceFlashProgressUsesTransferBytes() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto service = window.findChild<OugaFlashService *>();
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QVERIFY(service && progress);

    emit service->transferProgress(800, 1000);
    QCOMPARE(progress->value(), 80);
    progress->setProperty("rate", "12.5MB/s");
    emit service->progress(1, 4, "写入下一个分区");
    QCOMPARE(progress->value(), 80);
    QCOMPARE(progress->property("rate").toString(), QString("12.5MB/s"));
    QCOMPARE(progress->toolTip(), QString("写入下一个分区"));
    emit service->transferProgress(850, 1000);
    QCOMPARE(progress->value(), 85);
    emit service->transferProgress(840, 1000);
    QCOMPARE(progress->value(), 85);
    emit service->transferProgress(1000, 1000);
    QCOMPARE(progress->value(), 99);
    emit service->progress(4, 4, "清除数据");
    QCOMPARE(progress->value(), 99);
    emit service->progress(4, 4, "所有任务执行成功！");
    QCOMPARE(progress->value(), 100);
    QCOMPARE(progress->property("rate").toString(), QString("已完成"));

    emit service->resetProgress();
    QCOMPARE(progress->value(), 0);
    QCOMPARE(progress->property("rate").toString(), QString("0MB/s"));
    QVERIFY(progress->toolTip().isEmpty());
    emit service->transferProgress(100, 1000);
    QCOMPARE(progress->value(), 10);
  }
  void referenceRepairWidgetLogs_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<QString>("scenario");
    for (int platform : {1, 2})
      for (const QString scenario : {"success", "all-failed", "no-critical", "no-directory"})
        QTest::newRow(qPrintable(QString::number(platform) + '-' + scenario)) << platform << scenario;
  }
  void referenceRepairWidgetLogs() {
    QFETCH(int, platform); QFETCH(QString, scenario);
    FakeRunner runner; runner.multipleDevices = false;
    runner.device = fixtureDevice(Platform(platform), "a", false);
    if (scenario == "all-failed") runner.failAt = "flash ";
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    if (platform == int(Platform::MediaTek)) QVERIFY(put(dir + "/lk.img", QByteArray(512, 'l')));
    const QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    configure(*window.findChild<OugaFlashService *>());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    if (scenario != "no-directory") {
      folder->setText(dir);
      QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
      QTRY_VERIFY(!window.isBusy());
    }
    if (scenario == "no-critical") {
      QVERIFY(QFile::remove(dir + "/boot.img"));
      if (platform == int(Platform::MediaTek)) QVERIFY(QFile::remove(dir + "/lk.img"));
    }
    auto service = window.findChild<OugaFlashService *>();
    bool resetBeforeReboot = false;
    connect(service, &OugaFlashService::stepStarted, &window, [&](const QString &title) {
      if (title != "重启设备到FastbootD") return;
      auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
      resetBeforeReboot = progress->value() == 0 && progress->property("rate").toString() == "0MB/s";
    });
    window.findChild<QPushButton *>("FixFastbootDButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 5000);
    const QString text = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY(text.contains("开始修复FastbootD..."));
    QVERIFY(text.contains("等待Fastboot设备...OK"));
    QVERIFY(text.contains("等待设备稳定...OK"));
    QVERIFY(!text.contains("等待设备连接稳定..."));
    QVERIFY(!runner.trace.contains("getvar unlocked"));
    QVERIFY(!runner.trace.contains("getvar current-slot"));
    QVERIFY(!runner.trace.contains("getvar all"));
    QCOMPARE(runner.trace.contains("reboot fastboot"), scenario == "success");
    if (scenario == "success") {
      QVERIFY(resetBeforeReboot);
      QVERIFY(text.contains("找到 " + QString::number(platform == int(Platform::MediaTek) ? 2 : 1) + " 个关键分区..."));
      QVERIFY(text.indexOf("boot_b.img") < text.indexOf("警告: 未找到 dtbo 镜像文件，跳过"));
      QVERIFY(text.contains("重启设备到FastbootD ...OK"));
    } else if (scenario == "no-directory") {
      QVERIFY(text.contains("错误: 请先选择解包好的镜像文件夹..."));
      QVERIFY(!std::any_of(runner.trace.cbegin(), runner.trace.cend(), [](const QString &cmd) { return cmd.startsWith("flash "); }));
    } else {
      QVERIFY(text.contains("错误: 没有任何分区刷入成功，修复失败"));
      if (scenario == "no-critical") QVERIFY(text.contains("找到 0 个关键分区..."));
    }
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QCOMPARE(progress->value(), 0);
    QCOMPARE(progress->property("rate").toString(), QString("0MB/s"));
    QVERIFY(!DeviceOperationLease::owner());
  }
  void referenceProcessorGate() {
    QFETCH(int, platform); QFETCH(QString, scenario); QFETCH(int, mode);
    AuxiliaryFixture auxiliary;
    QVERIFY(auxiliary.install({"my_company", "my_preload"}));
    const Platform pf = Platform(platform);
    FakeRunner runner;
    runner.device = fixtureDevice(pf);
    runner.multipleDevices = false;
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    const QString feature = pf == Platform::MediaTek ? "lk" : "xbl";
    const QString other = pf == Platform::MediaTek ? "xbl" : "lk";
    if (scenario == "matched" || scenario == "unchecked-match" || scenario == "removed-feature" || scenario == "mixed")
      QVERIFY(put(dir + "/" + feature + "_b.img", QByteArray(512, 'f')));
    if (scenario == "mismatch" || scenario == "unchecked-mismatch" || scenario == "mixed")
      QVERIFY(put(dir + "/" + other + ".img", QByteArray(512, 'o')));
    const QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    configure(*window.findChild<OugaFlashService *>());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    if (scenario.startsWith("unchecked"))
      for (int row = 0; row < table->rowCount(); ++row)
        if (table->item(row, 1)->text() != "boot") table->item(row, 0)->setCheckState(Qt::Unchecked);
    if (scenario == "removed-feature") QVERIFY(QFile::remove(dir + "/" + feature + "_b.img"));
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    if (FlashMode(mode) == FlashMode::BothSlots) window.findChild<QCheckBox *>("FlashABCheckBox")->setChecked(true);
    if (FlashMode(mode) == FlashMode::Force) window.findChild<QCheckBox *>("FixSuperCheckBox")->setChecked(true);
    if (FlashMode(mode) == FlashMode::OnlyFastbootd) window.findChild<QCheckBox *>("PureFBDCheckBox")->setChecked(true);
    int prompts = 0;
    QStringList unexpected;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      if (dialog->objectName() == "OugaTargetSlotDialog") {
        QVERIFY(runner.trace.isEmpty());
        QVERIFY(dialog->findChild<QRadioButton *>("OugaTargetSlotA")->isChecked());
        dialog->accept();
        return;
      }
      if (dialog->objectName() != "OugaIncompletePackageDialog") {
        unexpected << dialog->windowTitle(); dialog->reject(); return;
      }
      ++prompts;
      QVERIFY(dialog->findChild<QPushButton *>("OugaIncompletePackageContinue"));
      QVERIFY(dialog->findChild<QPushButton *>("OugaIncompletePackageCancel"));
      if (scenario == "missing-cancel" && pf == Platform::Qualcomm)
        QVERIFY(dialog->grab().save(dir + "/incomplete-package.png"));
      if (scenario == "missing-stop") window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      if (scenario == "missing-cancel" || scenario == "removed-feature") dialog->reject();
      else dialog->accept();
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 8000);
    answer.stop();
    const bool missing = scenario.startsWith("missing") || scenario == "removed-feature";
    QCOMPARE(prompts, missing ? 1 : 0);
    QVERIFY2(unexpected.isEmpty(), qPrintable(unexpected.join(';')));
    const bool writes = scenario == "matched" || scenario == "unchecked-match" || scenario == "missing-continue";
    QCOMPARE(std::any_of(runner.trace.cbegin(), runner.trace.cend(), [](const QString &command) {
      return command.startsWith("flash ");
    }), writes);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY(log.contains("校验刷写文件处理器类型 ..."));
    if (scenario == "mixed") QVERIFY(log.contains("同时包含联发科特征文件lk和高通骁龙特征文件xbl"));
    if (scenario == "mismatch" || scenario == "unchecked-mismatch") QVERIFY(log.contains("刷写文件与设备处理器不匹配"));
    if (scenario == "missing-continue") QVERIFY(log.contains("用户已确认继续刷入，将继续使用设备分区表检测到的处理器类型."));
    if (!writes) QVERIFY(!runner.trace.contains("erase frp"));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void referenceSourcePreflight_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"empty", "unselected", "missing", "payload"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }
  void referenceSourcePreflight() {
    QFETCH(QString, scenario);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    if (scenario != "empty") {
      const QString path = dir + (scenario == "payload" ? "/payload.bin" : "/boot.img");
      QVERIFY(put(path, QByteArray(512, 'b')));
      auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
      folder->setText(dir);
      QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
      QTRY_VERIFY(!window.isBusy());
      if (scenario == "missing") QVERIFY(QFile::remove(path));
      if (scenario == "unselected") {
        auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
        for (int row = 0; row < table->rowCount(); ++row) table->item(row, 0)->setCheckState(Qt::Unchecked);
      }
    }
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(!window.isBusy());
    QVERIFY(runner.trace.isEmpty());
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    const QString expected = scenario == "empty" ? "分区表为空，请先选择解包完成的镜像文件夹后再开始线刷."
        : scenario == "unselected" ? "分区表中没有已勾选的镜像文件，请先勾选需要刷写的分区."
        : scenario == "payload" ? "检测到未解包的Payload.bin或全量包Zip文件，请先解包Payload并加载镜像分区后再开始线刷."
        : "分区表中没有已勾选且文件有效的镜像，请重新选择解包完成的镜像文件夹.";
    QVERIFY2(log.contains(expected), qPrintable(log));
  }
  void widgetStartWorkflow_data() {
    QTest::addColumn<int>("outcome");

    QTest::newRow("success") << 1;
    QTest::newRow("zero-exit-FAILED") << 2;
    QTest::newRow("nonzero") << 3;
  }
  void referenceWidgetDeviceWait_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"preferred", "multiple-wait", "late-single"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }
  void referenceFullSessionLifecycle_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("monitoring");
    for (const QString scenario : {"success", "locked", "unknown-unlock", "unknown-slot", "table-failure",
                                   "processor-mismatch", "incomplete-cancel", "wait-stop", "write-stop",
                                   "ab-cancel", "write-failure", "save-failure", "repeat"})
      for (bool monitoring : {false, true})
        QTest::newRow(qPrintable(scenario + (monitoring ? "-monitor-on" : "-monitor-off"))) << scenario << monitoring;
  }
  void referenceFullSessionLifecycle() {
    QFETCH(QString, scenario); QFETCH(bool, monitoring);
    FakeRunner runner;
    runner.multipleDevices = scenario == "wait-stop";
    runner.holdFlash = scenario == "write-stop";
    if (scenario == "locked" || scenario == "repeat") runner.device.unlocked = false;
    if (scenario == "unknown-unlock") runner.unlockedOutput = [] { return QString("USB Error"); };
    if (scenario == "unknown-slot") runner.device.slot.clear();
    if (scenario == "table-failure") runner.allOutput = [] { return QString("FAILED status read failed PREP-NATIVE"); };
    if (scenario == "write-failure") runner.failAt = "flash boot_a";
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    if (scenario != "incomplete-cancel")
      QVERIFY(put(dir + (scenario == "processor-mismatch" ? "/lk.img" : "/xbl.img"), QByteArray(512, 'f')));
    const QString tool = dir + "/fake-fastboot.exe";
    QVERIFY(put(tool, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", tool);
    const QString logDirectory = dir + "/logs";
    if (scenario == "save-failure") QVERIFY(put(logDirectory, "Block the log directory"));
    OugaFlashWindow window(nullptr, &runner, logDirectory, {}, [monitoring] { return monitoring; });
    window.show();
    auto service = window.findChild<OugaFlashService *>(); configure(*service);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("FlashABCheckBox")->setChecked(scenario == "ab-cancel");
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    int saved = 0, rejected = 0;
    bool continuousLease = true, continuousFastbootLease = true, stopIssued = false;
    bool overlayClosedBeforeSummary = true;
    connect(service, &OugaFlashService::finished, &window, [&] {
      if (window.isBusy() && DeviceOperationLease::owner() != service) continuousLease = false;
      if (window.isBusy() && DeviceOperationLease::activeKind() != DeviceOperationLease::OperationKind::Fastboot)
        continuousFastbootLease = false;
    });
    connect(service, &OugaFlashService::log, &window, [&](const QString &line) {
      if (line.startsWith("刷机日志已自动保存在:")) ++saved;
      if (line.startsWith("线刷流程结束："))
        overlayClosedBeforeSummary &= !window.findChild<QWidget *>("OugaFlashOverlay")->isVisible();
    });
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        continuousFastbootLease &= DeviceOperationLease::activeKind() == DeviceOperationLease::OperationKind::Fastboot;
        if (scenario == "ab-cancel") {
          QCOMPARE(dialog->objectName(), QString("OugaTargetSlotDialog"));
          QVERIFY(runner.trace.isEmpty());
          if (monitoring) QVERIFY(dialog->grab().save(dir + "/ab-slot-dialog.png"));
        }
        ++rejected; dialog->reject();
      }
      if (scenario == "wait-stop" && runner.deviceLists > 0 && !stopIssued) {
        stopIssued = true;
        window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      }
      if (scenario == "write-stop" && runner.active && runner.trace.last().startsWith("flash ") && !stopIssued) {
        QVERIFY(window.findChild<QWidget *>("OugaFlashOverlay")->isVisible());
        if (monitoring) QVERIFY(window.grab().save(dir + "/full-session-progress.png"));
        stopIssued = true;
        window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
        runner.complete(0, true, "OKAY\nFinished.");
      }
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 6000);
    answer.stop();
    QVERIFY(continuousLease);
    QVERIFY(continuousFastbootLease);
    QVERIFY(overlayClosedBeforeSummary);
    QCOMPARE(saved, scenario == "save-failure" ? 0 : 1);
    const QString text = log->toPlainText();
    const bool stopped = scenario.endsWith("-stop");
    const bool writes = scenario == "success" || scenario == "save-failure" || scenario == "write-failure" || scenario == "write-stop";
    QCOMPARE(std::any_of(runner.trace.cbegin(), runner.trace.cend(), [](const QString &command) {
      return command.startsWith("flash ");
    }), writes);
    QCOMPARE(text.count("刷写任务总结："), 1);
    QCOMPARE(text.count("委托主页停止异步设备检测 ...OK"), 1);
    QCOMPARE(text.count("委托主页开始异步设备检测 ...OK"), int(monitoring));
    QCOMPARE(rejected, scenario == "ab-cancel" || scenario == "incomplete-cancel" ? 1 : 0);
    if (stopped) QCOMPARE(text.count("线刷流程结束：任务已按用户请求停止."), 1);
    else if (scenario == "ab-cancel") QCOMPARE(text.count("线刷流程结束：任务已取消."), 1);
    else if (!writes) QVERIFY(!text.contains("线刷流程结束："));
    QVERIFY(!text.contains("已停止/失败："));
    QVERIFY(!window.findChild<QWidget *>("OugaFlashOverlay")->isVisible());
    if (scenario == "success" || scenario == "write-failure") {
      auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
      QCOMPARE(progress->value(), 0);
      QCOMPARE(progress->property("rate").toString(), QString("0MB/s"));
    }
    if (scenario == "success" && monitoring) QVERIFY(window.grab().save(dir + "/full-session-complete.png"));
    if (!writes) QVERIFY(text.contains("刷写任务总结：成功 0 个，失败 0 个."));
    if (scenario == "save-failure") QVERIFY(text.contains("生成日志文件失败:"));
    else {
      const auto files = QDir(logDirectory).entryList({"*.txt"}, QDir::Files);
      QCOMPARE(files.size(), 1);
      const QString content = QString::fromUtf8(read(logDirectory + "/" + files.first()));
      QCOMPARE(content.count("刷写任务总结："), 1);
      QCOMPARE(content.count("委托主页停止异步设备检测 ...OK"), 1);
      QCOMPARE(content.count("委托主页开始异步设备检测 ...OK"), int(monitoring));
      QVERIFY(!content.contains("刷机日志已自动保存在:"));
      if (monitoring) QVERIFY(content.indexOf("刷写任务总结：") < content.indexOf("委托主页开始异步设备检测"));
      if (scenario != "ab-cancel" && !stopped && !writes) QVERIFY(!content.contains("[FLASH BEGIN]"));
      QCOMPARE(content.contains("[FASTBOOT CMD] devices"), scenario != "ab-cancel");
      if (scenario == "table-failure") QVERIFY(content.contains("[FASTBOOT OUTPUT] FAILED status read failed PREP-NATIVE"));
      const int hashMarker = content.indexOf("\r\n=== 日志完整性信息 ===");
      QVERIFY(hashMarker > 0);
      const QByteArray hash = QCryptographicHash::hash(content.left(hashMarker).toUtf8(), QCryptographicHash::Sha256).toHex().toUpper();
      QVERIFY(content.endsWith("SHA-256: " + QString::fromLatin1(hash) + "\r\n"));
      if (scenario == "repeat") {
        runner.device.unlocked = true;
        runner.trace.clear();
        QVERIFY(QFile::remove(logDirectory + "/" + files.first()));
        window.findChild<QPushButton *>("StartFlashButton")->click();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 6000);
        QCOMPARE(saved, 2);
        const auto second = QDir(logDirectory).entryList({"*.txt"}, QDir::Files);
        QCOMPARE(second.size(), 1);
        const QString repeated = QString::fromUtf8(read(logDirectory + "/" + second.first()));
        const QString native = repeated.mid(repeated.indexOf("=== 完整Fastboot输出 ==="));
        QCOMPARE(native.count("[FASTBOOT CMD] devices"), runner.trace.count("devices"));
        QVERIFY(native.contains("[FLASH BEGIN] boot_a"));
      }
    }
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void referenceWidgetDeviceWait() {
    QFETCH(QString, scenario);
    FakeRunner runner;
    runner.multipleDevices = true;
    runner.deviceList = [&](int count) {
      return QString("TEST-SERIAL\tfastboot\n") +
          (scenario == "late-single" && count >= 4 ? QString() : QString("SECOND\tfastboot\n"));
    };
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    const QString tool = dir + "/fake-fastboot.exe";
    QVERIFY(put(tool, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", tool);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs", [scenario] {
      return scenario == "preferred" ? QString("TEST-SERIAL") : QString();
    });
    window.show();
    auto service = window.findChild<OugaFlashService *>();
    configure(*service);
    if (scenario == "multiple-wait") {
      OugaFlashService::Timing timing;
      timing.pollMs = 50; timing.modeTimeoutMs = 2400; timing.stableWindowMs = 1000;
      timing.waitScale = 0; service->setTiming(timing);
    }
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    int dialogs = 0;
    QTimer rejectDialogs;
    connect(&rejectDialogs, &QTimer::timeout, &window, [&] {
      if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        ++dialogs; dialog->reject();
      }
    });
    rejectDialogs.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    if (scenario == "multiple-wait") {
      QTRY_VERIFY_WITH_TIMEOUT(log->toPlainText().contains("等待Fastboot设备连接...2s"), 1700);
      QVERIFY(window.isBusy());
      QCOMPARE(log->toPlainText().count("等待Fastboot设备连接..."), 1);
      QVERIFY(window.grab().save(dir + "/device-wait.png"));
      window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
    }
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 5000);
    rejectDialogs.stop();
    QCOMPARE(dialogs, 0);
    const QString text = log->toPlainText();
    QCOMPARE(text.count("等待Fastboot设备连接..."), 1);
    QVERIFY(text.contains("等待Fastboot设备连接..." + (scenario == "multiple-wait" ? QString("已停止.")
        : QString("[TEST-SERIAL]"))));
    QCOMPARE(std::any_of(runner.trace.cbegin(), runner.trace.cend(), [](const QString &command) {
      return command.startsWith("flash ");
    }), scenario != "multiple-wait");
    for (const QString &command : runner.boundTrace)
      QVERIFY(command == "devices" || command.startsWith("-s TEST-SERIAL "));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void manualWaitResumeDialog() {
    FakeRunner runner;
    runner.multipleDevices = false;
    bool visible = false;
    runner.deviceList = [&](int) {
      return visible ? runner.device.serial + "\tfastboot\n" : QString();
    };
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    const QString tool = dir + "/fake-fastboot.exe";
    QVERIFY(put(tool, "Injected runner only"));
    QSettings().setValue("Ouga/fastboot", tool);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    auto service = window.findChild<OugaFlashService *>();
    QVERIFY(service);
    configure(*service);
    OugaFlashService::Timing timing;
    timing.pollMs = 20;
    timing.modeTimeoutMs = 300;
    timing.stableWindowMs = 1000;
    timing.waitScale = 0;
    timing.readTimeoutMs = 30;
    service->setTiming(timing);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    QVERIFY(folder);
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    int prompts = 0;
    bool busyDuringPrompt = true, leaseDuringPrompt = true;
    bool screenshotSaved = false, continueMissing = false;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog || dialog->objectName() != "OugaWaitTimeoutDialog" ||
          dialog->property("handled").toBool())
        return;
      dialog->setProperty("handled", true);
      ++prompts;
      busyDuringPrompt &= window.isBusy();
      leaseDuringPrompt &= DeviceOperationLease::owner() == service &&
          DeviceOperationLease::activeKind() == DeviceOperationLease::OperationKind::Fastboot;
      if (prompts == 1) {
        screenshotSaved = dialog->grab().save(dir + "/wait-timeout-dialog.png");
        dialog->reject();
        return;
      }
      visible = true;
      if (auto button = dialog->findChild<QPushButton *>("OugaWaitTimeoutContinue"))
        button->click();
      else {
        continueMissing = true;
        dialog->reject();
      }
    });
    answer.start(10);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(prompts, 2, 8000);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 10000);
    answer.stop();
    QVERIFY(busyDuringPrompt);
    QVERIFY(leaseDuringPrompt);
    QVERIFY(screenshotSaved);
    QVERIFY(!continueMissing);
    QVERIFY(visible);
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    const QString text = log->toPlainText();
    QVERIFY(text.contains("等待超时，任务已暂停"));
    QVERIFY(text.contains("用户选择继续等待设备连接"));
    QCOMPARE(text.count("等待Fastboot设备连接..."), 3);
    QVERIFY(std::any_of(runner.trace.cbegin(), runner.trace.cend(),
                        [](const QString &command) { return command.startsWith("flash "); }));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void widgetStartWorkflow() {
    QFETCH(int, outcome);
    FakeRunner runner;
    runner.multipleDevices = false;
    if (outcome >= 2) {
      runner.failAt = "flash boot_a";
      runner.failCode = outcome == 2 ? 0 : 1;
      runner.failOutput =
          outcome == 2 ? "FAILED (remote: denied)" : "command exited";
    }
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "TEST: executed only by injected FakeRunner"));
    QSettings().setValue("Ouga/fastboot", fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    auto service = window.findChild<OugaFlashService *>();
    configure(*service);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    bool confirmed = false, wasDisabled = false, hasSerial = false;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog || dialog->objectName() != "OugaFlashConfirmDialog")
        return;
      confirmed = true;
      auto box = dialog->findChild<QDialogButtonBox *>();
      wasDisabled = !box->button(QDialogButtonBox::Ok)->isEnabled();
      hasSerial = dialog->findChild<QPlainTextEdit *>("OugaConfirmedPlan")
                      ->toPlainText()
                      .contains(runner.device.serial);
      if (!outcome)
        box->button(QDialogButtonBox::Cancel)->click();
      else {
        dialog->findChild<QCheckBox *>("OugaConfirmAgreement")
            ->setChecked(true);
        box->button(QDialogButtonBox::Ok)->click();
      }
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(window.isBusy());
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 8000);
    answer.stop();
    QVERIFY(!confirmed);
    Q_UNUSED(wasDisabled);
    Q_UNUSED(hasSerial);
    QVERIFY(runner.trace.contains("devices"));
    QVERIFY(runner.trace.contains("getvar all"));
    const bool written =
        std::any_of(runner.trace.cbegin(), runner.trace.cend(),
                    [](const QString &s) { return s.startsWith("flash "); });
    QCOMPARE(written, outcome != 0);
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QCOMPARE(progress->value(), 0);
    QCOMPARE(progress->property("rate").toString(), QString("0MB/s"));
    QCOMPARE(runner.trace.count("erase frp"), 1);
    for (const QString &command : runner.trace)
      QVERIFY((!command.startsWith("erase ") || command == "erase frp") &&
              command != "-w" && command != "reboot");
    if (outcome >= 2) {
      QCOMPARE(std::count_if(
                   runner.trace.cbegin(), runner.trace.cend(),
                   [](const QString &s) { return s.startsWith("flash "); }),
               2);
    }
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void widgetStopDuringPrompt_data() {
    QTest::addColumn<QString>("stage");
    for (const auto &stage :
         {"tool", "device"})
      QTest::newRow(stage) << QString::fromLatin1(stage);
  }
  void widgetStopDuringPrompt() {
    QFETCH(QString, stage);
    FakeRunner runner;
    runner.multipleDevices = stage == "device";
    runner.device.userspace = stage != "mode";
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    if (stage != "platform")
      QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    if (stage == "slot") {
      QVERIFY(put(dir + "/my_company.img", QByteArray(512, 'c')));
      QVERIFY(put(dir + "/my_preload.img", QByteArray(512, 'p')));
    }
    QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "TEST: injected runner only"));
    QSettings().setValue("Ouga/fastboot",
                         stage == "tool" ? dir + "/missing.exe" : fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    configure(*window.findChild<OugaFlashService *>());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")
        ->setChecked(stage == "format");
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("FlashABCheckBox")
        ->setChecked(stage == "additional" || stage == "slot");
    const QMap<QString, QString> titles = {
        {"tool", "选择 fastboot.exe"},
        {"device", "选择线刷设备"},
        {"mode", "准备线刷模式"},
        {"additional",
         "选择与设备及ROM匹配的my_company.img（不使用内置替代镜像）"},
        {"platform", "核对刷机包平台"},
        {"slot", "选择最终启动槽"},
        {"format", "缺少格式化依赖"}};
    bool stoppedInPrompt = false;
    QStringList unexpected;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      if (stage == "device" && runner.deviceLists > 0 && !stoppedInPrompt) {
        stoppedInPrompt = true;
        window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      }
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      if (stoppedInPrompt || dialog->windowTitle() != titles.value(stage)) {
        unexpected << dialog->windowTitle();
        dialog->reject();
        return;
      }
      stoppedInPrompt = true;
      window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      // Accept after requesting stop: this must not resume the old workflow.
      if (auto message = qobject_cast<QMessageBox *>(dialog))
        message->button(QMessageBox::Yes)->click();
      else
        dialog->done(QDialog::Accepted);
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 8000);
    answer.stop();
    QVERIFY(stoppedInPrompt);
    QVERIFY2(unexpected.isEmpty(), qPrintable(unexpected.join(';')));
    for (const auto &command : runner.trace)
      QVERIFY2(command == "devices" || command.startsWith("getvar "),
               qPrintable(command));
    if (stage == "tool")
      QVERIFY(runner.trace.isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }
  void widgetStopAndCloseBoundary() {
    FakeRunner runner;
    runner.multipleDevices = false;
    runner.holdFlash = true;
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(dir + "/xbl.img", QByteArray(512, 'x')));
    QString fake = dir + "/fake-fastboot.exe";
    QVERIFY(put(fake, "TEST: FakeRunner only"));
    QSettings().setValue("Ouga/fastboot", fake);
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    configure(*window.findChild<OugaFlashService *>());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QCheckBox *>("ClearDataCheckBox")->setChecked(false);
    window.findChild<QCheckBox *>("AutoRebootOugaCheckBox")->setChecked(false);
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
      auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog || dialog->objectName() != "OugaFlashConfirmDialog")
        return;
      dialog->findChild<QCheckBox *>("OugaConfirmAgreement")->setChecked(true);
      dialog->findChild<QPushButton *>("OugaConfirmWriteButton")->click();
    });
    answer.start(5);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        runner.active && runner.trace.last().startsWith("flash "), 8000);
    answer.stop();
    QVERIFY(!window.close());
    window.showMinimized();
    const int count = runner.trace.size();
    window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
    const QString requested = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QCOMPARE(requested.count("已请求停止，将在 boot_a 刷入完成后终止后续分区任务"), 1);
    QVERIFY(window.isBusy());
    QVERIFY(runner.active);
    QCOMPARE(runner.trace.size(), count);
    runner.complete(0, true, "OKAY\nFinished");
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(runner.trace.size(), count);
    QVERIFY(window.findChild<QProgressBar *>("FlashProgressBar")->value() <
            100);
    QVERIFY(!DeviceOperationLease::owner());
    window.showNormal();
    QVERIFY(window.close());
  }
  void widgetExistingOperationBlocksStart() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    QVERIFY(put(dir + "/boot.img", QByteArray(512, 'b')));
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QObject other;
    QVERIFY(DeviceOperationLease::acquire(&other));
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(!window.isBusy());
    QVERIFY(runner.trace.isEmpty());
    QCOMPARE(DeviceOperationLease::owner(), &other);
    DeviceOperationLease::release(&other);
  }
  void archivePayloadOnly_data() {
    QTest::addColumn<bool>("scanImages");
    QTest::newRow("defer-image-scan-for-payload") << false;
    QTest::newRow("empty-sale-image-table") << true;
  }
  void archivePayloadOnly() {
    QFETCH(bool, scanImages);
    QVERIFY(QDir().mkpath(dir + "/input"));
    QString source = dir + "/input/only-payload.mock-archive";
    QVERIFY(put(source, "test helper input"));
    OugaPreparation prep;
    QSignalSpy extracted(&prep, &OugaPreparation::archiveExtracted);
    QSignalSpy prepared(&prep, &OugaPreparation::prepared);
    QSignalSpy done(&prep, &OugaPreparation::finished);
    prep.extractArchive(QCoreApplication::applicationFilePath(), source,
                        dir + "/output", scanImages);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(extracted.count(), 1);
    QCOMPARE(prepared.count(), scanImages ? 1 : 0);
    if (scanImages) QVERIFY(qvariant_cast<QVector<Partition>>(prepared[0][0]).isEmpty());
    QVERIFY(QFileInfo::exists(dir + "/output/payload.bin"));
    if (!scanImages)
      QCOMPARE(extracted[0][0].toString(), dir + "/output");
  }
  void archiveProgress_data() {
    QTest::addColumn<QString>("outcome");
    QTest::addColumn<bool>("scanImages");
    QTest::addColumn<bool>("success");
    QTest::newRow("fragmented-cr-backspace-two-streams")
        << "success" << false << true;
    QTest::newRow("zero-exit-with-failed-output")
        << "failed-marker" << false << false;
    QTest::newRow("nonzero-exit") << "nonzero" << false << false;
    QTest::newRow("empty-image-table-after-tool-100")
        << "scan-failure" << true << true;
    QTest::newRow("cancel-midway") << "cancel" << false << false;
    QTest::newRow("cancel-before-process-start")
        << "cancel-start" << false << false;
    QTest::newRow("failed-to-start") << "start-failure" << false << false;
    QTest::newRow("no-progress-output") << "silent" << false << true;
    QTest::newRow("listing-fails") << "list-failure" << false << false;
  }
  void archiveProgress() {
    QFETCH(QString, outcome);
    QFETCH(bool, scanImages);
    QFETCH(bool, success);
    const QString source = dir + "/input/progress.mock-archive";
    const QString output = dir + "/output";
    QVERIFY(QDir().mkpath(dir + "/input"));
    QVERIFY(put(source, "archive-progress-" + outcome.toUtf8()));
    OugaPreparation prep;
    QSignalSpy progress(&prep, &OugaPreparation::archiveProgress);
    QSignalSpy extracted(&prep, &OugaPreparation::archiveExtracted);
    QSignalSpy done(&prep, &OugaPreparation::finished);
    connect(&prep, &OugaPreparation::archiveProgress, &prep, [&](int percent) {
      if ((outcome == "cancel" && percent == 42) ||
          (outcome == "cancel-start" && percent == 0))
        prep.cancel();
      if (percent == 100) {
        QVERIFY(QFileInfo::exists(output + "/payload.bin"));
        QCOMPARE(read(output + "/payload.bin"), payloadBytes(false, 9));
        QCOMPARE(done.count(), 0);
      }
    });
    const QString tool = outcome == "start-failure"
        ? dir + "/missing-7z.exe" : QCoreApplication::applicationFilePath();
    prep.extractArchive(tool, source, output, scanImages);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QCOMPARE(done[0][0].toBool(), success);
    QCOMPARE(extracted.count(), success ? 1 : 0);
    QList<int> values;
    for (const auto &args : progress)
      values << args[0].toInt();
    QList<int> expected;
    if (outcome == "cancel-start")
      expected = {0};
    else if (outcome == "cancel")
      expected = {0, 12, 42};
    else if (outcome == "silent")
      expected = {0, 100};
    else if (outcome != "start-failure" && outcome != "list-failure")
      expected = {0, 12, 42, 64, 80, 99};
    if (success && outcome != "silent")
      expected << 100;
    QCOMPARE(values, expected);
    if (outcome == "failed-marker")
      QVERIFY(done[0][1].toString().contains("FAILED"));
    QVERIFY(!prep.busy());
  }
  void payloadProgress_data() {
    QTest::addColumn<QString>("outcome");
    QTest::addColumn<bool>("success");
    for (const auto &name : {"success", "silent", "corrupt", "cancel", "cancel-start",
                             "failed-marker", "nonzero", "start-failure"})
      QTest::newRow(name) << QString(name) << (QString(name) == "success" || QString(name) == "silent");
  }
  void payloadProgress() {
    QFETCH(QString, outcome);
    QFETCH(bool, success);
    QVERIFY(QDir().mkpath(dir + "/input"));
    const QString source = dir + "/input/payload.bin";
    const QString output = dir + "/counter-" + outcome;
    QVERIFY(put(source, payloadContainer(payloadCounterPartition("boot", 8) +
                                        payloadCounterPartition("vendor", 2))));
    OugaPreparation prep;
    QSignalSpy progress(&prep, &OugaPreparation::payloadProgress);
    QSignalSpy started(&prep, &OugaPreparation::payloadPartitionStarted);
    QSignalSpy rows(&prep, &OugaPreparation::payloadPartitionFinished);
    QSignalSpy prepared(&prep, &OugaPreparation::prepared);
    QSignalSpy done(&prep, &OugaPreparation::finished);
    QSignalSpy logs(&prep, &OugaPreparation::log);
    connect(&prep, &OugaPreparation::payloadProgress, &prep, [&](int percent) {
      if (done.isEmpty() && ((outcome == "cancel" && percent == 30) ||
          (outcome == "cancel-start" && percent == 0))) prep.cancel();
      if (percent == 100 && done.isEmpty()) {
        QCOMPARE(rows.count(), 2);
        QCOMPARE(done.count(), 0);
        QCOMPARE(read(output + "/boot.img"), QByteArray(512, 'p'));
      }
    });
    prep.payload(outcome == "start-failure" ? dir + "/absent.exe"
                                            : QCoreApplication::applicationFilePath(), source, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
    QCOMPARE(done[0][0].toBool(), success);
    QCOMPARE(prepared.count(), success ? 1 : 0);
    QList<int> values;
    for (const auto &args : progress) values << args[0].toInt();
    if (outcome == "cancel-start" || outcome == "start-failure")
      QCOMPARE(values, QList<int>{0});
    else if (outcome == "silent") QCOMPARE(values, (QList<int>{0,100}));
    else if (outcome == "cancel") QCOMPARE(values, (QList<int>{0,20,30}));
    else {
      QList<int> expected{0,20,30,50,60,99};
      if (success) expected << 100;
      QCOMPARE(values, expected);
    }
    if (success) {
      QCOMPARE(started.count(), 2);
      QCOMPARE(rows.count(), 2);
      for (const auto &row : rows) QVERIFY(row[1].toBool());
    } else {
      for (const auto &row : rows) QVERIFY(!row[1].toBool());
      QVERIFY(!values.contains(100));
    }
    if (outcome == "failed-marker") QVERIFY(done[0][1].toString().contains("FAILED"));
    if (outcome == "corrupt") QVERIFY(done[0][1].toString().contains("SHA-256"));
    for (const auto &row : logs) {
      QVERIFY(!row[0].toString().contains(QChar(0x1b)));
      QVERIFY(!row[0].toString().contains("ops/s"));
    }
    QVERIFY(!prep.busy());
    // A failed or cancelled terminal must release handles and reset all counters.
    progress.clear();
    prep.payload(QCoreApplication::applicationFilePath(), source, dir + "/retry");
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
    QVERIFY(done[1][0].toBool());
    QCOMPARE(progress.first()[0].toInt(), 0);
    QCOMPARE(progress.last()[0].toInt(), 100);
  }
  void archiveProgressResetsBetweenRuns() {
    QVERIFY(QDir().mkpath(dir + "/input"));
    const QString source = dir + "/input/reuse.mock-archive";
    OugaPreparation prep;
    QSignalSpy progress(&prep, &OugaPreparation::archiveProgress);
    QSignalSpy done(&prep, &OugaPreparation::finished);
    for (int i = 0; i < 2; ++i) {
      QVERIFY(put(source, i == 0 ? "archive-progress-failed-marker"
                                : "archive-progress-success"));
      progress.clear();
      prep.extractArchive(QCoreApplication::applicationFilePath(), source,
                          dir + "/output-" + QString::number(i), false);
      QTRY_COMPARE_WITH_TIMEOUT(done.count(), i + 1, 5000);
      QCOMPARE(done[i][0].toBool(), i == 1);
      QList<int> values;
      for (const auto &args : progress)
        values << args[0].toInt();
      QList<int> expected{0, 12, 42, 64, 80, 99};
      if (i == 1)
        expected << 100;
      QCOMPARE(values, expected);
    }
  }
  void authorizedAdbDiscoveryAndRead() {
    OugaPreparation prep;
    QSignalSpy devices(&prep, &OugaPreparation::adbDevicesFound);
    QSignalSpy done(&prep, &OugaPreparation::finished);
    QSignalSpy read(&prep, &OugaPreparation::arbRead);
    // Explicitly run this test executable as a fake tool, never installed ADB.
    prep.discoverAdb(QCoreApplication::applicationFilePath());
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(devices.count(), 1);
    QCOMPARE(devices[0][0].toStringList(), QStringList{"TEST-ADB"});
    prep.readCurrentArb(QCoreApplication::applicationFilePath(), "TEST-ADB",
                        dir + "/current.img");
    QTRY_COMPARE(done.count(), 2);
    QVERIFY(done[1][0].toBool());
    QCOMPARE(read.count(), 1);
    QCOMPARE(read[0][1].toUInt(), quint32(7));
    QCOMPARE(::read(dir + "/current.img"), arb(7));
    QVERIFY(!DeviceOperationLease::owner());
  }
};
int main(int argc, char **argv) {
  if (argc == 4 && std::strcmp(argv[2], "orange-test-reboot") == 0) {
    const QByteArray scenario(argv[3]);
    if (scenario == "normal-exit") {
      std::printf("OKAY\nFinished.\n"); std::fflush(stdout);
      return 0;
    }
    if (scenario == "failed-okay") {
      std::printf("FAILED (remote: denied)\nOKAY\n"); std::fflush(stdout);
    } else if (scenario.startsWith("okay")) {
      FILE *stream = scenario == "okay-stderr" ? stderr : stdout;
      std::fprintf(stream, "OKAY\n"); std::fflush(stream);
    }
    std::this_thread::sleep_for(std::chrono::seconds(3));
    return 0;
  }
  if (argc == 3 && std::strcmp(argv[2], "orange-test-helper") == 0) {
    // The real runner launches this test executable, never any device tool.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    std::fprintf(stderr, "FAILED (remote: injected test result)\n");
    return 0;
  }
  if (argc == 3 && std::strcmp(argv[2], "orange-test-encoding") == 0) {
    const QByteArray utf8 = QStringLiteral("连接到系统上的设备没有发挥作用。").toUtf8();
    std::fwrite(utf8.constData(), 1, 1, stderr);
    std::fflush(stderr);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::fwrite(utf8.constData() + 1, 1, size_t(utf8.size() - 1), stderr);
    std::fprintf(stderr, " (31)\n");
    std::fflush(stderr);
    const QByteArray local = QStringLiteral("本地编码中文").toLocal8Bit();
    std::fwrite(local.constData(), 1, size_t(local.size()), stdout);
    std::fprintf(stdout, "\n");
    std::fflush(stdout);
    return 0;
  }
  if (!qEnvironmentVariable("ORANGE_TEST_ARTIFACTS").isEmpty() && argc > 1) {
    const QString command = QString::fromLocal8Bit(argv[1]);
    if (command == "l" &&
        QString::fromLocal8Bit(argv[argc - 1]).endsWith(".mock-archive")) {
      const QByteArray scenario = read(QString::fromLocal8Bit(argv[argc - 1]));
      if (scenario == "archive-progress-list-failure") {
        std::fprintf(stderr, "FAILED (injected listing error)\n");
        return 0;
      }
      // Percent-looking listing text must never become extraction progress.
      std::printf("87%% \nPath = payload.bin\nSize = 100\nAttributes = A\n\n");
      return 0;
    }
    if (command == "x" &&
        QString::fromLocal8Bit(argv[argc - 1]).endsWith(".mock-archive")) {
      QString output;
      bool progressOutput = false, ordinaryOutput = false;
      for (int i = 2; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.startsWith("-o"))
          output = arg.mid(2);
        progressOutput |= arg == "-bsp1";
        ordinaryOutput |= arg == "-bso2";
      }
      if (output.isEmpty() || !progressOutput || !ordinaryOutput)
        return 2;
      const QByteArray scenario = read(QString::fromLocal8Bit(argv[argc - 1]));
      const auto writeChunk = [](FILE *stream, const QByteArray &bytes) {
        std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stream);
        std::fflush(stream);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      };
      if (scenario != "archive-progress-silent") {
        writeChunk(stdout, "\r  0%\b\b\b 1");
        writeChunk(stdout, "2");
        writeChunk(stdout, "% ");
        writeChunk(stdout, "\r4");
        writeChunk(stderr, "8% \n");
        writeChunk(stdout, "2%\b");
        writeChunk(stderr, "\r6");
        writeChunk(stdout, "1% \n");
        writeChunk(stderr, "4% \r");
        // Reject out-of-range, signed, decimal, filenames and embedded tokens.
        writeChunk(stdout, "101% \r1234% \r-9% \r1.5% \r41% \r42% "
                           "\r98%name\nprefix 97%\nfile96%.img\n");
        writeChunk(stdout, "filename " + QByteArray(8192, 'x') + "95% \n");
        writeChunk(stdout, "\r 80% \b\b\b\b\b 100%");
      }
      if (scenario == "archive-progress-failed-marker") {
        std::fprintf(stderr, "FAILED (injected extraction error)\n");
        return 0;
      }
      if (scenario == "archive-progress-nonzero") {
        std::fprintf(stderr, "Injected extraction error\n");
        return 9;
      }
      // Modern full Ouga packages can carry minor_version=9 without source ops.
      if (!put(output + "/payload.bin", payloadBytes(false, 9)))
        return 3;
      std::fprintf(stderr, "Everything is Ok\n");
      return 0;
    }
    if (command == "-m" && argc >= 7 &&
        QString::fromLocal8Bit(argv[2]) == "--output" &&
        QString::fromLocal8Bit(argv[argc - 1]).endsWith("payload.bin")) {
      // Assert the production invocation uses bounded CPU parallelism.
      if (std::strcmp(argv[4], "--concurrency") != 0 ||
          QString::fromLocal8Bit(argv[5]).toInt() != qBound(2, QThread::idealThreadCount(), 8))
        return 11;
      const QByteArray excluded = payloadContainer(payloadPartition("boot", 0) + payloadPartition("misc", 0));
      if (read(QString::fromLocal8Bit(argv[argc - 1])) == excluded) {
        const QString output = QString::fromLocal8Bit(argv[3]);
        return put(output + "/boot.img", QByteArray(512, 'p')) &&
               put(output + "/misc.img", QByteArray(512, output.endsWith("corrupt") ? 'x' : 'p')) ? 0 : 12;
      }
      // Only this executable's fixture format is accepted; no real tools.
      const QString source = QString::fromLocal8Bit(argv[argc - 1]);
      const QByteArray bytes = read(source);
      if (bytes == payloadContainer(payloadCounterPartition("boot", 8) +
                                    payloadCounterPartition("vendor", 2))) {
        const QString out = QDir::fromNativeSeparators(QString::fromLocal8Bit(argv[3]));
        const auto chunk = [](const char *s) {
          std::fputs(s, stdout); std::fflush(stdout);
          std::this_thread::sleep_for(std::chrono::milliseconds(60));
        };
        if (!out.endsWith("counter-silent")) {
          chunk("\x1b]0;fake boot 99%|#| 8/8 [title]\a\r");
          chunk("boot 25%|##| 2/"); chunk("8 [00:00 ops/s]\r\n");
          chunk("\x1b[35mvendor 50%|##| 1/2 [00:00 ops/s]\x1b[0m\r\n");
          chunk("unknown 100%|#| 1/1 [ignored]\r\n");
          chunk("boot 99%|#| 99/8 [ignored]\r\n");
          chunk("boot 99%|#| 8/9 [ignored]\r\n");
          chunk("boot 0%|#| 0/8 [ignored]\r\n");
          chunk("boot 50%|##| 4/8 [00:00 ops/s]\r\n");
          chunk("vendor 100%|##| 2/2 [00:00 ops/s]\r\n");
          chunk("boot 100%|##| 8/8 [00:00 ops/s]\r\n");
        }
        if (out.endsWith("counter-failed-marker")) { chunk("FAILED (injected)\n"); return 0; }
        if (out.endsWith("counter-nonzero")) return 9;
        if (!put(out + "/boot.img", QByteArray(512, out.endsWith("counter-corrupt") ? 'x' : 'p')) ||
            !put(out + "/vendor.img", QByteArray(512, 'p'))) return 8;
        return 0;
      }
      const bool sourceOperation = bytes == payloadBytes(true, 9);
      if (bytes != payloadBytes() && bytes != payloadBytes(false, 9) &&
          bytes != payloadBytes(false, 9, true) && !sourceOperation &&
          bytes != mixedPayloadBytes())
        return 5;
      bool delta = false;
      for (int i = 2; i < argc - 1; ++i)
        delta |= std::strcmp(argv[i], "--old") == 0;
      if (delta != sourceOperation)
        return 7;
      const QString output = QDir::fromNativeSeparators(
          QString::fromLocal8Bit(argv[3]));
      const bool corrupt = output.contains("/corrupt-output/");
      if (!put(output + "/boot.img", QByteArray(512, corrupt ? 'x' : 'p')))
        return 6;
      std::printf("boot 100%%|########| 1/1 [00:00 ops/s]\r\n");
      std::fflush(stdout);
      return 0;
    }
    if (command == "devices" && argc == 2) {
      std::printf(
          "List of devices "
          "attached\nTEST-"
          "ADB\tdevice\nUNAUTHORIZED\tunauthorized\nOFFLINE\toffline\n");
      return 0;
    }
    if (command == "-s" && argc == 6 && std::strcmp(argv[2], "TEST-ADB") == 0) {
      if (std::strcmp(argv[3], "shell") == 0 &&
          std::strcmp(argv[4], "getprop") == 0 &&
          std::strcmp(argv[5], "ro.boot.slot_suffix") == 0) {
        std::printf("_a\n");
        return 0;
      }
      if (std::strcmp(argv[3], "exec-out") == 0 &&
          std::strcmp(argv[4], "cat") == 0 &&
          std::strcmp(argv[5], "/dev/block/by-name/xbl_config_a") == 0) {
        const auto bytes = arb(7);
        std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
        return 0;
      }
      return 4;
    }
  }
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  OugaTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "ougatests.moc"
