#include "ouga-tests.h"

void OugaTests::decorativeTimersFollowVisibility() {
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

void OugaTests::referenceFullSlotResolution_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("normalMode");
    for (const QString scenario : {"a", "b", "underscores", "non-ab-no", "non-ab-false", "non-ab-zero",
                                   "unknown-ab", "unknown-support", "unknown-timeout", "changed", "no-return", "timeout", "exception", "stop"})
      for (bool normalMode : {false, true})
        QTest::newRow(qPrintable(scenario + (normalMode ? "-normal" : "-single"))) << scenario << normalMode;
  }

void OugaTests::referenceFullSlotResolution() {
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

void OugaTests::referenceWidgetSlotRefresh_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<int>("mode");
    for (FlashMode mode : {FlashMode::Normal, FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
      for (const QString scenario : {"changed", "fallback", "non-ab", "unknown", "incompatible"})
        QTest::newRow(qPrintable(QString::number(int(mode)) + '-' + scenario)) << scenario << int(mode);
  }

void OugaTests::referenceWidgetSlotRefresh() {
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

void OugaTests::referenceSaleSlotRefresh_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<QString>("scenario");
    for (FlashMode mode : {FlashMode::AfterSalesBootloader, FlashMode::AfterSalesFastbootd})
      for (const QString scenario : {"changed", "missing", "timeout", "exception", "stop"})
        QTest::newRow(qPrintable(QString::number(int(mode)) + '-' + scenario)) << int(mode) << scenario;
  }

void OugaTests::referenceSaleSlotRefresh() {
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

void OugaTests::referenceSparseTransfer() {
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

void OugaTests::referenceAbMissingSide() {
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

void OugaTests::referenceSaleLiteralNamesAndRescan() {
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

void OugaTests::referencePostActions_data() {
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

void OugaTests::referencePostActions() {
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

void OugaTests::referenceLogicalCreateSize_data() {
    QTest::addColumn<int>("mode");
    for (auto mode : {FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
      QTest::newRow(qPrintable(QString::number(int(mode)))) << int(mode);
  }

void OugaTests::referenceLogicalCreateSize() {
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

void OugaTests::referencePostActionsExecution_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("clear"); QTest::addColumn<bool>("reboot");
    QTest::addColumn<bool>("initial");
    for (auto mode : {FlashMode::Normal, FlashMode::AfterSalesFastbootd})
      for (int pf : {1, 2})
        for (int flags = 0; flags < 8; ++flags)
          QTest::newRow(qPrintable(QString("m%1-p%2-f%3").arg(int(mode)).arg(pf).arg(flags)))
              << int(mode) << pf << bool(flags & 1) << bool(flags & 2) << bool(flags & 4);
  }

void OugaTests::referencePostActionsExecution() {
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

void OugaTests::referenceLatePostActions_data() {
    QTest::addColumn<bool>("sale"); QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("clear"); QTest::addColumn<bool>("reboot");
    for (bool sale : {false, true})
      for (int platform : {1, 2})
        for (int flags = 0; flags < 4; ++flags)
          QTest::newRow(qPrintable(QString("sale%1-p%2-f%3").arg(sale).arg(platform).arg(flags)))
              << sale << platform << bool(flags & 1) << bool(flags & 2);
  }

void OugaTests::referenceLatePostActions() {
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

void OugaTests::referenceCowCleanup_data() {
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

void OugaTests::referenceCowCleanup() {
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

void OugaTests::referenceRebuildCowOrder_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform"); QTest::addColumn<QString>("slot");
    for (auto mode : {FlashMode::Force, FlashMode::OnlyFastbootd})
      for (int platform : {1, 2}) {
        if (mode == FlashMode::OnlyFastbootd && platform == 2) continue;
        for (const QString slot : {"a", "b"})
          QTest::newRow(qPrintable(QString("m%1-p%2-%3").arg(int(mode)).arg(platform).arg(slot)))
              << int(mode) << platform << slot;
      }
  }

void OugaTests::referenceRebuildCowOrder() {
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

void OugaTests::referenceRebuildIncompleteTable_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<bool>("logicalOnly");
    for (auto mode : {FlashMode::Force, FlashMode::OnlyFastbootd})
      for (const QString slot : {"a", "b"})
        for (bool logicalOnly : {false, true})
          QTest::newRow(qPrintable(QString("m%1-%2-logical%3").arg(int(mode)).arg(slot).arg(logicalOnly)))
              << int(mode) << slot << logicalOnly;
  }

void OugaTests::referenceRebuildIncompleteTable() {
    QFETCH(int, mode); QFETCH(QString, slot); QFETCH(bool, logicalOnly);
    const auto fm = FlashMode(mode);
    const QString target = fm == FlashMode::Force ? "a" : slot == "a" ? "b" : "a";
    FakeRunner runner; runner.device = fixtureDevice(Platform::Qualcomm, slot);
    Device reported = runner.device;
    for (const QString suffix : {"a", "b"}) {
      const QString name = "my_bigball_" + suffix;
      runner.device.partitions.insert(name);
      runner.device.sizes[name] = 4096;
      runner.device.logical.insert(name);
      if (logicalOnly) reported.logical.insert(name);
    }
    reported = parseDevice(reported.serial, dump(reported));
    for (const QString suffix : {"a", "b"}) {
      const QString name = "my_bigball_" + suffix;
      QVERIFY(!reported.partitions.contains(name));
      QCOMPARE(reported.logical.contains(name), logicalOnly);
    }
    auto ps = QVector<Partition>{image("my_bigball"), image("my_company"),
                                image("my_preload"), image("vendor")};
    ps.last().selected = false;
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, reported, options(fm), &plan, &error), qPrintable(error));
    QStringList actual, expected;
    for (const auto &step : plan.steps)
      if (step.arguments.value(0) == "delete-logical-partition" ||
          step.arguments.value(0) == "create-logical-partition")
        actual << step.arguments.join(' ');
    for (const QString suffix : {"a", "b"})
      for (const QString name : {"my_bigball", "my_company", "my_preload"})
        expected << "delete-logical-partition " + name + "_" + suffix;
    for (const QString name : {"my_bigball", "my_company", "my_preload"})
      expected << "create-logical-partition " + name + "_" + target + " 40";
    QCOMPARE(actual, expected);

    QStringList deleted;
    bool recreated = false;
    runner.after = [&](const QStringList &args) {
      if (args.value(0) == "delete-logical-partition" && args.value(1).startsWith("my_bigball_")) {
        deleted << args.value(1);
        QVERIFY(!runner.device.partitions.contains(args.value(1)));
      }
      if (args.value(0) == "create-logical-partition" && args.value(1) == "my_bigball_" + target) {
        QCOMPARE(deleted, QStringList({"my_bigball_a", "my_bigball_b"}));
        recreated = true;
      }
    };
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    QVERIFY(recreated);
    QCOMPARE(deleted, QStringList({"my_bigball_a", "my_bigball_b"}));
    QVERIFY(runner.trace.contains("flash my_bigball_" + target + " " + ps.first().path));
    for (const QString suffix : {"a", "b"}) {
      const QString name = "vendor_" + suffix;
      QVERIFY(!runner.trace.contains("delete-logical-partition " + name));
      QVERIFY(runner.device.partitions.contains(name));
      QCOMPARE(runner.device.sizes.value(name), quint64(1024 * 1024));
    }
    QVERIFY(!DeviceOperationLease::owner());
  }

void OugaTests::referenceRebuildDeleteResults_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("slot");
    QTest::addColumn<QString>("outcome");
    for (auto mode : {FlashMode::Force, FlashMode::OnlyFastbootd})
      for (const QString slot : {"a", "b"})
        for (const QString outcome : {"not-found", "does-not-exist", "no-such-partition",
                                      "unknown-partition", "denied", "transport-timeout"})
          QTest::newRow(qPrintable(QString("m%1-%2-%3").arg(int(mode)).arg(slot, outcome)))
              << int(mode) << slot << outcome;
  }

void OugaTests::referenceRebuildDeleteResults() {
    QFETCH(int, mode); QFETCH(QString, slot); QFETCH(QString, outcome);
    const auto fm = FlashMode(mode);
    const bool missing = outcome != "denied" && outcome != "transport-timeout";
    const QString target = fm == FlashMode::Force ? "a" : slot == "a" ? "b" : "a";
    FakeRunner runner; runner.device = fixtureDevice(Platform::Qualcomm, slot);
    const auto ps = QVector<Partition>{image("my_bigball"), image("my_company"), image("my_preload")};
    runner.failAt = "delete-logical-partition my_bigball_" + target;
    const QMap<QString, QString> failures = {
        {"not-found", "FAILED (remote: not found)"},
        {"does-not-exist", "FAILED (remote: partition does not exist)"},
        {"no-such-partition", "FAILED (remote: no such partition)"},
        {"unknown-partition", "FAILED (remote: unknown partition)"},
        {"denied", "FAILED (remote: permission denied)"},
        {"transport-timeout", "FAILED transport timeout: partition does not exist"}};
    runner.failOutput = failures.value(outcome);
    Plan plan; QString error;
    QVERIFY2(OugaFlashPlanner::build(ps, runner.device, options(fm), &plan, &error), qPrintable(error));
    OugaFlashService service(&runner); configure(service);
    QSignalSpy done(&service, &OugaFlashService::finished);
    service.execute(plan);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QCOMPARE(done[0][0].toBool(), missing);
    QVERIFY(runner.trace.contains(runner.failAt));
    QStringList creates;
    for (const QString &command : runner.trace)
      if (command.startsWith("create-logical-partition ")) creates << command;
    QCOMPARE(creates.size(), missing ? 3 : 0);
    if (missing) {
      QVERIFY(runner.trace.indexOf(runner.failAt) < runner.trace.indexOf(creates.first()));
      QVERIFY(runner.trace.contains("flash my_bigball_" + target + " " + ps.first().path));
    } else {
      for (const QString &command : runner.trace) QVERIFY(!command.startsWith("flash "));
    }
    QVERIFY(!DeviceOperationLease::owner());
  }

void OugaTests::referenceSaleWidgetSources_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<bool>("fb");
    for (int platform : {1, 2})
      for (bool fb : {false, true})
        QTest::newRow(qPrintable(QString("p%1-fb%2").arg(platform).arg(fb))) << platform << fb;
  }

void OugaTests::referenceSaleWidgetSources() {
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

void OugaTests::referenceUncheckedSuper_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<QString>("slot");
    QTest::addColumn<bool>("checked");
    for (int platform : {1, 2})
      for (const QString slot : {"a", "b"})
        for (bool checked : {false, true})
          QTest::newRow(qPrintable(QString("p%1-%2-super%3").arg(platform).arg(slot).arg(checked)))
              << platform << slot << checked;
  }

void OugaTests::referenceUncheckedSuper() {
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

void OugaTests::referenceSaleCleanupFailures_data() {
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

void OugaTests::referenceSaleCleanupFailures() {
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
    const bool flashFailed = failure == "flash misc";
    QCOMPARE(done[0][0].toBool(), !flashFailed);
    if (flashFailed) QVERIFY(done[0][1].toString().contains("misc"));
    QStringList actual;
    for (const auto &line : runner.trace)
      if (line == "erase userdata" || line == "erase metadata" || line == "-w" ||
          line.startsWith("flash misc ") || line == "erase frp" || line == "reboot")
        actual << (line.startsWith("flash misc ") ? "flash misc" : line);
    QStringList expected = {"erase userdata", "erase metadata", "-w"};
    if (misc) expected << "flash misc";
    expected << "erase frp";
    if (!flashFailed) expected << "reboot";
    QCOMPARE(actual, expected);
    for (const QString title : {"清除手机数据", "擦除FRP"}) {
      QVERIFY(labels.contains(title)); QVERIFY(labels[title]);
    }
    QCOMPARE(labels.value("自动重启设备"), !flashFailed);
    bool errorShown = false;
    for (const auto &line : diagnostics)
      errorShown |= line[1].toBool() && line[0].toString().contains("FAILED");
    QVERIFY(errorShown); // LogStepEndOk must not silently suppress the command diagnostic.
    QVERIFY(!DeviceOperationLease::owner());
  }

void OugaTests::referenceSalePostModeFailure_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<int>("failure"); QTest::addColumn<int>("flags");
    for (int platform : {1, 2})
      for (int failure : {0, 1, 3})
        for (int flags = 1; flags <= 3; ++flags)
          QTest::newRow(qPrintable(QString("p%1-failure%2-flags%3").arg(platform).arg(failure).arg(flags)))
              << platform << failure << flags;
  }

void OugaTests::referenceSalePostModeFailure() {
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

void OugaTests::referenceWriteProgress_data() {
    QTest::addColumn<bool>("sale"); QTest::addColumn<int>("platform");
    QTest::addColumn<bool>("failed");
    for (bool sale : {false, true})
      for (int platform : {1, 2})
        for (bool failed : {false, true})
          QTest::newRow(qPrintable(QString("sale%1-p%2-fail%3").arg(sale).arg(platform).arg(failed)))
              << sale << platform << failed;
  }

void OugaTests::referenceWriteProgress() {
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

void OugaTests::referenceCriticalTargets_data() {
    QTest::addColumn<int>("mode"); QTest::addColumn<int>("platform");
    QTest::addColumn<int>("layout");
    for (auto mode : {FlashMode::RepairFastbootd, FlashMode::AfterSalesBootloader})
      for (int platform : {1, 2})
        for (int layout = 0; layout < 3; ++layout)
          QTest::newRow(qPrintable(QString("m%1-p%2-layout%3").arg(int(mode)).arg(platform).arg(layout)))
              << int(mode) << platform << layout;
  }

void OugaTests::referenceCriticalTargets() {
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

void OugaTests::referenceCriticalExecution_data() { referenceCriticalTargets_data(); }

void OugaTests::referenceCriticalExecution() {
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

void OugaTests::referenceSaleFreshTable_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("add");
    QTest::addColumn<bool>("tableFailure");
    for (int mode : {5, 6})
      for (bool add : {false, true})
        for (bool failed : {false, true})
          QTest::newRow(qPrintable(QString("m%1-add%2-queryfail%3").arg(mode).arg(add).arg(failed)))
              << mode << add << failed;
  }

void OugaTests::referenceSaleFreshTable() {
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

void OugaTests::referenceSaleSlotFailureContinues() {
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

void OugaTests::referenceSaleSlotNames() {
    Device device;
    device.partitions = {"system_a", "system_b", "custom_b"};
    device.sizes = {{"system_a", 100}, {"system_b", 99}, {"custom_b", 100000}};
    device.logical.insert("custom_b");
    QCOMPARE(afterSalesSlot(device), QString("a"));
    device.sizes["system_b"] = 101;
    QCOMPARE(afterSalesSlot(device), QString("b"));
  }

void OugaTests::referenceSaleMissingCritical() {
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

void OugaTests::referenceSaleModemFailure_data() {
    QTest::addColumn<int>("platform");
    QTest::addColumn<QString>("failure");
    for (int platform : {1, 2})
      for (const QString failure : {"none", "slot-a", "slot-b", "reboot", "wait"})
        QTest::newRow(qPrintable(QString("p%1-%2").arg(platform).arg(failure)))
            << platform << failure;
  }

void OugaTests::referenceSaleModemFailure() {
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
    const bool flashFailed = failure == "slot-a" || failure == "slot-b";
    QCOMPARE(done[0][0].toBool(), !flashFailed);
    const bool skipModem = failure == "reboot" || failure == "wait";
    QCOMPARE(runner.trace.contains("flash modem_a " + ps.last().path), !skipModem);
    QCOMPARE(runner.trace.contains("flash modem_b " + ps.last().path), !skipModem);
    QVERIFY(runner.trace.contains("erase userdata"));
    QVERIFY(runner.trace.contains("erase frp"));
    QCOMPARE(runner.trace.contains("reboot"), !flashFailed);
    QVERIFY(!transfer.isEmpty());
    const qint64 modemBytes = skipModem ? 0 : failure == "none" ? 512 : 256;
    QCOMPARE(transfer.last()[0].toLongLong(), 512 + modemBytes);
    QCOMPARE(transfer.last()[1].toLongLong(), 1025);
    QVERIFY(!DeviceOperationLease::owner());
  }
