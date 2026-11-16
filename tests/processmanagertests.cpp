#include "fixtures/process-test-support.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "deviceoperationlease.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>

// 仅用于本测试启动的 helper；持有句柄后不再按 PID 查找进程。
class HelperHandle
{
public:
    explicit HelperHandle(qint64 pid)
        : handle(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE,
                             FALSE, static_cast<DWORD>(pid))) {}
    ~HelperHandle()
    {
        if (handle) {
            if (WaitForSingleObject(handle, 0) == WAIT_TIMEOUT) {
                TerminateProcess(handle, 0);
                WaitForSingleObject(handle, 3000);
            }
            CloseHandle(handle);
        }
    }
    HANDLE handle;
};
#endif

// 仅运行测试自身的副本，不调用实际的 ADB/Fastboot、不连接设备或访问网络。
class ProcessManagerTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();
    void sameNameUnmanagedProcessSurvives_data();
    void sameNameUnmanagedProcessSurvives();
    void cleanupWithoutOwnedProcessesIsHarmless();
    void destroyedOwnerIsIgnored();
    void naturallyFinishedProcessIsReleased();
    void reusableProcessIsStoppedOnEveryRun();
    void startingProcessIsStopped();
    void shutdownDoesNotRunCompletionHandlers();
    void failedStartReturnsNull();
    void newConsoleUsesItsOwnStandardHandles();
    void interactiveConsoleDoesNotBlockDeviceOperations();
    void applicationQuitStopsOwnedProcesses();
    void sharedDescendantIsNotStopped();
    void asynchronousStartReportsFailureOnce();
    void asynchronousShutdownSuppressesContinuation();
    void asynchronousShutdownStopsExitExemptLease();
    void asynchronousShutdownPreservesProtectedLease();
    void waitKeepsEventLoopResponsive();
    void shutdownPreservesExitObservers();
    void stoppedWaitDeadlineAndContextCancellation();
    void typedRolesSurviveReparenting();
    void asynchronousShutdownDoesNotPoisonReusableProcess();
    void disposalCancelsBusinessCallbacksOnce();
    void namedCleanupStopsAllMatchingProcesses();
    void namedCleanupWithoutMatchesCompletesOnce();
    void namedCleanupDestroyedContextCancels();
    void applicationShutdownGateRejectsNewCommands();

private:
    QString helperPath(const QString &name) const;
    bool waitForReady(QProcess *process);
};

QString ProcessManagerTests::helperPath(const QString &name) const
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

void ProcessManagerTests::asynchronousStartReportsFailureOnce()
{
    int calls = 0;
    ProcessManager::startProcessAsync(helperPath("missing-async.exe"), {},
        QCoreApplication::applicationDirPath(), this,
        [&](QProcess *process, const QString &error) {
            ++calls;
            QVERIFY(!process);
            QVERIFY(!error.isEmpty());
        });
    QTRY_COMPARE(calls, 1);
    QTest::qWait(40);
    QCOMPARE(calls, 1);
}

void ProcessManagerTests::asynchronousShutdownSuppressesContinuation()
{
    QObject owner;
    QPointer<QProcess> process;
    bool started = false, continued = false, stopped = false;
    ProcessManager::startProcessAsync(helperPath("adb.exe"), {"--process-helper"},
        QCoreApplication::applicationDirPath(), this,
        [&](QProcess *child, const QString &) { process = child; started = child != nullptr; });
    QTRY_VERIFY(started);
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
        &owner, [&] { continued = true; });
    ProcessManager::stopAllProcessesAsync(this, [&] {
        QVERIFY(!process || process->state() == QProcess::NotRunning);
        stopped = true;
    });
    QTRY_VERIFY(stopped);
    QVERIFY(!continued);
}

void ProcessManagerTests::asynchronousShutdownStopsExitExemptLease()
{
    QObject owner;
    owner.setProperty(DeviceOperationLease::ApplicationExitExemptProperty, true);
    QVERIFY(DeviceOperationLease::acquire(&owner));
    QProcess *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    QVERIFY(waitForReady(process));
#ifdef Q_OS_WIN
    HelperHandle child(process->processId());
    QVERIFY(child.handle);
#endif
    bool continued = false;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            &owner, [&] { continued = true; });
    int callbacks = 0;
    ProcessManager::stopAllProcessesAsync(this, [&] {
        ++callbacks;
        QCOMPARE(process->state(), QProcess::NotRunning);
#ifdef Q_OS_WIN
        QCOMPARE(WaitForSingleObject(child.handle, 0), DWORD(WAIT_OBJECT_0));
#endif
    });
    QTRY_COMPARE(callbacks, 1);
    QVERIFY(!continued);
    QCOMPARE(DeviceOperationLease::owner(), &owner);
    DeviceOperationLease::release(&owner);
}

void ProcessManagerTests::asynchronousShutdownPreservesProtectedLease()
{
    QObject owner;
    QVERIFY(DeviceOperationLease::acquire(&owner));
    QProcess *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("fastboot.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    QVERIFY(waitForReady(process));
    bool notified = false;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            &owner, [&] { notified = true; });
    bool completed = false;
    ProcessManager::stopAllProcessesAsync(this, [&] { completed = true; });
    QVERIFY(completed);
    QCOMPARE(process->state(), QProcess::Running);
    QVERIFY(!process->waitForFinished(50));
    QCOMPARE(DeviceOperationLease::owner(), &owner);
    DeviceOperationLease::release(&owner);
    // Only our disposable helper is ended. A rejected shutdown must also keep
    // its existing completion connections intact.
    process->kill();
    QVERIFY(process->waitForFinished());
    QVERIFY(notified);
}

void ProcessManagerTests::waitKeepsEventLoopResponsive()
{
    bool finished = false;
    int beats = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; });
    heartbeat.start();
    QObject owner;
    auto *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    QTimer::singleShot(150, process, &QProcess::kill);
    AsyncProcess::waitForStopped({process}, this, 1000, [&](bool success) {
        QVERIFY(success);
        finished = true;
    });
    QVERIFY(!finished);
    QTRY_VERIFY(finished);
    QVERIFY(beats >= 5);
}

void ProcessManagerTests::shutdownPreservesExitObservers()
{
    QObject owner;
    auto *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    int businessCalls = 0, observedStops = 0;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
        &owner, [&] { ++businessCalls; });
    AsyncProcess::waitForStopped({process}, this, 1000, [&](bool stopped) {
        QVERIFY(stopped);
        ++observedStops;
    });
    bool completed = false;
    ProcessManager::stopAllProcessesAsync(this, [&] { completed = true; });
    QTRY_VERIFY(completed);
    QTRY_COMPARE(observedStops, 1);
    QCOMPARE(businessCalls, 0);
}

void ProcessManagerTests::stoppedWaitDeadlineAndContextCancellation()
{
    QObject owner;
    auto *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    int callbacks = 0;
    AsyncProcess::waitForStopped({process}, this, 25, [&](bool stopped) {
        QVERIFY(!stopped);
        ++callbacks;
    });
    QTRY_COMPARE(callbacks, 1);
    auto *context = new QObject;
    AsyncProcess::waitForStopped({process}, context, -1, [&](bool) { ++callbacks; });
    delete context;
    process->kill();
    QTRY_COMPARE(process->state(), QProcess::NotRunning);
    QTest::qWait(40);
    QCOMPARE(callbacks, 1);
}

void ProcessManagerTests::typedRolesSurviveReparenting()
{
    QObject firstOwner, secondOwner;
    auto *process = ProcessManager::createProcess(&firstOwner);
    ProcessManager::setRole(process, ProcessManager::Role::Monitor);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    QVERIFY(!ProcessManager::hasActiveDeviceProcesses());
    process->setParent(&secondOwner);
    QCOMPARE(ProcessManager::registration(process).role, ProcessManager::Role::Monitor);
    ProcessManager::setRole(process, ProcessManager::Role::DeviceOperation);
    QVERIFY(ProcessManager::hasActiveDeviceProcesses());
    ProcessManager::setReleasePending(process);
    QVERIFY(ProcessManager::hasPendingDeviceReleases());
    process->kill();
    QTRY_COMPARE(process->state(), QProcess::NotRunning);
    QVERIFY(!ProcessManager::hasPendingDeviceReleases());
}

void ProcessManagerTests::asynchronousShutdownDoesNotPoisonReusableProcess()
{
    QObject owner;
    auto *process = ProcessManager::createProcess(&owner);
    for (const bool waitForStart : {false, true}) {
        process->start(helperPath("adb.exe"), {"--process-helper"});
        if (waitForStart) QVERIFY(process->waitForStarted());
        bool stopped = false;
        ProcessManager::stopAllProcessesAsync(this, [&] { stopped = true; });
        QTRY_VERIFY(stopped);
        QCOMPARE(process->state(), QProcess::NotRunning);
        process->start(helperPath("adb.exe"), {"--process-helper"});
        QVERIFY(process->waitForStarted());
        QVERIFY(waitForReady(process));
        QVERIFY(!process->waitForFinished(50));
        process->kill();
        QVERIFY(process->waitForFinished());
    }
}

void ProcessManagerTests::disposalCancelsBusinessCallbacksOnce()
{
    QObject owner;
    QPointer<QProcess> process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    int businessCalls = 0, observedStops = 0;
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
        &owner, [&] { ++businessCalls; });
    AsyncProcess::waitForStopped({process}, this, 1000, [&](bool stopped) {
        QVERIFY(stopped);
        ++observedStops;
    });
    ProcessManager::setReleasePending(process);
    AsyncProcess::dispose(process);
    AsyncProcess::dispose(process);
    QTRY_VERIFY(!process);
    QTRY_COMPARE(observedStops, 1);
    QCOMPARE(businessCalls, 0);
}

void ProcessManagerTests::namedCleanupStopsAllMatchingProcesses()
{
#ifdef Q_OS_WIN
    QTemporaryDir directory(QDir(QCoreApplication::applicationDirPath()).filePath("named-cleanup-XXXXXX"));
    QVERIFY(directory.isValid());
    const QString stem = QString("orange-cleanup-test-%1-%2")
        .arg(QCoreApplication::applicationPid()).arg(QUuid::createUuid().toString(QUuid::Id128));
    const QString name = stem + ".exe", aliasName = stem + "-alias.exe";
    const QString path = directory.filePath(name), aliasPath = directory.filePath(aliasName);
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), path));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), aliasPath));
    QProcess first, second, alias;
    first.start(path, {"--process-helper"});
    second.start(path, {"--process-helper"});
    alias.start(aliasPath, {"--process-helper"});
    QVERIFY(first.waitForStarted());
    QVERIFY(second.waitForStarted());
    QVERIFY(alias.waitForStarted());
    QVERIFY(waitForReady(&first));
    QVERIFY(waitForReady(&second));
    QVERIFY(waitForReady(&alias));
    HelperHandle firstHandle(first.processId()), secondHandle(second.processId()), aliasHandle(alias.processId());
    QVERIFY(firstHandle.handle);
    QVERIFY(secondHandle.handle);
    QVERIFY(aliasHandle.handle);
    int callbacks = 0;
    // A unique helper name is the only global target. Case differs deliberately.
    ProcessManager::stopProcessesByNameAsync({name.toUpper()}, this, [&] {
        ++callbacks;
        QCOMPARE(WaitForSingleObject(firstHandle.handle, 0), DWORD(WAIT_OBJECT_0));
        QCOMPARE(WaitForSingleObject(secondHandle.handle, 0), DWORD(WAIT_OBJECT_0));
        QCOMPARE(WaitForSingleObject(aliasHandle.handle, 0), DWORD(WAIT_TIMEOUT));
    });
    QCOMPARE(callbacks, 0);
    QTRY_COMPARE(callbacks, 1);
    QTRY_COMPARE(first.state(), QProcess::NotRunning);
    QTRY_COMPARE(second.state(), QProcess::NotRunning);
    QCOMPARE(alias.state(), QProcess::Running);
    QTest::qWait(30);
    QCOMPARE(callbacks, 1);
    alias.kill();
    QVERIFY(alias.waitForFinished());
#else
    QSKIP("Windows named process cleanup");
#endif
}

void ProcessManagerTests::namedCleanupWithoutMatchesCompletesOnce()
{
    int callbacks = 0;
    const QString name = QString("orange-no-match-%1-%2.exe")
        .arg(QCoreApplication::applicationPid()).arg(QUuid::createUuid().toString(QUuid::Id128));
    ProcessManager::stopProcessesByNameAsync({name}, this, [&] { ++callbacks; });
    QCOMPARE(callbacks, 0);
    QTRY_COMPARE(callbacks, 1);
    QTest::qWait(30);
    QCOMPARE(callbacks, 1);
}

void ProcessManagerTests::namedCleanupDestroyedContextCancels()
{
#ifdef Q_OS_WIN
    QTemporaryDir directory(QDir(QCoreApplication::applicationDirPath()).filePath("named-cleanup-XXXXXX"));
    QVERIFY(directory.isValid());
    const QString name = QString("orange-cleanup-cancel-%1-%2.exe")
        .arg(QCoreApplication::applicationPid()).arg(QUuid::createUuid().toString(QUuid::Id128));
    const QString path = directory.filePath(name);
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), path));
    QProcess helper;
    helper.start(path, {"--process-helper"});
    QVERIFY(helper.waitForStarted());
    QVERIFY(waitForReady(&helper));
    auto *context = new QObject;
    int callbacks = 0;
    ProcessManager::stopProcessesByNameAsync({name}, context, [&] { ++callbacks; });
    delete context;
    QTest::qWait(50);
    QCOMPARE(callbacks, 0);
    QCOMPARE(helper.state(), QProcess::Running);
    helper.kill();
    QVERIFY(helper.waitForFinished());
#else
    auto *context = new QObject;
    int callbacks = 0;
    ProcessManager::stopProcessesByNameAsync({}, context, [&] { ++callbacks; });
    delete context;
    QTest::qWait(30);
    QCOMPARE(callbacks, 0);
#endif
}

// Last test: application shutdown is intentionally a one-way process-wide gate.
void ProcessManagerTests::applicationShutdownGateRejectsNewCommands()
{
    int lateCallbacks = 0;
    ProcessManager::startProcessAsync(helperPath("adb.exe"), {"--process-helper"},
        QCoreApplication::applicationDirPath(), this,
        [&](QProcess *, const QString &) {
            if (DeviceOperationLease::applicationShuttingDown()) ++lateCallbacks;
        });
    QObject owner, next;
    owner.setProperty(DeviceOperationLease::ApplicationExitExemptProperty, true);
    QVERIFY(DeviceOperationLease::acquire(&owner));
    QVERIFY(!DeviceOperationLease::applicationShuttingDown());
    DeviceOperationLease::beginApplicationShutdown();
    DeviceOperationLease::beginApplicationShutdown();
    QVERIFY(DeviceOperationLease::applicationShuttingDown());
    QString error;
    QVERIFY(!DeviceOperationLease::acquire(&owner, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(DeviceOperationLease::owner(), &owner);
    DeviceOperationLease::release(&owner);
    error.clear();
    QVERIFY(!DeviceOperationLease::acquire(&next, &error));
    QVERIFY(!error.isEmpty());
    int callbacks = 0;
    ProcessManager::startProcessAsync(helperPath("adb.exe"), {"--process-helper"},
        QCoreApplication::applicationDirPath(), this,
        [&](QProcess *process, const QString &failure) {
            ++callbacks;
            QVERIFY(!process);
            QVERIFY(!failure.isEmpty());
        });
    QCOMPARE(callbacks, 1);
    QVERIFY(!ProcessTestSupport::startProcess(helperPath("adb.exe"), {"--process-helper"},
                                         QCoreApplication::applicationDirPath()));
    bool stopped = false;
    ProcessManager::stopAllProcessesAsync(this, [&] { stopped = true; });
    QTRY_VERIFY(stopped);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(lateCallbacks, 0);
    QVERIFY(!ProcessManager::hasActiveDeviceProcesses());
}

bool ProcessManagerTests::waitForReady(QProcess *process)
{
    QByteArray output;
    for (int i = 0; i < 30; ++i) {
        output += process->readAllStandardOutput();
        if (output.contains("helper-ready")) {
            return true;
        }
        if (!process->waitForReadyRead(100) && process->state() == QProcess::NotRunning) {
            break;
        }
    }
    return false;
}

void ProcessManagerTests::initTestCase()
{
    const QString executable = QCoreApplication::applicationFilePath();
    for (const QString &name : {QString("adb.exe"), QString("fastboot.exe"),
                                QString("cmd.exe"), QString("NDM.exe")}) {
        // 不覆盖已有文件；测试副本位于专用构建目录，任务结束后统一安全清理。
        if (QFile::exists(helperPath(name))) {
            QFile source(executable);
            QFile copy(helperPath(name));
            QVERIFY(source.open(QIODevice::ReadOnly));
            QVERIFY(copy.open(QIODevice::ReadOnly));
            QCOMPARE(QCryptographicHash::hash(copy.readAll(), QCryptographicHash::Sha256),
                     QCryptographicHash::hash(source.readAll(), QCryptographicHash::Sha256));
        } else {
            QVERIFY2(QFile::copy(executable, helperPath(name)), qPrintable(helperPath(name)));
        }
    }
}

void ProcessManagerTests::cleanup()
{
    ProcessTestSupport::stopAllProcesses();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void ProcessManagerTests::sameNameUnmanagedProcessSurvives_data()
{
    QTest::addColumn<QString>("name");
    QTest::newRow("adb") << QString("adb.exe");
    QTest::newRow("fastboot") << QString("fastboot.exe");
    QTest::newRow("cmd") << QString("cmd.exe");
    QTest::newRow("external-tool") << QString("NDM.exe");
}

void ProcessManagerTests::sameNameUnmanagedProcessSurvives()
{
    QFETCH(QString, name);
    QProcess unrelated;
    unrelated.start(helperPath(name), {"--process-helper"});
    QVERIFY(unrelated.waitForStarted());
    QVERIFY(waitForReady(&unrelated));

    QProcess *owned = ProcessTestSupport::startProcess(helperPath(name), {"--process-helper"},
                                                   QCoreApplication::applicationDirPath());
    QVERIFY(owned);
    QVERIFY(waitForReady(owned));
    ProcessTestSupport::stopAllProcesses();
    QCOMPARE(owned->state(), QProcess::NotRunning);
    QCOMPARE(unrelated.state(), QProcess::Running);
    // 不仅检查 QProcess 缓存，确认外部实例仍真正存活。
    QVERIFY(!unrelated.waitForFinished(100));
    unrelated.kill();
    QVERIFY(unrelated.waitForFinished());
}

void ProcessManagerTests::cleanupWithoutOwnedProcessesIsHarmless()
{
    QProcess unrelated;
    unrelated.start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(unrelated.waitForStarted());
    QVERIFY(waitForReady(&unrelated));
    ProcessTestSupport::stopAllProcesses();
    ProcessTestSupport::stopAllProcesses();
    QVERIFY(!unrelated.waitForFinished(100));
    unrelated.kill();
    QVERIFY(unrelated.waitForFinished());
}

void ProcessManagerTests::destroyedOwnerIsIgnored()
{
    QPointer<QProcess> process;
    {
        QObject owner;
        process = ProcessManager::createProcess(&owner);
        process->start(helperPath("NDM.exe"), {"--exit-helper"});
        QVERIFY(process->waitForStarted());
        QVERIFY(process->waitForFinished());
    }
    QVERIFY(process.isNull());
    ProcessTestSupport::stopAllProcesses();
}

void ProcessManagerTests::naturallyFinishedProcessIsReleased()
{
    QPointer<QProcess> process = ProcessTestSupport::startProcess(helperPath("NDM.exe"),
                                    {"--exit-helper"}, QCoreApplication::applicationDirPath());
    QVERIFY(process);
    if (process->state() != QProcess::NotRunning) {
        QVERIFY(process->waitForFinished());
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(process.isNull());
    ProcessTestSupport::stopAllProcesses();
}

void ProcessManagerTests::reusableProcessIsStoppedOnEveryRun()
{
    QObject owner;
    QProcess *process = ProcessManager::createProcess(&owner);
    for (int i = 0; i < 2; ++i) {
        process->start(helperPath("fastboot.exe"), {"--process-helper"});
        QVERIFY(process->waitForStarted());
        QVERIFY(waitForReady(process));
        ProcessTestSupport::stopAllProcesses();
        QCOMPARE(process->state(), QProcess::NotRunning);
        QVERIFY(!process->signalsBlocked());
    }
}

void ProcessManagerTests::startingProcessIsStopped()
{
    QObject owner;
    QProcess *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    ProcessTestSupport::stopAllProcesses();
    QCOMPARE(process->state(), QProcess::NotRunning);
}

void ProcessManagerTests::shutdownDoesNotRunCompletionHandlers()
{
    QObject owner;
    QProcess *first = ProcessManager::createProcess(&owner);
    QProcess *next = ProcessManager::createProcess(&owner);
    bool continued = false;
    ProcessManager::connectBusiness(first, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &owner,
            [this, next, &continued]() {
        continued = true;
        next->start(helperPath("adb.exe"), {"--process-helper"});
    });
    first->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(first->waitForStarted());
    QVERIFY(waitForReady(first));
    ProcessTestSupport::stopAllProcesses();
    QVERIFY(!continued);
    QCOMPARE(next->state(), QProcess::NotRunning);
}

void ProcessManagerTests::failedStartReturnsNull()
{
    QVERIFY(!ProcessTestSupport::startProcess(helperPath("does-not-exist.exe"), {},
                                          QCoreApplication::applicationDirPath()));
    ProcessTestSupport::stopAllProcesses();
}

void ProcessManagerTests::newConsoleUsesItsOwnStandardHandles()
{
#ifdef Q_OS_WIN
    // 检查 CMD 的创建参数而不实际弹出可见控制台。
    QObject owner;
    QProcess *process = ProcessManager::createProcess(&owner, true);
    auto modifier = process->createProcessArgumentsModifier();
    QVERIFY(modifier);
    STARTUPINFOW startupInfo = {};
    startupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    QProcess::CreateProcessArguments arguments = {};
    arguments.flags = CREATE_NO_WINDOW;
    arguments.startupInfo = &startupInfo;
    modifier(&arguments);
    QVERIFY(arguments.flags & CREATE_NEW_CONSOLE);
    QVERIFY(!(arguments.flags & CREATE_NO_WINDOW));
    QVERIFY(!(startupInfo.dwFlags & STARTF_USESTDHANDLES));
    QVERIFY(!(startupInfo.dwFlags & STARTF_USESHOWWINDOW));
    QCOMPARE(process->processChannelMode(), QProcess::ForwardedChannels);
    QCOMPARE(process->inputChannelMode(), QProcess::ForwardedInputChannel);
#else
    QSKIP("Windows console creation flags");
#endif
}

void ProcessManagerTests::interactiveConsoleDoesNotBlockDeviceOperations()
{
    // 用户打开的 CMD 不应让“执行重启”等操作误判设备通道占用。
    QObject owner;
    QCOMPARE(ProcessManager::registration(ProcessManager::createProcess(&owner, true)).role, ProcessManager::Role::ExternalTool);
    QProcess *process = ProcessManager::createProcess(&owner);
    process->start(helperPath("adb.exe"), {"--process-helper"});
    QVERIFY(process->waitForStarted());
    QVERIFY(waitForReady(process));
    QVERIFY(ProcessManager::hasActiveDeviceProcesses());
    ProcessManager::setRole(process, ProcessManager::Role::ExternalTool);
    QVERIFY(!ProcessManager::hasActiveDeviceProcesses());
    ProcessTestSupport::stopAllProcesses();
}

void ProcessManagerTests::applicationQuitStopsOwnedProcesses()
{
#ifdef Q_OS_WIN
    QProcess host;
    host.start(QCoreApplication::applicationFilePath(), {"--quit-host"});
    QVERIFY(host.waitForStarted());
    QVERIFY(waitForReady(&host));
    host.setReadChannel(QProcess::StandardError);
    if (host.bytesAvailable() == 0) {
        QVERIFY(host.waitForReadyRead(3000));
    }
    const QByteArray output = host.readAllStandardError().trimmed();
    bool ok = false;
    const qint64 pid = output.toLongLong(&ok);
    QVERIFY2(ok, output.constData());
    HelperHandle child(pid);
    QVERIFY(child.handle);
    host.write("quit\n");
    host.closeWriteChannel();
    QVERIFY(host.waitForFinished());
    QCOMPARE(host.exitCode(), 0);
    QCOMPARE(WaitForSingleObject(child.handle, 3000), DWORD(WAIT_OBJECT_0));
#else
    QSKIP("Windows process handle lifetime");
#endif
}

void ProcessManagerTests::sharedDescendantIsNotStopped()
{
#ifdef Q_OS_WIN
    QProcess *owned = ProcessTestSupport::startProcess(helperPath("NDM.exe"), {"--spawn-helper"},
                                                   QCoreApplication::applicationDirPath());
    QVERIFY(owned);
    QVERIFY(waitForReady(owned));
    owned->setReadChannel(QProcess::StandardError);
    if (owned->bytesAvailable() == 0) {
        QVERIFY(owned->waitForReadyRead(3000));
    }
    const QByteArray output = owned->readAllStandardError().trimmed();
    bool ok = false;
    const qint64 pid = output.toLongLong(&ok);
    QVERIFY2(ok, output.constData());
    HelperHandle service(pid);
    QVERIFY(service.handle);
    ProcessTestSupport::stopAllProcesses();
    QCOMPARE(owned->state(), QProcess::NotRunning);
    // 模拟 ADB Server 的派生服务不会因客户端所属应用退出而被强杀。
    QCOMPARE(WaitForSingleObject(service.handle, 100), DWORD(WAIT_TIMEOUT));
#else
    QSKIP("Windows shared descendant lifetime");
#endif
}

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    const QStringList arguments = application.arguments();
    if (arguments.contains("--exit-helper")) {
        return 0;
    }
    if (arguments.contains("--process-helper")) {
        std::puts("helper-ready");
        std::fflush(stdout);
        return application.exec();
    }
    if (arguments.contains("--quit-host") || arguments.contains("--spawn-helper")) {
        const bool quitHost = arguments.contains("--quit-host");
        // 派生服务故意不注册，用于验证不会越过受管实例边界。
        QProcess service;
        QProcess *child = nullptr;
        const QString helper = QDir(application.applicationDirPath()).filePath("adb.exe");
        if (quitHost) {
            child = ProcessTestSupport::startProcess(helper, {"--process-helper"},
                                                 application.applicationDirPath());
        } else {
            service.start(helper, {"--process-helper"});
            if (service.waitForStarted()) {
                child = &service;
            }
        }
        if (!child) {
            return 1;
        }
        std::fprintf(stderr, "%lld\n", static_cast<long long>(child->processId()));
        std::fflush(stderr);
        std::puts("helper-ready");
        std::fflush(stdout);
        if (quitHost) {
            QObject::connect(&application, &QCoreApplication::aboutToQuit,
                             &application, &ProcessTestSupport::stopAllProcesses);
            // 测试端取得子进程句柄后才关闭输入，消除 PID 记录/退出时序的竞争。
            std::getchar();
            QTimer::singleShot(0, &application, &QCoreApplication::quit);
        }
        return application.exec();
    }
    ProcessManagerTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "processmanagertests.moc"
