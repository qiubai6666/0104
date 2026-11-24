#include "device-operation-tests.h"
#include <QFontDatabase>

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::uniqueTargetReboot_data()
{
    QTest::addColumn<bool>("adb");
    QTest::newRow("adb") << true;
    QTest::newRow("fastboot") << false;
}

void DeviceOperationTests::uniqueTargetReboot()
{
    QFETCH(bool, adb);
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QJsonArray command{adb ? "adb" : "fastboot", "-s", "mock-serial", "reboot"};
    QVERIFY(audit().contains(QString::fromUtf8(QJsonDocument(command).toJson(QJsonDocument::Compact))));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::rebootCleanupKeepsLeaseUntilComplete_data()
{
    QTest::addColumn<bool>("adb");
    QTest::addColumn<bool>("failed");
    QTest::newRow("adb-success") << true << false;
    QTest::newRow("fastboot-success") << false << false;
    QTest::newRow("adb-error") << true << true;
    QTest::newRow("fastboot-error") << false << true;
}

void DeviceOperationTests::rebootCleanupKeepsLeaseUntilComplete()
{
    QFETCH(bool, adb);
    QFETCH(bool, failed);
    if (failed) QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-reboot"));
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    std::function<void()> cleanupCompleted;
    QStringList names;
    DeviceRebootSupport::cleanupToolsForTest() = [&](const QStringList &requested, QObject *, std::function<void()> done) {
        names = requested;
        cleanupCompleted = std::move(done);
    };
    window.onRebootButtonClicked();
    QTRY_VERIFY(bool(cleanupCompleted));
    QCOMPARE(names, (QStringList{"adb.exe", "fastboot.exe"}));
    QVERIFY(audit().contains("\"reboot\""));
    QVERIFY(!window.currentProcess);
    QVERIFY(window.isOperationInProgress());
    QCOMPARE(DeviceOperationLease::owner(), &window);
    QVERIFY(DeviceManager::instance()->paused());
    QTest::qWait(50);
    QVERIFY(window.isOperationInProgress());
    cleanupCompleted();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->paused());
    QCOMPARE(messages, 0);
}

void DeviceOperationTests::rebootCleanupIgnoresDestroyedWindow()
{
    auto *window = new DeviceCheckWindow;
    awaitFastboot(*window);
    std::function<void()> cleanupCompleted;
    DeviceRebootSupport::cleanupToolsForTest() = [&](const QStringList &, QObject *, std::function<void()> done) {
        cleanupCompleted = std::move(done);
    };
    window->onRebootButtonClicked();
    QTRY_VERIFY(bool(cleanupCompleted));
    delete window;
    cleanupCompleted();
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->paused());
}

void DeviceOperationTests::rebootDisplayHidesOldDetailsUntilRefresh_data()
{
    QTest::addColumn<bool>("adb");
    QTest::addColumn<bool>("unchanged");
    QTest::newRow("adb-new-details") << true << false;
    QTest::newRow("fastboot-new-details") << false << false;
    QTest::newRow("adb-unchanged-details") << true << true;
    QTest::newRow("fastboot-unchanged-details") << false << true;
}

void DeviceOperationTests::rebootDisplayHidesOldDetailsUntilRefresh()
{
    QFETCH(bool, adb);
    QFETCH(bool, unchanged);
    if (!qEnvironmentVariableIsEmpty("ORANGE_UI_SNAPSHOT_DIR")
        && QGuiApplication::platformName() == "offscreen") {
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyhbd.ttc");
    }
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    auto *manager = DeviceManager::instance();
    DeviceManager::DeviceSnapshot oldDetails;
    oldDetails.model = QStringLiteral("Previous phone");
    oldDetails.codename = QStringLiteral("previous-code");
    oldDetails.slot = DeviceManager::Slot::A;
    oldDetails.unlockState = DeviceManager::UnlockState::Unlocked;
    manager->publishSnapshot(oldDetails);
    oldDetails = manager->deviceSnapshot();
    QCOMPARE(window.deviceNameLabel->text(), oldDetails.model);
    window.showDeviceDetails();
    QVERIFY(window.detailsSheet->isVisible());
    std::function<void()> cleanupCompleted;
    DeviceRebootSupport::cleanupToolsForTest() = [&](const QStringList &, QObject *, std::function<void()> done) {
        cleanupCompleted = std::move(done);
    };
    const auto verifyDisconnectedDisplay = [&window] {
        QVERIFY(window.emptyState->isVisible());
        QVERIFY(window.connectedState->isHidden());
        QCOMPARE(window.modePillLabel->text(), QStringLiteral("未连接"));
        QVERIFY(window.detailsSheet->isHidden());
        QVERIFY(!window.detailsButton->isEnabled());
        QVERIFY(!window.rebootSelectButton->isEnabled());
        QVERIFY(!window.executeButton->isEnabled());
        QVERIFY(!window.bootButton->isEnabled());
        QVERIFY(!window.initBootButton->isEnabled());
        QCOMPARE(window.flashNoteLabel->text(), QStringLiteral("等待设备接入"));
        QCOMPARE(window.slotStack->currentWidget(), window.dropZonePage);
        QCOMPARE(window.dropTitleLabel->text(), QStringLiteral("等待设备接入"));
        QCOMPARE(window.footLabel->text(), QStringLiteral("持续检测中 · 设备接入后自动刷新"));
    };

    window.onRebootButtonClicked();
    // These checks intentionally happen before processing events: a click must
    // remove old values before target verification or the reboot command exits.
    verifyDisconnectedDisplay();
    const QString snapshotDir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!adb && !unchanged && !snapshotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshotDir));
        QVERIFY(window.grab().save(snapshotDir + "/device-reboot-disconnected.png"));
    }
    QCOMPARE(window.deviceSerialLabel->text(), QStringLiteral("—"));
    QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("—"));
    QCOMPARE(window.slotValueLabel->text(), QStringLiteral("—"));
    QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("—"));
    QVERIFY(!window.detailsSheet->isVisible());
    QVERIFY(!window.detailsButton->isEnabled());
    window.showDeviceDetails();
    QVERIFY(!window.detailsSheet->isVisible());
    window.onDeviceInfoUpdated(oldDetails);
    verifyDisconnectedDisplay();

    QTRY_VERIFY(bool(cleanupCompleted));
    verifyDisconnectedDisplay();
    QVERIFY(window.isOperationInProgress());
    cleanupCompleted();
    QVERIFY(!window.isOperationInProgress());
    verifyDisconnectedDisplay();

    auto incomplete = oldDetails;
    incomplete.ready = false;
    window.onDeviceInfoUpdated(incomplete);
    auto otherDevice = oldDetails;
    otherDevice.targetSerial = QStringLiteral("other-device");
    window.onDeviceInfoUpdated(otherDevice);
    verifyDisconnectedDisplay();

    auto freshDetails = oldDetails;
    if (!unchanged) {
        freshDetails.model = QStringLiteral("Reconnected phone");
        freshDetails.codename = QStringLiteral("new-code");
        freshDetails.slot = DeviceManager::Slot::B;
    }
    // Publishing identical details must still end the pending display after a
    // same-mode reboot; otherwise the previous snapshot equality guard hides it.
    manager->publishSnapshot(freshDetails);
    QVERIFY(window.connectedState->isVisible());
    QVERIFY(window.emptyState->isHidden());
    QCOMPARE(window.deviceNameLabel->text(), freshDetails.model);
    QCOMPARE(window.codenameValueLabel->text(), freshDetails.codename.toUpper());
    QVERIFY(window.detailsButton->isEnabled());
    QCOMPARE(messages, 0);
}

void DeviceOperationTests::rebootDisplayRestoresDetailsWhenCommandRejected_data()
{
    QTest::addColumn<bool>("adb");
    QTest::addColumn<bool>("commandSent");
    QTest::newRow("adb-target-missing") << true << false;
    QTest::newRow("fastboot-target-missing") << false << false;
    QTest::newRow("adb-reboot-rejected") << true << true;
    QTest::newRow("fastboot-reboot-rejected") << false << true;
}

void DeviceOperationTests::rebootDisplayRestoresDetailsWhenCommandRejected()
{
    QFETCH(bool, adb);
    QFETCH(bool, commandSent);
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    auto *manager = DeviceManager::instance();
    DeviceManager::DeviceSnapshot oldDetails;
    oldDetails.model = QStringLiteral("Unchanged phone");
    oldDetails.codename = QStringLiteral("same-code");
    manager->publishSnapshot(oldDetails);
    if (commandSent) QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-stay"));
    else QVERIFY(putFile(fixturePath + "/mode.txt", "none"));

    window.onRebootButtonClicked();
    QVERIFY(window.emptyState->isVisible());
    QVERIFY(window.connectedState->isHidden());
    QCOMPARE(window.modePillLabel->text(), QStringLiteral("未连接"));
    QCOMPARE(window.slotStack->currentWidget(), window.dropZonePage);
    QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("—"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QVERIFY(window.connectedState->isVisible());
    QVERIFY(window.emptyState->isHidden());
    QCOMPARE(window.deviceNameLabel->text(), oldDetails.model);
    QCOMPARE(window.codenameValueLabel->text(), oldDetails.codename.toUpper());
    QVERIFY(window.detailsButton->isEnabled());
    QVERIFY(!DeviceOperationLease::owner());
    QTRY_COMPARE(messages, 1);
    QCOMPARE(audit().contains(QStringLiteral("\"reboot\"")), commandSent);
}

void DeviceOperationTests::rebootDisplayRemainsEmptyWhileDetectionManuallyPaused()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    auto *manager = DeviceManager::instance();
    DeviceManager::DeviceSnapshot oldDetails;
    oldDetails.model = QStringLiteral("Previous phone");
    oldDetails.codename = QStringLiteral("previous-code");
    manager->publishSnapshot(oldDetails);
    oldDetails = manager->deviceSnapshot();
    manager->setManualPause(true);

    window.onRebootButtonClicked();
    QVERIFY(window.emptyState->isVisible());
    QVERIFY(window.connectedState->isHidden());
    QCOMPARE(window.modePillLabel->text(), QStringLiteral("未连接"));
    QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("—"));
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(manager->manuallyPaused());
    QVERIFY(manager->paused());
    QVERIFY(window.emptyState->isVisible());
    QVERIFY(window.connectedState->isHidden());
    QCOMPARE(window.slotStack->currentWidget(), window.dropZonePage);
    QVERIFY(window.detectionPauseButton->isVisible());
    QVERIFY(window.detectionPauseButton->isEnabled());
    QCOMPARE(window.detectionPauseButton->text(), QStringLiteral("恢复检测"));
    QCOMPARE(window.footLabel->text(), QStringLiteral("检测已暂停 · 点“恢复检测”继续刷新"));
    QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("—"));
    QVERIFY(!window.detailsButton->isEnabled());
    QVERIFY(!window.deviceNameLabel->text().contains(oldDetails.model));

    manager->setManualPause(false);
    manager->m_probe->pollTimer->stop();
    manager->publishSnapshot(oldDetails);
    QVERIFY(window.connectedState->isVisible());
    QVERIFY(window.emptyState->isHidden());
    QCOMPARE(window.codenameValueLabel->text(), oldDetails.codename.toUpper());
    QVERIFY(window.detailsButton->isEnabled());
    QCOMPARE(messages, 0);
}

void DeviceOperationTests::rebootFailureWhileStillInFastbootReportsDecodedAdvice()
{
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-stay"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QTRY_COMPARE(messages, 1);
    // fastboot 的 UTF-8 错误文本必须按 UTF-8 解码，不能再出现 GBK 乱码。
    QVERIFY(lastMessage.contains(QStringLiteral("信号灯超时时间已到")));
    QVERIFY(lastMessage.contains(QStringLiteral("121")));
    QVERIFY(lastMessage.contains(QStringLiteral("仍停留在 Fastboot")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->paused());
}

void DeviceOperationTests::flashRebootCleanupKeepsLeaseUntilComplete_data()
{
    QTest::addColumn<QString>("partition");
    QTest::addColumn<bool>("failed");
    QTest::newRow("boot-success") << QString("boot") << false;
    QTest::newRow("init-boot-success") << QString("init_boot") << false;
    QTest::newRow("boot-reboot-error") << QString("boot") << true;
    QTest::newRow("init-boot-reboot-error") << QString("init_boot") << true;
}

void DeviceOperationTests::flashRebootCleanupKeepsLeaseUntilComplete()
{
    ScopedFlashTimeouts timeouts;
    QFETCH(QString, partition);
    QFETCH(bool, failed);
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    if (failed) QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-reboot"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int cleanups = 0;
    std::function<void()> cleanupCompleted;
    DeviceRebootSupport::cleanupToolsForTest() = [&](const QStringList &names, QObject *, std::function<void()> done) {
        QCOMPARE(names, (QStringList{"adb.exe", "fastboot.exe"}));
        ++cleanups;
        cleanupCompleted = std::move(done);
    };
    QVERIFY(window.beginOperation(DeviceOperationLease::OperationKind::Fastboot));
    window.performFlash(partition, "test.img");
    QTRY_VERIFY_WITH_TIMEOUT(bool(cleanupCompleted), 5000);
    const QString write = QString::fromUtf8(QJsonDocument(QJsonArray{
        "fastboot", "-s", "mock-serial", "flash", partition, "test.img"}).toJson(QJsonDocument::Compact));
    QVERIFY(audit().contains(write));
    QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
    QCOMPARE(cleanups, 1); // getvar/flash must not trigger global cleanup.
    QVERIFY(!window.flashController->currentProcess);
    QVERIFY(window.flashController->isActive());
    QVERIFY(window.isOperationInProgress());
    QCOMPARE(DeviceOperationLease::owner(), &window);
    QVERIFY(DeviceManager::instance()->paused());
    cleanupCompleted();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QVERIFY(!window.flashController->isActive());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->paused());
    QCOMPARE(messages, 0);
}

void DeviceOperationTests::flashRebootCleanupIgnoresCancelledOperation()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    std::function<void()> cleanupCompleted;
    DeviceRebootSupport::cleanupToolsForTest() = [&](const QStringList &, QObject *, std::function<void()> done) {
        cleanupCompleted = std::move(done);
    };
    QVERIFY(window.beginOperation(DeviceOperationLease::OperationKind::Fastboot));
    window.performFlash("boot", "test.img");
    QTRY_VERIFY_WITH_TIMEOUT(bool(cleanupCompleted), 5000);
    window.flashController->cancel();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QString before = audit();
    cleanupCompleted();
    QTest::qWait(100);
    QCOMPARE(audit(), before);
    QVERIFY(!DeviceOperationLease::owner());
    QCOMPARE(messages, 0);
}

void DeviceOperationTests::rebootFailureWithDeviceGoneIsSilent_data()
{
    uniqueTargetReboot_data();
}

void DeviceOperationTests::rebootFailureWithDeviceGoneIsSilent()
{
    QFETCH(bool, adb);
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-reboot"));
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    // 传输报错但设备已经离开原模式：视为重启已生效，不再弹“重启失败”。
    QTest::qWait(200);
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->paused());
}

void DeviceOperationTests::rebootFailureWithUnverifiedStateExplains()
{
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-stay-unverified"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("未能确认设备状态")));
    QVERIFY(lastMessage.contains(QStringLiteral("信号灯超时时间已到")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->paused());
}

void DeviceOperationTests::postFlashRebootFailureWithDeviceGoneIsSilent()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-reboot"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QTest::qWait(200);
    QCOMPARE(messages, 0);
    QVERIFY(audit().contains(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
    QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::multipleDevicesUseSelectedTarget_data()
{
    uniqueTargetReboot_data();
}

void DeviceOperationTests::multipleDevicesUseSelectedTarget()
{
    ScopedFlashTimeouts timeouts;
    QFETCH(bool, adb);
    QVERIFY(putFile(fixturePath + "/mode.txt", adb ? "adb" : "fastboot"));
    QVERIFY(putFile(fixturePath + "/multiple.txt", "yes"));
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    DeviceCheckWindow window;
    window.show();
    QTRY_COMPARE(DeviceManager::instance()->deviceSerials().size(), 2);
    QCOMPARE(DeviceManager::instance()->deviceSerial(), QString("mock-serial"));
    QVERIFY(!DeviceManager::instance()->hasUniqueOperableDevice());

    window.onRebootButtonClicked();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QByteArray reboot = QJsonDocument(QJsonArray{
        adb ? "adb" : "fastboot", "-s", "mock-serial", "reboot"}).toJson(QJsonDocument::Compact);
    QTRY_VERIFY(audit().contains(QString::fromUtf8(reboot)));
    QVERIFY(!audit().contains("other-device"));
    QVERIFY(!DeviceOperationLease::owner());

    // ADB 目标刷写需要先重启到 bootloader；另一台手机仍在线时也必须等待
    // 原目标进入 Fastboot，而不是把目标切换或放弃操作。
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(),
                              DeviceManager::ADB, 5000);
    // 重启后先等设备卡片取得新信息、恢复操作，再发起下一项任务。
    QTRY_VERIFY_WITH_TIMEOUT(window.executeButton->isEnabled(), 5000);
    if (adb) {
        QVERIFY(window.beginOperation());
        window.pendingFlashPartition = "boot";
        window.pendingFlashImage = "boot.img";
        QProcess *process = window.createOperationProcess();
        QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         &window, [&window, process](int code, QProcess::ExitStatus status) {
            window.releaseOperationProcess(process);
            if (code == 0 && status == QProcess::NormalExit) window.waitForFastbootMode();
            else window.finishOperation();
        });
        window.startDeviceCommand(process, DeviceManager::ADB, {"reboot", "bootloader"});
        QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 8000);
        QTRY_VERIFY(audit().contains(
            "[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
        QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
        QVERIFY(!audit().contains("other-device"));
        QVERIFY(!DeviceOperationLease::owner());
        QTRY_COMPARE(DeviceManager::instance()->currentMode(), DeviceManager::ADB);
    }

    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    const QString path = fixturePath + "/multi-target.txt";
    QVERIFY(putFile(path, "contents"));
    QVERIFY(window.transferFiles({path}));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 5000);
    QVERIFY(pushes().contains(QJsonArray{"adb", "-s", "mock-serial", "push", path,
                                       "/sdcard/multi-target.txt"}));
    QVERIFY(!DeviceOperationLease::owner());

    // 维修工具仍要求唯一设备，避免其自身命令落到非预期手机。
    if (adb) {
        RepairWindow repair;
        QVERIFY(!repair.beginAdbOperation());
        QVERIFY(repair.operationSerial.isEmpty());
    }
}

void DeviceOperationTests::physicalTargetChangeStopsOperation_data()
{
    QTest::addColumn<bool>("adb");
    QTest::addColumn<QString>("change");
    for (bool adb : {true, false}) {
        for (const QString &change : {QString("serial"), QString("none"), QString("multiple")})
            QTest::newRow(qPrintable((adb ? QString("adb-") : QString("fastboot-")) + change)) << adb << change;
    }
}

void DeviceOperationTests::physicalTargetChangeStopsOperation()
{
    QFETCH(bool, adb);
    QFETCH(QString, change);
    const bool extraDevice = change == "multiple";
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    DeviceManager::instance()->pauseMonitoring();
    if (change == "serial") QVERIFY(putFile(fixturePath + "/serial.txt", "another-device"));
    else if (change == "none") QVERIFY(putFile(fixturePath + "/mode.txt", "none"));
    else QVERIFY(putFile(fixturePath + "/multiple.txt", "yes"));
    // Cached UI data intentionally still points to the original device.
    QCOMPARE(DeviceManager::instance()->uniqueDeviceSerial(), QString("mock-serial"));
    window.onRebootButtonClicked();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QByteArray reboot = QJsonDocument(QJsonArray{
        adb ? "adb" : "fastboot", "-s", "mock-serial", "reboot"}).toJson(QJsonDocument::Compact);
    if (extraDevice) {
        // 新插入另一台设备不等于目标改变：复用原序列号继续本次操作。
        QVERIFY(audit().contains(QString::fromUtf8(reboot)));
        QVERIFY(!audit().contains("other-device"));
        QVERIFY(!DeviceOperationLease::owner());
        return;
    }
    QVERIFY(!audit().contains("\"reboot\""));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!lastMessage.isEmpty());
    if (adb) {
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "mock-serial");
        DeviceManager::instance()->pauseMonitoring();
        RepairWindow repair;
        QVERIFY(repair.beginAdbOperation());
        repair.repairProcess = ProcessManager::createProcess(&repair);
        repair.startAdbCommand({"reboot"});
        QTRY_VERIFY(repair.operationSerial.isEmpty());
        QVERIFY(repair.buttons[RepairWindow::UsbFix]->isEnabled());
        QVERIFY(!DeviceOperationLease::owner());
        QVERIFY(!audit().contains("\"reboot\""));
    }
}

void DeviceOperationTests::physicalDisconnectStopsFileBatch()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    const QString first = fixturePath + "/first.txt";
    const QString second = fixturePath + "/second.txt";
    QVERIFY(putFile(first, "first"));
    QVERIFY(putFile(second, "second"));
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "disconnect-after-first"));
    QVERIFY(window.transferFiles({first, second}));
    QTRY_VERIFY(!window.isOperationInProgress());
    QCOMPARE(pushes().size(), 1);
    QVERIFY(!DeviceOperationLease::owner());
}
