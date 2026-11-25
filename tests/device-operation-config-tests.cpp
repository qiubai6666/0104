#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::managedToolShutdownCancelsBusiness_data()
{
    QTest::addColumn<bool>("repairTask");
    QTest::newRow("config-extractor") << false;
    QTest::newRow("repair-module") << true;
}

void DeviceOperationTests::managedToolShutdownCancelsBusiness()
{
    QFETCH(bool, repairTask);
    std::unique_ptr<ConfigWindow> config;
    std::unique_ptr<RepairWindow> repair;
    QPointer<QProcess> process;
    if (repairTask) {
        QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
        QVERIFY(putFile(fixturePath + "/push-behavior.txt", "hang"));
        repair.reset(new RepairWindow);
        QTRY_COMPARE(DeviceManager::instance()->currentMode(), DeviceManager::ADB);
        repair->repairProcess = ProcessManager::createProcess(repair.get());
        repair->moduleFilesToInstall = {fixturePath + "/test.zip"};
        QVERIFY(repair->beginAdbOperation());
        // Opt in only in this test so shutdown can exercise the normal protected task's callbacks.
        repair->setProperty(DeviceOperationLease::ApplicationExitExemptProperty, true);
        repair->startModuleInstall();
        process = repair->repairProcess;
        QTRY_VERIFY_WITH_TIMEOUT(audit().contains(QStringLiteral("\"push\"")), 5000);
    } else {
        const QString toolDir = fixturePath + "/config-tools/5";
        QVERIFY(QDir().mkpath(toolDir));
        QVERIFY(QDir().mkpath(fixturePath + "/bin/7zip"));
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixturePath + "/bin/7zip/7z.exe"));
        QVERIFY(putFile(fixturePath + "/bin/7zip/7z.dll", "stub"));
        QVERIFY(putFile(fixturePath + "/bin/7zip/7z-behavior.txt", "hang"));
        QVERIFY(putFile(toolDir + "/target.zip", QByteArray("PK\x03\x04", 4) + "fake archive"));
        QVERIFY(putFile(fixturePath + "/download_config.txt",
            "header\n5|zip|target.exe|https://example.test/archive\n"));
        config.reset(new ConfigWindow);
        config->downloadFile(5);
        QTRY_VERIFY_WITH_TIMEOUT(config->extractProcess && config->extractProcess->state() == QProcess::Running, 5000);
        process = config->extractProcess;
    }
    QVERIFY(process && process->state() == QProcess::Running);
    QVERIFY(!ProcessManager::registration(process).businessConnections.isEmpty());
    int exitObservers = 0;
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
        [&](int, QProcess::ExitStatus) { ++exitObservers; });
    const int messagesBefore = messages;
    bool stopped = false;
    ProcessManager::stopAllProcessesAsync(this, [&] { stopped = true; });
    QTRY_VERIFY_WITH_TIMEOUT(stopped, 5000);
    QCOMPARE(exitObservers, 1);
    QVERIFY(process && process->state() == QProcess::NotRunning);
    QVERIFY(ProcessManager::registration(process).businessConnections.isEmpty());
    const QString commandsAtStop = audit();
    QTest::qWait(80);
    QCOMPARE(messages, messagesBefore);
    QCOMPARE(audit(), commandsAtStop);
    if (repairTask) {
        QCOMPARE(repair->currentModuleIndex, 0);
        QCOMPARE(repair->moduleInstallStep, RepairWindow::ModuleInstallStep::Push);
    } else {
        QCOMPARE(config->pendingToolId, 5);
        QVERIFY(!QFile::exists(fixturePath + "/config-tools/5/app/payload/target-started.txt"));
    }
}

void DeviceOperationTests::externalLauncherDetectsKinds()
{
    QCOMPARE(int(ExternalLauncher::executableKind(QCoreApplication::applicationFilePath())),
             int(ExternalLauncher::Kind::Console));
    const QString text = fixturePath + "/plain.txt";
    QVERIFY(putFile(text, "not a program"));
    QCOMPARE(int(ExternalLauncher::executableKind(text)), int(ExternalLauncher::Kind::Unknown));
    const QString notepad = qEnvironmentVariable("SystemRoot") + "/notepad.exe";
    if (QFile::exists(notepad))
        QCOMPARE(int(ExternalLauncher::executableKind(notepad)), int(ExternalLauncher::Kind::Gui));
}

void DeviceOperationTests::externalLauncherReportsMissingFile()
{
    const QString error = ExternalLauncher::launch(fixturePath + "/missing.exe", fixturePath);
    QVERIFY2(error.contains("找不到"), qPrintable(error));
}

void DeviceOperationTests::configRejectsUnsafeInputs()
{
    QVERIFY(putFile(fixturePath + "/download_config.txt",
        "id|type|file|url\n"
        "1|exe|safe.exe|https://example.test/file\n"
        "2|zip|tool.exe|https://example.test/archive\n"
        "3|exe|bad.exe|http://example.test/file\n"
        "4|exe|../bad.exe|https://example.test/file\n"
        "5|bat|bad.bat|https://example.test/file\n"
        "6|exe|bad.exe|https:///file\n"));
    ConfigWindow window;
    QCOMPARE(window.configData.size(), 2);
    for (const QString &name : {QString("CON.exe"), QString("LPT1.exe"), QString("bad?.exe"),
                                QString("bad.exe."), QString("bad.exe "), QString("../tool.exe")})
        QVERIFY(!ConfigWindow::isSafeFileName(name));
    QVERIFY(ConfigWindow::isSafeFileName("中文 tool.exe"));
    QVERIFY(putFile(fixturePath + "/download_config.txt", "header\n6|exe|new.exe|https://example.test/new\n"));
    window.loadConfigFile();
    QCOMPARE(window.configData.size(), 1);
    QVERIFY(window.configData.contains(6));
}

void DeviceOperationTests::configTimeoutRetryRestoresButton()
{
    QVERIFY(putFile(fixturePath + "/download_config.txt", "header\n1|exe|tool.exe|https://example.test/tool\n"));
    ConfigWindow window;
    window.activeDownloadPaths[1] = fixturePath + "/tool.exe";
    window.buttons[0]->setEnabled(false);
    ConfigIoService::Result result;
    result.error = QStringLiteral("下载传输停滞超时");
    result.timedOut = true;
    window.onFileDownloadFinished(1, window.configData.value(1), result);
    QCOMPARE(window.retryCount.value(1), 1);
    QVERIFY(!window.buttons[0]->isEnabled());
    // The retry uses the offline proxy configured by initTestCase and fails.
    QTRY_VERIFY_WITH_TIMEOUT(window.buttons[0]->isEnabled(), 10000);
    QVERIFY(window.activeDownloadPaths.isEmpty());
    QVERIFY(window.retryCount.isEmpty());
    QCOMPARE(window.buttons[0]->text(), QString("tool"));
    QVERIFY(!QFile::exists(fixturePath + "/tool.exe"));
}

void DeviceOperationTests::configExistingExeWithoutHashCanLaunch()
{
    QVERIFY(putFile(fixturePath + "/download_config.txt", "header\n1|exe|adb.exe|https://example.test/tool\n"));
    QVERIFY(QDir().mkpath(fixturePath + "/config-tools/1"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/config-tools/1/adb.exe"));
    ConfigWindow window;
    window.downloadFile(1);
    // 控制台程序由 ShellExecuteEx 启动，审计文件写入其独立目录。
    QTRY_VERIFY_WITH_TIMEOUT(audit().contains("[\"adb\"]"), 10000);
    QVERIFY(window.buttons[0]->isEnabled());
    QVERIFY(window.activeDownloadPaths.isEmpty());
}

void DeviceOperationTests::configRejectsInvalidCachedExe()
{
    const QString toolDir = fixturePath + "/config-tools/1";
    QVERIFY(QDir().mkpath(toolDir));
    QVERIFY(putFile(toolDir + "/tool.exe", "<html>not an exe</html>"));
    QVERIFY(putFile(fixturePath + "/download_config.txt",
        "header\n1|exe|tool.exe|https://example.test/tool\n"));
    ConfigWindow window;
    window.downloadFile(1);
    QCOMPARE(readFile(toolDir + "/tool.exe"), QByteArray("<html>not an exe</html>"));
    QCOMPARE(window.activeDownloadPaths.value(1), toolDir + "/tool.exe");
    // 离线代理让重下失败，按钮恢复可用即可证明走了重新下载分支。
    QTRY_VERIFY_WITH_TIMEOUT(window.activeDownloadPaths.isEmpty(), 5000);
    QVERIFY(window.buttons[0]->isEnabled());
    QCOMPARE(readFile(toolDir + "/tool.exe"), QByteArray("<html>not an exe</html>"));
    QVERIFY(audit().isEmpty());
}

void DeviceOperationTests::configEntriesUseIndependentDirectories()
{
    QVERIFY(putFile(fixturePath + "/download_config.txt",
        "header\n1|exe|adb.exe|https://example.test/one\n2|exe|adb.exe|https://example.test/two\n"));
    QVERIFY(QDir().mkpath(fixturePath + "/config-tools/1"));
    QVERIFY(QDir().mkpath(fixturePath + "/config-tools/2"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/config-tools/1/adb.exe"));
    QVERIFY(putFile(fixturePath + "/config-tools/2/adb.exe", "<html>not an exe</html>"));
    ConfigWindow window;
    window.downloadFile(2);
    // 2 号无效缓存只在新下载校验成功后替换，绝不复用 1 号程序。
    QCOMPARE(readFile(fixturePath + "/config-tools/2/adb.exe"), QByteArray("<html>not an exe</html>"));
    QCOMPARE(window.activeDownloadPaths.value(2), fixturePath + "/config-tools/2/adb.exe");
    QVERIFY(QFile::exists(fixturePath + "/config-tools/1/adb.exe"));
    QTRY_VERIFY_WITH_TIMEOUT(window.activeDownloadPaths.isEmpty(), 5000);
    QVERIFY(window.buttons[1]->isEnabled());
    QCOMPARE(readFile(fixturePath + "/config-tools/2/adb.exe"), QByteArray("<html>not an exe</html>"));
    QVERIFY(audit().isEmpty());
}

void DeviceOperationTests::configZipExtractsToIsolatedDirectory()
{
    const QString toolDir = fixturePath + "/config-tools/5";
    const QString appDir = toolDir + "/app";
    QVERIFY(QDir().mkpath(toolDir));
    // 假 7z：记录参数并生成带 payload 子目录的目标文件。
    QVERIFY(QDir().mkpath(fixturePath + "/bin/7zip"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/bin/7zip/7z.exe"));
    QVERIFY(putFile(fixturePath + "/bin/7zip/7z.dll", "stub"));
    QVERIFY(putFile(toolDir + "/target.zip",
                    QByteArray("PK\x03\x04", 4) + "fake archive"));
    QVERIFY(putFile(fixturePath + "/download_config.txt",
        "header\n5|zip|target.exe|https://example.test/archive\n"));
    QVERIFY(QDir().mkpath(fixturePath + "/config-tools/2"));
    QVERIFY(putFile(fixturePath + "/config-tools/2/sentinel.txt", "keep"));
    const QByteArray adbHash = QCryptographicHash::hash(
        readFile(fixturePath + "/adb.exe"), QCryptographicHash::Sha256);

    ConfigWindow window;
    QVERIFY(putFile(fixturePath + "/bin/7zip/7z-behavior.txt", "partial"));
    window.downloadFile(5);
    QTRY_VERIFY_WITH_TIMEOUT(lastMessage.contains(QStringLiteral("7z 退出码 1")), 10000);
    QVERIFY(!QFileInfo::exists(appDir + "/payload/target.exe"));
    QTRY_VERIFY_WITH_TIMEOUT(QDir(toolDir).entryList({"app-stage-*"}, QDir::Dirs).isEmpty(), 5000);
    QVERIFY(putFile(fixturePath + "/bin/7zip/7z-behavior.txt", "success"));
    window.downloadFile(5);
    window.downloadFile(5); // Duplicate requests while lookup is pending are ignored.
    QCOMPARE(window.activeDownloadPaths.size(), 1);
    QVERIFY(!window.buttons[4]->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(appDir + "/payload/target-started.txt"), 10000);

    int extractions = 0;
    for (const QString &line : audit().split('\n', Qt::SkipEmptyParts)) {
        const auto args = QJsonDocument::fromJson(line.toUtf8()).array();
        if (args.at(0).toString() != "7z" || args.at(1).toString() != "x") continue;
        ++extractions;
        QCOMPARE(args.size(), 8);
        QVERIFY(args.at(5).toString().startsWith("-o"));
        const auto stage = QDir::fromNativeSeparators(args.at(5).toString().mid(2));
        QCOMPARE(QFileInfo(stage).absolutePath(), toolDir);
        QVERIFY(QFileInfo(stage).fileName().startsWith("app-stage-"));
        QVERIFY(!QFileInfo::exists(stage));
        QCOMPARE(QDir::fromNativeSeparators(args.at(7).toString()), toolDir + "/target.zip");
    }
    QCOMPARE(extractions, 2); // One incomplete attempt, one retry despite the duplicate click.
    // 解压只影响本编号目录，根目录内置工具与其它编号保持不变。
    QCOMPARE(QCryptographicHash::hash(readFile(fixturePath + "/adb.exe"),
                                      QCryptographicHash::Sha256), adbHash);
    QVERIFY(QFile::exists(fixturePath + "/config-tools/2/sentinel.txt"));
    QVERIFY(!QDir(fixturePath + "/config-tools/2/app").exists());
}

void DeviceOperationTests::configDestroyDuringLookupDoesNotLaunch()
{
    QVERIFY(putFile(fixturePath + "/download_config.txt",
        "header\n1|zip|tool.exe|https://example.test/tool\n"));
    const QString path = fixturePath + "/config-tools/1/tool.zip";
    const QString directory = fixturePath + "/config-tools/1/app";
    auto entered = std::make_shared<std::atomic_bool>(false);
    auto stopped = std::make_shared<std::atomic_bool>(false);
    auto runs = std::make_shared<std::atomic_int>(0);
    auto *window = new ConfigWindow;
    QVERIFY(ConfigIoService::start("tool:" + path, window,
        [=](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
            ++*runs;
            *entered = true;
            while (!cancel) QThread::msleep(1);
            const auto result = ConfigIoService::findExecutable(directory, "tool.exe", cancel);
            *stopped = true;
            return result;
        }, {}, {}, "https://example.test/tool|zip|tool.exe"));
    window->downloadFile(1);
    window->downloadFile(1);
    QCOMPARE(window->activeDownloadPaths.size(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(entered->load(), 1000);
    delete window;
    QTRY_VERIFY_WITH_TIMEOUT(!ConfigIoService::hasPendingTasks(), 2000);
    QCOMPARE(runs->load(), 1);
    QVERIFY(stopped->load());
    QVERIFY(audit().isEmpty());
    QVERIFY(!QDir(directory).exists());
}

void DeviceOperationTests::installationFailureIsNotSuccess_data()
{
    QTest::addColumn<bool>("apk");
    QTest::addColumn<QByteArray>("output");
    QTest::addColumn<int>("code");
    QTest::newRow("module-not-installed") << false << QByteArray("Error: module is not installed") << 1;
    QTest::newRow("module-done-failure") << false << QByteArray("Done unpacking; installation failed") << 1;
    QTest::newRow("module-zero-with-error") << false << QByteArray("Error: installation failed") << 0;
    QTest::newRow("apk-unsuccessful") << true << QByteArray("Installation unsuccessful") << 0;
    QTest::newRow("apk-success-nonzero") << true << QByteArray("Success") << 1;
}

void DeviceOperationTests::installationFailureIsNotSuccess()
{
    QFETCH(bool, apk);
    QFETCH(QByteArray, output);
    QFETCH(int, code);
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + "/install-output.txt", output));
    QVERIFY(putFile(fixturePath + "/install-code.txt", QByteArray::number(code)));
    RepairWindow repair;
    repair.repairProcess = ProcessManager::createProcess(&repair);
    QVERIFY(repair.beginAdbOperation());
    if (apk) {
        repair.apkFilesToInstall = {fixturePath + "/test.apk"};
        ProcessManager::connectBusiness(repair.repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                &repair, &RepairWindow::onApkInstallStepFinished);
        repair.startAdbCommand({"push", repair.apkFilesToInstall.first(), "/data/local/tmp/test.apk"});
        QTRY_COMPARE_WITH_TIMEOUT(repair.currentApkIndex, 1, 5000);
        QCOMPARE(repair.successCount, 0);
        QCOMPARE(repair.failCount, 1);
    } else {
        repair.moduleFilesToInstall = {fixturePath + "/test.zip"};
        repair.startModuleInstall();
        QTRY_COMPARE_WITH_TIMEOUT(repair.currentModuleIndex, 1, 5000);
        QCOMPARE(repair.moduleSuccessCount, 0);
        QCOMPARE(repair.moduleFailCount, 1);
    }
    QVERIFY(!audit().contains("\"reboot\""));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::repairTimeoutRestoresControls_data()
{
    QTest::addColumn<QString>("stage");
    QTest::newRow("push") << "push";
    QTest::newRow("root-command") << "shell";
}

void DeviceOperationTests::repairTimeoutRestoresControls()
{
    QFETCH(QString, stage);
    DeviceCheckWindow detector;
    awaitAdb(detector);
    QVERIFY(putFile(fixturePath + (stage == "push" ? "/push-behavior.txt" : "/shell-behavior.txt"), "hang"));
    RepairWindow repair;
    repair.commandTimeoutMs = 150;
    repair.repairProcess = ProcessManager::createProcess(&repair);
    QVERIFY(repair.beginAdbOperation());
    bool continued = false;
    ProcessManager::connectBusiness(repair.repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            &repair, [&](int, QProcess::ExitStatus) { continued = true; });
    repair.startAdbCommand(stage == "push" ? QStringList{"push", "test.zip", "/data/local/tmp/test.zip"}
                                           : QStringList{"shell", "su -c id"});
    QTRY_VERIFY_WITH_TIMEOUT(repair.operationSerial.isEmpty(), 5000);
    QVERIFY(!continued);
    QCOMPARE(repair.repairProcess->state(), QProcess::NotRunning);
    QVERIFY(!repair.commandWatchdog.isActive());
    QVERIFY(repair.buttons[RepairWindow::InstallModule]->isEnabled());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(lastMessage.contains(QStringLiteral("操作结果未确认")));
}

void DeviceOperationTests::rootQuoting_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QString>("option");
    const QStringList names = {"Normal.apk", "My App.apk", "单引号'空 格.apk",
                              "semi;printf INJECTED.apk", "$(printf INJECTED).zip",
                              "back\x60printf INJECTED\x60.zip", "dollar$HOME&test.zip", "percent%1%2.apk"};
    for (int i = 0; i < names.size(); ++i) {
        for (const QString &option : {QString("-c"), QString("-s")}) {
            QTest::newRow(qPrintable(QString::number(i) + option)) << names[i] << option;
        }
    }
}

void DeviceOperationTests::rootQuoting()
{
    QFETCH(QString, fileName);
    QFETCH(QString, option);
    const QString remote = "/data/local/tmp/" + fileName;
    const QString command = ShellCommand::asRoot("printf '%s' " + ShellCommand::quote(remote), option);
    // 仅用本地 POSIX shell 模拟两层解析；su 被无权限的函数替身覆盖。
    const QString bash = "C:/Program Files/Git/bin/bash.exe";
    QVERIFY2(QFile::exists(bash), "POSIX shell is required for quoting regression tests");
    QProcess process;
    process.start(bash, {"--noprofile", "--norc", "-c",
        "su() { /bin/sh -c \"$2\"; }; " + command});
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitCode(), 0);
    QCOMPARE(QString::fromUtf8(process.readAllStandardOutput()), remote);
    QVERIFY(process.readAllStandardError().isEmpty());
}

void DeviceOperationTests::apkCommandsQuoteInstallAndCleanup()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QTRY_COMPARE(DeviceManager::instance()->currentMode(), DeviceManager::ADB);
    repair.apkFilesToInstall = {fixturePath + "/My App's;test.apk"};
    repair.repairProcess = ProcessManager::createProcess(&repair);
    ProcessManager::connectBusiness(repair.repairProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            &repair, &RepairWindow::onApkInstallStepFinished);
    QVERIFY(repair.beginAdbOperation());
    repair.startAdbCommand({"push", repair.apkFilesToInstall[0],
        "/data/local/tmp/My App's;test.apk"});
    QTRY_COMPARE_WITH_TIMEOUT(repair.currentApkIndex, 1, 5000);
    QCOMPARE(repair.successCount, 1);
    QCOMPARE(repair.failCount, 0);
    const QString remote = "/data/local/tmp/My App's;test.apk";
    for (const QString cmd : {"pm install -r ", "rm -f "}) {
        const QString quoted = ShellCommand::asRoot(cmd + ShellCommand::quote(remote));
        const QByteArray json = QJsonDocument(QJsonArray{"adb", "-s", "mock-serial", "shell", quoted}).toJson(QJsonDocument::Compact);
        QVERIFY(audit().contains(QString::fromUtf8(json)));
    }
}

void DeviceOperationTests::moduleCommandsQuoteInstallAndCleanup_data()
{
    QTest::addColumn<int>("manager");
    QTest::addColumn<QString>("installPrefix");
    QTest::newRow("Magisk") << 0 << "magisk --install-module ";
    QTest::newRow("APatch") << 1 << "/data/adb/ap/bin/apd module install ";
    QTest::newRow("KernelSU") << 2 << "/data/adb/ksu/bin/ksud module install ";
}

void DeviceOperationTests::moduleCommandsQuoteInstallAndCleanup()
{
    QFETCH(int, manager);
    QFETCH(QString, installPrefix);
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QTRY_COMPARE(DeviceManager::instance()->currentMode(), DeviceManager::ADB);
    repair.rootManagerType = static_cast<RepairWindow::RootManager>(manager);
    repair.moduleFilesToInstall = {fixturePath + "/My Module's;test.zip"};
    repair.repairProcess = ProcessManager::createProcess(&repair);
    QVERIFY(repair.beginAdbOperation());
    repair.startModuleInstall();
    QTRY_COMPARE_WITH_TIMEOUT(repair.currentModuleIndex, 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(repair.buttons[RepairWindow::InstallModule]->text(), QString("安装模块"), 5000);
    QCOMPARE(repair.moduleSuccessCount, 1);
    QCOMPARE(repair.moduleFailCount, 0);
    const QString remote = "/data/local/tmp/My Module's;test.zip";
    for (const QString &cmd : {installPrefix, QString("rm -f ")}) {
        const QString quoted = ShellCommand::asRoot(cmd + ShellCommand::quote(remote));
        const QByteArray json = QJsonDocument(QJsonArray{"adb", "-s", "mock-serial", "shell", quoted}).toJson(QJsonDocument::Compact);
        QVERIFY(audit().contains(QString::fromUtf8(json)));
    }
}
