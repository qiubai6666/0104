#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::imgExtractionStopsSafely_data()
{
    QTest::addColumn<QByteArray>("behavior");
    QTest::newRow("listing-error") << QByteArray("ls-fail");
    QTest::newRow("listing-hang") << QByteArray("ls-hang");
    QTest::newRow("pull-hang") << QByteArray("pull-hang");
    QTest::newRow("target-change") << QByteArray("change");
    QTest::newRow("failed-start") << QByteArray("start-fail");
}

void DeviceOperationTests::imgExtractionStopsSafely()
{
    QFETCH(QByteArray, behavior);
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", behavior));
    MenuWidget menu;
    menu.imgTimeoutMs = 5000;
    menu.imgDesktopForTest = fixturePath;
    if (behavior == "start-fail") adbOverride = fixturePath + "/missing-adb.exe";
    menu.extractImg();
    const QString listing = QString::fromUtf8(QJsonDocument(QJsonArray{
        "adb", "-s", "mock-serial", "shell", "ls", "-t", "-1", "/sdcard/Download/*.img"}).toJson(QJsonDocument::Compact));
    // Wait for the fake command to enter its hanging state before expiring it;
    // a short wall-clock timeout can kill Windows process startup instead.
    if (behavior == "ls-hang" || behavior == "pull-hang") {
        QTRY_VERIFY(audit().contains(listing));
        if (behavior == "pull-hang")
            QTRY_VERIFY(audit().contains("[\"adb\",\"-s\",\"mock-serial\",\"pull\""));
        auto *watchdog = menu.imgExtractionService->findChild<QTimer *>("ImgExtractionWatchdog");
        QVERIFY(watchdog && watchdog->isActive());
        QVERIFY(QMetaObject::invokeMethod(watchdog, "timeout", Qt::DirectConnection));
    }
    QTRY_VERIFY_WITH_TIMEOUT(!menu.imgExtractionService->running(), 5000);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(menu.buttons[MenuWidget::ExtractImg]->isEnabled());
    QVERIFY(!menu.imgExtractionService->findChild<QTimer *>("ImgExtractionWatchdog")->isActive());
    auto *process = menu.imgExtractionService->findChild<QProcess *>();
    QVERIFY(process && process->state() == QProcess::NotRunning);
    if (behavior != "start-fail") QVERIFY(audit().contains(listing));
    if (behavior == "pull-hang") {
        QVERIFY(audit().contains("[\"adb\",\"-s\",\"mock-serial\",\"pull\""));
    } else {
        QVERIFY(!audit().contains("\"pull\""));
    }
    QVERIFY(messages > 0);
}

void DeviceOperationTests::imgExtractionServiceProcessesResults_data()
{
    QTest::addColumn<QByteArray>("behavior");
    QTest::addColumn<QString>("expectedError");
    QTest::newRow("success") << QByteArray("success") << QString();
    QTest::newRow("empty-list") << QByteArray("ls-empty") << QStringLiteral("没有 .img 文件");
    QTest::newRow("invalid-path") << QByteArray("ls-outside") << QStringLiteral("路径无效");
    QTest::newRow("pull-error") << QByteArray("pull-fail") << QStringLiteral("pull failed");
}

void DeviceOperationTests::imgExtractionServiceProcessesResults()
{
    QFETCH(QByteArray, behavior);
    QFETCH(QString, expectedError);
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", behavior));
    ImgExtractionService service;
    QSignalSpy pulling(&service, &ImgExtractionService::pulling);
    QSignalSpy completed(&service, &ImgExtractionService::finished);
    service.start("mock-serial", fixturePath);
    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 10000);
    QVERIFY(!service.running());
    const QString error = completed.first().at(0).toString();
    const QString output = completed.first().at(1).toString();
    if (expectedError.isEmpty()) {
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(output, QDir(fixturePath).filePath("IMG"));
        QVERIFY(QFileInfo(output).isDir());
    } else {
        QVERIFY2(error.contains(expectedError), qPrintable(error));
        QVERIFY(output.isEmpty());
    }
    const bool shouldPull = behavior == "success" || behavior == "pull-fail";
    QCOMPARE(pulling.size(), shouldPull ? 1 : 0);
    QCOMPARE(audit().contains("[\"adb\",\"-s\",\"mock-serial\",\"pull\",\"/sdcard/Download/test.img\""), shouldPull);
    QVERIFY(!service.findChild<QTimer *>("ImgExtractionWatchdog")->isActive());
}

void DeviceOperationTests::imgExtractionServiceDisposesRunningCommand()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", "ls-hang"));
    auto *service = new ImgExtractionService;
    service->start("mock-serial", fixturePath);
    QTRY_VERIFY(audit().contains("\"ls\",\"-t\",\"-1\""));
    const QPointer<QProcess> process = service->findChild<QProcess *>();
    QVERIFY(process && process->state() != QProcess::NotRunning);
    delete service;
    QTRY_VERIFY_WITH_TIMEOUT(!process, 5000);
    QVERIFY(!audit().contains("\"pull\""));
}

void DeviceOperationTests::imgExtractionRejectsEmptySerial_data()
{
    QTest::addColumn<QString>("serial");
    QTest::newRow("empty") << QString();
    QTest::newRow("whitespace") << QStringLiteral(" \t ");
}

void DeviceOperationTests::imgExtractionRejectsEmptySerial()
{
    QFETCH(QString, serial);
    ImgExtractionService service;
    QSignalSpy completed(&service, &ImgExtractionService::finished);
    service.start(serial, fixturePath);
    QCOMPARE(completed.size(), 1);
    QVERIFY(completed.first().at(0).toString().contains(QStringLiteral("未指定目标设备")));
    QVERIFY(completed.first().at(1).toString().isEmpty());
    QVERIFY(!service.running());
    QVERIFY(service.findChildren<QProcess *>().isEmpty());
    QVERIFY(audit().isEmpty());
}

void DeviceOperationTests::imgExtractionIgnoresConcurrentStart()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", "ls-hang"));
    ImgExtractionService service;
    QSignalSpy completed(&service, &ImgExtractionService::finished);
    service.start("mock-serial", fixturePath, 5000);
    QVERIFY(service.running());
    const QPointer<QProcess> first = service.findChild<QProcess *>();
    QVERIFY(first);
    service.start("replacement-device", fixturePath + "/unused-output", 1);
    QCOMPARE(service.findChild<QProcess *>(), first.data());
    QTRY_VERIFY(audit().contains("\"ls\",\"-t\",\"-1\""));
    QCOMPARE(completed.size(), 0);
    QVERIFY(service.running());
    QVERIFY(!audit().contains("replacement-device"));
    auto *watchdog = service.findChild<QTimer *>("ImgExtractionWatchdog");
    QVERIFY(watchdog && watchdog->isActive());
    QVERIFY(QMetaObject::invokeMethod(watchdog, "timeout", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 5000);
    QVERIFY(!service.running());
    QVERIFY(!QFileInfo::exists(fixturePath + "/unused-output"));
    QVERIFY(!audit().contains("\"pull\""));
}

void DeviceOperationTests::imgExtractionPullingCanDestroyService()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", "success"));
    QPointer<ImgExtractionService> service = new ImgExtractionService;
    int pullingCount = 0;
    connect(service, &ImgExtractionService::pulling, this, [&] {
        ++pullingCount;
        delete service.data();
    });
    service->start("mock-serial", fixturePath);
    QTRY_VERIFY_WITH_TIMEOUT(!service, 5000);
    QCOMPARE(pullingCount, 1);
    QVERIFY(!audit().contains("\"pull\""));
}

void DeviceOperationTests::imgExtractionFinishedCanRestart()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", "success"));
    ImgExtractionService service;
    QSignalSpy pulling(&service, &ImgExtractionService::pulling);
    bool fixtureUpdated = false;
    int completions = 0;
    connect(&service, &ImgExtractionService::finished, this, [&] {
        if (++completions != 1) return;
        fixtureUpdated = putFile(fixturePath + "/img-behavior.txt", "ls-empty");
        service.start("mock-serial", fixturePath);
    });
    // Observe after the earlier direct slot has restarted and cleared service state.
    QSignalSpy completed(&service, &ImgExtractionService::finished);
    service.start("mock-serial", fixturePath);
    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 2, 10000);
    QVERIFY(fixtureUpdated);
    QVERIFY2(completed.at(0).at(0).toString().isEmpty(), qPrintable(completed.at(0).at(0).toString()));
    QCOMPARE(completed.at(0).at(1).toString(), QDir(fixturePath).filePath("IMG"));
    QVERIFY(completed.at(1).at(0).toString().contains(QStringLiteral("没有 .img 文件")));
    QVERIFY(completed.at(1).at(1).toString().isEmpty());
    QCOMPARE(pulling.size(), 1);
    QCOMPARE(audit().count("\"ls\",\"-t\",\"-1\""), 2);
    QCOMPARE(audit().count("\"pull\""), 1);
    QVERIFY(!service.running());
    QVERIFY(!service.findChild<QTimer *>("ImgExtractionWatchdog")->isActive());
}

void DeviceOperationTests::imgExtractionPullingTimeoutCanRestart()
{
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/img-behavior.txt", "success"));
    ImgExtractionService service;
    QSignalSpy completed(&service, &ImgExtractionService::finished);
    int pullingCount = 0;
    bool expired = false;
    bool restarted = false;
    connect(&service, &ImgExtractionService::pulling, this, [&] {
        if (++pullingCount != 1) return;
        auto *watchdog = service.findChild<QTimer *>("ImgExtractionWatchdog");
        expired = watchdog && QMetaObject::invokeMethod(watchdog, "timeout", Qt::DirectConnection);
    });
    connect(&service, &ImgExtractionService::finished, this, [&] {
        if (completed.size() != 1) return;
        restarted = true;
        service.start("mock-serial", fixturePath);
    });
    service.start("mock-serial", fixturePath);
    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 2, 10000);
    QVERIFY(expired && restarted);
    QVERIFY(completed.at(0).at(0).toString().contains(QStringLiteral("长时间无响应")));
    QVERIFY2(completed.at(1).at(0).toString().isEmpty(), qPrintable(completed.at(1).at(0).toString()));
    QCOMPARE(pullingCount, 2);
    QCOMPARE(audit().count("\"ls\",\"-t\",\"-1\""), 2);
    QCOMPARE(audit().count("\"pull\""), 1);
    QVERIFY(!service.running());
    QVERIFY(!service.findChild<QTimer *>("ImgExtractionWatchdog")->isActive());
}
