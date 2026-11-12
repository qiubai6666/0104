#include "ouga-tests.h"

void OugaTests::sparse_data() {
    QTest::addColumn<int>("fault");
    for (int i = 0; i < 11; ++i)
      QTest::newRow(qPrintable(QString::number(i))) << i;
  }

void OugaTests::sparse() {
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

void OugaTests::imageCandidates_data() {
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

void OugaTests::imageCandidates() {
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

void OugaTests::scanBoundaries() {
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

void OugaTests::scanWithoutHashThenHashSelected() {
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

void OugaTests::referenceImageFormats_data() {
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

void OugaTests::referenceImageFormats() {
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

void OugaTests::referenceHiddenImages_data() {
    QTest::addColumn<int>("mode");
    for (int mode : {0, 1, 2})
      QTest::newRow(qPrintable(QString::number(mode))) << mode;
  }

void OugaTests::referenceHiddenImages() {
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

void OugaTests::referenceImageFormatBoundaries() {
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

void OugaTests::referenceSaleLoaderPriority() {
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

void OugaTests::parallelScanKeepsHashesAndOrder() {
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

void OugaTests::payloadExcludedImageStillVerified_data() {
    QTest::addColumn<bool>("corrupt");
    QTest::newRow("excluded-valid") << false;
    QTest::newRow("excluded-corrupt") << true;
  }

void OugaTests::payloadExcludedImageStillVerified() {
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

void OugaTests::rawprogram_data() {
    QTest::addColumn<QString>("extra");
    QTest::addColumn<bool>("valid");
    QTest::newRow("whole") << "file_sector_offset=\"0\"" << true;
    QTest::newRow("offset") << "file_sector_offset=\"1\"" << false;
    QTest::newRow("garbage-offset") << "file_sector_offset=\"oops\"" << false;
    QTest::newRow("partial")
        << "num_partition_sectors=\"2\" SECTOR_SIZE_IN_BYTES=\"512\"" << false;
  }

void OugaTests::rawprogram() {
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

void OugaTests::traversalAndAmbiguity() {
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

void OugaTests::archive_data() {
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

void OugaTests::archive() {
    QFETCH(QString, entry);
    QFETCH(bool, ok);
    QString e;
    QCOMPARE(OugaPackage::safeArchiveListing(entry, &e), ok);
  }

void OugaTests::independentSparseConversion() {
    QString source = dir + "/source.img", dest = dir + "/copy.img", e;
    auto b = ::sparse();
    QVERIFY(put(source, b));
    QVERIFY2(OugaPackage::toRaw(source, dest, 4096, &e), qPrintable(e));
    QCOMPARE(read(source), b);
    QCOMPARE(QFileInfo(dest).size(), 4096);
    QVERIFY(!OugaPackage::toRaw(source, dest, 4096, &e));
  }

void OugaTests::payloadAndArb() {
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

void OugaTests::payloadClassification_data() {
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

void OugaTests::payloadClassification() {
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

void OugaTests::superDefinition() {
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

void OugaTests::referenceSuperGroups_data() {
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

void OugaTests::referenceSuperGroups() {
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

void OugaTests::referenceSuperPaths_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("accepted");
    for (const QString value : {"normal", "windows-separators", "flattened",
                               "normal-wins", "meta-relative"})
      QTest::newRow(qPrintable(value)) << value << true;
    for (const QString value : {"missing", "outside", "duplicate-defs",
                               "ambiguous-relative", "oversized-image"})
      QTest::newRow(qPrintable(value)) << value << false;
  }

void OugaTests::referenceSuperPaths() {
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

void OugaTests::referenceSuperNative_data() {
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

void OugaTests::referenceSuperNative() {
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
