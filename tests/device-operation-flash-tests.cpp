#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::waitTimeoutReleasesOperation()
{
    DeviceCheckWindow window;
    awaitFastboot(window);
    DeviceManager::instance()->m_currentMode = DeviceManager::ADB;
    QVERIFY(window.beginOperation());
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    window.waitForFastbootMode();
    window.waitCounter = 39;
    QVERIFY(QMetaObject::invokeMethod(window.waitTimer, "timeout", Qt::DirectConnection));
    QVERIFY(!window.isOperationInProgress());
    QVERIFY(!window.waitTimer);
    QVERIFY(window.pendingFlashImage.isEmpty());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::fastbootDelayRemainsExclusive()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    window.waitForFastbootMode();
    QVERIFY(QMetaObject::invokeMethod(window.waitTimer, "timeout", Qt::DirectConnection));
    QVERIFY(!window.waitTimer);
    QVERIFY(window.isOperationInProgress());
    QVERIFY(!window.beginOperation());
    QVERIFY(window.close());
    QVERIFY(!window.isVisible());
    QVERIFY(!window.flashController->currentProcess);
    QTRY_VERIFY_WITH_TIMEOUT(window.flashController->currentProcess && window.flashController->currentProcess->state() == QProcess::Running, 4000);
    QVERIFY(DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::legacyWaitWorksWithApplicationLease()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceCheckWindow window;
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QVERIFY(window.beginOperation());
    QVERIFY(DeviceManager::instance()->m_isPaused);
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    // A completed fake ADB reboot makes the original fixture visible in Fastboot.
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    window.waitForFastbootMode();
    QVERIFY(!DeviceManager::instance()->m_isPaused);
    QVERIFY(DeviceOperationLease::owner() == &window);
    QVERIFY(awaitFlashStarted(window));
    QVERIFY(DeviceManager::instance()->m_isPaused);
    QTRY_VERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
    window.flashController->currentProcess->kill(); // This is the isolated test executable, never a device command.
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::manualPauseAllowsFastbootWait()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceCheckWindow window;
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_isChecking, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    auto *manager = DeviceManager::instance();
    // Stop polling before pausing; manual pause must not prevent the mode-wait
    // from restarting read-only polling with its own lease owner.
    manager->m_checkTimer->stop();
    manager->setManualPause(true);
    QVERIFY(manager->manuallyPaused());
    QVERIFY(manager->m_isPaused);
    QVERIFY(window.canAcceptFileTransfer());
    QVERIFY(window.beginOperation());
    QVERIFY(!window.detectionPauseButton->isEnabled());
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    window.waitForFastbootMode();
    QVERIFY(!manager->m_isPaused);
    QVERIFY(awaitFlashStarted(window));
    QVERIFY(manager->m_isPaused);
    QVERIFY(manager->manuallyPaused());

    const int commandsBefore = deviceCommandCount();
    window.finishOperation();
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(manager->manuallyPaused());
    QVERIFY2(manager->m_isPaused, "finishOperation must not clear manual pause");
    QTest::qWait(1200);
    QCOMPARE(deviceCommandCount(), commandsBefore);

    manager->setManualPause(false);
    QVERIFY(!manager->m_isPaused);
    QTRY_VERIFY_WITH_TIMEOUT(deviceCommandCount() > commandsBefore, 4000);
}

void DeviceOperationTests::flashTransportErrorsAreNotAll121()
{
    DeviceCheckWindow window;
    window.flashController->pendingFlashPartition = "boot";
    window.flashController->flashStep = DeviceFlashController::FlashStep::Write;
    const auto transport = DeviceFlashController::FlashFailure::Transport;
    const QString disconnected = window.flashController->flashFailureMessage(transport,
        QStringLiteral("AdbWriteEndpointSync failed: device disconnected (31)"), false, false);
    QVERIFY(!disconnected.contains(QStringLiteral("Windows 错误 121")));
    const QString timeout = window.flashController->flashFailureMessage(transport,
        QStringLiteral("AdbWriteEndpointSync failed: (121)"), false, false);
    QVERIFY(timeout.contains(QStringLiteral("Windows 错误 121")));
    const QString appTimeout = window.flashController->flashFailureMessage(transport, QString(), false, true);
    QVERIFY(appTimeout.contains(QStringLiteral("应用已中止等待")));
    const QString waiting = window.flashController->flashFailureMessage(transport,
        QStringLiteral("< waiting for mock-serial >"), false, false);
    QVERIFY(waiting.contains(QStringLiteral("未连接到目标设备")));
}

void DeviceOperationTests::flashDiagnosticsKeepFirstFailure()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "no-adb"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int prompts = 0;
    window.flashRetryPromptForTest = [&prompts]() { return ++prompts == 1; };
    QVERIFY(window.beginOperation());
    window.performFlash("init_boot", "init_boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QVERIFY(window.flashController->firstCommandFailure.contains(QStringLiteral("fastboot flash init_boot")));
    QVERIFY(window.flashController->firstCommandFailure.contains(QStringLiteral("(121)")));
    QVERIFY(window.flashController->firstCommandFailure.contains(QStringLiteral("exit=1")));
    QVERIFY(window.lastFlashPromptTextForTest.contains(QStringLiteral("首次失败记录")));
    QVERIFY(window.lastFlashPromptTextForTest.contains(window.flashController->firstCommandFailure));
}

void DeviceOperationTests::interruptedMonitorPreventsFlash()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    auto *manager = DeviceManager::instance();
    manager->m_checkTimer->stop();
    QVERIFY(putFile(fixturePath + "/getvar-behavior.txt", "hang"));
    manager->updateDeviceInfo();
    QTRY_COMPARE(manager->m_infoProcess->state(), QProcess::Running);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 5000);
    QVERIFY(!QFile::exists(fixturePath + "/flash-started.txt"));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::externalFastbootBlocksLaterCommands_data()
{
    QTest::addColumn<int>("stage");
    QTest::newRow("preflight") << int(DeviceFlashController::FlashStep::ProductProbe);
    QTest::newRow("recovery") << int(DeviceFlashController::FlashStep::RecoveryReboot);
    QTest::newRow("after-write") << int(DeviceFlashController::FlashStep::PostReboot);
}

void DeviceOperationTests::externalFastbootBlocksLaterCommands()
{
    QFETCH(int, stage);
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.flashController->operationInProgress = true;
    window.flashController->taskContext = new QObject(window.flashController);
    window.flashController->operationSerial = window.operationSerial;
    window.flashController->pendingFlashPartition = "boot";
    window.flashController->flashStep = DeviceFlashController::FlashStep(stage);
    QVERIFY(putFile(fixturePath + "/devices-delay-ms.txt", "2000"));
    QProcess external;
    external.setWorkingDirectory(fixturePath);
    external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "devices"});
    QVERIFY(external.waitForStarted(3000));
    QTRY_VERIFY(DeviceManager::instance()->externalFastbootRunning());
    bool advanced = false;
    window.flashController->runFastbootCommand({"reboot"}, 1000, 1000, QString(),
        [&advanced](const DeviceFlashController::FastbootCommandResult &) { advanced = true; });
    QVERIFY(!window.isOperationInProgress());
    QVERIFY(!advanced);
    QVERIFY(!audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!DeviceOperationLease::owner());
    if (stage == int(DeviceFlashController::FlashStep::PostReboot))
        QVERIFY(lastMessage.contains(QStringLiteral("镜像已写入")));
    else
        QVERIFY(lastMessage.contains(QStringLiteral("其他终端")));
    QVERIFY(external.waitForFinished(5000));
}

void DeviceOperationTests::flashTransportFailureRecoversAndRetries()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-second"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("init_boot", "init_boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 2);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashSystemRecoveryAfterQuickRetryFails()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    const int rebootCount = audit().count(QStringLiteral(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
    QCOMPARE(rebootCount, 2);
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashSystemRecoveryTolerates121Delivery()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "deliver-121-once"));
    QVERIFY(putFile(fixturePath + "/adb-reboot-behavior.txt", "deliver-121"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashSystemRecoveryNoAdbShowsManualSteps()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "no-adb"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int prompts = 0;
    window.flashRetryPromptForTest = [&prompts]() { return ++prompts == 1; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 2);
    QCOMPARE(prompts, 2);
    QVERIFY(window.lastFlashPromptTextForTest.contains(QStringLiteral("USB 调试")));
    QVERIFY(!audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashBlockedWhileExternalFastbootRuns()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(putFile(fixturePath + "/devices-delay-ms.txt", "2000"));
    QProcess external;
    external.setWorkingDirectory(fixturePath);
    external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "devices"});
    QVERIFY(external.waitForStarted(3000));
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 0);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("其他终端")));
    QVERIFY(external.waitForFinished(5000));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashPreflightHangSkipsWrite()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(putFile(fixturePath + "/getvar-behavior.txt", "hang-once"));
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("init_boot", "init_boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QVERIFY(readFile(fixturePath + "/getvar-attempts.txt").toInt() >= 2);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashWatchdogTimesOut()
{
    ScopedFlashTimeouts timeouts;
    timeouts.set("ORANGE_FLASH_IDLE_TIMEOUT_MS", "600");
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("不是设备返回的 121")));
    QVERIFY(!lastMessage.contains(QStringLiteral("USB 写入超时（Windows 错误 121）")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashWithoutFinishedFails()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "no-finish"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("Finished")));
    QVERIFY(!audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashRemoteLockedDoesNotRetry()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "remote-locked"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QVERIFY(!audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("已解锁")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashNoInfiniteRetry()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "fail-121"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int prompts = 0;
    window.flashRetryPromptForTest = [&prompts]() { return ++prompts <= 1; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QCOMPARE(prompts, 2);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashManualRetryRunsAgain()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-fourth"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 4);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashWaitsForPreflight()
{
    ScopedFlashTimeouts timeouts;
    timeouts.set("ORANGE_FASTBOOT_PROBE_TIMEOUT_MS", "3000");
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(putFile(fixturePath + "/getvar-behavior.txt", "slow"));
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTest::qWait(400);
    QVERIFY(!QFile::exists(fixturePath + "/flash-started.txt"));
    QVERIFY(awaitFlashStarted(window));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashSuspendsUsbCastAndResumesOnAdb()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    DeviceCheckWindow window;
    awaitAdb(window);
    ScreenCastController cast;
    cast.toggle();
    QTRY_COMPARE(cast.state(), ScreenCastController::Streaming);
    QTRY_COMPARE(scrcpyCommandCount(), 1);

    QVERIFY(window.beginOperation(DeviceOperationLease::OperationKind::Fastboot));
    QTRY_COMPARE(cast.state(), ScreenCastController::WaitingForDevice);
    QCOMPARE(scrcpyCommandCount(), 1);

    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    DeviceManager::instance()->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);

    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "mock-serial");
    QTRY_COMPARE_WITH_TIMEOUT(cast.state(), ScreenCastController::Streaming, 3000);
    QTRY_COMPARE(scrcpyCommandCount(), 2);
    cast.stop();
    QTRY_COMPARE(cast.state(), ScreenCastController::Idle);
}

void DeviceOperationTests::flashControllerRequiresLease()
{
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner, otherOwner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&otherOwner); });
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);

    QVERIFY(!controller.start(&owner, "mock-serial", "boot", "boot.img"));
    QVERIFY(DeviceOperationLease::acquire(&otherOwner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    QVERIFY(!controller.start(&owner, "mock-serial", "boot", "boot.img"));
    QVERIFY(!controller.start(nullptr, "mock-serial", "boot", "boot.img"));
    QVERIFY(!controller.isActive());
    QVERIFY(!controller.currentProcess);
    QCOMPARE(finished.count(), 0);
    QVERIFY(audit().isEmpty());
    QCOMPARE(DeviceOperationLease::owner(), &otherOwner);
}

void DeviceOperationTests::flashControllerRestartIgnoresOldWork_data()
{
    QTest::addColumn<int>("cancelAt");
    QTest::newRow("settle-timer") << 0;
    QTest::newRow("first-progress") << 1;
    QTest::newRow("probe-command-progress") << 2;
    QTest::newRow("write-command-progress") << 3;
}

void DeviceOperationTests::flashControllerRestartIgnoresOldWork()
{
    QFETCH(int, cancelAt);
    ScopedFlashTimeouts timeouts;
    timeouts.set("ORANGE_FASTBOOT_SETTLE_MS", "250");
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);
    bool cancelIssued = false, restarted = false, idleAtFinished = false;
    int completions = 0, probeLabels = 0, writeLabels = 0;
    connect(&controller, &DeviceFlashController::finished, this,
            [&](DeviceFlashController::MessageKind, const QString &, const QString &) {
        if (++completions != 1) return;
        idleAtFinished = !controller.isActive() && !controller.currentProcess;
        // Exercise direct signal reentrancy: the old stack must not mutate this task.
        restarted = controller.start(&owner, "mock-serial", "init_boot", "replacement.img");
    });
    connect(&controller, &DeviceFlashController::progressChanged, this, [&](const QString &text) {
        if (cancelIssued || cancelAt == 0) return;
        if (text == QStringLiteral("正在检查 Fastboot 通道…")) ++probeLabels;
        if (text == QStringLiteral("正在刷入 Boot 分区…")) ++writeLabels;
        if ((cancelAt == 1 && probeLabels == 1)
            || (cancelAt == 2 && probeLabels == 2)
            || (cancelAt == 3 && writeLabels == 2)) {
            cancelIssued = true;
            controller.cancel();
        }
    });

    QVERIFY(controller.start(&owner, "mock-serial", "boot", "obsolete.img"));
    if (cancelAt == 0) {
        QTest::qWait(80); // Let channel drain finish while the settle timer remains pending.
        QVERIFY(controller.isActive());
        QVERIFY(!controller.currentProcess);
        QVERIFY(audit().isEmpty());
        cancelIssued = true;
        controller.cancel();
    }
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 8000);
    QVERIFY(cancelIssued);
    QVERIFY(restarted);
    QVERIFY(idleAtFinished);
    QVERIFY(!controller.isActive());
    QVERIFY(!ProcessManager::hasPendingDeviceReleases());
    const QString commands = audit();
    QVERIFY2(!commands.contains("obsolete.img"), qPrintable(commands));
    QCOMPARE(commands.count(QStringLiteral(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"init_boot\",\"replacement.img\"]")), 1);
    QVERIFY(!commands.contains(QStringLiteral("\"-s\",\"\"")));
    QCOMPARE(DeviceOperationLease::owner(), &owner);
}

void DeviceOperationTests::flashControllerIgnoresStaleConfirmations()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "fail-121"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);
    QList<quint64> requests;
    connect(&controller, &DeviceFlashController::confirmationRequested, this,
            [&](quint64 id, const QString &, const QString &, const QString &, const QString &) {
        requests.append(id);
    });
    QVERIFY(controller.start(&owner, "mock-serial", "boot", "obsolete.img"));
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, 5000);
    const quint64 oldRequest = requests.first();
    controller.cancel();
    QTRY_COMPARE(finished.count(), 1);

    QVERIFY(controller.start(&owner, "mock-serial", "init_boot", "replacement.img"));
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 2, 5000);
    const quint64 currentRequest = requests.last();
    QVERIFY(currentRequest != 0 && currentRequest != oldRequest);
    const QString before = audit();
    controller.confirm(oldRequest, true);
    controller.confirm(oldRequest, false);
    controller.confirm(0, true);
    QTest::qWait(100);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(controller.pendingRequestId, currentRequest);
    QCOMPARE(audit(), before);

    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    controller.confirm(currentRequest, true);
    controller.confirm(currentRequest, true);
    controller.confirm(currentRequest, false);
    QVERIFY(controller.isActive());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000);
    QCOMPARE(requests.size(), 2);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QCOMPARE(audit().count(QStringLiteral("\"reboot-bootloader\"")), 1);
    QCOMPARE(audit().count(QStringLiteral("\"obsolete.img\"")), 1);
    QCOMPARE(audit().count(QStringLiteral("\"replacement.img\"")), 2);
    QVERIFY(!controller.isActive());
}

void DeviceOperationTests::flashControllerCancelWaitsForProcess()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "hang"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);
    QVERIFY(controller.start(&owner, "mock-serial", "boot", "boot.img"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(fixturePath + "/flash-started.txt"), 5000);
    QPointer<QProcess> process = controller.currentProcess;
    QVERIFY(process && process->state() == QProcess::Running);
    bool stoppedAtFinished = false;
    connect(&controller, &DeviceFlashController::finished, this,
            [&](DeviceFlashController::MessageKind, const QString &, const QString &) {
        stoppedAtFinished = (!process || process->state() == QProcess::NotRunning)
            && !ProcessManager::hasPendingDeviceReleases();
    });
    controller.cancel();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY(stoppedAtFinished);
    QVERIFY(!controller.isActive());
    QVERIFY(!controller.currentProcess);
    QVERIFY(!controller.taskContext);
    QVERIFY(!audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QCOMPARE(DeviceOperationLease::owner(), &owner);
}

void DeviceOperationTests::flashControllerStopsPresenceProbe_data()
{
    QTest::addColumn<bool>("destroyController");
    QTest::newRow("cancel") << false;
    QTest::newRow("destroy") << true;
}

void DeviceOperationTests::flashControllerStopsPresenceProbe()
{
    QFETCH(bool, destroyController);
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "fail-121"));
    QVERIFY(putFile(fixturePath + "/devices-delay-ms.txt", "30000"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    std::unique_ptr<DeviceFlashController> controller(new DeviceFlashController);
    QSignalSpy finished(controller.get(), &DeviceFlashController::finished);
    connect(controller.get(), &DeviceFlashController::confirmationRequested, this,
            [&](quint64 id, const QString &, const QString &, const QString &, const QString &) {
        controller->confirm(id, true);
    });
    const auto existingProcesses = ProcessManager::managedProcesses();
    QVERIFY(controller->start(&owner, "mock-serial", "boot", "boot.img"));
    QTRY_VERIFY_WITH_TIMEOUT(audit().contains(QStringLiteral("[\"fastboot\",\"devices\"]")), 7000);
    QPointer<QProcess> probe;
    QVERIFY(controller->taskContext);
    // Presence probes outlive their callback context until async disposal finishes.
    for (const QPointer<QProcess> &process : ProcessManager::managedProcesses()) {
        if (process && !existingProcesses.contains(process)
            && process->arguments() == QStringList{QStringLiteral("devices")}) probe = process;
    }
    QVERIFY(probe && probe->state() == QProcess::Running);
    bool stoppedAtFinished = false;
    connect(controller.get(), &DeviceFlashController::finished, this,
            [&](DeviceFlashController::MessageKind, const QString &, const QString &) {
        stoppedAtFinished = (!probe || probe->state() == QProcess::NotRunning)
            && !ProcessManager::hasPendingDeviceReleases();
    });
    if (destroyController) controller.reset();
    else controller->cancel();
    QTRY_VERIFY_WITH_TIMEOUT(!probe || probe->state() == QProcess::NotRunning, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasPendingDeviceReleases(), 5000);
    if (destroyController) QCOMPARE(finished.count(), 0);
    else {
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(stoppedAtFinished);
        QVERIFY(!controller->isActive());
    }
    QTest::qWait(100);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QCOMPARE(audit().count(QStringLiteral("[\"fastboot\",\"devices\"]")), 1);
    QVERIFY(!audit().contains(QStringLiteral("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]")));
}
