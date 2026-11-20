#include "ouga-tests.h"

void OugaTests::readOnlyQueryDeadline() {
    OugaProcessRunner runner;
    QSignalSpy done(&runner, &OugaCommandRunner::completed);
    runner.run(QCoreApplication::applicationFilePath(),
               {"getvar", "orange-test-helper"}, 30);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    QVERIFY(!done[0][1].toBool());
    QVERIFY(done[0][2].toString().contains("timed out"));
    QVERIFY(!runner.running());
  }

void OugaTests::runnerOutputEncoding() {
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

void OugaTests::referenceUnlockFallback_data() {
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

void OugaTests::referenceUnlockFallback() {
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

void OugaTests::referenceBooleanAndPlatformParsing() {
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

void OugaTests::referencePartitionTableRead_data() {
    QTest::addColumn<QString>("output"); QTest::addColumn<bool>("success");
    QTest::newRow("lk-and-xbl") << QString("partition-size:lk_b: 0x1000\npartition-size:xbl_a: 0x1000") << true;
    QTest::newRow("no-lk") << QString("partition-type:boot_a: raw") << true;
    QTest::newRow("empty") << QString() << false;
    QTest::newRow("transport") << QString("FAILED (remote: status read failed)") << false;
    QTest::newRow("ordinary-error") << QString("FAILED (remote: unknown command)") << false;
  }

void OugaTests::referencePartitionTableRead() {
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

void OugaTests::writeIgnoresReadDeadline() {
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

void OugaTests::referenceRebootRunnerPolicy_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("acceptOkay");
    for (const QString scenario : {"okay-stdout", "okay-stderr", "no-okay", "failed-okay", "normal-exit"})
      for (bool accept : {false, true})
        QTest::newRow(qPrintable(scenario + (accept ? "-accept" : "-wait"))) << scenario << accept;
  }

void OugaTests::referenceRebootRunnerPolicy() {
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

void OugaTests::referenceRebootServicePolicy_data() {
    QTest::addColumn<bool>("repair");
    QTest::newRow("full") << false;
    QTest::newRow("repair") << true;
  }

void OugaTests::referenceRebootServicePolicy() {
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

void OugaTests::noWipeAfterFailure() {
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
    QVERIFY(!runner.trace.contains("reboot"));
  }

void OugaTests::leaseOwnerLifecycle() {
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
