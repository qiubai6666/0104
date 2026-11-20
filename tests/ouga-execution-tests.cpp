#include "ouga-tests.h"

void OugaTests::stableProbeIgnoresTableChanges() {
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

void OugaTests::referenceInitialDeviceWait_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"single", "delayed", "multiple-then-single", "multiple-timeout", "preferred",
                                   "preferred-missing", "empty-timeout", "invalid-list", "mode-delayed", "mode-timeout", "stop"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }

void OugaTests::referenceInitialDeviceWait() {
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

void OugaTests::manualWaitResumeDevice() {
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

void OugaTests::manualWaitResumeStable() {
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

void OugaTests::manualWaitStopWhilePaused() {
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

void OugaTests::referencePreparationQueries_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"full", "locked", "unknown-unlock", "unknown-slot", "only-fbd",
                                   "sale-fbd", "repair", "full-switch"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }

void OugaTests::referencePreparationQueries() {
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

void OugaTests::referenceTransitionDoesNotRevalidateIdentity() {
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

void OugaTests::referenceConnectionStability_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<int>("samples");
    for (const QString scenario : {"steady", "dropout", "other-device", "case",
                                   "invalid-list", "wrong-mode", "fallback", "super-fallback", "true-value"})
      for (int samples : {1, 3})
        QTest::newRow(qPrintable(scenario + QString::number(samples))) << scenario << samples;
  }

void OugaTests::referenceConnectionStability() {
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

void OugaTests::changedSlotPropertyDoesNotStopBeforeWrite() {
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

void OugaTests::stopDuringAsyncVerification() {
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

void OugaTests::changedImageBetweenWrites() {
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

void OugaTests::logSaveFailurePreservesFlashResult() {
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

void OugaTests::successfulExecutionAndLogs() {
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

void OugaTests::forcePrewriteFailure() {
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

void OugaTests::fullFlashRebootGuard_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("failFlash");
    for (FlashMode mode : {FlashMode::Normal, FlashMode::BothSlots, FlashMode::Force,
                           FlashMode::OnlyFastbootd})
      for (bool failFlash : {false, true})
        QTest::newRow(qPrintable(QString("mode%1-%2").arg(int(mode)).arg(failFlash ? "failed" : "success")))
            << int(mode) << failFlash;
  }

void OugaTests::fullFlashRebootGuard() {
    QFETCH(int, mode);
    QFETCH(bool, failFlash);
    FakeRunner runner;
    OugaFlashService service(&runner);
    configure(service);
    auto opts = options(FlashMode(mode));
    opts.targetSlot = "b";
    opts.autoReboot = true;
    Plan plan;
    QString error;
    QVERIFY2(OugaFlashPlanner::build(images(), runner.device, opts, &plan, &error), qPrintable(error));
    const QString target = "system_" + plan.options.targetSlot;
    if (failFlash) runner.failAt = "flash " + target;

    QSignalSpy done(&service, &OugaFlashService::finished);
    QSignalSpy logs(&service, &OugaFlashService::log);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    QCOMPARE(done[0][0].toBool(), !failFlash);
    QCOMPARE(runner.trace.contains("reboot"), !failFlash);
    QVERIFY(runner.trace.contains("erase frp"));
    if (FlashMode(mode) == FlashMode::Normal) {
      QVERIFY(runner.trace.contains("reboot bootloader"));
      QVERIFY(runner.trace.contains("reboot fastboot"));
    }
    const auto skippedReboots = std::count_if(logs.cbegin(), logs.cend(), [](const auto &row) {
      return row[0].toString().contains("已跳过本次自动重启");
    });
    QCOMPARE(skippedReboots, int(failFlash));
    if (failFlash) QVERIFY(done[0][1].toString().contains(target));
  }

void OugaTests::stopAndLease() {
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

void OugaTests::afterSuperCheckpoint() {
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

void OugaTests::standardFbdSequence_data() {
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

void OugaTests::standardFbdSequence() {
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

void OugaTests::standardFbdExecution_data() {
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

void OugaTests::standardFbdExecution() {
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

void OugaTests::manualWaitResumeMidFlash_data() {
    QTest::addColumn<bool>("recoveredOutput");
    QTest::addColumn<int>("outputStyle");
    QTest::newRow("normal") << false << 0;
    QTest::newRow("waiting-then-success") << true << 0;
    QTest::newRow("streamed-waiting-then-success") << true << 1;
  }

void OugaTests::manualWaitResumeMidFlash() {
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

void OugaTests::standardFbdFailureBoundary_data() {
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

void OugaTests::standardFbdFailureBoundary() {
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
    QCOMPARE(runner.trace.contains("reboot"), ignored);
    for (const QString &line : runner.trace)
      QVERIFY(!line.startsWith("set_active ") &&
              !line.startsWith("create-logical-partition "));
    for (const auto &row : progress)
      QVERIFY(row[2].toString() != "全部步骤成功");
    QCOMPARE(runner.device.slot, slot);
    QVERIFY(!DeviceOperationLease::owner());
  }
