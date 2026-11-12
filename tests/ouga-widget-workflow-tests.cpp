#include "ouga-tests.h"
#include <QListWidget>

void OugaTests::widgetRescueSelectionLifetime_data() {
  QTest::addColumn<QString>("action");
  QTest::addColumn<QString>("stage");
  for (const auto &stage : {"model", "version", "save"}) {
    QTest::newRow(qPrintable(QStringLiteral("destroy-") + stage))
        << QStringLiteral("destroy") << QString::fromLatin1(stage);
    QTest::newRow(qPrintable(QStringLiteral("stop-restart-") + stage))
        << QStringLiteral("restart") << QString::fromLatin1(stage);
  }
}

void OugaTests::widgetRescueSelectionLifetime() {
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

void OugaTests::referenceProcessorGate_data() {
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

void OugaTests::referenceEarlyAuxiliaryCheck_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("singleMissing");
    for (FlashMode mode : {FlashMode::BothSlots, FlashMode::Force, FlashMode::OnlyFastbootd})
      for (bool single : {false, true})
        QTest::newRow(qPrintable(QString::number(int(mode)) + (single ? "-single" : "-both")))
            << int(mode) << single;
  }

void OugaTests::referenceEarlyAuxiliaryCheck() {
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

void OugaTests::referenceFlashProgressReset_data() {
    QTest::addColumn<bool>("restart");
    QTest::newRow("delayed-reset") << false;
    QTest::newRow("stale-reset-new-task") << true;
  }

void OugaTests::referenceFlashProgressReset() {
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

void OugaTests::referenceFlashProgressUsesTransferBytes() {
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

void OugaTests::referenceRepairWidgetLogs_data() {
    QTest::addColumn<int>("platform"); QTest::addColumn<QString>("scenario");
    for (int platform : {1, 2})
      for (const QString scenario : {"success", "all-failed", "no-critical", "no-directory"})
        QTest::newRow(qPrintable(QString::number(platform) + '-' + scenario)) << platform << scenario;
  }

void OugaTests::referenceRepairWidgetLogs() {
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

void OugaTests::referenceProcessorGate() {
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

void OugaTests::referenceSourcePreflight_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"empty", "unselected", "missing", "payload"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }

void OugaTests::referenceSourcePreflight() {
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

void OugaTests::widgetStartWorkflow_data() {
    QTest::addColumn<int>("outcome");

    QTest::newRow("success") << 1;
    QTest::newRow("zero-exit-FAILED") << 2;
    QTest::newRow("nonzero") << 3;
  }

void OugaTests::referenceWidgetDeviceWait_data() {
    QTest::addColumn<QString>("scenario");
    for (const QString scenario : {"preferred", "multiple-wait", "late-single"})
      QTest::newRow(qPrintable(scenario)) << scenario;
  }

void OugaTests::referenceFullSessionLifecycle_data() {
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("monitoring");
    for (const QString scenario : {"success", "locked", "unknown-unlock", "unknown-slot", "table-failure",
                                   "processor-mismatch", "incomplete-cancel", "wait-stop", "write-stop",
                                   "ab-cancel", "write-failure", "save-failure", "repeat"})
      for (bool monitoring : {false, true})
        QTest::newRow(qPrintable(scenario + (monitoring ? "-monitor-on" : "-monitor-off"))) << scenario << monitoring;
  }

void OugaTests::referenceFullSessionLifecycle() {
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

void OugaTests::referenceWidgetDeviceWait() {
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

void OugaTests::manualWaitResumeDialog() {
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

void OugaTests::widgetStartWorkflow() {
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

void OugaTests::widgetStopDuringPrompt_data() {
    QTest::addColumn<QString>("stage");
    for (const auto &stage :
         {"tool", "device"})
      QTest::newRow(stage) << QString::fromLatin1(stage);
  }

void OugaTests::widgetStopDuringPrompt() {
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

void OugaTests::widgetStopAndCloseBoundary() {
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

void OugaTests::widgetExistingOperationBlocksStart() {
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
