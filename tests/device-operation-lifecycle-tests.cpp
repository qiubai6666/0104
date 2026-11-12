#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::openListMenuAndSingleWindow()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OpenList]->click();
    auto *first=repair.openListWindow; QVERIFY(first); QVERIFY(first->isVisible());
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    repair.buttons[RepairWindow::OpenList]->click(); QCOMPARE(repair.openListWindow,first);
    QCloseEvent close; QApplication::sendEvent(first,&close); QVERIFY(close.isAccepted());
    QVERIFY(repair.toolWorkspace->closeTool(first)); QVERIFY(!first->isVisible());
    repair.buttons[RepairWindow::OpenList]->click(); QCOMPARE(repair.openListWindow,first); QVERIFY(first->isVisible());
    QObject operation(first); QVERIFY(DeviceOperationLease::acquire(&operation));
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(!repair.toolWorkspace->closeTool(first));
    QVERIFY(DeviceOperationLease::busyFor(&repair));
    DeviceOperationLease::release(&operation);
    QVERIFY(repair.toolWorkspace->closeTool(first));
}

void DeviceOperationTests::openListApplicationExit_data()
{
    QTest::addColumn<QString>("state");
    for (const QString &state : {QString("visible"), QString("minimized"), QString("hidden"),
             QString("busy"), QString("download"), QString("install"), QString("transfer"),
             QString("quit"), QString("quit-repeat"), QString("quit-busy"),
             QString("locked-file"), QString("large-directory"),
             QString("wireless-connect"), QString("wireless-reconnect")})
        QTest::newRow(qPrintable(state)) << state;
}

void DeviceOperationTests::openListApplicationExit()
{
    QFETCH(QString, state);
    // 退出清理只允许作用于本次测试的桌面隔离目录，绝不触碰真实桌面。
    const QString desktop = fixturePath + "/desktop";
    QVERIFY(QDir().mkpath(desktop + "/Tools Folder"));
    QVERIFY(putFile(desktop + "/Tools Folder/leftover.txt", "leftover"));
    QVERIFY(putFile(desktop + "/keep.txt", "keep"));
    QProcess child;
    child.setWorkingDirectory(fixturePath);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("ORANGE_TOOLS_DESKTOP_ROOT"), desktop);
    child.setProcessEnvironment(environment);
    child.start(QCoreApplication::applicationFilePath(), {"--exit-helper", state, fixturePath});
    QVERIFY(child.waitForFinished(25000));
    const QByteArray output = child.readAllStandardOutput() + child.readAllStandardError();
    QVERIFY2(child.exitStatus() == QProcess::NormalExit, output.constData());
    QVERIFY2(child.exitCode() == 0,
             qPrintable(QStringLiteral("Exit helper returned %1: %2")
                            .arg(child.exitCode()).arg(QString::fromLocal8Bit(output))));
    QCOMPARE(readFile(fixturePath + "/exit-result.txt"), QByteArray("all windows closed"));
    if (state == "busy" || state == "quit-busy")
        QCOMPARE(readFile(fixturePath + "/busy-result.txt"), QByteArray("exit blocked"));
    QVERIFY2(!QFileInfo::exists(desktop + "/Tools Folder"), "exit must remove desktop Tools Folder");
    QVERIFY2(QFileInfo::exists(desktop + "/keep.txt"), "exit must not delete unrelated desktop files");
    const auto report = QJsonDocument::fromJson(readFile(fixturePath + "/shutdown-result.json")).object();
    QVERIFY2(!report.isEmpty(), output.constData());
    QCOMPARE(report.value("prepare_calls").toInt(), 1);
    QVERIFY(report.value("late_lease_rejected").toBool());
    QVERIFY(report.value("processes_stopped_before_cleanup").toBool());
    QVERIFY(report.value("workers_stopped_before_cleanup").toBool());
    QVERIFY(report.value("removed").toArray().size() >= 1);
    if (state == "locked-file") {
        QVERIFY(!report.value("failed").toArray().isEmpty());
        QCOMPARE(readFile(fixturePath + "/exit-resources/locked.bin"), QByteArray("keep locked contents"));
    } else {
        QVERIFY2(report.value("failed").toArray().isEmpty(),
                 QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
        QVERIFY(!QFileInfo::exists(fixturePath + "/exit-resources"));
    }
    if (state == "large-directory")
        QVERIFY2(report.value("cleanup_heartbeats").toInt() >= 2,
                 "The UI event loop must keep responding during recursive cleanup");
    if (state == "install" || state == "transfer" || state.startsWith("wireless-")) {
        QVERIFY(report.value("active_process_seen").toBool());
        QVERIFY(report.value("active_process_stopped").toBool());
        QCOMPARE(report.value("commands_after_exit_request").toInt(), 0);
    }
}

void DeviceOperationTests::repeatedActionsKeepRunningFlash()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", fixturePath + "/boot.img");
    QVERIFY(awaitFlashStarted(window));
    const QPointer<QProcess> original = window.flashController->currentProcess;
    const qint64 pid = original->processId();
    window.onRebootButtonClicked();
    window.onFlashBootClicked();
    window.onFlashInitBootClicked();
    window.performFlash("init_boot", "another.img");
    window.onDeviceModeChanged(DeviceManager::ADB);
    QCOMPARE(window.flashController->currentProcess, original.data());
    QCOMPARE(original->processId(), pid);
    QCOMPARE(original->state(), QProcess::Running);
    QVERIFY(window.isOperationInProgress());
    QVERIFY(!window.executeButton->isEnabled());
    QVERIFY(!window.bootButton->isEnabled());
    QVERIFY(!window.initBootButton->isEnabled());
    QVERIFY(!window.cmdButton->isEnabled());
}

void DeviceOperationTests::windowCloseCannotInterruptFlash()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.show();
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QVERIFY(awaitFlashStarted(window));
    QPointer<QProcess> running = window.flashController->currentProcess;
    QVERIFY(window.close());
    QVERIFY(!window.isVisible());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(running);
    QCOMPARE(DeviceOperationLease::owner(), &window);
    window.show();
    QCOMPARE(window.flashController->currentProcess, running.data());
    QCOMPARE(window.flashController->currentProcess->state(), QProcess::Running);
    QVERIFY(DeviceManager::instance()->paused());
    window.flashController->currentProcess->kill(); // 仅结束本测试的模拟进程，覆盖失败收尾。
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(!DeviceManager::instance()->paused());
    QVERIFY(window.close());
    // Hiding emitted no warning; only the fake-process failure did.
    QVERIFY(messages >= 1);
}

void DeviceOperationTests::menuToggleAndExitCannotInterruptFlash()
{
    ScopedFlashTimeouts timeouts;
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::DeviceCheck]->click();
    QPointer<DeviceCheckWindow> window = menu.deviceCheckWindow;
    QVERIFY(window);
    awaitFastboot(*window);
    QVERIFY(window->beginOperation());
    window->performFlash("boot", "boot.img");
    QVERIFY(awaitFlashStarted(*window));
    QPointer<QProcess> running = window->flashController->currentProcess;
    menu.buttons[MenuWidget::DeviceCheck]->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(menu.deviceCheckWindow, window.data());
    QVERIFY(!window->isVisible());
    QCOMPARE(window->flashController->currentProcess, running.data());
    QCOMPARE(running->state(), QProcess::Running);
    QCOMPARE(DeviceOperationLease::owner(), window.data());
    QCOMPARE(messages, 0);
    menu.buttons[MenuWidget::DeviceCheck]->click();
    QVERIFY(window->isVisible());
    QCOMPARE(menu.deviceCheckWindow, window.data());
    menu.cleanupAndExit();
    QVERIFY(!menu.close());
    QVERIFY(menu.isVisible());
    QCOMPARE(running->state(), QProcess::Running);
    QVERIFY(messages >= 1); // Explicit application exit still warns/blocks.
    window->flashController->currentProcess->kill();
    QTRY_VERIFY(!window->isOperationInProgress());
    menu.buttons[MenuWidget::DeviceCheck]->click();
    QVERIFY(!window->isVisible());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(window);
    menu.buttons[MenuWidget::DeviceCheck]->click();
    QCOMPARE(menu.deviceCheckWindow, window.data());
    QVERIFY(window->isVisible());
}

void DeviceOperationTests::repairMenuCanHideAndResume_data()
{
    QTest::addColumn<int>("operationKind");
    QTest::newRow("xiaomi-flash") << 0;
    QTest::newRow("ouga-flash") << 1;
    QTest::newRow("repair-owned-operation") << 2;
}

void DeviceOperationTests::repairMenuCanHideAndResume()
{
    QFETCH(int, operationKind);
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::RepairTools]->click();
    QPointer<RepairWindow> repair = menu.repairWindow;
    QVERIFY(repair);
    QWidget *operationWindow = repair;
    if (operationKind != 2) {
        repair->buttons[operationKind == 0 ? RepairWindow::XiaomiFlash : RepairWindow::OugaFlash]->click();
        operationWindow = operationKind == 0 ? static_cast<QWidget *>(repair->xiaomiWindow)
                                            : static_cast<QWidget *>(repair->ougaWindow);
    }
    QVERIFY(operationWindow);
    QPointer<QWidget> flashWindow = operationKind == 2 ? nullptr : operationWindow;
    QObject *owner = operationKind == 2 ? static_cast<QObject *>(repair.data()) : new QObject(operationWindow);
    QVERIFY(DeviceOperationLease::acquire(owner));
    QPointer<QProcess> process = ProcessManager::createProcess(operationWindow);
    process->start(ResourceExtractor::getFastbootPath(), {"flash", "boot", "test.img"});
    QTRY_COMPARE(process->state(), QProcess::Running);
    menu.buttons[MenuWidget::RepairTools]->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(repair); QVERIFY(process);
    QVERIFY(!repair->isVisible());
    QCOMPARE(menu.repairWindow, repair.data());
    QCOMPARE(process->state(), QProcess::Running);
    QCOMPARE(DeviceOperationLease::owner(), owner);
    QCOMPARE(messages, 0);
    if (flashWindow) QVERIFY(flashWindow->isVisible());
    menu.buttons[MenuWidget::RepairTools]->click();
    QCOMPARE(menu.repairWindow, repair.data());
    QVERIFY(repair->isVisible());
    QVERIFY(repair->close()); // Native Close also retains an active submenu.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(repair); QVERIFY(!repair->isVisible());
    QCOMPARE(process->state(), QProcess::Running);
    QCOMPARE(DeviceOperationLease::owner(), owner);
    if (flashWindow) {
        QVERIFY(!flashWindow->close()); // The actual flashing window stays protected.
        menu.buttons[MenuWidget::RepairTools]->click();
        repair->buttons[operationKind == 0 ? RepairWindow::XiaomiFlash : RepairWindow::OugaFlash]->click();
        QCOMPARE(operationKind == 0 ? static_cast<QWidget *>(repair->xiaomiWindow)
                                   : static_cast<QWidget *>(repair->ougaWindow), flashWindow.data());
    }
    QVERIFY(!menu.close());
    menu.cleanupAndExit();
    QCOMPARE(process->state(), QProcess::Running);
    process->kill(); // Only our isolated fake fastboot, never a real device.
    QVERIFY(process->waitForFinished(3000));
    DeviceOperationLease::release(owner);
    if (operationKind != 2) delete owner;
    if (flashWindow) {
        delete flashWindow.data();
        repair->xiaomiWindow = nullptr; repair->ougaWindow = nullptr;
    }
}

void DeviceOperationTests::hiddenDeviceCheckDoesNotKeepFastbootMonitoring()
{
    auto *manager = DeviceManager::instance();
    DeviceCheckWindow window;
    QCOMPARE(manager->m_fullModeRefCount, 0);
    QVERIFY(!manager->m_probe->pollTimer->isActive());
    awaitFastboot(window);
    QCOMPARE(manager->m_fullModeRefCount, 1);
    window.show();
    QCOMPARE(manager->m_fullModeRefCount, 1);
    window.hide();
    QCOMPARE(manager->m_fullModeRefCount, 0);
    QVERIFY(!manager->m_probe->pollTimer->isActive());
    const QString before = audit();
    QTest::qWait(1100);
    QCOMPARE(audit(), before);
    window.show();
    QCOMPARE(manager->m_fullModeRefCount, 1);
    QVERIFY(manager->m_probe->pollTimer->isActive());
    window.hide();
    QCOMPARE(manager->m_fullModeRefCount, 0);
}

void DeviceOperationTests::hiddenDeviceCheckRetainsMonitoringUntilOperationEnds()
{
    auto *manager = DeviceManager::instance();
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation(DeviceOperationLease::OperationKind::Fastboot));
    window.hide();
    QCOMPARE(manager->m_fullModeRefCount, 1);
    QVERIFY(window.isOperationInProgress());
    window.finishOperation();
    QCOMPARE(manager->m_fullModeRefCount, 0);
    QVERIFY(!manager->m_probe->pollTimer->isActive());
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::hiddenVisualFlashDefersAutomaticRead()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    auto *manager = DeviceManager::instance();
    VisualFlashWindow window;
    QCOMPARE(manager->m_fullModeRefCount, 0);
    window.show();
    QCOMPARE(manager->m_fullModeRefCount, 1);
    window.hide();
    QCOMPARE(manager->m_fullModeRefCount, 0);
    QTest::qWait(250);
    QVERIFY(!window.isBusy());
    QVERIFY(!window.m_autoReadDone);
    QCOMPARE(window.m_model->rowCount(), 0);
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(window.m_model->rowCount(), 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 5000);
    window.hide();
    QCOMPARE(manager->m_fullModeRefCount, 0);
}

void DeviceOperationTests::destructionRestoresMonitoring()
{
    ScopedFlashTimeouts timeouts;
    auto *window = new DeviceCheckWindow;
    awaitFastboot(*window);
    QVERIFY(window->beginOperation());
    window->performFlash("boot", "boot.img");
    QVERIFY(awaitFlashStarted(*window));
    QVERIFY(DeviceManager::instance()->paused());
    delete window; // 模拟强制销毁/退出，不能遗留暂停或运行结束回调。
    QVERIFY(!DeviceManager::instance()->paused());
    DeviceManager::instance()->m_currentMode = DeviceManager::None;
    DeviceCheckWindow reopened;
    reopened.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::Fastboot, 5000);
}

void DeviceOperationTests::successfulFlashAndRebootRestoreMonitoring()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.show();
    window.performFlash("boot", "boot.img");
    QVERIFY(window.close());
    QVERIFY(!window.isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 5000);
    QVERIFY(!window.flashController->currentProcess);
    QVERIFY(!DeviceManager::instance()->paused());
    QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
    QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
    QVERIFY(!window.isVisible());
    window.show();
    QVERIFY(window.bootButton->isEnabled());
}

void DeviceOperationTests::failedStartRestoresMonitoring()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    fastbootOverride = fixturePath + "/not-present.exe";
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(!window.flashController->currentProcess);
    QVERIFY(!DeviceManager::instance()->paused());
    QTRY_VERIFY(messages > 0);
}

void DeviceOperationTests::menuStartsMonitoringWithoutOtherWindows()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    MenuWidget menu;
    QVERIFY(!menu.deviceCheckWindow);
    QVERIFY(menu.screenCastController);
    QVERIFY(DeviceManager::instance()->m_probe->pollTimer->isActive());
    QCOMPARE(DeviceManager::instance()->m_connectionRefCount, 1);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QVERIFY(!audit().contains("\"fastboot\""));
}

void DeviceOperationTests::repairStartsMonitoringWithoutOtherWindows()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QVERIFY(DeviceManager::instance()->m_probe->pollTimer->isActive());
    QCOMPARE(DeviceManager::instance()->m_adbOnlyRefCount, 1);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
}
