#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::visualFlashLogKeepsPartitionResultsInOrder()
{
    VisualFlashWindow window;
    window.m_autoReadDone = true;
    window.show();
    auto *service = window.m_service;
    emit service->log(QStringLiteral("before steps"));
    emit service->itemStarted(QStringLiteral("boot"), QStringLiteral("write"));
    emit service->log(QStringLiteral("between steps"));
    emit service->itemStarted(QStringLiteral("vendor"), QStringLiteral("write"));
    emit service->log(QStringLiteral("after starts"));
    emit service->itemFinished(QStringLiteral("vendor"), false, QStringLiteral("vendor failure"));
    emit service->itemFinished(QStringLiteral("boot"), true, QString());
    const QString text = window.m_log->toPlainText();
    const auto lines = text.split(QLatin1Char('\n'));
    QCOMPARE(lines.size(), 6);
    QVERIFY(lines.at(0).endsWith(QStringLiteral("before steps")));
    QVERIFY(lines.at(1).endsWith(QStringLiteral("[write] boot ... OK")));
    QVERIFY(lines.at(2).endsWith(QStringLiteral("between steps")));
    QVERIFY(lines.at(3).endsWith(QStringLiteral("[write] vendor ... Error")));
    QVERIFY(lines.at(4).endsWith(QStringLiteral("after starts")));
    QVERIFY(lines.at(5).endsWith(QStringLiteral("vendor：vendor failure")));
    QTest::qWait(70);
    QCOMPARE(window.m_log->toPlainText(), text);
    for (int i = 0; i < 100; ++i)
        emit service->log(QStringLiteral("tail-%1").arg(i));
    emit service->finished(false, QStringLiteral("finished summary"));
    QCOMPARE(window.m_log->verticalScrollBar()->value(), window.m_log->verticalScrollBar()->maximum());
    QVERIFY(window.m_log->toPlainText().endsWith(QStringLiteral("finished summary")));
}

void DeviceOperationTests::visualFlashReadbackRunsAndFinishes()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceManager *manager = DeviceManager::instance();
    manager->m_currentMode = DeviceManager::ADB;
    manager->m_deviceSerial = QStringLiteral("mock-serial");
    manager->m_deviceSerials = QStringList{QStringLiteral("mock-serial")};

    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);

    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("boot_a");
    entry.bytes = 16;
    entry.blockPath = QStringLiteral("/dev/block/by-name/boot_a");

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Readback;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("ADB");
    request.items = QVector<VisualFlash::PartitionEntry>{entry};
    request.outputDirectory = output.path();
    request.extension = QStringLiteral(".img");

    QString error;
    // 修复前的索引从 -1 开始，会在这里越界崩溃。
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 5000);
    QVERIFY(finished.first().value(0).toBool());

    QFile image(output.filePath(QStringLiteral("boot_a.img")));
    QVERIFY(image.open(QIODevice::ReadOnly));
    // dd 的 "records in/out ... copied" 统计必须被丢弃，文件保持 16 字节。
    QCOMPARE(image.size(), qint64(16));
    QCOMPARE(image.readAll(), QByteArray("VISUALFLASH0001!"));
}

void DeviceOperationTests::visualFlashReadbackStopsAsynchronously_data()
{
    QTest::addColumn<bool>("timeout");
    QTest::newRow("cancel") << false;
    QTest::newRow("watchdog") << true;
}

void DeviceOperationTests::visualFlashReadbackStopsAsynchronously()
{
    QFETCH(bool, timeout);
    QTemporaryDir output;
    QVERIFY(output.isValid());
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QVERIFY(putFile(fixturePath + "/readback-behavior.txt", "hang"));
    auto *manager = DeviceManager::instance();
    manager->m_currentMode = DeviceManager::ADB;
    manager->m_deviceSerial = QStringLiteral("mock-serial");
    manager->m_deviceSerials = QStringList{QStringLiteral("mock-serial")};
    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    auto *process = service.findChild<QProcess *>();
    QVERIFY(process);
    bool exitedBeforeCompletion = false;
    connect(&service, &VisualFlashService::finished, this, [&] {
        exitedBeforeCompletion = process->state() == QProcess::NotRunning;
    });
    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("boot_a");
    entry.bytes = 16;
    entry.blockPath = QStringLiteral("/dev/block/by-name/boot_a");
    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Readback;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("ADB");
    request.items = {entry};
    if (!timeout) {
        entry.name = QStringLiteral("vendor_a");
        entry.blockPath = QStringLiteral("/dev/block/by-name/vendor_a");
        request.items.append(entry);
    }
    request.outputDirectory = output.path();
    request.extension = QStringLiteral(".img");
    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_VERIFY(QFile::exists(fixturePath + "/readback-started.txt"));
    QCOMPARE(DeviceOperationLease::owner(), &service);
    int beats = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; });
    heartbeat.start();
    QTimer::singleShot(150, &service, [&] {
        if (!timeout) { service.stop(); return; }
        for (auto *timer : service.findChildren<QTimer *>())
            if (timer->isSingleShot() && timer->isActive()) {
                QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection);
                return;
            }
        QFAIL("Readback watchdog was not active");
    });
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY(!finished.first().first().toBool());
    QVERIFY(exitedBeforeCompletion);
    QVERIFY(beats >= 5);
    QVERIFY(!service.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(QDir(output.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    QCOMPARE(audit().count(QStringLiteral("\"exec-out\"")), 1);
}

void DeviceOperationTests::visualFlashAdbWriteSucceeds()
{
    QTemporaryDir imageDir;
    QVERIFY(imageDir.isValid());
    const QString imagePath = imageDir.filePath(QStringLiteral("boot.img"));
    QVERIFY(putFile(imagePath, QByteArrayLiteral("VISUALFLASH0001!")));
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QVERIFY(putFile(fixturePath + "/exec-in-behavior.txt", "ok"));
    DeviceManager *manager = DeviceManager::instance();
    manager->m_currentMode = DeviceManager::ADB;
    manager->m_deviceSerial = QStringLiteral("mock-serial");
    manager->m_deviceSerials = QStringList{QStringLiteral("mock-serial")};

    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy items(&service, &VisualFlashService::itemFinished);

    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("boot_a");
    entry.bytes = 16;
    entry.blockPath = QStringLiteral("/dev/block/by-name/boot_a");
    entry.imagePath = imagePath;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Flash;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("ADB");
    request.items = QVector<VisualFlash::PartitionEntry>{entry};

    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 10000);
    QVERIFY(finished.first().value(0).toBool());
    QCOMPARE(items.count(), 1);
    QVERIFY(items.first().value(1).toBool());
    QVERIFY(items.first().value(2).toString().contains(QStringLiteral("未做写后校验")));
    QVERIFY(finished.first().value(1).toString().contains(QStringLiteral("未做写后校验")));
    QCOMPARE(readFile(fixturePath + "/exec-in-bytes.txt").toLongLong(), qint64(16));
    QVERIFY(audit().contains(QStringLiteral("\"exec-in\"")));
    QVERIFY(audit().contains(QStringLiteral("dd of=/dev/block/by-name/boot_a")));
}

void DeviceOperationTests::visualFlashAdbWriteFailsOnStderr()
{
    QTemporaryDir imageDir;
    QVERIFY(imageDir.isValid());
    const QString imagePath = imageDir.filePath(QStringLiteral("boot.img"));
    QVERIFY(putFile(imagePath, QByteArrayLiteral("VISUALFLASH0001!")));
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QVERIFY(putFile(fixturePath + "/exec-in-behavior.txt", "io-error"));
    DeviceManager *manager = DeviceManager::instance();
    manager->m_currentMode = DeviceManager::ADB;
    manager->m_deviceSerial = QStringLiteral("mock-serial");
    manager->m_deviceSerials = QStringList{QStringLiteral("mock-serial")};

    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy items(&service, &VisualFlashService::itemFinished);

    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("boot_a");
    entry.bytes = 16;
    entry.blockPath = QStringLiteral("/dev/block/by-name/boot_a");
    entry.imagePath = imagePath;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Flash;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("ADB");
    request.items = QVector<VisualFlash::PartitionEntry>{entry};

    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 10000);
    QVERIFY(!finished.first().value(0).toBool());
    QCOMPARE(items.count(), 1);
    QVERIFY(!items.first().value(1).toBool());
    QVERIFY(items.first().value(2).toString().contains(QStringLiteral("Input/output error")));
    // 假 dd 已收完全部字节，失败只能来自 stderr 判定。
    QCOMPARE(readFile(fixturePath + "/exec-in-bytes.txt").toLongLong(), qint64(16));
}

void DeviceOperationTests::visualFlashRejectsUnsafeAdbWrite_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<bool>("mounted");
    QTest::addColumn<bool>("protect");
    QTest::addColumn<QString>("expected");
    QTest::newRow("mounted-boot") << QStringLiteral("boot_a") << true << false
                                  << QStringLiteral("挂载");
    QTest::newRow("mounted-userdata") << QStringLiteral("userdata") << true << true
                                      << QStringLiteral("挂载");
    QTest::newRow("super") << QStringLiteral("super") << false << false
                           << QStringLiteral("super");
    QTest::newRow("frp") << QStringLiteral("frp") << false << false
                         << QStringLiteral("不允许写入");
}

void DeviceOperationTests::visualFlashRejectsUnsafeAdbWrite()
{
    QFETCH(QString, name);
    QFETCH(bool, mounted);
    QFETCH(bool, protect);
    QFETCH(QString, expected);

    QTemporaryDir imageDir;
    QVERIFY(imageDir.isValid());
    const QString imagePath = imageDir.filePath(QStringLiteral("boot.img"));
    QVERIFY(putFile(imagePath, QByteArrayLiteral("VISUALFLASH0001!")));
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceManager *manager = DeviceManager::instance();
    manager->m_currentMode = DeviceManager::ADB;
    manager->m_deviceSerial = QStringLiteral("mock-serial");
    manager->m_deviceSerials = QStringList{QStringLiteral("mock-serial")};

    VisualFlashService service;
    VisualFlash::PartitionEntry entry;
    entry.name = name;
    entry.bytes = 16;
    entry.mounted = mounted;
    entry.blockPath = QStringLiteral("/dev/block/by-name/") + name;
    entry.imagePath = imagePath;

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Flash;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("ADB");
    request.items = QVector<VisualFlash::PartitionEntry>{entry};
    request.protectPartitions = protect;

    QString error;
    QVERIFY(!service.start(request, &error));
    QVERIFY2(error.contains(expected), qPrintable(error));
    QVERIFY(!service.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::visualFlashAdbEraseFrpSucceeds()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceManager *manager = DeviceManager::instance();
    manager->m_currentMode = DeviceManager::ADB;
    manager->m_deviceSerial = QStringLiteral("mock-serial");
    manager->m_deviceSerials = QStringList{QStringLiteral("mock-serial")};

    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy items(&service, &VisualFlashService::itemFinished);

    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("frp");
    entry.bytes = 512 * 1024;
    entry.blockPath = QStringLiteral("/dev/block/by-name/frp");
    VisualFlash::applyProtection(&entry);
    QVERIFY(entry.hardBlocked);

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Erase;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("ADB");
    request.items = QVector<VisualFlash::PartitionEntry>{entry};
    request.protectPartitions = true;

    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 10000);
    QVERIFY(finished.first().value(0).toBool());
    QCOMPARE(items.count(), 1);
    QVERIFY(items.first().value(1).toBool());
    QVERIFY(audit().contains(QStringLiteral("blkdiscard -f /dev/block/by-name/frp")));
    QVERIFY(!audit().contains(QStringLiteral("\"exec-in\"")));
}

void DeviceOperationTests::visualFlashFastbootEraseFrpSucceeds()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    DeviceCheckWindow detector;
    awaitFastboot(detector);

    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);

    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("frp");
    entry.bytes = 512 * 1024;
    entry.blockPath = QStringLiteral("/dev/block/by-name/frp");
    VisualFlash::applyProtection(&entry);

    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Erase;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("Fastboot");
    request.items = QVector<VisualFlash::PartitionEntry>{entry};
    request.protectPartitions = true;

    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 10000);
    QVERIFY(finished.first().value(0).toBool());
    QVERIFY(audit().contains(
        QStringLiteral("[\"fastboot\",\"-s\",\"mock-serial\",\"erase\",\"frp\"]")));
}

void DeviceOperationTests::visualFlashFastbootTableRejectsTransportErrors_data()
{
    QTest::addColumn<bool>("completeTable");
    QTest::addColumn<QByteArray>("transportError");
    const QByteArray timeout = "AdbWriteEndpointSync failed: semaphore timeout (121)\n";
    const QByteArray usbError = "USB Error\n";
    QTest::newRow("partial-121") << false << timeout;
    QTest::newRow("complete-121") << true << timeout;
    QTest::newRow("partial-usb-error") << false << usbError;
    QTest::newRow("complete-usb-error") << true << usbError;
}

void DeviceOperationTests::visualFlashFastbootTableRejectsTransportErrors()
{
    QFETCH(bool, completeTable);
    QFETCH(QByteArray, transportError);
    DeviceCheckWindow detector;
    awaitFastboot(detector);
    QByteArray output = "(bootloader) product: mock\n"
                        "(bootloader) partition-size:boot_a: 0x1000\n";
    if (completeTable) {
        output += "(bootloader) current-slot: a\n(bootloader) unlocked: yes\n"
                  "(bootloader) partition-size:boot_b: 0x1000\n"
                  "Finished. Total time: 0.1s\n";
    }
    output += transportError;
    // Both fixtures are parseable tables; rejection must come from the USB error.
    QVERIFY(!VisualFlash::parseFastbootTable("mock-serial", QString::fromUtf8(output))
                 .partitions.isEmpty());
    QVERIFY(putFile(fixturePath + "/getvar-all-output.txt", output));
    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy tables(&service, &VisualFlashService::tableReady);
    QString error;
    QVERIFY2(service.readTable(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QVERIFY(!finished.first().value(0).toBool());
    QCOMPARE(tables.count(), 0);
    QVERIFY(!service.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
    QCOMPARE(audit().count(QStringLiteral(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"getvar\",\"all\"]")), 1);
}

void DeviceOperationTests::visualFlashFastbootBlocksLaterCommands_data()
{
    QTest::addColumn<bool>("flash");
    QTest::newRow("flash") << true;
    QTest::newRow("erase") << false;
}

void DeviceOperationTests::visualFlashFastbootBlocksLaterCommands()
{
    QFETCH(bool, flash);
    DeviceCheckWindow detector;
    awaitFastboot(detector);
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    const QString imagePath = fixturePath + "/batch.img";
    QVERIFY(putFile(imagePath, "batch-image"));
    VisualFlash::Request request;
    request.kind = flash ? VisualFlash::JobKind::Flash : VisualFlash::JobKind::Erase;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("Fastboot");
    for (const QString &name : {QStringLiteral("test_a"), QStringLiteral("test_b")}) {
        VisualFlash::PartitionEntry entry;
        entry.name = name;
        entry.bytes = 4096;
        entry.imagePath = imagePath;
        request.items.append(entry);
    }
    const QString blocked = QStringLiteral("test: another Fastboot command started between items");
    const auto resetCommandCheck = qScopeGuard([] {
        DeviceOperationLease::setCommandCheck({});
    });
    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy items(&service, &VisualFlashService::itemFinished);
    QSignalSpy started(&service, &VisualFlashService::itemStarted);
    connect(&service, &VisualFlashService::itemFinished, &service,
            [blocked](const QString &, bool success, const QString &) {
        if (!success) return;
        DeviceOperationLease::setCommandCheck([blocked](DeviceOperationLease::OperationKind kind) {
            return kind == DeviceOperationLease::OperationKind::Fastboot ? blocked : QString();
        });
    });
    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QCOMPARE(DeviceOperationLease::activeKind(), DeviceOperationLease::OperationKind::Fastboot);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QVERIFY(!finished.first().value(0).toBool());
    QCOMPARE(finished.first().value(1).toString(), blocked);
    QCOMPARE(items.count(), 1);
    QVERIFY(items.first().value(1).toBool());
    QCOMPARE(started.count(), 2);
    const QString verb = flash ? QStringLiteral("flash") : QStringLiteral("erase");
    const QString prefix = QStringLiteral("[\"fastboot\",\"-s\",\"mock-serial\",\"%1\",").arg(verb);
    QCOMPARE(audit().count(prefix + QStringLiteral("\"test_a\"")), 1);
    QVERIFY(!audit().contains(prefix + QStringLiteral("\"test_b\"")));
    QVERIFY(!service.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::visualFlashFastbootTransportFailureStopsBatch_data()
{
    QTest::addColumn<bool>("flash");
    QTest::newRow("flash") << true;
    QTest::newRow("erase") << false;
}

void DeviceOperationTests::visualFlashFastbootTransportFailureStopsBatch()
{
    QFETCH(bool, flash);
    DeviceCheckWindow detector;
    awaitFastboot(detector);
    QVERIFY(putFile(fixturePath + (flash ? "/flash-behavior.txt" : "/erase-behavior.txt"), "fail-121"));
    const QString imagePath = fixturePath + "/batch.img";
    QVERIFY(putFile(imagePath, "batch-image"));
    VisualFlash::Request request;
    request.kind = flash ? VisualFlash::JobKind::Flash : VisualFlash::JobKind::Erase;
    request.serial = QStringLiteral("mock-serial");
    request.mode = QStringLiteral("Fastboot");
    for (const QString &name : {QStringLiteral("test_a"), QStringLiteral("test_b")}) {
        VisualFlash::PartitionEntry entry;
        entry.name = name;
        entry.bytes = 4096;
        entry.imagePath = imagePath;
        request.items.append(entry);
    }
    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy items(&service, &VisualFlashService::itemFinished);
    QSignalSpy started(&service, &VisualFlashService::itemStarted);
    QString error;
    QVERIFY2(service.start(request, &error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QVERIFY(!finished.first().value(0).toBool());
    QCOMPARE(started.count(), 1);
    QCOMPARE(items.count(), 2);
    QCOMPARE(items.at(0).value(0).toString(), QStringLiteral("test_a"));
    QVERIFY(!items.at(0).value(1).toBool());
    QCOMPARE(items.at(1).value(0).toString(), QStringLiteral("test_b"));
    QVERIFY(!items.at(1).value(1).toBool());
    QCOMPARE(items.at(1).value(2).toString(), QStringLiteral("已跳过"));
    const QString verb = flash ? QStringLiteral("flash") : QStringLiteral("erase");
    const QString prefix = QStringLiteral("[\"fastboot\",\"-s\",\"mock-serial\",\"%1\",").arg(verb);
    QCOMPARE(audit().count(prefix + QStringLiteral("\"test_a\"")), 1);
    QVERIFY(!audit().contains(prefix + QStringLiteral("\"test_b\"")));
    QVERIFY(!service.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::visualFlashFrpEraseRequiresDoubleConfirm()
{
    VisualFlashWindow window;
    VisualFlash::PartitionEntry frp;
    frp.name = QStringLiteral("frp");
    frp.bytes = 512 * 1024;
    frp.blockPath = QStringLiteral("/dev/block/by-name/frp");
    VisualFlash::applyProtection(&frp);

    bool sawDialog = false;
    bool sawWarning = false;
    bool initialDisabled = false;
    bool firstOnlyDisabled = false;
    bool bothEnabled = false;
    QTimer timer;
    connect(&timer, &QTimer::timeout, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != QStringLiteral("VisualFlashEraseConfirmDialog"))
            return;
        auto *ok = dialog->findChild<QPushButton *>(
            QStringLiteral("VisualFlashEraseConfirmOkButton"));
        auto *first = dialog->findChild<QCheckBox *>(
            QStringLiteral("VisualFlashEraseConfirmCheckBox"));
        auto *second = dialog->findChild<QCheckBox *>(
            QStringLiteral("VisualFlashEraseFrpConfirmCheckBox"));
        auto *warning = dialog->findChild<QLabel *>(
            QStringLiteral("VisualFlashEraseFrpWarning"));
        timer.stop();
        if (!ok || !first || !second || !warning) {
            dialog->reject();
            return;
        }
        sawDialog = true;
        sawWarning = warning->text().contains(QStringLiteral("frp")) &&
                     warning->text().contains(QStringLiteral("不可恢复"));
        initialDisabled = !ok->isEnabled();
        first->setChecked(true);
        firstOnlyDisabled = !ok->isEnabled();
        second->setChecked(true);
        bothEnabled = ok->isEnabled();
        dialog->reject();
    });
    timer.start(10);
    QVERIFY(!window.confirmErase(QVector<VisualFlash::PartitionEntry>{frp}));
    QVERIFY(sawDialog);
    QVERIFY(sawWarning);
    QVERIFY(initialDisabled);
    QVERIFY(firstOnlyDisabled);
    QVERIFY(bothEnabled);
}

void DeviceOperationTests::visualFlashEraseWithoutFrpKeepsSingleConfirm()
{
    VisualFlashWindow window;
    VisualFlash::PartitionEntry boot;
    boot.name = QStringLiteral("boot_a");
    boot.bytes = 1024 * 1024;
    boot.blockPath = QStringLiteral("/dev/block/by-name/boot_a");
    VisualFlash::applyProtection(&boot);

    bool sawDialog = false;
    bool singleCheckBox = false;
    bool noFrpWarning = false;
    bool initialDisabled = false;
    bool checkedEnabled = false;
    QTimer timer;
    connect(&timer, &QTimer::timeout, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != QStringLiteral("VisualFlashEraseConfirmDialog"))
            return;
        timer.stop();
        auto *ok = dialog->findChild<QPushButton *>(
            QStringLiteral("VisualFlashEraseConfirmOkButton"));
        auto *first = dialog->findChild<QCheckBox *>(
            QStringLiteral("VisualFlashEraseConfirmCheckBox"));
        if (!ok || !first) {
            dialog->reject();
            return;
        }
        sawDialog = true;
        singleCheckBox = dialog->findChildren<QCheckBox *>().size() == 1;
        noFrpWarning = dialog->findChild<QLabel *>(
                           QStringLiteral("VisualFlashEraseFrpWarning")) == nullptr;
        initialDisabled = !ok->isEnabled();
        first->setChecked(true);
        checkedEnabled = ok->isEnabled();
        dialog->reject();
    });
    timer.start(10);
    QVERIFY(!window.confirmErase(QVector<VisualFlash::PartitionEntry>{boot}));
    QVERIFY(sawDialog);
    QVERIFY(singleCheckBox);
    QVERIFY(noFrpWarning);
    QVERIFY(initialDisabled);
    QVERIFY(checkedEnabled);
}

void DeviceOperationTests::visualFlashRejectsChangedTarget()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    VisualFlashService service;
    VisualFlash::PartitionEntry entry;
    entry.name = "boot_a";
    entry.blockPath = "/dev/block/by-name/boot_a";
    entry.bytes = 16;
    VisualFlash::Request request;
    request.kind = VisualFlash::JobKind::Erase;
    request.items = {entry};
    request.serial = "old-device";
    request.mode = "ADB";
    QString error;
    QVERIFY(!service.start(request, &error));
    QVERIFY(error.contains(QStringLiteral("目标设备或模式已变化")));
    request.serial = "mock-serial";
    request.mode = "Fastboot";
    QVERIFY(!service.start(request, &error));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!service.isBusy());
}

void DeviceOperationTests::visualFlashModalRejectsChangedTable()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    VisualFlashWindow window;
    VisualFlash::TableSnapshot snapshot;
    snapshot.serial = "mock-serial";
    snapshot.mode = "ADB";
    VisualFlash::PartitionEntry entry;
    entry.name = "boot_a";
    entry.blockPath = "/dev/block/by-name/boot_a";
    entry.bytes = 16;
    snapshot.partitions = {entry};
    window.applyTable(snapshot);
    window.m_model->setAllSelected(true);
    QTimer change;
    bool changed = false;
    connect(&change, &QTimer::timeout, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->windowTitle() != QStringLiteral("确认擦除分区")) return;
        // 即使序列号恢复成原值，旧确认框也不能跨分区表代次生效。
        changed = true;
        window.resetTable("test disconnect");
        window.applyTable(snapshot);
        dialog->accept();
        change.stop();
    });
    change.start(10);
    window.eraseSelected();
    QVERIFY(changed);
    QVERIFY(!window.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!audit().contains("exec-out"));
}

void DeviceOperationTests::visualFlashReadbackKeepsExistingFile_data()
{
    QTest::addColumn<bool>("late");
    QTest::newRow("exists-at-start") << false;
    QTest::newRow("created-during-readback") << true;
}

void DeviceOperationTests::visualFlashReadbackKeepsExistingFile()
{
    QFETCH(bool, late);
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QTemporaryDir output;
    QVERIFY(output.isValid());
    const QString target = output.filePath("boot_a.img");
    if (!late) QVERIFY(putFile(target, "original-backup"));
    VisualFlashService service;
    QSignalSpy finished(&service, &VisualFlashService::finished);
    QSignalSpy items(&service, &VisualFlashService::itemFinished);
    if (late) QVERIFY(putFile(fixturePath + "/competing-backup.txt", target.toUtf8()));
    VisualFlash::PartitionEntry entry;
    entry.name = "boot_a";
    entry.blockPath = "/dev/block/by-name/boot_a";
    entry.bytes = 16;
    VisualFlash::Request request;
    request.serial = "mock-serial";
    request.mode = "ADB";
    request.kind = VisualFlash::JobKind::Readback;
    request.items = {entry};
    request.extension = ".img";
    request.outputDirectory = output.path();
    QString error;
    QCOMPARE(service.start(request, &error), late);
    if (late) {
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
        QVERIFY(!finished.first().at(0).toBool());
        QCOMPARE(items.count(), 1);
        QVERIFY(!items.first().at(1).toBool());
    }
    QCOMPARE(readFile(target), QByteArray("original-backup"));
    QCOMPARE(QDir(output.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
    QVERIFY(!DeviceOperationLease::owner());
}
