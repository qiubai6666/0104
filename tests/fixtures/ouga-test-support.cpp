#include "ouga-test-support.h"

namespace OugaTestSupport {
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

QByteArray payloadPartition(const QByteArray &name, int type,
                            bool oldMetadata,
                            const QByteArray &operationExtras) {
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

QByteArray payloadBytes(bool delta, quint64 minorVersion,
                        bool oldMetadata) {
  return payloadContainer(payloadPartition("boot", delta ? 4 : 0,
                                           delta || oldMetadata) +
                          vi(12 << 3) + vi(minorVersion));
}

QByteArray mixedPayloadBytes() {
  return payloadContainer(payloadPartition("boot", 0) +
                          payloadPartition("system", 4, true) +
                          vi(12 << 3) + vi(9));
}

QByteArray sha(const QByteArray &b) {
  return QCryptographicHash::hash(b, QCryptographicHash::Sha256);
}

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

QByteArray zipBytes(const QByteArray &name, const QByteArray &data,
                    quint16 method, bool duplicate) {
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

Device fixtureDevice(Platform platform,
                     const QString &slot, bool userspace) {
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

bool AuxiliaryFixture::install(const QStringList &names) {
    const QString directory = QCoreApplication::applicationDirPath() + "/tmp";
    if (!QDir().mkpath(directory)) return false;
    for (const QString &name : names) {
      const QString file = directory + '/' + name + ".img";
      previous[file] = QFileInfo::exists(file) ? read(file) : QByteArray();
      const QByteArray reference = read(QFINDTESTDATA(qPrintable("../../qiubai/tmp/" + name + ".img")));
      if (reference.isEmpty() || !put(file, reference)) return false;
    }
    return true;
  }

AuxiliaryFixture::~AuxiliaryFixture() {
    for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
      if (it.value().isNull()) QFile::remove(it.key());
      else put(it.key(), it.value());
    }
  }

PayloadRangeServer::PayloadRangeServer(const QByteArray &bytes, const QString &mode)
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

QUrl PayloadRangeServer::url() const {
    return QUrl(QString("http://127.0.0.1:%1/ota.zip?token=SECRET").arg(serverPort()));
  }

void FakeRunner::runWithPolicy(const QString &program, const QStringList &args, int timeoutMs, bool acceptOkay) {
    controlledPolicies << qMakePair(timeoutMs, acceptOkay);
    run(program, args, timeoutMs);
  }

void FakeRunner::run(const QString &, const QStringList &args, int readTimeoutMs) {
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

void FakeRunner::complete(int c, bool n, const QString &out) {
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

bool FakeRunner::running() const { return active; }
}
