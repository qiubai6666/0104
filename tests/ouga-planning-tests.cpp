#include "ouga-tests.h"

void OugaTests::sequences_data() {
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

void OugaTests::sequences() {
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

void OugaTests::targetRouting_data() {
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

void OugaTests::targetRouting() {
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

void OugaTests::sharedRules() {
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

void OugaTests::snapshotRules() {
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

void OugaTests::deterministicOrderAndProgress() {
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

void OugaTests::abStagedSequence_data() {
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

void OugaTests::abStagedSequence() {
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

void OugaTests::referenceAbRebuildOrder_data() {
    QTest::addColumn<int>("platform");
    QTest::newRow("qualcomm") << 1;
    QTest::newRow("mediatek") << 2;
  }

void OugaTests::referenceAbRebuildOrder() {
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

void OugaTests::abPrewriteBoundary_data() {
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

void OugaTests::abPrewriteBoundary() {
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

void OugaTests::abSuccessfulExecution_data() {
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

void OugaTests::abSuccessfulExecution() {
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

void OugaTests::forceMtkModemLast() {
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

void OugaTests::cowCapacitySequence_data() {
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

void OugaTests::cowCapacitySequence() {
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

void OugaTests::cowCapacityGuards_data() {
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

void OugaTests::cowCapacityGuards() {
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

void OugaTests::cowCapacityExecution_data() {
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

void OugaTests::cowCapacityExecution() {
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

void OugaTests::planOverflow_data() {
    QTest::addColumn<bool>("dual");
    QTest::newRow("single-slot-sum") << false;
    QTest::newRow("dual-slot-write-count") << true;
  }

void OugaTests::planOverflow() {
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

void OugaTests::internalModeGuards() {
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

void OugaTests::guardrails() {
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

void OugaTests::slotlessModem() {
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

void OugaTests::safeDeleteFailure_data() {
    QTest::addColumn<QString>("output");
    QTest::addColumn<bool>("missing");
    QTest::newRow("absent")
        << "FAILED (remote: partition does not exist)" << true;
    QTest::newRow("transport")
        << "FAILED transport read failed: partition does not exist" << false;
    QTest::newRow("denied") << "FAILED (remote: permission denied)" << false;
    QTest::newRow("timeout") << "ERROR timeout partition not found" << false;
  }

void OugaTests::safeDeleteFailure() {
    QFETCH(QString, output);
    QFETCH(bool, missing);
    QCOMPARE(partitionMissing(output), missing);
    QVERIFY(!commandSucceeded(0, true, output));
  }

void OugaTests::executionFailure_data() {
    QTest::addColumn<int>("kind");
    for (int i = 0; i < 6; ++i)
      QTest::newRow(qPrintable(QString::number(i))) << i;
  }

void OugaTests::executionFailure() {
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

void OugaTests::formatDependencies_data() {
    QTest::addColumn<QString>("missing");
    QTest::addColumn<bool>("empty");
    QTest::newRow("complete") << QString() << false;
    for (const QString name : {"mke2fs.exe", "make_f2fs.exe", "mke2fs.conf"}) {
      QTest::newRow(qPrintable(name + "-missing")) << name << false;
      QTest::newRow(qPrintable(name + "-empty")) << name << true;
    }
  }

void OugaTests::formatDependencies() {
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

void OugaTests::streamedOutput_data() {
    QTest::addColumn<int>("style");
    QTest::newRow("completion-only") << 0;
    QTest::newRow("all-streamed") << 1;
    QTest::newRow("streamed-prefix-final-tail") << 2;
  }

void OugaTests::streamedOutput() {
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
