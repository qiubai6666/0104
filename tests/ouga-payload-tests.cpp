#include "ouga-tests.h"

void OugaTests::payloadFailureNeverPrepared() {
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

void OugaTests::payloadPreparationClassification_data() {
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

void OugaTests::payloadPreparationClassification() {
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

void OugaTests::nativePayloadExtraction_data() {
    QTest::addColumn<bool>("zip");
    QTest::addColumn<QStringList>("selected");
    QTest::newRow("payload-all") << false << QStringList();
    QTest::newRow("stored-zip-all") << true << QStringList();
    QTest::newRow("stored-zip-selected") << true << QStringList{"vendor"};
  }

void OugaTests::nativePayloadExtraction() {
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

void OugaTests::nativePayloadRejectsTamperedData() {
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

void OugaTests::nativePayloadRepeatedOperations_data() {
    QTest::addColumn<int>("type");
    QTest::addColumn<int>("workers");
    for (int type : {0, 1, 8, 14})
      for (int workers : {1, 4})
        QTest::newRow(qPrintable(QString("type-%1-workers-%2").arg(type).arg(workers)))
            << type << workers;
  }

void OugaTests::nativePayloadRepeatedOperations() {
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

void OugaTests::nativePayloadReusesWorkers() {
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

void OugaTests::nativePayloadRetriesLockedSource() {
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

void OugaTests::nativePayloadReportsLockedSource() {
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

void OugaTests::nativePayloadXzBounds_data() {
    QTest::addColumn<int>("fault");
    QTest::newRow("truncated-footer") << 0;
    QTest::newRow("corrupted-stream") << 1;
    QTest::newRow("short-output") << 2;
    QTest::newRow("oversized-output") << 3;
    QTest::newRow("trailing-junk") << 4;
  }

void OugaTests::nativePayloadXzBounds() {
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

void OugaTests::nativePayloadZstdExtraction_data() {
    QTest::addColumn<bool>("zip");
    QTest::addColumn<QStringList>("selected");
    QTest::newRow("payload-all") << false << QStringList();
    QTest::newRow("stored-zip-all") << true << QStringList();
    QTest::newRow("payload-selected-compressed") << false << QStringList{"boot"};
    QTest::newRow("stored-zip-selected-unknown-size") << true << QStringList{"system"};
  }

void OugaTests::nativePayloadZstdExtraction() {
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

void OugaTests::nativePayloadZstdBounds_data() {
    QTest::addColumn<int>("fault");
    const char *names[] = {"truncated-checksum", "invalid-checksum", "short-output",
        "oversized-output", "trailing-junk", "concatenated-frames", "skippable-frame",
        "dictionary-required", "oversized-window", "reserved-block-type",
        "truncated-frame-header", "unknown-size-short-output",
        "unknown-size-oversized-output", "corrupt-compressed-data"};
    for (int i = 0; i < int(sizeof(names) / sizeof(names[0])); ++i)
      QTest::newRow(names[i]) << i;
  }

void OugaTests::nativePayloadZstdBounds() {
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

void OugaTests::nativePayloadZstdTamperedData() {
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

void OugaTests::nativePayloadRejectsWrongPartitionHash_data() {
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

void OugaTests::nativePayloadRejectsWrongPartitionHash() {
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

void OugaTests::nativePayloadValidatesWrittenBytes_data() {
    QTest::addColumn<QString>("mutation");
    QTest::newRow("unchanged-multichunk") << QString();
    QTest::newRow("changed-byte") << QString("byte");
    QTest::newRow("truncated-output") << QString("truncate");
  }

void OugaTests::nativePayloadValidatesWrittenBytes() {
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

void OugaTests::nativePayloadEligibility() {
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

void OugaTests::remotePayloadRequestPolicy() {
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

void OugaTests::remotePayloadRange_data() {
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

void OugaTests::remotePayloadRange() {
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

void OugaTests::widgetRemoteShortcutPartition_data() {
    QTest::addColumn<bool>("cloudUnpack");
    QTest::newRow("typed-partition") << false;
    QTest::newRow("cloud-scheme-ignores-local-field") << true;
  }

void OugaTests::widgetRemoteShortcutPartition() {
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

void OugaTests::payloadZipLateHeaderAndBounds() {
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

void OugaTests::payloadZipLocation() {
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

void OugaTests::zipArchiveListsAndExtracts() {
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

void OugaTests::zipArchiveRejectsUnsafeNames_data() {
    QTest::addColumn<QByteArray>("name");
    QTest::newRow("parent") << QByteArray("../evil.bin");
    QTest::newRow("absolute") << QByteArray("/abs.bin");
    QTest::newRow("drive") << QByteArray("C:/evil.bin");
    QTest::newRow("backslash-parent") << QByteArray("..\\evil.bin");
    QTest::newRow("device") << QByteArray("firmware/NUL");
    QTest::newRow("trailing-space") << QByteArray("dir/file.bin ");
  }

void OugaTests::zipArchiveRejectsUnsafeNames() {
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

void OugaTests::zipArchiveRejectsBadCrc() {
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

void OugaTests::zipArchiveRejectsUnsupportedMethod() {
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

void OugaTests::zipArchiveListsZip64Entry() {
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

void OugaTests::nativePayloadCancel() {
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

void OugaTests::missingPreparationTools() {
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

void OugaTests::superBoundaries_data() {
    QTest::addColumn<int>("kind");
    for (int i = 0; i < 7; ++i)
      QTest::newRow(qPrintable(QString::number(i))) << i;
  }

void OugaTests::superBoundaries() {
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
