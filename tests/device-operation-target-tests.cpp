#include "device-operation-tests.h"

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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
