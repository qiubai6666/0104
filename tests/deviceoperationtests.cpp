#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

int DeviceOperationTests::exitHelper(QApplication &application, const QStringList &arguments)
{
    const QString state = arguments.value(2), evidence = arguments.value(3);
    // cleanupAndExit may remove only this child's disposable resource directory.
    fixturePath = evidence + "/exit-resources";
    if (!QDir().mkpath(fixturePath) || !putFile(fixturePath + "/download_config.txt", "")) return 80;
    adbOverride = evidence + "/adb.exe"; fastbootOverride = evidence + "/fastboot.exe";
    qputenv("ORANGE_EXIT_HELPER_EVIDENCE", evidence.toUtf8());
    QCoreApplication::setOrganizationName("OrangeToolsTests");
    QCoreApplication::setApplicationName("ExitHelper");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, evidence + "/settings");
    application.setQuitOnLastWindowClosed(false);
    // Refuse network traffic locally; never contact the cloud in exit regressions.
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 1));
    MenuWidget menu; menu.show();
    menu.buttons[MenuWidget::RepairTools]->click();
    auto *repair = menu.repairWindow;
    repair->buttons[RepairWindow::OpenList]->click();
    auto *openlist = repair->openListWindow;
    if (state == "minimized") repair->toolWorkspace->showMinimized();
    if (state == "hidden") repair->toolWorkspace->hide();
    // The actual installer runs this test executable's fake ADB. Never reserve
    // a lease by hand to pretend an install/transfer process is in flight.
    DeviceManager::instance()->stopMonitoring();
    auto *installer = openlist->findChild<OpenListInstaller *>();
    if (!installer) return 81;
    if (state.startsWith("wireless-")) {
        if (!QFile::copy(evidence + "/scrcpy.exe", fixturePath + "/scrcpy.exe") ||
            !putFile(evidence + "/openlist-exit-behavior.txt", state.toUtf8())) return 87;
        menu.wirelessCastEntry->click();
        if (!menu.wirelessCastWindow) return 88;
    }
    if (state == "install" || state == "transfer") {
        if (!putFile(evidence + "/mode.txt", "adb") ||
            !putFile(evidence + "/openlist-exit-behavior.txt", state.toUtf8()) ||
            !putFile(evidence + "/exit-package.apk", "fixture APK")) return 82;
    }
    if (state == "large-directory") {
        for (int directory = 0; directory < 30; ++directory) {
            const QString path = fixturePath + QString("/large-%1").arg(directory);
            if (!QDir().mkpath(path)) return 83;
            for (int file = 0; file < 100; ++file)
                if (!putFile(path + QString("/file-%1.txt").arg(file), "cleanup fixture")) return 84;
        }
    }
#ifdef Q_OS_WIN
    HANDLE locked = INVALID_HANDLE_VALUE;
    if (state == "locked-file") {
        const QString file = fixturePath + "/locked.bin";
        if (!putFile(file, "keep locked contents")) return 85;
        locked = CreateFileW(reinterpret_cast<LPCWSTR>(file.utf16()), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
        if (locked == INVALID_HANDLE_VALUE) return 86;
    }
    const auto unlock = qScopeGuard([&] { if (locked != INVALID_HANDLE_VALUE) CloseHandle(locked); });
#endif
    QObject operation(openlist);
    const bool protectedOperation = state == "busy" || state == "quit-busy";
    if (protectedOperation && !DeviceOperationLease::acquire(&operation)) return 90;
    auto *shutdown = ApplicationShutdown::instance();
    QObject observer;
    int prepares = 0, cleanupHeartbeats = 0, commandCountAtExit = -1;
    bool cleaning = false, processesStopped = false, workersStopped = false;
    bool activeProcessSeen = false;
    QPointer<QProcess> activeProcess;
    auto cancellationWorkerStarted = std::make_shared<std::atomic_bool>(false);
    if (state == "wireless-reconnect") {
        // Keep the event loop alive beyond the production 1500 ms reconnect
        // delay, as a slow cancellable I/O operation would during shutdown.
        if (!ConfigIoService::start("exit-drain-fixture", &observer,
            [cancellationWorkerStarted](const ConfigIoService::Cancel &cancel, const ConfigIoService::Progress &) {
                *cancellationWorkerStarted = true;
                while (!cancel) QThread::msleep(1);
                QThread::msleep(1800);
                return ConfigIoService::Result();
            }, {})) return 89;
    }
    shutdown->registerWindow(&observer, [] { return false; }, [&] { ++prepares; });
    QObject::connect(shutdown, &ApplicationShutdown::cleanupStarted, &observer, [&] {
        cleaning = true;
        processesStopped = !ProcessManager::hasActiveDeviceProcesses() &&
                           (!activeProcess || activeProcess->state() == QProcess::NotRunning);
        workersStopped = !ConfigIoService::hasPendingTasks();
    });
    QTimer heartbeat;
    QObject::connect(&heartbeat, &QTimer::timeout, &observer, [&] {
        if (cleaning) ++cleanupHeartbeats;
    });
    heartbeat.start(1);
    const auto commandCount = [&] { return QDir(evidence).entryList({"command-*.json"}, QDir::Files).size(); };
    QTimer messageCloser;
    QObject::connect(&messageCloser, &QTimer::timeout, &menu, [] {
        for (QWidget *widget : QApplication::topLevelWidgets())
            if (auto *message = qobject_cast<QMessageBox *>(widget)) message->accept();
    });
    messageCloser.start(10);
    QObject::connect(&application, &QCoreApplication::aboutToQuit, &menu, [&] {
        if (!menu.isVisible() && !repair->isVisible() && !openlist->isVisible())
            putFile(evidence + "/exit-result.txt", "all windows closed");
        const auto &result = shutdown->cleanupResult();
        QObject lateOperation;
        const bool rejected = !DeviceOperationLease::acquire(&lateOperation);
        if (!rejected) DeviceOperationLease::release(&lateOperation);
        QJsonObject report;
        report.insert("prepare_calls", prepares);
        report.insert("late_lease_rejected", rejected);
        report.insert("processes_stopped_before_cleanup", processesStopped);
        report.insert("workers_stopped_before_cleanup", workersStopped);
        report.insert("cleanup_heartbeats", cleanupHeartbeats);
        report.insert("active_process_seen", activeProcessSeen);
        report.insert("active_process_stopped", !activeProcess || activeProcess->state() == QProcess::NotRunning);
        report.insert("commands_after_exit_request", commandCountAtExit < 0 ? 0 : commandCount() - commandCountAtExit);
        report.insert("removed", QJsonArray::fromStringList(result.removed));
        report.insert("failed", QJsonArray::fromStringList(result.failed));
        report.insert("skipped", QJsonArray::fromStringList(result.skipped));
        putFile(evidence + "/shutdown-result.json", QJsonDocument(report).toJson(QJsonDocument::Compact));
    });
    const auto requestExit = [&] {
        commandCountAtExit = int(commandCount());
        if (state.startsWith("quit")) {
            QCoreApplication::postEvent(&application, new QEvent(QEvent::Quit));
            if (state == "quit-repeat") {
                QCoreApplication::postEvent(&application, new QEvent(QEvent::Quit));
                QTimer::singleShot(1, &menu, [&] { shutdown->requestExit(); });
            }
        } else menu.buttons[MenuWidget::Exit]->click();
    };
    QTimer processReady;
    QObject::connect(&processReady, &QTimer::timeout, &menu, [&] {
        if (state.startsWith("wireless-")) {
            if (state == "wireless-connect") {
                if (!QFile::exists(evidence + "/openlist-process-started.txt")) return;
                for (QProcess *process : menu.wirelessCastWindow->findChildren<QProcess *>())
                    if (process->state() == QProcess::Running) activeProcess = process;
            } else {
                if (menu.screenCastController->state() != ScreenCastController::Streaming ||
                    !cancellationWorkerStarted->load()) return;
                bool scrcpyStarted = false;
                for (const QString &file : QDir(evidence).entryList({"command-*.json"}, QDir::Files)) {
                    const auto command = QJsonDocument::fromJson(readFile(evidence + '/' + file)).array();
                    if (!command.isEmpty() && command.at(0).toString() == "scrcpy")
                        scrcpyStarted = true;
                }
                if (!scrcpyStarted) return;
                for (QProcess *process : menu.screenCastController->findChildren<QProcess *>())
                    if (process->state() == QProcess::Running) activeProcess = process;
            }
            if (!activeProcess) { application.exit(97); return; }
            activeProcessSeen = true;
            processReady.stop();
            requestExit();
            return;
        }
        if (!QFile::exists(evidence + "/openlist-process-started.txt")) return;
        for (QProcess *process : installer->findChildren<QProcess *>())
            if (process->state() == QProcess::Running) activeProcess = process;
        if (!activeProcess || DeviceOperationLease::owner() != installer ||
            DeviceOperationLease::blocksApplicationExit()) { application.exit(95); return; }
        activeProcessSeen = true;
        processReady.stop();
        requestExit();
    });
    processReady.setInterval(5);
    QTimer::singleShot(50, &menu, [&] {
        if (state.startsWith("wireless-")) {
            auto *page = menu.wirelessCastWindow;
            auto *ip = page->findChild<QLineEdit *>("wirelessIp");
            auto *port = page->findChild<QLineEdit *>("wirelessPort");
            auto *connect = page->findChild<QPushButton *>("wirelessConnectButton");
            if (!ip || !port || !connect) { application.exit(98); return; }
            ip->setText("192.0.2.1"); port->setText("37123");
            connect->click();
            processReady.start();
            return;
        }
        if (state == "install" || state == "transfer") {
            const bool started = state == "install"
                ? installer->install(evidence + "/exit-package.apk", "mock-serial")
                : installer->transfer(evidence + "/exit-package.apk", "mock-serial");
            if (!started) { application.exit(96); return; }
            processReady.start();
            return;
        }
        if (state == "download") {
            auto *button = openlist->findChild<QPushButton *>("openListInstallMt");
            if (!button) { application.exit(93); return; }
            button->click(); // Active download, before the proxy failure is delivered.
            if (!openlist->isBusy() || repair->hasActiveOugaTask()) { application.exit(94); return; }
        }
        requestExit();
        if (!protectedOperation) return;
        QTimer::singleShot(80, &menu, [&] {
            if (!menu.isVisible() || !repair->isVisible() || !openlist->isVisible() ||
                DeviceOperationLease::owner() != &operation || shutdown->inProgress() ||
                DeviceOperationLease::applicationShuttingDown()) { application.exit(92); return; }
            putFile(evidence + "/busy-result.txt", "exit blocked");
            DeviceOperationLease::release(&operation);
            requestExit(); // The same exit path succeeds after protection is released.
        });
    });
    QTimer::singleShot(15000, &application, [&] { application.exit(91); });
    const int result = application.exec();
    return result;
}

// 假 ADB/Fastboot 只读写临时夹具，不访问 USB、网络或运行任何刷机程序。
int helperMain(QCoreApplication &application)
{
    const QString base = QFileInfo(application.applicationFilePath()).baseName();
    const QString directory = application.applicationDirPath();
    QStringList args = application.arguments().mid(1);
    if (args.value(0) == "--instance-lock-probe") {
        QLockFile lock(args.value(1));
        lock.setStaleLockTime(0);
        return lock.tryLock(0) ? 0 : 73;
    }
    QJsonArray command;
    command.append(base);
    for (const QString &arg : args) command.append(arg);
    // One closed record per command: no shared append races or buffered records
    // hidden while the fake flash deliberately stays running.
    const QString auditDirectory = qEnvironmentVariable("ORANGE_EXIT_HELPER_EVIDENCE", directory);
    QFile auditFile(auditDirectory + "/command-" + QUuid::createUuid().toString(QUuid::Id128) + ".json");
    if (!auditFile.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return 90;
    const QByteArray record = QJsonDocument(command).toJson(QJsonDocument::Compact);
    if (auditFile.write(record) != record.size() || !auditFile.flush()) return 91;
    auditFile.close();
    if (base == "scrcpy") return application.exec();
    if (base == "7z") {
        if (readFile(directory + "/7z-behavior.txt") == "hang") return application.exec();
        // 假 7z：把自身复制成解压目标，模拟压缩包内的多层目录。
        QString outputDir;
        for (const QString &arg : args) {
            if (arg.startsWith("-o")) { outputDir = arg.mid(2); break; }
        }
        if (outputDir.isEmpty() || !QDir().mkpath(outputDir + "/payload")) return 92;
        const QString target = outputDir + "/payload/target.exe";
        QFile::remove(target);
        if (!QFile::copy(application.applicationFilePath(), target)) return 93;
        if (readFile(directory + "/7z-behavior.txt") == "partial") return 1;
        return 0;
    }
    if (base == "payload-dumper-go") {
        QString output;
        QStringList partitions;
        for (int i = 0; i < args.size(); ++i) {
            if (args.at(i) == "--output" && i + 1 < args.size())
                output = args.at(++i);
            else if (args.at(i) == "-p" && i + 1 < args.size())
                partitions = args.at(++i).split(QLatin1Char(','), Qt::SkipEmptyParts);
        }
        const QByteArray behavior = readFile(directory + "/payload-behavior.txt");
        if (behavior == "hang") {
            for (;;)
                QThread::sleep(1);
        }
        if (behavior == "fail") {
            std::fprintf(stderr, "simulated payload extraction failure\n");
            return 2;
        }
        if (behavior == "missing")
            return 0;
        if (output.isEmpty() || !QDir().mkpath(output))
            return 95;
        QByteArray image = readFile(directory + "/expected-boot.img");
        if (image.isEmpty())
            return 96;
        if (behavior == "badhash")
            image.append('\0');
        for (const QString &partition : partitions) {
            if (!putFile(QDir(output).filePath(partition + ".img"), image))
                return 97;
        }
        std::fputs("50%\n", stdout);
        return 0;
    }
    if (base == "target") {
        return putFile(directory + "/target-started.txt", "yes") ? 0 : 94;
    }
    if (args.value(0) == "-s") { args.removeFirst(); args.removeFirst(); }
    const QByteArray exitBehavior = readFile(directory + "/openlist-exit-behavior.txt");
    if (base == "adb" &&
        ((exitBehavior == "wireless-connect" && args.value(0) == "connect") ||
         (exitBehavior == "transfer" && args.value(0) == "push") ||
         (exitBehavior == "install" && args.value(0) == "shell" &&
          args.join(QLatin1Char(' ')).contains("pm install -r")))) {
        if (!putFile(directory + "/openlist-process-started.txt", QByteArray::number(application.applicationPid()))) return 98;
        return application.exec();
    }
    if (base == "adb" && exitBehavior == "wireless-reconnect" && args.value(0) == "connect") {
        std::printf("connected to %s\n", args.value(1).toUtf8().constData());
        return 0;
    }
    const QByteArray mode = readFile(directory + "/mode.txt");
    if (base == "fastboot" && args.value(0) == "devices") {
        const QByteArray delay = readFile(directory + "/devices-delay-ms.txt");
        if (!delay.isEmpty()) {
            // 外部 fastboot 阻塞替身：保持进程存活，供刷写前通道检查观察。
            QTimer::singleShot(delay.toInt(), &application,
                               [&application]() { application.quit(); });
            return application.exec();
        }
    }
    if (args.value(0) == "devices") {
        if (readFile(directory + "/devices-behavior.txt") == "fail") return 1;
        const QByteArray serial = QFile::exists(directory + "/serial.txt")
            ? readFile(directory + "/serial.txt") : QByteArray("mock-serial");
        const bool multiple = QFile::exists(directory + "/multiple.txt");
        if (base == "adb") {
            std::puts("List of devices attached");
            if (mode == "adb") {
                std::printf("%s\tdevice\n", serial.constData());
                if (multiple) std::puts("other-device\tdevice");
            }
        } else if (mode == "fastboot") {
            std::printf("%s\tfastboot\n", serial.constData());
            if (multiple) std::puts("other-device\tfastboot");
        }
        return 0;
    }
    if (base == "fastboot" && args.value(0) == "flash") {
        putFile(directory + "/flash-started.txt", "yes");
        const QString partition = args.value(1);
        const QByteArray behavior = readFile(directory + "/flash-behavior.txt");
        const QByteArray legacyBehavior = readFile(directory + "/behavior.txt");
        auto countAttempt = [&directory]() {
            const QString path = directory + "/flash-attempts.txt";
            const int attempts = readFile(path).toInt() + 1;
            putFile(path, QByteArray::number(attempts));
            return attempts;
        };
        auto printTransportFailure = [&partition]() {
            const QByteArray name = partition.toUtf8();
            std::fprintf(stderr,
                "Warning: skip copying %s image avb footer (%s partition size: 0, %s image size: 8388608).\n"
                "Sending '%s' (8192 KB) FAILED (AdbWriteEndpointSync failed: 信号灯超时时间已到 (121))\n"
                "fastboot: error: Command failed\n",
                name.constData(), name.constData(), name.constData(), name.constData());
        };
        if (behavior == "fail-121") {
            countAttempt();
            printTransportFailure();
            return 1;
        }
        if (behavior == "succeed-on-second" || behavior == "succeed-on-third"
            || behavior == "succeed-on-fourth") {
            const int attempts = countAttempt();
            const int successAt = behavior == "succeed-on-second" ? 2
                : behavior == "succeed-on-third" ? 3 : 4;
            if (attempts < successAt) {
                printTransportFailure();
                return 1;
            }
        } else if (behavior == "no-finish") {
            countAttempt();
            std::puts("Sending 'boot' (8192 KB) OKAY");
            return 0;
        } else if (behavior == "failed-finished") {
            countAttempt();
            std::puts("FAILED (remote: 'Flashing is not allowed in Locked State')");
            std::puts("Finished. Total time: 0.1s");
            return 0;
        } else if (behavior == "remote-locked") {
            countAttempt();
            std::fputs("FAILED (remote: 'Flashing is not allowed in Locked State')\n"
                       "fastboot: error: Command failed\n", stderr);
            return 1;
        } else if (behavior == "hang"
                   || (behavior.isEmpty() && legacyBehavior == "hang")) {
            countAttempt();
            return application.exec();
        } else {
            countAttempt();
        }
        QTimer::singleShot(200, &application, [&application]() {
            std::puts("OKAY\nFinished. Total time: 0.2s");
            application.quit();
        });
        return application.exec();
    }
    if (base == "fastboot" && args.value(0) == "erase"
        && readFile(directory + "/erase-behavior.txt") == "fail-121") {
        std::fputs("Erasing FAILED (AdbWriteEndpointSync failed: semaphore timeout (121))\n"
                   "fastboot: error: Command failed\n", stderr);
        return 1;
    }
    if (base == "adb" && args.value(0) == "push" && QFile::exists(directory + "/push-behavior.txt")) {
        const QByteArray behavior = readFile(directory + "/push-behavior.txt");
        if (behavior == "hang") return application.exec();
        QTimer::singleShot(200, &application, [&application, directory, args, behavior]() {
            if (QFileInfo(args.value(1)).fileName() == "first.txt") {
                if (behavior == "crash-first") {
#ifdef Q_OS_WIN
                    // CRT abort exits with code 3 (NormalExit) and may invoke
                    // Windows crash reporting. End only this fake-tool process
                    // with an exception status to exercise QProcess::CrashExit.
                    TerminateProcess(GetCurrentProcess(), 0xC0000005u);
#else
                    std::abort();
#endif
                    return;
                }
                if (behavior == "fail-first") {
                    std::fprintf(stderr, "adb: error: simulated device transfer failure\n");
                    application.exit(1);
                    return;
                }
            }
            QDir().mkpath(directory + "/device");
            const QString target = directory + "/device/" + QFileInfo(args.value(2)).fileName();
            QFile::remove(target);
            if (!QFile::copy(args.value(1), target)) { application.exit(1); return; }
            if (behavior == "disconnect-after-first") putFile(directory + "/mode.txt", "none");
            std::puts("1 file pushed");
            application.exit(0);
        });
        return application.exec();
    }
    if (base == "fastboot" && args.value(0) == "reboot-bootloader") {
        const QByteArray behavior = readFile(directory + "/reboot-bootloader-behavior.txt");
        // 模拟设备离开再重新枚举，供应用的重进 Fastboot 轮询观察。
        putFile(directory + "/mode.txt", "none");
        QThread::msleep(400);
        putFile(directory + "/mode.txt", "fastboot");
        if (behavior == "fail-121") {
            std::fputs("Rebooting into bootloader FAILED "
                       "(AdbWriteEndpointSync failed: 信号灯超时时间已到 (121))\n"
                       "fastboot: error: Command failed\n", stderr);
            return 1;
        }
        return 0;
    }
    if (args.value(0) == "reboot") {
        if (base == "adb") {
            const QByteArray adbBehavior = readFile(directory + "/adb-reboot-behavior.txt");
            if (adbBehavior == "deliver-121") {
                putFile(directory + "/mode.txt",
                        args.contains("bootloader") ? "fastboot" : "adb");
                std::fputs("error: closed\n", stderr);
                return 1;
            }
            if (adbBehavior == "stay-adb") {
                putFile(directory + "/mode.txt", "adb");
                return 0;
            }
        }
        const QByteArray behavior = readFile(directory + "/reboot-behavior.txt");
        if (base == "fastboot"
            && (behavior == "deliver-121" || behavior == "deliver-121-once")) {
            putFile(directory + "/mode.txt", "adb");
            if (behavior == "deliver-121-once")
                QFile::remove(directory + "/reboot-behavior.txt");
            std::fputs("Rebooting FAILED (AdbWriteEndpointSync failed: "
                       "信号灯超时时间已到 (121))\nfastboot: error: Command failed\n", stderr);
            return 1;
        }
        if (base == "fastboot" && behavior == "no-adb") {
            putFile(directory + "/mode.txt", "none");
            return 0;
        }
        if (behavior == "fail-stay" || behavior == "fail-reboot"
            || behavior == "fail-stay-unverified") {
            if (base == "fastboot") {
                std::fputs("Rebooting                                  FAILED "
                           "(AdbWriteEndpointSync failed: 信号灯超时时间已到。 (121))\n"
                           "fastboot: error: Command failed\n", stderr);
            } else {
                std::fputs("error: closed\n", stderr);
            }
            if (behavior == "fail-stay-unverified")
                putFile(directory + "/devices-behavior.txt", "fail");
            if (behavior == "fail-reboot")
                putFile(directory + "/mode.txt", base == "fastboot" ? "adb" : "none");
            return 1;
        }
        putFile(directory + "/mode.txt", args.contains("bootloader") ? "fastboot" : "adb");
        return 0;
    }
    if (args.value(0) == "getvar") {
        if (args.value(1) == "all" && QFile::exists(directory + "/getvar-all-output.txt")) {
            const QByteArray output = readFile(directory + "/getvar-all-output.txt");
            std::fwrite(output.constData(), 1, size_t(output.size()), stderr);
            return 0;
        }
        const QByteArray behavior = readFile(directory + "/getvar-behavior.txt");
        if (behavior == "hang") return application.exec();
        if (behavior == "hang-once") {
            const QString attemptsPath = directory + "/getvar-attempts.txt";
            const int attempts = readFile(attemptsPath).toInt() + 1;
            putFile(attemptsPath, QByteArray::number(attempts));
            if (attempts == 1) return application.exec();
        } else if (behavior == "fail-121") {
            std::fputs("getvar product FAILED "
                       "(AdbWriteEndpointSync failed: 信号灯超时时间已到 (121))\n"
                       "fastboot: error: Command failed\n", stderr);
            return 1;
        } else if (behavior == "slow") {
            QTimer::singleShot(800, &application, [&application]() {
                std::fprintf(stderr, "product: mock\ncurrent-slot: a\nunlocked: yes\n");
                application.quit();
            });
            return application.exec();
        }
        std::fprintf(stderr, "product: mock\ncurrent-slot: a\nunlocked: yes\n");
        return 0;
    }
    if (base == "adb" && args.value(0) == "exec-out") {
        if (readFile(directory + "/readback-behavior.txt") == "hang") {
            std::fputs("PARTIAL", stdout);
            std::fflush(stdout);
            if (!putFile(directory + "/readback-started.txt", "started")) return 97;
            return application.exec();
        }
        const QString competing = QString::fromUtf8(readFile(directory + "/competing-backup.txt"));
        if (!competing.isEmpty() && !putFile(competing, "original-backup")) return 98;
        // 分区回读替身：16 字节裸数据 + dd 打到 stdout 的统计信息，
        // 后者必须被接收端丢弃，不能进镜像。
        const char payload[16] = {'V', 'I', 'S', 'U', 'A', 'L', 'F', 'L',
                                  'A', 'S', 'H', '0', '0', '0', '1', '!'};
        std::fwrite(payload, 1, sizeof(payload), stdout);
        std::fflush(stdout);
        std::puts("2+0 records in");
        std::puts("2+0 records out");
        std::puts("16 bytes (16 B) copied, 0.001 s, 16 kB/s");
        return 0;
    }
    if (base == "adb" && args.value(0) == "exec-in") {
        // 写入替身：先 drain stdin 到 EOF，模拟 dd 吃完全部数据后才结束。
        _setmode(_fileno(stdin), _O_BINARY);
        qint64 received = 0;
        char buffer[64 * 1024];
        for (;;) {
            const int count = _read(0, buffer, int(sizeof(buffer)));
            if (count <= 0) break;
            received += count;
        }
        if (!putFile(directory + "/exec-in-bytes.txt", QByteArray::number(received))) return 99;
        if (readFile(directory + "/exec-in-behavior.txt") == "io-error") {
            // 退出码仍为 0：服务必须靠 stderr 判失败。
            std::fprintf(stderr,
                         "dd: error writing '/dev/block/by-name/boot_a': Input/output error\n");
            return 0;
        }
        std::fputs("1+0 records in\n1+0 records out\n"
                   "16 bytes (16 B) copied, 0.001 s, 16 kB/s\n",
                   stderr);
        return 0;
    }
    if (args.value(0) == "shell") {
        const QString shellCommand = args.join(QLatin1Char(' '));
        if (readFile(directory + "/shell-behavior.txt") == "hang") return application.exec();
        if ((shellCommand.contains("pm install") || shellCommand.contains("--install-module") ||
             shellCommand.contains("module install")) && QFile::exists(directory + "/install-output.txt")) {
            const QByteArray output = readFile(directory + "/install-output.txt");
            std::puts(output.constData());
            return readFile(directory + "/install-code.txt").toInt();
        }
        if (args.value(1) == "ls") {
            const QByteArray behavior = readFile(directory + "/img-behavior.txt");
            if (behavior == "ls-hang") return application.exec();
            if (behavior == "ls-empty") return 0;
            std::puts(behavior == "ls-outside" ? "/sdcard/other/test.img" : "/sdcard/Download/test.img");
            if (behavior == "change") putFile(directory + "/serial.txt", "replacement-device");
            if (behavior == "ls-fail") { std::fputs("permission denied\n", stderr); return 1; }
            return 0;
        }
        // Root 探测必须返回 0，否则 ADB 写入/擦除/回读会在预检阶段终止。
        if (shellCommand.contains(QStringLiteral("id -u"))) {
            std::puts("0");
        } else if (shellCommand.contains(QStringLiteral("__QF_SLOT__"))) {
            std::puts("__QF_SLOT__\na\n__QF_PRODUCT__\nmock\n__QF_LOCKED__\n0");
            std::puts("__QF_LS__\n__QF_ROOT=/dev/block/by-name");
            std::puts("lrwxrwxrwx 1 root root 16 1970-01-01 00:00 abl_a -> /dev/block/sde1");
            std::puts("lrwxrwxrwx 1 root root 16 1970-01-01 00:00 boot_a -> /dev/block/sde2");
            std::puts("lrwxrwxrwx 1 root root 16 1970-01-01 00:00 system -> /dev/block/dm-0");
            std::puts("lrwxrwxrwx 1 root root 16 1970-01-01 00:00 slot_metadata -> /dev/block/sde3");
            std::puts("lrwxrwxrwx 1 root root 16 1970-01-01 00:00 sda -> /dev/block/sda");
            std::puts("__QF_PROC__\nmajor minor  #blocks  name");
            std::puts(" 259        1     1024 sde1");
            std::puts(" 259        2     2048 sde2");
            std::puts(" 253        0     4096 dm-0");
            std::puts("__QF_MOUNTS__");
            std::puts("/dev/block/dm-0 /system ext4 rw,seclabel,relatime 0 0");
        } else {
            std::puts("Success");
        }
    }
    if (base == "adb" && args.value(0) == "pull" &&
        readFile(directory + "/img-behavior.txt") == "pull-hang") return application.exec();
    if (base == "adb" && args.value(0) == "pull" &&
        readFile(directory + "/img-behavior.txt") == "pull-fail") {
        std::fputs("pull failed\n", stderr);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const QString base = QFileInfo(QString::fromLocal8Bit(argv[0])).baseName();
    if (base == "adb" || base == "fastboot" || base == "scrcpy" || base == "7z" || base == "target" ||
        base == "payload-dumper-go") {
        QCoreApplication application(argc, argv);
        return helperMain(application);
    }
    ScreenScaling::prepare();
    QApplication application(argc, argv);
    if (application.arguments().value(1) == "--exit-helper")
        return DeviceOperationTests::exitHelper(application, application.arguments());
    application.setQuitOnLastWindowClosed(false);
    DeviceOperationTests tests;
    return QTest::qExec(&tests, argc, argv);
}
