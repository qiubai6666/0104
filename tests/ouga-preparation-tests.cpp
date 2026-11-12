#include "ouga-tests.h"

void OugaTests::archivePayloadOnly_data() {
    QTest::addColumn<bool>("scanImages");
    QTest::newRow("defer-image-scan-for-payload") << false;
    QTest::newRow("empty-sale-image-table") << true;
  }

void OugaTests::archivePayloadOnly() {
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

void OugaTests::archiveProgress_data() {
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

void OugaTests::archiveProgress() {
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

void OugaTests::payloadProgress_data() {
    QTest::addColumn<QString>("outcome");
    QTest::addColumn<bool>("success");
    for (const auto &name : {"success", "silent", "corrupt", "cancel", "cancel-start",
                             "failed-marker", "nonzero", "start-failure"})
      QTest::newRow(name) << QString(name) << (QString(name) == "success" || QString(name) == "silent");
  }

void OugaTests::payloadProgress() {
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

void OugaTests::archiveProgressResetsBetweenRuns() {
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

void OugaTests::authorizedAdbDiscoveryAndRead() {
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
    QCOMPARE(OugaTestSupport::read(dir + "/current.img"), arb(7));
    QVERIFY(!DeviceOperationLease::owner());
  }
