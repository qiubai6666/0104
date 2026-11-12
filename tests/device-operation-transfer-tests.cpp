#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::onlyDeviceDetectionTransfersFiles_data()
{
    QTest::addColumn<int>("submenu");
    QTest::newRow("screen-cast") << -1;
    QTest::newRow("repair") << int(MenuWidget::RepairTools);
    QTest::newRow("payload") << int(MenuWidget::Payload);
    QTest::newRow("device-check") << int(MenuWidget::DeviceCheck);
    QTest::newRow("configuration") << int(MenuWidget::Configuration);
    QTest::newRow("ouga-flash") << 100;
    QTest::newRow("xiaomi-flash") << 101;
    QTest::newRow("openlist") << 102;
}

void DeviceOperationTests::onlyDeviceDetectionTransfersFiles()
{
    QFETCH(int, submenu);
    MenuWidget menu;
    menu.show();
    QWidget *target = nullptr;
    if (submenu == -1) {
        // 主页不能触发手机文件传输。
        target = &menu;
    } else if (submenu >= 100) {
        menu.buttons[MenuWidget::RepairTools]->click();
        const int action = submenu == 100 ? RepairWindow::OugaFlash :
                           submenu == 101 ? RepairWindow::XiaomiFlash : RepairWindow::OpenList;
        menu.repairWindow->buttons[action]->click();
        target = submenu == 100 ? static_cast<QWidget *>(menu.repairWindow->ougaWindow) :
                 submenu == 101 ? static_cast<QWidget *>(menu.repairWindow->xiaomiWindow) :
                                  static_cast<QWidget *>(menu.repairWindow->openListWindow);
    } else {
        menu.buttons[submenu]->click();
        target = submenu == MenuWidget::RepairTools ? static_cast<QWidget *>(menu.repairWindow) :
                 submenu == MenuWidget::Payload ? static_cast<QWidget *>(menu.payloadWindow) :
                 submenu == MenuWidget::DeviceCheck ? static_cast<QWidget *>(menu.deviceCheckWindow) :
                                                      static_cast<QWidget *>(menu.configWindow);
    }
    QVERIFY(target);
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_information->active(), 5000);
    DeviceManager::instance()->m_probe->pollTimer->stop();
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    const QString path = fixturePath + QStringLiteral("/中文 文件's;&.txt");
    QVERIFY(putFile(path, "original contents"));
    const bool hadDeviceWindow = menu.deviceCheckWindow;
    if (submenu != MenuWidget::DeviceCheck) {
        QVERIFY(!menu.fileDropSurface(target));
        dropFiles(*target, {QUrl::fromLocalFile(path)});
        QTest::qWait(100);
        QCOMPARE(bool(menu.deviceCheckWindow), hadDeviceWindow);
        QVERIFY(pushes().isEmpty());
        QCOMPARE(messages, 0);
        return;
    }
    QVERIFY(target->acceptDrops());
    QVERIFY(dropFiles(*target, {QUrl::fromLocalFile(path)}));
    QVERIFY(menu.deviceCheckWindow);
    QVERIFY(menu.deviceCheckWindow->operationInProgress);
    QCOMPARE(menu.deviceCheckWindow->fileTransferSource.data(), target);
    QCOMPARE(DeviceOperationLease::owner(), menu.deviceCheckWindow);
    if (!hadDeviceWindow) QVERIFY(!menu.deviceCheckWindow->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(!menu.deviceCheckWindow->operationInProgress, 5000);
    QTest::qWait(50);
    QCOMPARE(messages, 0);
    QCOMPARE(pushes().size(), 1);
    QVERIFY(pushes().contains(QJsonArray{"adb", "-s", "mock-serial", "push", path,
                                       "/sdcard/" + QFileInfo(path).fileName()}));
    QCOMPARE(readFile(path), QByteArray("original contents"));
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshots));
        QVERIFY(target->grab().save(snapshots + '/' + QString::fromLatin1(QTest::currentDataTag()) + ".png"));
    }
}

void DeviceOperationTests::deviceDropOverChildCopiesFile()
{
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::DeviceCheck]->click();
    auto *editor = new QLineEdit(menu.deviceCheckWindow);
    // Native drop targets must not insert the local path or consume the drop.
    editor->setAcceptDrops(true);
    editor->setText("keep editor text");
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_information->active(), 5000);
    DeviceManager::instance()->m_probe->pollTimer->stop();
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    const QString path = fixturePath + "/editor-drop.txt";
    QVERIFY(putFile(path, "contents"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction | Qt::MoveAction, &mime,
                         Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(editor, &enter);
    QVERIFY(enter.isAccepted());
    QCOMPARE(enter.dropAction(), Qt::CopyAction);
    QDragMoveEvent move(QPoint(5, 5), Qt::CopyAction | Qt::MoveAction, &mime,
                       Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(editor, &move);
    QVERIFY(move.isAccepted());
    QCOMPARE(move.dropAction(), Qt::CopyAction);
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction | Qt::MoveAction, &mime,
                    Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(editor, &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(drop.dropAction(), Qt::CopyAction);
    QTRY_VERIFY_WITH_TIMEOUT(!menu.deviceCheckWindow->operationInProgress, 5000);
    QTest::qWait(50);
    QCOMPARE(messages, 0);
    QCOMPARE(editor->text(), QString("keep editor text"));
    QCOMPARE(pushes().size(), 1);
    QVERIFY(QFile::exists(path));
}

void DeviceOperationTests::submenuTransferSurvivesSwitchAndRejectsSecondDrop()
{
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::DeviceCheck]->click();
    awaitAdb(*menu.deviceCheckWindow);
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "hang"));
    const QString path = fixturePath + "/retained-drop.txt";
    QVERIFY(putFile(path, "contents"));
    QVERIFY(dropFiles(*menu.deviceCheckWindow, {QUrl::fromLocalFile(path)}));
    QTRY_COMPARE(menu.deviceCheckWindow->currentProcess->state(), QProcess::Running);
    menu.buttons[MenuWidget::Configuration]->click();
    QVERIFY(!menu.deviceCheckWindow->isVisible());
    QVERIFY(!dropFiles(*menu.configWindow, {QUrl::fromLocalFile(path)}));
    QCOMPARE(menu.deviceCheckWindow->currentProcess->state(), QProcess::Running);
    QCOMPARE(DeviceOperationLease::owner(), menu.deviceCheckWindow);
    QTRY_COMPARE(pushes().size(), 1);
    menu.deviceCheckWindow->currentProcess->kill();
    QTRY_VERIFY_WITH_TIMEOUT(!menu.deviceCheckWindow->operationInProgress, 5000);
    QTRY_COMPARE(messages, 1);
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::submenuDropRechecksModeAndLease_data()
{
    QTest::addColumn<int>("change");
    QTest::newRow("disconnected") << 0;
    QTest::newRow("fastboot") << 1;
    QTest::newRow("lease-held") << 2;
    QTest::newRow("move-only") << 3;
}

void DeviceOperationTests::submenuDropRechecksModeAndLease()
{
    QFETCH(int, change);
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::DeviceCheck]->click();
    awaitAdb(*menu.deviceCheckWindow);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(ResourceExtractor::getAdbPath())});
    QDragEnterEvent enter(QPoint(30, 80), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu.deviceCheckWindow, &enter);
    QVERIFY(enter.isAccepted());
    QObject other;
    if (change == 0) DeviceManager::instance()->setDetectedDevice(DeviceManager::None, {});
    if (change == 1) DeviceManager::instance()->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    if (change == 2) QVERIFY(DeviceOperationLease::acquire(&other));
    QDropEvent drop(QPointF(30, 80), change == 3 ? Qt::MoveAction : Qt::CopyAction,
                    &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu.deviceCheckWindow, &drop);
    QVERIFY(!drop.isAccepted());
    QCOMPARE(pushes().size(), 0);
    QVERIFY(!menu.deviceCheckWindow->operationInProgress);
    if (change == 2) DeviceOperationLease::release(&other);
}

void DeviceOperationTests::unrelatedWindowsAndFoldersDoNotTransfer()
{
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::RepairTools]->click();
    menu.repairWindow->buttons[RepairWindow::OugaFlash]->click();
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_information->active(), 5000);
    DeviceManager::instance()->m_probe->pollTimer->stop();
    QWidget unrelated;
    unrelated.setAcceptDrops(true);
    QVERIFY(!menu.fileDropSurface(&unrelated));
    QVERIFY(!dropFiles(unrelated, {QUrl::fromLocalFile(ResourceExtractor::getAdbPath())}));
    QMessageBox dialog(menu.repairWindow);
    QVERIFY(!menu.fileDropSurface(&dialog));
    QMimeData folder;
    folder.setUrls({QUrl::fromLocalFile(fixturePath)});
    QVERIFY(DeviceCheckWindow::droppedFiles(&folder).isEmpty());
    QDragEnterEvent enter(QPoint(30, 80), Qt::CopyAction, &folder, Qt::LeftButton, Qt::NoModifier);
    // The existing after-sales flash-folder handler still sees the folder drag.
    auto *sales = menu.repairWindow->ougaWindow->findChild<QCheckBox *>("AfterSalesPackageModeCheckBox");
    QVERIFY(sales);
    sales->setChecked(true);
    QApplication::sendEvent(menu.repairWindow->ougaWindow, &enter);
    QVERIFY(enter.isAccepted());
    QVERIFY(!menu.deviceCheckWindow);
    QCOMPARE(pushes().size(), 0);
}

void DeviceOperationTests::droppedFilesReachSharedStorage()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    const QStringList names = {QStringLiteral("中文 文件's;&.txt"), "error-failed.txt"};
    QList<QUrl> urls;
    for (const QString &name : names) {
        const QString path = fixturePath + '/' + name;
        QVERIFY(putFile(path, name.toUtf8()));
        urls.append(QUrl::fromLocalFile(path));
    }
    // Duplicate URLs are copied only once; local files are never removed.
    urls.append(urls.first());
    QVERIFY(dropFiles(window, urls));
    QVERIFY(window.operationInProgress);
    QCOMPARE(DeviceOperationLease::owner(), &window);
    QVERIFY(!window.executeButton->isEnabled());
    QVERIFY(window.transferCountLabel->text().contains("1 / 2"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.operationInProgress, 5000);
    QTest::qWait(50);
    QCOMPARE(messages, 0);
    QCOMPARE(pushes().size(), 2);
    for (const QString &name : names) {
        const QString path = fixturePath + '/' + name;
        QVERIFY(pushes().contains(QJsonArray{"adb", "-s", "mock-serial", "push", path, "/sdcard/" + name}));
        QCOMPARE(readFile(fixturePath + "/device/" + name), name.toUtf8());
        QVERIFY(QFile::exists(path));
    }
    QVERIFY(window.currentProcess == nullptr);
    QVERIFY(DeviceOperationLease::owner() == nullptr);
    QVERIFY(!DeviceManager::instance()->paused());
    QVERIFY(window.executeButton->isEnabled());
}

void DeviceOperationTests::invalidDropsAreRejected_data()
{
    QTest::addColumn<QString>("reason");
    for (const QString reason : {"none", "fastboot", "lease", "serial", "directory", "remote", "missing", "mixed", "text", "move"})
        QTest::newRow(qPrintable(reason)) << reason;
}

void DeviceOperationTests::invalidDropsAreRejected()
{
    QFETCH(QString, reason);
    DeviceCheckWindow window;
    awaitAdb(window);
    const QString path = fixturePath + "/valid.txt";
    QVERIFY(putFile(path, "original"));
    QList<QUrl> urls{QUrl::fromLocalFile(path)};
    auto *manager = DeviceManager::instance();
    QObject other;
    if (reason == "none") manager->m_currentMode = DeviceManager::None;
    if (reason == "fastboot") manager->m_currentMode = DeviceManager::Fastboot;
    if (reason == "serial") manager->setDetectedDevice(DeviceManager::ADB, {});
    if (reason == "lease") QVERIFY(DeviceOperationLease::acquire(&other));
    if (reason == "directory") urls = {QUrl::fromLocalFile(fixturePath)};
    if (reason == "remote") urls = {QUrl("https://example.invalid/file.txt")};
    if (reason == "missing") urls = {QUrl::fromLocalFile(fixturePath + "/missing.txt")};
    if (reason == "mixed") urls.append(QUrl::fromLocalFile(fixturePath));
    if (reason == "text" || reason == "move") {
        QMimeData mime;
        if (reason == "text") mime.setText(path);
        else mime.setUrls(urls);
        QDragEnterEvent enter(QPoint(20, 80), reason == "move" ? Qt::MoveAction : Qt::CopyAction,
                              &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&window, &enter);
        QVERIFY(!enter.isAccepted());
    } else {
        QVERIFY(!dropFiles(window, urls));
    }
    QVERIFY(!window.operationInProgress);
    QVERIFY(window.currentProcess == nullptr);
    QCOMPARE(pushes().size(), 0);
    DeviceOperationLease::release(&other);
}

void DeviceOperationTests::dropRechecksModeAndLease()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(ResourceExtractor::getAdbPath())});
    for (bool changeMode : {true, false}) {
        QDragEnterEvent enter(QPoint(30, 80), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&window, &enter);
        QVERIFY(enter.isAccepted());
        QObject other;
        if (changeMode) DeviceManager::instance()->m_currentMode = DeviceManager::Fastboot;
        else QVERIFY(DeviceOperationLease::acquire(&other));
        QDropEvent drop(QPointF(30, 80), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&window, &drop);
        QVERIFY(!drop.isAccepted());
        QVERIFY(!window.operationInProgress);
        DeviceOperationLease::release(&other);
        DeviceManager::instance()->m_currentMode = DeviceManager::ADB;
    }
    QCOMPARE(pushes().size(), 0);
}

void DeviceOperationTests::transferFailures_data()
{
    QTest::addColumn<QByteArray>("behavior");
    QTest::newRow("nonzero") << QByteArray("fail-first");
    QTest::newRow("crash") << QByteArray("crash-first");
}

void DeviceOperationTests::transferFailures()
{
    QFETCH(QByteArray, behavior);
    DeviceCheckWindow window;
    awaitAdb(window);
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", behavior));
    QList<QUrl> urls;
    for (const QString name : {"first.txt", "second.txt"}) {
        const QString path = fixturePath + '/' + name;
        QVERIFY(putFile(path, "data"));
        urls.append(QUrl::fromLocalFile(path));
    }
    QElapsedTimer transferTimer;
    transferTimer.start();
    QVERIFY(dropFiles(window, urls));
    const QPointer<QProcess> firstTransfer = window.currentProcess;
    QVERIFY(firstTransfer);
    QSignalSpy firstStarted(firstTransfer, &QProcess::started);
    QSignalSpy firstFinished(firstTransfer, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished));
    const bool alreadyRunning = firstTransfer->state() == QProcess::Running;
    // Target verification precedes QProcess::start; do not mistake the initial
    // NotRunning state for completion of the first push.
    QTRY_VERIFY_WITH_TIMEOUT(alreadyRunning || !firstStarted.isEmpty(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(firstFinished.size(), 1, 5000);
    const qint64 firstExitMs = transferTimer.elapsed();
    QVERIFY(!firstTransfer || firstTransfer->state() == QProcess::NotRunning);
    QCOMPARE(firstFinished.first().at(1).value<QProcess::ExitStatus>(),
             behavior == "crash-first" ? QProcess::CrashExit : QProcess::NormalExit);
    QTRY_VERIFY_WITH_TIMEOUT(!window.operationInProgress, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasPendingDeviceReleases(), 5000);
    qInfo() << "transfer fixture" << behavior << "first exit ms" << firstExitMs
            << "operation complete ms" << transferTimer.elapsed()
            << "exit code" << firstFinished.first().at(0).toInt()
            << "exit status" << firstFinished.first().at(1).value<QProcess::ExitStatus>();
    QTRY_COMPARE(messages, 1);
    QCOMPARE(pushes().size(), 2);
    QVERIFY(lastMessage.contains(QStringLiteral("成功：1，失败：1，未传输：0")));
    QVERIFY(lastMessage.contains("first.txt"));
    QVERIFY(QFile::exists(fixturePath + "/device/second.txt"));
    QVERIFY(DeviceOperationLease::owner() == nullptr);
}

void DeviceOperationTests::failedTransferStartReleasesOperation()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    const QString path = fixturePath + "/first.txt";
    QVERIFY(putFile(path, "data"));
    adbOverride = fixturePath + "/missing-adb.exe";
    QVERIFY(dropFiles(window, {QUrl::fromLocalFile(path), QUrl::fromLocalFile(ResourceExtractor::getFastbootPath())}));
    QTRY_VERIFY(!window.operationInProgress);
    QTRY_COMPARE(messages, 1);
    // The connection preflight now fails before either push is attempted.
    QVERIFY(lastMessage.contains(QStringLiteral("成功：0，失败：0，未传输：2")));
    QVERIFY(lastMessage.contains(QStringLiteral("无法启动设备连接复核")));
    QVERIFY(pushes().isEmpty());
    QVERIFY(window.fileTransfer.files.isEmpty());
    QVERIFY(window.currentProcess == nullptr);
    QVERIFY(DeviceOperationLease::owner() == nullptr);
    QVERIFY(!DeviceManager::instance()->paused());
    adbOverride.clear();
}

void DeviceOperationTests::transferHideAndRepeatedDrop()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    const QString path = fixturePath + "/first.txt";
    QVERIFY(putFile(path, "data"));
    window.show();
    QVERIFY(dropFiles(window, {QUrl::fromLocalFile(path)}));
    QTRY_COMPARE(window.currentProcess->state(), QProcess::Running);
    auto *process = window.currentProcess;
    QVERIFY(!dropFiles(window, {QUrl::fromLocalFile(path)}));
    window.onRebootButtonClicked();
    QCOMPARE(window.currentProcess, process);
    QVERIFY(window.close());
    QVERIFY(!window.isVisible());
    QTRY_VERIFY(!window.operationInProgress);
    QTest::qWait(50);
    QCOMPARE(messages, 0);
    QCOMPARE(pushes().size(), 1);
    QVERIFY(QFile::exists(fixturePath + "/device/first.txt"));
}

void DeviceOperationTests::transferDestructionDoesNotStartNextFile()
{
    auto *window = new DeviceCheckWindow;
    awaitAdb(*window);
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "hang"));
    QVERIFY(dropFiles(*window, {QUrl::fromLocalFile(ResourceExtractor::getAdbPath()),
                              QUrl::fromLocalFile(ResourceExtractor::getFastbootPath())}));
    QTRY_COMPARE(window->currentProcess->state(), QProcess::Running);
    QTRY_COMPARE(pushes().size(), 1);
    delete window;
    QTest::qWait(200);
    QCOMPARE(pushes().size(), 1);
    QCOMPARE(messages, 0);
    QVERIFY(DeviceOperationLease::owner() == nullptr);
    QVERIFY(!DeviceManager::instance()->paused());
}

void DeviceOperationTests::transferDeviceChangeStopsBatch_data()
{
    QTest::addColumn<bool>("disconnected");
    QTest::newRow("disconnected") << true;
    QTest::newRow("different-serial") << false;
}

void DeviceOperationTests::transferDeviceChangeStopsBatch()
{
    QFETCH(bool, disconnected);
    DeviceCheckWindow window;
    awaitAdb(window);
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    QVERIFY(dropFiles(window, {QUrl::fromLocalFile(ResourceExtractor::getAdbPath()),
                              QUrl::fromLocalFile(ResourceExtractor::getFastbootPath())}));
    QTRY_COMPARE(window.currentProcess->state(), QProcess::Running);
    if (disconnected) DeviceManager::instance()->m_currentMode = DeviceManager::None;
    else DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "different-device");
    QTRY_VERIFY(!window.operationInProgress);
    QTRY_COMPARE(messages, 1);
    QCOMPARE(pushes().size(), 1);
    QVERIFY(lastMessage.contains(QStringLiteral("未传输：1")));
    QVERIFY(lastMessage.contains(QStringLiteral("原设备已断开或改变")));
    QVERIFY(DeviceOperationLease::owner() == nullptr);
}
