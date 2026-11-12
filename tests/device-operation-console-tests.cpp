#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::openCmdWithoutDeviceOrLease()
{
    DeviceManager::instance()->setDetectedDevice(DeviceManager::None, {});
    DeviceCheckWindow window;
    QVERIFY(window.cmdButton->isEnabled());
    QObject operation;
    QVERIFY(DeviceOperationLease::acquire(&operation));
    // 无设备且设备通道被占用时仍应打开 CMD；缺少 CMD.bat 是唯一阻止原因。
    window.cmdButton->click();
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("找不到 CMD.bat")));
    QVERIFY(!lastMessage.contains(QStringLiteral("无法打开 CMD")));
    QVERIFY(!lastMessage.contains(QStringLiteral("未检测到")));
    QVERIFY(!DeviceManager::instance()->consoleSessionActive());
    QVERIFY(!window.cmdProcess);
    DeviceOperationLease::release(&operation);
}

void DeviceOperationTests::cmdWindowKeepsDetectionAndAllowsOperations()
{
    DeviceCheckWindow window;
    window.show();
    // 本用例验证轮询仍在运行，不能使用会停掉 checkTimer 的 awaitFastboot。
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(),
                              DeviceManager::Fastboot, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_isChecking, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    window.updateUIForMode(DeviceManager::Fastboot);
    QVERIFY(writeFakeCmdBat());
    window.cmdUseNewConsoleForTest = false;
    window.cmdButton->click();
    QTRY_VERIFY_WITH_TIMEOUT(window.cmdProcess
                             && window.cmdProcess->state() == QProcess::Running, 5000);

    auto *manager = DeviceManager::instance();
    QVERIFY(manager->consoleSessionActive());
    QVERIFY(!manager->m_isPaused);
    QCOMPARE(window.modePillLabel->text(), QStringLiteral("Fastboot 模式"));
    QCOMPARE(window.deviceLinkLabel->text(), QStringLiteral("Fastboot · USB"));
    QCOMPARE(window.footLabel->text(), QStringLiteral("CMD 已打开 · 检测继续运行"));
    QCOMPARE(window.flashNoteLabel->text(),
             QStringLiteral("CMD 已打开 · 刷写时勿在终端执行命令"));
    QVERIFY(!window.cmdButton->isEnabled());
    QVERIFY(window.detectionPauseButton->isEnabled());
    QVERIFY(window.rebootSelectButton->isEnabled());
    QVERIFY(window.executeButton->isEnabled());
    QVERIFY(window.bootButton->isEnabled());
    QVERIFY(window.initBootButton->isEnabled());

    const int commandsDuring = deviceCommandCount();
    QTest::qWait(2500);
    QVERIFY(deviceCommandCount() > commandsDuring);

    QVERIFY(window.beginOperation());
    QVERIFY(manager->m_isPaused);
    window.finishOperation();
    QVERIFY(!window.isOperationInProgress());
    QTRY_VERIFY(!manager->m_isPaused);

    QPointer<QProcess> process = window.cmdProcess;
    QVERIFY(process);
    process->kill();
    QTRY_VERIFY(!window.cmdProcess);
    QTRY_VERIFY(!manager->consoleSessionActive());
    QVERIFY(!manager->m_isPaused);
    QVERIFY(window.cmdButton->isEnabled());
    QVERIFY(window.executeButton->isEnabled());
}

void DeviceOperationTests::cmdWindowKeepsAdbTransferAvailable()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    QVERIFY(window.canAcceptFileTransfer());
    QVERIFY(writeFakeCmdBat());
    window.cmdUseNewConsoleForTest = false;
    window.cmdButton->click();
    QTRY_VERIFY_WITH_TIMEOUT(window.cmdProcess
                             && window.cmdProcess->state() == QProcess::Running, 5000);
    QVERIFY(DeviceManager::instance()->consoleSessionActive());
    QVERIFY(window.canAcceptFileTransfer());

    QPointer<QProcess> process = window.cmdProcess;
    process->kill();
    QTRY_VERIFY(!window.cmdProcess);
    QVERIFY(window.canAcceptFileTransfer());
}

void DeviceOperationTests::cmdSessionKeepsLastDetailsAndRejectsDuplicate()
{
    DeviceCheckWindow window;
    awaitFastboot(window);
    QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("mock"));
    QCOMPARE(window.slotValueLabel->text(), QStringLiteral("a"));
    QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));
    QVERIFY(writeFakeCmdBat());
    window.cmdUseNewConsoleForTest = false;
    window.cmdButton->click();
    QTRY_VERIFY_WITH_TIMEOUT(window.cmdProcess
                             && window.cmdProcess->state() == QProcess::Running, 5000);
    QCOMPARE(window.modePillLabel->text(), QStringLiteral("Fastboot 模式"));
    QCOMPARE(window.deviceLinkLabel->text(), QStringLiteral("Fastboot · USB"));
    QVERIFY(window.executeButton->isEnabled());
    QVERIFY(window.detectionPauseButton->isEnabled());
    QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("mock"));
    QCOMPARE(window.slotValueLabel->text(), QStringLiteral("a"));
    QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));

    QPointer<QProcess> process = window.cmdProcess;
    window.onOpenCmdClicked();
    QCOMPARE(window.cmdProcess, process.data());
    QTRY_VERIFY(messages > 0);
    window.hide();
    QTest::qWait(100);
    QCOMPARE(window.cmdProcess, process.data());
    QVERIFY(DeviceManager::instance()->consoleSessionActive());
    window.show();
    process->kill();
    QTRY_VERIFY(!window.cmdProcess);
    QTRY_VERIFY(!DeviceManager::instance()->consoleSessionActive());
}

void DeviceOperationTests::cmdSessionSurvivesHideAndDestruction()
{
    auto *window = new DeviceCheckWindow;
    awaitFastboot(*window);
    QVERIFY(writeFakeCmdBat());
    window->cmdUseNewConsoleForTest = false;
    window->cmdButton->click();
    QTRY_VERIFY_WITH_TIMEOUT(window->cmdProcess
                             && window->cmdProcess->state() == QProcess::Running, 5000);
    QPointer<QProcess> process = window->cmdProcess;
    QVERIFY(DeviceManager::instance()->consoleSessionActive());
    delete window;
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QTRY_VERIFY(!process);
    QTRY_VERIFY(!DeviceManager::instance()->consoleSessionActive());
    QTRY_VERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::cmdWindowLeaseReleaseResumesDetection()
{
    DeviceCheckWindow window;
    awaitFastboot(window);
    QObject operation;
    QVERIFY(DeviceOperationLease::acquire(&operation));
    QVERIFY(DeviceManager::instance()->m_isPaused);
    QVERIFY(writeFakeCmdBat());
    window.cmdUseNewConsoleForTest = false;
    window.cmdButton->click();
    QTRY_VERIFY_WITH_TIMEOUT(window.cmdProcess
                             && window.cmdProcess->state() == QProcess::Running, 5000);
    QVERIFY(DeviceManager::instance()->consoleSessionActive());
    QVERIFY(DeviceManager::instance()->m_isPaused);

    DeviceOperationLease::release(&operation);
    DeviceManager::instance()->resumeMonitoring(); // 模拟 main.cpp 的 changed(false)
    QVERIFY(DeviceManager::instance()->consoleSessionActive());
    QVERIFY(!DeviceManager::instance()->m_isPaused);

    QPointer<QProcess> process = window.cmdProcess;
    process->kill();
    QTRY_VERIFY(!window.cmdProcess);
    QTRY_VERIFY(!DeviceManager::instance()->consoleSessionActive());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::secondWindowCannotOpenCmd()
{
    DeviceCheckWindow first;
    awaitFastboot(first);
    QVERIFY(writeFakeCmdBat());
    first.cmdUseNewConsoleForTest = false;
    first.cmdButton->click();
    QTRY_VERIFY_WITH_TIMEOUT(first.cmdProcess
                             && first.cmdProcess->state() == QProcess::Running, 5000);
    QPointer<QProcess> firstProcess = first.cmdProcess;

    {
        DeviceCheckWindow second;
        QVERIFY(!second.cmdButton->isEnabled());
        second.onOpenCmdClicked();
        QVERIFY(!second.cmdProcess);
        QCOMPARE(first.cmdProcess, firstProcess.data());
    }
    QVERIFY(DeviceManager::instance()->consoleSessionActive());
    QCOMPARE(first.cmdProcess, firstProcess.data());

    firstProcess->kill();
    QTRY_VERIFY(!first.cmdProcess);
    QTRY_VERIFY(!DeviceManager::instance()->consoleSessionActive());
}
