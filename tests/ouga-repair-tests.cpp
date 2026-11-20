#include "ouga-tests.h"

void OugaTests::referenceRepairSources_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("sale");
    for (const QString scenario : {"root-img", "root-bin", "images", "radio", "root-priority",
                                   "table-priority", "table-missing", "unchecked", "no-source"})
      for (bool sale : {false, true})
        QTest::newRow(qPrintable(scenario + QString::number(sale))) << scenario << sale;
  }

void OugaTests::referenceRepairSources() {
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

void OugaTests::referenceIndependentDeviceGates_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("condition");
    for (auto mode : {FlashMode::RepairFastbootd, FlashMode::AfterSalesBootloader, FlashMode::AfterSalesFastbootd})
      for (const QString condition : {"locked", "unlock-unknown", "platform-unknown", "no-slot", "product-changes", "slot-changes"})
        QTest::newRow(qPrintable(QString::number(int(mode)) + condition)) << int(mode) << condition;
  }

void OugaTests::referenceIndependentDeviceGates() {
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

void OugaTests::repairFastbootdSequence_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("start");
    QTest::addColumn<int>("layout");
    for (int pf : {1, 2})
      for (const QString slot : {"a", "b"})
        for (int layout = 0; layout < 3; ++layout)
          QTest::newRow(qPrintable(QString("%1-%2-layout%3").arg(pf).arg(slot).arg(layout)))
              << pf << slot << layout;
  }

void OugaTests::repairFastbootdSequence() {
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

void OugaTests::repairFastbootdExecution_data() { repairFastbootdSequence_data(); }

void OugaTests::repairFastbootdExecution() {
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

void OugaTests::repairFastbootdPreflight_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    for (int pf : {1, 2})
      for (int failure = 0; failure < 10; ++failure)
        QTest::newRow(qPrintable(QString("%1-invalid%2").arg(pf).arg(failure))) << pf << failure;
  }

void OugaTests::repairFastbootdPreflight() {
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

void OugaTests::repairFastbootdFailureBoundary_data() {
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

void OugaTests::repairFastbootdFailureBoundary() {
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

void OugaTests::afterSalesBootloaderSequence_data() {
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

void OugaTests::afterSalesBootloaderSequence() {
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

void OugaTests::afterSalesBootloaderPreflight_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    for (int pf : {1, 2})
      for (int failure = 0; failure < 6; ++failure)
        QTest::newRow(qPrintable(QString("%1-invalid%2").arg(pf).arg(failure))) << pf << failure;
  }

void OugaTests::afterSalesBootloaderPreflight() {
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

void OugaTests::afterSalesBootloaderExecution_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("start");
    QTest::addColumn<int>("largerSlot");
    for (int pf : {1, 2})
      for (const QString slot : {"a", "b"})
        for (int larger : {0, 1, 2})
          QTest::newRow(qPrintable(QString("%1-%2-size%3").arg(pf).arg(slot).arg(larger)))
              << pf << slot << larger;
  }

void OugaTests::afterSalesBootloaderExecution() {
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

void OugaTests::afterSalesBootloaderFailureBoundary_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure");
    for (int pf : {1, 2})
      for (int failure = 0; failure < 11; ++failure)
        QTest::newRow(qPrintable(QString("%1-failure%2").arg(pf).arg(failure))) << pf << failure;
  }

void OugaTests::afterSalesBootloaderFailureBoundary() {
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
    // still allow slot selection and cleanup, but suppress the final system reboot.
    const bool postActions = failure != 3 && failure != 4;
    QCOMPARE(runner.trace.contains("erase userdata"), postActions);
    QCOMPARE(runner.trace.contains("erase frp"), postActions);
    QCOMPARE(runner.trace.contains("reboot"), failure >= 5);
    for (const QString &cmd : runner.boundTrace)
      QVERIFY(cmd == "devices" || cmd.startsWith("-s TEST-SERIAL "));
    if (failure == 5 || failure == 6 || failure == 10)
      QVERIFY(runner.trace.contains("set_active a"));
    QVERIFY(!DeviceOperationLease::owner());
  }

void OugaTests::afterSalesTailUsesVerifiedTargets_data() {
    QTest::addColumn<int>("platform");
    QTest::newRow("qualcomm") << 1;
    QTest::newRow("mediatek") << 2;
  }

void OugaTests::afterSalesTailUsesVerifiedTargets() {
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

void OugaTests::afterSuperReconfirmationAndResume() {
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
