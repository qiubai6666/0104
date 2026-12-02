#include "device-adb-tracker.h"
#include "device-probe.h"
#include "device-information-query.h"
#include "device-console-monitor.h"
#include "fixtures/process-test-support.h"
#include "asyncprocess.h"
#include "deviceinfoformat.h"
#include "devicemanager.h"
#include "deviceinfowindow.h"
#include "devicecheckwindow.h"
#include "uihelper.h"
#include "deviceoperationlease.h"
#include "fastbootdiagnostics.h"
#include "processmanager.h"
#include "resourceextractor.h"
#include "version.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QNetworkProxy>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QFontDatabase>
#include <QTextEdit>
#include <QTextBlock>
#include <QAbstractTextDocumentLayout>
#include <QPushButton>
#include <QClipboard>
#include <QUuid>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
QString fixturePath;
bool unavailable = false;
QByteArray load(const QString &name) {
    QFile file(name); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
bool save(const QString &name, const QByteArray &bytes) {
    QFile file(name); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QJsonObject config() { return QJsonDocument::fromJson(load(fixturePath + "/config.json")).object(); }
void setting(const QString &key, const QJsonValue &value) {
    auto object = config(); object.insert(key, value);
    QVERIFY(save(fixturePath + "/config.json", QJsonDocument(object).toJson()));
}
QString snapshot(const QString &device = "alpha", const QString &slot = "a", const QString &unlock = QStringLiteral("已解锁")) {
    return QStringLiteral("代号:%1\n分区:%2\n解锁:%3").arg(device.toUpper(), slot.toUpper(), unlock);
}
// Text renderers keep the existing presentation expectations readable. Production
// transports only DeviceSnapshot; identity and missing fields are asserted below.
QString compact(const DeviceManager::DeviceSnapshot &s) {
    if (!s.ready) return {};
    const QString unlock = s.unlockState == DeviceManager::UnlockState::Unknown
        ? QStringLiteral("未知") : DeviceInfoFormat::unlock(s);
    return QStringLiteral("代号:%1\n分区:%2\n解锁:%3")
        .arg(DeviceInfoFormat::codename(s.codename), DeviceInfoFormat::slot(s.slot), unlock);
}
QString basicText(const DeviceManager::DeviceSnapshot &s) {
    if (!s.ready) return {};
    return QStringLiteral("设备代号：%1\n活动分区：%2\n解锁状态：%3")
        .arg(DeviceInfoFormat::codename(s.codename), DeviceInfoFormat::slot(s.slot), DeviceInfoFormat::unlock(s));
}
QString extendedText(const DeviceManager::DeviceSnapshot &s) {
    if (!s.ready || s.mode != DeviceManager::ADB) return {};
    return QStringLiteral("设备序列号：%1\n设备名称：%2\n设备代号：%3\n安卓版本：%4\n解锁状态：%5\n版本信息：%6\n构建日期：%7\n内核版本：%8\nA/B 分区：%9\nCPU 代号：%10\n操作系统：Android %4\nSELinux：%11")
        .arg(DeviceInfoFormat::value(s.serial), DeviceInfoFormat::value(s.model), DeviceInfoFormat::codename(s.codename),
             DeviceInfoFormat::value(s.androidVersion), DeviceInfoFormat::unlock(s), DeviceInfoFormat::value(s.versionInfo),
             DeviceInfoFormat::value(s.buildDate), DeviceInfoFormat::value(s.kernelVersion), DeviceInfoFormat::slot(s.slot),
             DeviceInfoFormat::value(s.cpu), DeviceInfoFormat::selinux(s.selinux));
}
DeviceManager::DeviceSnapshot details() {
    auto s = DeviceManager::instance()->deviceSnapshot();
    s.mode = DeviceManager::instance()->currentMode();
    s.targetSerial = DeviceManager::instance()->deviceSerial();
    s.ready = true; s.codename = "alpha";
    s.slot = DeviceManager::Slot::A; s.unlockState = DeviceManager::UnlockState::Unlocked;
    return s;
}
QStringList audit() {
    QStringList records;
    for (const QString &file : QDir(fixturePath).entryList({"command-*.json"})) records << QString::fromUtf8(load(fixturePath + "/" + file));
    return records;
}
int queryCount(const QString &property) {
    int count = 0; for (const QString &record : audit()) if (record.contains(property)) ++count; return count;
}
int commandCount(const QString &tool, const QString &verb) {
    int count = 0;
    for (const QString &file : QDir(fixturePath).entryList({"command-*.json"})) {
        const QJsonArray record = QJsonDocument::fromJson(load(fixturePath + "/" + file)).array();
        if (record.size() < 2 || record.at(0).toString() != tool) continue;
        int index = 1;
        if (record.at(index).toString() == QStringLiteral("-s")) index += 2;
        if (index < record.size() && record.at(index).toString() == verb) ++count;
    }
    return count;
}

void useAdbServerPort(quint16 port)
{
    qputenv("ADB_SERVER_SOCKET", "tcp:127.0.0.1:" + QByteArray::number(port));
}

QByteArray adbTrackingFrame(const QByteArray &listing)
{
    return QByteArray::number(listing.size(), 16).rightJustified(4, '0') + listing;
}

void respondWithAdbVersion(QTcpServer &server, const QByteArray &version)
{
    QTRY_VERIFY(server.hasPendingConnections());
    auto *connection = server.nextPendingConnection();
    const QByteArray request("000chost:version");
    QTRY_VERIFY(connection->bytesAvailable() >= request.size());
    QCOMPARE(connection->readAll(), request);
    const QByteArray response = "OKAY" + adbTrackingFrame(version);
    QCOMPARE(connection->write(response), response.size());
    connection->disconnectFromHost();
}

#ifdef Q_OS_WIN
quint64 cpuMicroseconds(bool currentThread = false)
{
    FILETIME creation{}, exit{}, kernel{}, user{};
    const bool ok = currentThread
        ? GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)
        : GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
    if (!ok) return 0;
    const auto ticks = [](const FILETIME &time) {
        return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return (ticks(kernel) + ticks(user)) / 10;
}
#endif
}
QString ResourceExtractor::getResourcePath() { return fixturePath; }
QString ResourceExtractor::getAdbPath() { return fixturePath + (unavailable ? "/missing-adb.exe" : "/adb.exe"); }
QString ResourceExtractor::getFastbootPath() { return fixturePath + (unavailable ? "/missing-fastboot.exe" : "/fastboot.exe"); }
QString ResourceExtractor::getNeilImagePath() { return fixturePath + "/Neil.jpg"; }

class DeviceInformationTests : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> fixture;
    QTcpSocket unusedAdbEndpoint;
    QByteArray savedAdbServerSocket;
    DeviceManager *manager = nullptr;
    void select(DeviceManager::DeviceMode mode = DeviceManager::ADB, const QString &serial = "first") {
        manager->setDetectedDevice(mode, serial);
        manager->updateDeviceInfo();
    }
    void freezePolling() {
        manager->m_probe->pollTimer->stop();
        manager->pauseMonitoring();
        manager->resumeMonitoring();
    }
private slots:
    void initTestCase() {
        savedAdbServerSocket = qgetenv("ADB_SERVER_SOCKET");
        unusedAdbEndpoint.setProxy(QNetworkProxy::NoProxy);
        QVERIFY2(unusedAdbEndpoint.bind(QHostAddress::LocalHost, 0, QAbstractSocket::DontShareAddress),
                 qPrintable(unusedAdbEndpoint.errorString()));
    }
    void cleanupTestCase() {
        if (savedAdbServerSocket.isNull()) qunsetenv("ADB_SERVER_SOCKET");
        else qputenv("ADB_SERVER_SOCKET", savedAdbServerSocket);
    }
    void measureDevicePolling_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("no-subscription") << QStringLiteral("no-subscription");
        QTest::newRow("idle") << QStringLiteral("idle");
        QTest::newRow("connection-idle") << QStringLiteral("connection-idle");
        QTest::newRow("connected") << QStringLiteral("connected");
        QTest::newRow("attach") << QStringLiteral("attach");
    }
    void measureDevicePolling() {
        if (!qEnvironmentVariableIsSet("ORANGE_MEASURE_POLLING"))
            QSKIP("Set ORANGE_MEASURE_POLLING to run the polling measurements.");
#ifndef Q_OS_WIN
        QSKIP("The process enumeration and CPU measurements require Windows.");
#else
        QFETCH(QString, scenario);
        bool secondsProvided = false;
        const int requested = qEnvironmentVariableIntValue("ORANGE_MEASURE_POLL_SECONDS", &secondsProvided);
        const int sampleMs = 1000 * (secondsProvided ? qBound(1, requested, 300) : 300);
        const QByteArray previousLog = qgetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
        const auto restoreLog = qScopeGuard([&] {
            if (previousLog.isNull()) qunsetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
            else qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", previousLog);
        });
        qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", (fixturePath + "/polling-device-channel.log").toUtf8());
        setting("mode", scenario == "connected" ? "adb" : "none");
        QList<qint64> heartbeatGaps;
        heartbeatGaps.reserve(sampleMs / 5 + 1);
        QElapsedTimer sample;
        qint64 lastBeatNs = 0;
        QTimer heartbeat;
        heartbeat.setTimerType(Qt::PreciseTimer);
        heartbeat.setInterval(5);
        connect(&heartbeat, &QTimer::timeout, this, [&] {
            const qint64 now = sample.nsecsElapsed();
            heartbeatGaps.append(now - lastBeatNs);
            lastBeatNs = now;
        });

        const auto cpuStart = cpuMicroseconds();
        const auto threadCpuStart = cpuMicroseconds(true);
        const int snapshots = manager->m_console->processSnapshots;
        sample.start();
        if (qEnvironmentVariableIsSet("ORANGE_MEASURE_POLL_HEARTBEAT") && scenario != "attach")
            heartbeat.start();
        DeviceManager::MonitoringLease monitoring;
        if (scenario != "no-subscription")
            monitoring = manager->acquireMonitoring(scenario == "connection-idle"
                ? DeviceManager::MonitoringMode::Connection : DeviceManager::MonitoringMode::Full);
        if (scenario == "attach") {
            QList<qint64> delays;
            QElapsedTimer attached;
            const auto connection = connect(manager, &DeviceManager::deviceModeChanged,
                this, [&](DeviceManager::DeviceMode mode) {
                    if (mode == DeviceManager::ADB && attached.isValid()) delays.append(attached.elapsed());
                });
            const auto disconnectProbe = qScopeGuard([&] { disconnect(connection); });
            for (int trial = 0; trial < 5; ++trial) {
                QTest::qWait(200 + trial * 175);
                attached.start();
                setting("mode", "adb");
                QTRY_COMPARE_WITH_TIMEOUT(manager->currentMode(), DeviceManager::ADB, 5000);
                setting("mode", "none");
                QTRY_COMPARE_WITH_TIMEOUT(manager->currentMode(), DeviceManager::None, 6500);
            }
            QCOMPARE(delays.size(), 5);
            qInfo() << "poll simulated-attach-ms" << delays;
            return;
        }
        QEventLoop loop;
        QTimer::singleShot(sampleMs, Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
        const qint64 elapsed = sample.elapsed();
        heartbeat.stop();
        const quint64 threadCpu = cpuMicroseconds(true) - threadCpuStart;
        const quint64 appCpu = cpuMicroseconds() - cpuStart;
        const int snapshotCount = manager->m_console->processSnapshots - snapshots;
        monitoring.reset();
        quint64 probeCpu = 0;
        for (const QString &file : QDir(fixturePath).entryList({"probe-cpu-*.txt"}))
            probeCpu += load(fixturePath + "/" + file).toULongLong();
        const int adb = commandCount("adb", "devices");
        const int fastboot = commandCount("fastboot", "devices");
        qInfo() << "poll" << scenario << "wall-ms" << elapsed << "app-cpu-us" << appCpu
                << "main-thread-cpu-us" << threadCpu << "probe-cpu-us" << probeCpu
                << "adb" << adb << "fastboot" << fastboot
                << "snapshots" << snapshotCount << "probes-per-minute" << (adb + fastboot) * 60000.0 / elapsed;
        if (!heartbeatGaps.isEmpty()) {
            std::sort(heartbeatGaps.begin(), heartbeatGaps.end());
            const auto percentileMs = [&](double fraction) {
                const auto index = static_cast<qsizetype>(std::ceil(fraction * heartbeatGaps.size())) - 1;
                return heartbeatGaps.at(index) / 1000000.0;
            };
            const auto countOver = [&](qint64 ms) {
                return heartbeatGaps.cend() - std::upper_bound(heartbeatGaps.cbegin(), heartbeatGaps.cend(), ms * 1000000);
            };
            qInfo() << "poll heartbeat" << scenario << "samples" << heartbeatGaps.size()
                    << "p50-ms" << percentileMs(.50) << "p95-ms" << percentileMs(.95)
                    << "p99-ms" << percentileMs(.99) << "max-ms" << percentileMs(1)
                    << "over-10-ms" << countOver(10) << "over-20-ms" << countOver(20) << "over-30-ms" << countOver(30);
        }
        if (scenario == "no-subscription") QCOMPARE(adb + fastboot + snapshotCount, 0);
        else QVERIFY(adb > 0);
#endif
    }
    void monitoringLeasesReleaseExactlyOnce() {
        auto *manager = DeviceManager::instance();
        auto full = manager->acquireMonitoring(DeviceManager::MonitoringMode::Full);
        auto adb = manager->acquireMonitoring(DeviceManager::MonitoringMode::AdbOnly,
                                               DeviceManager::AdbDetails::OnDemand);
        auto connection = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        QCOMPARE(manager->m_fullModeRefCount, 1);
        QCOMPARE(manager->m_adbOnlyRefCount, 1);
        QCOMPARE(manager->m_connectionRefCount, 1);
        QCOMPARE(manager->m_periodicAdbDetailsRefCount, 1);
        auto moved = std::move(full);
        QVERIFY(!full);
        QVERIFY(moved);
        QCOMPARE(manager->m_fullModeRefCount, 1);
        adb = std::move(moved);
        QCOMPARE(manager->m_adbOnlyRefCount, 0);
        QCOMPARE(manager->m_fullModeRefCount, 1);
        QCOMPARE(manager->m_periodicAdbDetailsRefCount, 1);
        connection.reset();
        connection.reset();
        QCOMPARE(manager->m_connectionRefCount, 0);
        adb.reset();
        QCOMPARE(manager->m_fullModeRefCount, 0);
        QVERIFY(!manager->monitoringEnabled());
    }
    void detectionWindowLeaseTracksVisibilityAndHiddenOperation() {
        auto *window = new DeviceCheckWindow;
        QCOMPARE(manager->m_fullModeRefCount, 0);
        window->show();
        QCOMPARE(manager->m_fullModeRefCount, 1);
        window->hide();
        QCOMPARE(manager->m_fullModeRefCount, 0);
        window->show();
        QCOMPARE(manager->m_fullModeRefCount, 1);
        manager->setDetectedDevice(DeviceManager::ADB, "first");
        QVERIFY(window->beginOperation());
        window->hide();
        QCOMPARE(manager->m_fullModeRefCount, 1);
        QVERIFY(window->monitoringLease);
        window->finishOperation();
        QVERIFY(!DeviceOperationLease::owner());
        QCOMPARE(manager->m_fullModeRefCount, 0);
        window->show();
        QCOMPARE(manager->m_fullModeRefCount, 1);
        delete window;
        QCOMPARE(manager->m_fullModeRefCount, 0);
    }
    void init() {
        useAdbServerPort(unusedAdbEndpoint.localPort());
        fixture.reset(new QTemporaryDir(QDir::tempPath() + "/device-info-XXXXXX"));
        QVERIFY(fixture->isValid());
        fixturePath = fixture->path(); unavailable = false;
        for (const QString &name : QStringList{"adb", "fastboot", "scrcpy"})
            QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixturePath + "/" + name + ".exe"));
        QVERIFY(save(fixturePath + "/config.json", "{}"));
        manager = DeviceManager::instance();
        manager->stopMonitoring(); manager->m_runState = DeviceManager::RunState::Running; manager->m_probe->scope = DeviceProbe::Scope::AdbAndFastboot;
        manager->setDetectedDevice(DeviceManager::None, QString());
        manager->m_information->stepTimer->setInterval(5000);
        DeviceOperationLease::setIdleCheck({});
    }
    void cleanup() {
        QVERIFY(!DeviceOperationLease::owner());
        if (manager->consoleSessionActive()) manager->endConsoleSession(nullptr);
        if (manager->manuallyPaused()) manager->setManualPause(false);
        manager->stopMonitoring();
        manager->setDetectedDevice(DeviceManager::None, QString());
        ProcessTestSupport::stopAllProcesses();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(manager->m_fullModeRefCount, 0);
        QCOMPARE(manager->m_adbOnlyRefCount, 0);
        QCOMPARE(manager->m_connectionRefCount, 0);
        QCOMPARE(manager->m_periodicAdbDetailsRefCount, 0);
        FastbootDiagnostics::flush();
        fixture.reset();
    }
    void pauseDiscardsPendingProbeSnapshot() {
#ifndef Q_OS_WIN
        QSKIP("Process snapshots are Windows-specific.");
#else
        setting("mode", "none");
        // Exercise the snapshot race through the CLI path, with no pending server handshake.
        qputenv("ADB_SERVER_SOCKET", "tcp:0");
        auto *probe = manager->m_probe;
        QTRY_VERIFY(!probe->externalFastbootCheck);
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        probe->pollTimer->stop();
        QCOMPARE(probe->phase, DeviceProbe::Phase::CheckingBeforeAdb);
        const auto *pending = probe->externalFastbootCheck;
        QVERIFY(pending);
        const int snapshots = manager->m_console->processSnapshots;
        manager->checkDeviceStatus();
        QVERIFY(probe->externalFastbootCheck == pending);
        QCOMPARE(manager->m_console->processSnapshots, snapshots);
        // Pause before the event loop can deliver the scan result.
        manager->pauseMonitoring();
        QVERIFY(manager->paused());
        QTRY_VERIFY(!probe->externalFastbootCheck);
        QTRY_VERIFY(manager->channelsReleased());
        QCOMPARE(commandCount("adb", "devices"), 0);
        QCOMPARE(commandCount("fastboot", "devices"), 0);

        manager->resumeMonitoring();
        manager->checkDeviceStatus();
        QTRY_COMPARE(commandCount("fastboot", "devices"), 1);
        QTRY_VERIFY(!probe->active());
        QCOMPARE(commandCount("adb", "devices"), 1);
#endif
    }
    void preparedAdbTrackingPublishesOnlyWithMonitoring() {
        setting("mode", "none");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        useAdbServerPort(server.serverPort());
        manager->prepareAdbTracking();

        respondWithAdbVersion(server, QByteArrayLiteral("0029"));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *connection = server.nextPendingConnection();
        const QByteArray request("0014host:track-devices-l");
        QTRY_VERIFY(connection->bytesAvailable() >= request.size());
        QCOMPARE(connection->readAll(), request);
        const QByteArray listing = "OKAY" + adbTrackingFrame("first\tdevice model:Prepared_Model\n");
        QCOMPARE(connection->write(listing), listing.size());
        QTRY_VERIFY(manager->m_probe->adbTracker->available());
        QCOMPARE(manager->currentMode(), DeviceManager::None);
        QCOMPARE(commandCount("adb", "devices"), 0);
        QCOMPARE(commandCount("fastboot", "devices"), 0);

        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        QCOMPARE(manager->currentMode(), DeviceManager::ADB);
        QCOMPARE(manager->deviceEntries().value(0).model, QStringLiteral("Prepared Model"));
        QCOMPARE(commandCount("adb", "devices"), 0);
    }
    void adbTrackerPublishesInitialChangedAndEmptyListings() {
        setting("mode", "none");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        useAdbServerPort(server.serverPort());
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::AdbOnly);

        respondWithAdbVersion(server, QByteArrayLiteral("0029"));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *connection = server.nextPendingConnection();
        const QByteArray request("0014host:track-devices-l");
        QTRY_VERIFY(connection->bytesAvailable() >= request.size());
        QCOMPARE(connection->readAll(), request);
        const QByteArray initial = adbTrackingFrame("first\tdevice model:Tracking_First\n");
        QCOMPARE(connection->write("OK"), 2);
        connection->flush();
        QTest::qWait(25);
        QCOMPARE(manager->currentMode(), DeviceManager::None);
        const QByteArray prefix = "AY" + initial.left(6);
        QCOMPARE(connection->write(prefix), prefix.size());
        connection->flush();
        QTest::qWait(25);
        QCOMPARE(manager->currentMode(), DeviceManager::None);
        const QByteArray suffix = initial.mid(6);
        QCOMPARE(connection->write(suffix), suffix.size());
        QTRY_COMPARE(manager->deviceSerial(), QStringLiteral("first"));
        QCOMPARE(manager->currentMode(), DeviceManager::ADB);
        const auto currentModel = [&] { return manager->deviceEntries().value(0).model; };
        QCOMPARE(currentModel(), QStringLiteral("Tracking First"));
        QCOMPARE(commandCount("adb", "devices"), 0);

        const QByteArray changed = adbTrackingFrame("first\tdevice model:Tracking_Second\n");
        QCOMPARE(connection->write(changed), changed.size());
        QTRY_COMPARE(currentModel(), QStringLiteral("Tracking Second"));

        manager->pauseMonitoring();
        QTRY_VERIFY(manager->channelsReleased());
        const QByteArray paused = adbTrackingFrame("first\tdevice model:Tracking_While_Paused\n");
        QCOMPARE(connection->write(paused), paused.size());
        QTest::qWait(100);
        QCOMPARE(currentModel(), QStringLiteral("Tracking Second"));
        manager->resumeMonitoring();
        QTRY_COMPARE(currentModel(), QStringLiteral("Tracking While Paused"));

        const QByteArray empty = adbTrackingFrame({});
        QCOMPARE(connection->write(empty), empty.size());
        QTRY_COMPARE_WITH_TIMEOUT(manager->currentMode(), DeviceManager::None, 6000);
        QVERIFY(manager->deviceEntries().isEmpty());
        QCOMPARE(commandCount("adb", "devices"), 0);
        QCOMPARE(commandCount("fastboot", "devices"), 0);

        monitoring.reset();
        QTRY_COMPARE(connection->state(), QAbstractSocket::UnconnectedState);
    }
    void adbTrackerDisconnectFallsBackAndReconnects() {
        setting("mode", "none");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        useAdbServerPort(server.serverPort());
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);

        respondWithAdbVersion(server, QByteArrayLiteral("0029"));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *connection = server.nextPendingConnection();
        const QByteArray request("0014host:track-devices-l");
        QTRY_VERIFY(connection->bytesAvailable() >= request.size());
        QCOMPARE(connection->readAll(), request);
        const QByteArray initial = "OKAY" + adbTrackingFrame("first\tdevice model:Push_Model\n");
        QCOMPARE(connection->write(initial), initial.size());
        QTRY_COMPARE(manager->deviceSerial(), QStringLiteral("first"));
        QCOMPARE(commandCount("adb", "devices"), 0);

        setting("adb.devices", "List of devices attached\nfirst\tdevice model:Fallback_Model\n");
        connection->disconnectFromHost();
        QTRY_VERIFY(commandCount("adb", "devices") > 0);
        const auto currentModel = [&] { return manager->deviceEntries().value(0).model; };
        QTRY_COMPARE(currentModel(), QStringLiteral("Fallback Model"));
        QCOMPARE(manager->currentMode(), DeviceManager::ADB);

        respondWithAdbVersion(server, QByteArrayLiteral("0029"));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *reconnected = server.nextPendingConnection();
        QTRY_VERIFY(reconnected->bytesAvailable() >= request.size());
        QCOMPARE(reconnected->readAll(), request);
        const QByteArray next = "OKAY" + adbTrackingFrame("first\tdevice model:Reconnected_Model\n");
        QCOMPARE(reconnected->write(next), next.size());
        QTRY_COMPARE(currentModel(), QStringLiteral("Reconnected Model"));
        const int fallbackCount = commandCount("adb", "devices");
        QTest::qWait(manager->m_probe->pollTimer->interval() + 50);
        QCOMPARE(commandCount("adb", "devices"), fallbackCount);
        QCOMPARE(commandCount("fastboot", "devices"), 0);
    }
    void incompatibleAdbServerFallsBackToDeviceCommand() {
        setting("adb.devices", "List of devices attached\nfirst\tdevice model:Fallback_Model\n");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        useAdbServerPort(server.serverPort());
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::AdbOnly);

        respondWithAdbVersion(server, QByteArrayLiteral("0028"));
        QTRY_COMPARE(manager->deviceSerial(), QStringLiteral("first"));
        QVERIFY(commandCount("adb", "devices") > 0);
        QCOMPARE(manager->deviceEntries().value(0).model, QStringLiteral("Fallback Model"));
    }
    void slowAdbServerStartupStillDetectsConnectedDevice() {
        setting("mode", "none");
        setting("adb.devices", "List of devices attached\ncold-start\tdevice\n");
        setting("adb.devices.delay", 6000);
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);

        QTRY_VERIFY_WITH_TIMEOUT(manager->currentMode() == DeviceManager::ADB
                                     || !manager->detectionWarning().isEmpty(), 8500);
        QVERIFY2(manager->detectionWarning().isEmpty(), qPrintable(manager->detectionWarning()));
        QCOMPARE(manager->deviceSerial(), QStringLiteral("cold-start"));
    }
    void pauseDrainsEntireFastbootBatch() {
        setting("product.delay", 300);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(queryCount("product"), 1);
        QProcess *query = manager->m_information->process;
        manager->pauseMonitoring();
        QTRY_COMPARE(query->state(), QProcess::NotRunning);
        QCOMPARE(query->exitStatus(), QProcess::NormalExit);
        QCOMPARE(query->exitCode(), 0);
        QCOMPARE(queryCount("current-slot"), 1);
        {
            bool finished = false, ready = false;
            manager->quiesceDeviceChannels(this, [&](bool ok) { ready = ok; finished = true; });
            QTRY_VERIFY(finished);
            QVERIFY(ready);
        }
        QVERIFY(compact(manager->deviceSnapshot()).isEmpty());
        manager->resumeMonitoring();
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
    }
    void slowNonProductQueryRejectsFlashHandoff() {
        setting("unlocked.delay", 3900);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(queryCount("product"), 1);
        manager->pauseMonitoring();
        bool finished = false, ready = true;
        int beats = 0;
        QTimer heartbeat;
        heartbeat.setInterval(10);
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; });
        heartbeat.start();
        manager->quiesceDeviceChannels(this, [&](bool ok) { ready = ok; finished = true; });
        QVERIFY(!finished);
        QTRY_VERIFY_WITH_TIMEOUT(finished, 4000);
        QVERIFY(!ready);
        QVERIFY(beats >= 5);
        QVERIFY(!manager->m_information->released());
        QTRY_VERIFY(!manager->draining());
        QVERIFY(manager->m_information->released());
        QCOMPARE(queryCount("current-slot"), 1);
        manager->resumeMonitoring();
        setting("unlocked.delay", 0);
        manager->setDetectedDevice(DeviceManager::None, QString());
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        {
            bool finished = false, ready = false;
            manager->quiesceDeviceChannels(this, [&](bool ok) { ready = ok; finished = true; });
            QTRY_VERIFY(finished);
            QVERIFY(ready);
        }
    }
    void slowFastbootBatchUsesOneProcessAndFinishesNaturally() {
        setting("product.delay", 5400);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(queryCount("product"), 1);
        QTRY_COMPARE(queryCount("current-slot"), 1);
        QTRY_COMPARE(queryCount("unlocked"), 1);
        QTRY_COMPARE(queryCount("device-info"), 1);
        QCOMPARE(commandCount("fastboot", "getvar"), 1);
        QCOMPARE(commandCount("fastboot", "oem"), 0);
        QVERIFY(manager->m_information->process->state() == QProcess::Running);
        QVERIFY(!manager->m_information->stepTimer->isActive());
        manager->updateDeviceInfo();
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot(), 8000);
        QCOMPARE(manager->m_information->process->exitStatus(), QProcess::NormalExit);
        QCOMPARE(queryCount("product"), 1);
    }
    void fastbootTransportFailureSuppressesNextBatch_data() {
        QTest::addColumn<QString>("output");
        QTest::newRow("windows-121") << QStringLiteral("FAILED (AdbWriteEndpointSync failed: 信号灯超时时间已到 (121))");
        QTest::newRow("english-121") << QStringLiteral("FAILED (AdbWriteEndpointSync failed: The semaphore timeout period has expired. (121))");
        QTest::newRow("read-failure") << QStringLiteral("FAILED (status read failed (Too many links))");
    }
    void fastbootTransportFailureSuppressesNextBatch() {
        QFETCH(QString, output);
        setting("product.value", output);
        setting("product.code", 1);
        select(DeviceManager::Fastboot);
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(queryCount("product"), 1);
        QCOMPARE(queryCount("current-slot"), 1);
        QCOMPARE(queryCount("unlocked"), 1);
        manager->m_information->refreshClock.invalidate();
        manager->updatePolledDeviceInfo();
        QTest::qWait(100);
        QCOMPARE(queryCount("product"), 1);
    }
    void unsupportedFastbootVariableKeepsOtherBatchResults() {
        setting("product.value", "FAILED (remote: 'GetVar Variable Not found')");
        setting("product.code", 1);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot(QStringLiteral("未知")));
        QCOMPARE(queryCount("product"), 1);
        QCOMPARE(queryCount("current-slot"), 1);
        QCOMPARE(queryCount("unlocked"), 1);
    }
    void fastbootTransportFailureAfterGetvarsKeepsCompletedFields() {
        setting("device-info.value", "FAILED (AdbWriteEndpointSync failed: timeout (121))");
        setting("device-info.code", 1);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QVERIFY(manager->m_faultedFastbootSerials.contains("first"));
        manager->updateDeviceInfo();
        QCOMPARE(commandCount("fastboot", "getvar"), 1);
    }
    void fastbootFaultKeepsSnapshotAndWaitsForExplicitRefresh() {
        setting("mode", "fastboot");
        manager->ensureMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseFullModeMonitoring(); });
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QTRY_VERIFY(!manager->m_information->active());
        setting("product.value", "FAILED (AdbWriteEndpointSync failed: timeout (121))");
        setting("product.code", 1);
        manager->updateDeviceInfo();
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot());
        const int failedCount = queryCount("product");
        const int probes = commandCount("fastboot", "devices");
        setting("product.value", "product: recovered");
        setting("product.code", 0);
        manager->m_information->refreshClock.invalidate();
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("fastboot", "devices") > probes, 3000);
        QCOMPARE(queryCount("product"), failedCount);
        manager->refreshDevices();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("recovered"));
        QCOMPARE(queryCount("product"), failedCount + 1);
    }
    void fastbootFaultCanRecoverAfterReconnect() {
        setting("product.value", "FAILED (AdbWriteEndpointSync failed: timeout (121))");
        setting("product.code", 1);
        select(DeviceManager::Fastboot);
        QTRY_VERIFY(!manager->m_information->active());
        manager->setDetectedDevice(DeviceManager::None, QString());
        setting("product.value", "product: reconnected");
        setting("product.code", 0);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("reconnected"));
    }
    void failedFastbootEnumerationsKeepFaultAndSuppressFurtherQueries_data() {
        QTest::addColumn<int>("exitCode");
        QTest::newRow("exit-zero") << 0;
        QTest::newRow("exit-one") << 1;
    }
    void failedFastbootEnumerationsKeepFaultAndSuppressFurtherQueries() {
        QFETCH(int, exitCode);
        setting("mode", "fastboot");
        manager->ensureMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseFullModeMonitoring(); });
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QTRY_VERIFY(!manager->m_information->active());
        manager->m_probe->pollTimer->stop();
        QTRY_VERIFY(!manager->m_probe->active());
        const int initialQueries = commandCount("fastboot", "getvar");
        const QString originalDetails = basicText(manager->deviceSnapshot());
        setting("fastboot.devices", "first\tfastboot\nFAILED (AdbWriteEndpointSync failed: semaphore timeout (121))\n");
        setting("fastboot.devices.code", exitCode);
        for (int i = 0; i < 4; ++i) {
            manager->checkDeviceStatus();
            QTRY_VERIFY(!manager->m_probe->active());
            QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
            QCOMPARE(basicText(manager->deviceSnapshot()), originalDetails);
            QVERIFY(manager->m_faultedFastbootSerials.contains("first"));
        }
        setting("fastboot.devices", "first\tfastboot\n");
        setting("fastboot.devices.code", 0);
        manager->m_information->refreshClock.invalidate();
        manager->checkDeviceStatus();
        QTRY_VERIFY(!manager->m_probe->active());
        QVERIFY(manager->m_faultedFastbootSerials.contains("first"));
        QCOMPARE(commandCount("fastboot", "getvar"), initialQueries);
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot());
    }
    void targetVerificationRejectsTransportFailureDespiteMatchingSerial() {
        select(DeviceManager::Fastboot);
        QTRY_VERIFY(!manager->m_information->active());
        const int initialQueries = commandCount("fastboot", "getvar");
        setting("fastboot.devices", "first\tfastboot\nFAILED (status read failed (Too many links))\n");
        bool completed = false;
        DeviceManager::TargetPresence presence = DeviceManager::TargetPresence::Present;
        manager->probeTargetPresence(DeviceManager::Fastboot, "first", this,
            [&](DeviceManager::TargetPresence value, const QString &reason) {
                presence = value; completed = true; QVERIFY(!reason.isEmpty());
            });
        QTRY_VERIFY(completed);
        QCOMPARE(presence, DeviceManager::TargetPresence::Unknown);
        QVERIFY(manager->m_faultedFastbootSerials.contains("first"));
        manager->updateDeviceInfo();
        QCOMPARE(commandCount("fastboot", "getvar"), initialQueries);
    }
    void targetVerificationCancelsWhenContextCloses_data() {
        QTest::addColumn<bool>("fastboot");
        QTest::newRow("adb") << false;
        QTest::newRow("fastboot-trace") << true;
    }
    void targetVerificationCancelsWhenContextCloses() {
        QFETCH(bool, fastboot);
        const QByteArray previousLog = qgetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
        const auto restoreLog = qScopeGuard([previousLog] {
            if (previousLog.isNull()) qunsetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
            else qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", previousLog);
        });
        const QString logPath = fixturePath + "/cancelled-verification.log";
        qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", logPath.toUtf8());
        const QString tool = fastboot ? QStringLiteral("fastboot") : QStringLiteral("adb");
        setting(tool + ".devices.delay", 10000);
        auto *context = new QObject;
        const auto existing = ProcessManager::managedProcesses();
        int callbacks = 0;
        manager->probeTargetPresence(fastboot ? DeviceManager::Fastboot : DeviceManager::ADB, "first", context,
            [&](DeviceManager::TargetPresence, const QString &) { ++callbacks; });
        QPointer<QProcess> verification;
        for (const auto &process : ProcessManager::managedProcesses())
            if (process && !existing.contains(process)) verification = process;
        QVERIFY(verification);
        QTRY_COMPARE(commandCount(tool, "devices"), 1);
        const qint64 pid = verification->processId();
        int exitCode = -1;
        connect(verification, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [&](int code, QProcess::ExitStatus) { exitCode = code; });
        delete context;
        QVERIFY(verification); // Reaping must outlive the requesting window.
        QCOMPARE(verification->parent(), QCoreApplication::instance());
        QTRY_VERIFY_WITH_TIMEOUT(!verification, 5000);
        QCOMPARE(callbacks, 0);
        if (fastboot) {
            FastbootDiagnostics::flush();
            int started = 0, finished = 0;
            for (const QByteArray &line : load(logPath).split('\n')) {
                const QJsonObject entry = QJsonDocument::fromJson(line).object();
                if (entry.value("source").toString() != "target-verification") continue;
                QCOMPARE(qint64(entry.value("pid").toDouble()), pid);
                if (entry.value("reason").toString() == "started") ++started;
                else {
                    ++finished;
                    QCOMPARE(entry.value("reason").toString(), QStringLiteral("request-cancelled"));
                    QCOMPARE(entry.value("exitCode").toInt(), exitCode);
                }
            }
            QCOMPARE(started, 1);
            QCOMPARE(finished, 1);
        }
    }
    void targetVerificationShutdownCancelsDeadline() {
        setting("adb.devices.delay", 10000);
        const auto existing = ProcessManager::managedProcesses();
        int callbacks = 0;
        manager->probeTargetPresence(DeviceManager::ADB, "first", this,
            [&](DeviceManager::TargetPresence, const QString &) { ++callbacks; });
        QPointer<QProcess> verification;
        for (const auto &process : ProcessManager::managedProcesses())
            if (process && !existing.contains(process)) verification = process;
        QVERIFY(verification);
        QTimer *deadline = verification->findChild<QTimer *>();
        QVERIFY(deadline);
        QTRY_COMPARE(commandCount("adb", "devices"), 1);
        bool stopped = false;
        ProcessManager::stopAllProcessesAsync(this, [&] { stopped = true; });
        QTRY_VERIFY(stopped);
        QVERIFY(QMetaObject::invokeMethod(deadline, "timeout", Qt::DirectConnection));
        QCOMPARE(callbacks, 0);
        AsyncProcess::dispose(verification);
        QTRY_VERIFY(!verification);
    }
    void stoppedFastbootTraceSurvivesBusinessDisconnection_data() {
        QTest::addColumn<bool>("dispose");
        QTest::newRow("reusable-monitor") << false;
        QTest::newRow("disposed-operation") << true;
    }
    void stoppedFastbootTraceSurvivesBusinessDisconnection() {
        QFETCH(bool, dispose);
        const QByteArray previousLog = qgetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
        const auto restoreLog = qScopeGuard([previousLog] {
            if (previousLog.isNull()) qunsetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
            else qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", previousLog);
        });
        const QString logPath = fixturePath + "/device-channel.log";
        qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", logPath.toUtf8());
        setting("mode", "fastboot");
        setting("fastboot.devices.delay", 10000);
        manager->ensureMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseFullModeMonitoring(); });
        QTRY_COMPARE(commandCount("fastboot", "devices"), 1);
        const QPointer<QProcess> process = manager->m_probe->fastbootProcess;
        const qint64 pid = process->processId();
        QVERIFY(pid > 0);
        int exitCode = -1;
        connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [&](int code, QProcess::ExitStatus) { exitCode = code; });
        manager->stopMonitoring();
        // Shutdown disconnects registered business callbacks, leaving diagnostic
        // observers and process-exit subscriptions attached.
        ProcessManager::disconnectBusiness(process);
        if (dispose) {
            manager->m_probe->fastbootProcess = ProcessManager::createProcess(manager);
            ProcessManager::setRole(manager->m_probe->fastbootProcess, ProcessManager::Role::Monitor);
            AsyncProcess::dispose(process);
            QTRY_VERIFY(!process);
        } else {
            QTRY_COMPARE(process->state(), QProcess::NotRunning);
            QTRY_VERIFY(!ProcessManager::registration(process).fastbootTrace.open);
        }
        FastbootDiagnostics::flush();
        int started = 0, finished = 0;
        for (const QByteArray &line : load(logPath).split('\n')) {
            const QJsonObject entry = QJsonDocument::fromJson(line).object();
            if (entry.value("source").toString() != "device-enumeration") continue;
            QCOMPARE(qint64(entry.value("pid").toDouble()), pid);
            if (entry.value("reason").toString() == "started") ++started;
            else {
                ++finished;
                QCOMPARE(entry.value("reason").toString(), QStringLiteral("monitor-stopped"));
                QCOMPARE(entry.value("exitCode").toInt(), exitCode);
            }
        }
        QCOMPARE(started, 1);
        QCOMPARE(finished, 1);
    }
    void completedLateDrainStillRejectsTargetVerification() {
        setting("product.delay", 2300);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(queryCount("product"), 1);
        manager->pauseMonitoring();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->draining(), 4000);
        const int probes = commandCount("fastboot", "devices");
        bool completed = false;
        DeviceManager::TargetPresence presence = DeviceManager::TargetPresence::Present;
        manager->probeTargetPresence(DeviceManager::Fastboot, "first", this,
            [&](DeviceManager::TargetPresence value, const QString &reason) {
                presence = value; completed = true; QVERIFY(!reason.isEmpty());
            });
        QVERIFY(completed);
        QCOMPARE(presence, DeviceManager::TargetPresence::Unknown);
        QCOMPARE(commandCount("fastboot", "devices"), probes);
    }
    void naturalTransportFailureDuringDrainRejectsHandoff() {
        setting("product.delay", 300);
        setting("product.value", "FAILED (AdbWriteEndpointSync failed: timeout (121))");
        setting("product.code", 1);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(queryCount("product"), 1);
        bool completed = false, ready = true;
        manager->quiesceDeviceChannels(this, [&](bool value) { ready = value; completed = true; });
        QTRY_VERIFY(completed);
        QVERIFY(!ready);
        QCOMPARE(queryCount("current-slot"), 1);
    }
    void releasingFullMonitoringFinishesCurrentQueryAndKeepsCache_data() {
        QTest::addColumn<bool>("connectionMonitoring");
        QTest::newRow("adb-only") << false;
        QTest::newRow("connection-monitoring") << true;
    }
    void releasingFullMonitoringFinishesCurrentQueryAndKeepsCache() {
        QFETCH(bool, connectionMonitoring);
        setting("mode", "fastboot");
        if (connectionMonitoring) manager->ensureConnectionMonitoring();
        else manager->ensureAdbOnlyMonitoring();
        const auto monitoring = qScopeGuard([this, connectionMonitoring] {
            if (connectionMonitoring) manager->releaseConnectionMonitoring();
            else manager->releaseAdbOnlyMonitoring();
        });
        manager->ensureMonitoring();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QTRY_VERIFY(!manager->m_information->active());
        setting("product.delay", 300);
        manager->updateDeviceInfo();
        QTRY_COMPARE(queryCount("product"), 2);
        QProcess *query = manager->m_information->process;
        QTRY_COMPARE(queryCount("current-slot"), 2);
        const int slotsBefore = queryCount("current-slot");
        manager->releaseFullModeMonitoring();
        QTRY_COMPARE(query->state(), QProcess::NotRunning);
        QCOMPARE(query->exitStatus(), QProcess::NormalExit);
        QCOMPARE(query->exitCode(), 0);
        QCOMPARE(queryCount("current-slot"), slotsBefore);
        QTRY_VERIFY(!manager->m_information->active());
        const int probes = commandCount("adb", "devices");
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("adb", "devices") > probes, 3000);
        QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot());
    }
    void pollingReusesRecentInfoButExplicitRefreshStillWorks() {
        manager->ensureAdbOnlyMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseAdbOnlyMonitoring(); });
        QTRY_VERIFY_WITH_TIMEOUT(!extendedText(manager->deviceSnapshot()).isEmpty(), 6000);
        QTRY_VERIFY(!manager->m_information->active());
        const int initialQueries = queryCount("__ORANGE_INFO_PROPS__");
        QTest::qWait(2200);
        qInfo() << "Device information batches after 2.2 seconds:" << queryCount("__ORANGE_INFO_PROPS__");
        QCOMPARE(queryCount("__ORANGE_INFO_PROPS__"), initialQueries);
        QVERIFY(queryCount("devices") >= 3);

        setting("ro.product.device.value", "beta");
        manager->updateDeviceInfo();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(queryCount("__ORANGE_INFO_PROPS__"), initialQueries + 1);
    }
    void reopeningFullMonitoringReusesRecentAdbInfo() {
        const auto connection = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot(), 6000);
        QTRY_VERIFY(!manager->m_information->active());
        const int initialQueries = commandCount("adb", "shell");
        QVERIFY(initialQueries > 0);
        setting("ro.product.device.value", "beta");

        for (int opening = 0; opening < 2; ++opening) {
            const int previousProbes = commandCount("adb", "devices");
            const auto page = manager->acquireMonitoring(DeviceManager::MonitoringMode::Full);
            QTRY_VERIFY_WITH_TIMEOUT(commandCount("adb", "devices") > previousProbes
                                    && !manager->m_probe->active()
                                    && !manager->m_information->active(), 3500);
            QCOMPARE(commandCount("adb", "shell"), initialQueries);
            QCOMPARE(compact(manager->deviceSnapshot()), snapshot());
        }

        manager->refreshDevices();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        QCOMPARE(commandCount("adb", "shell"), initialQueries + 1);
    }
    void backgroundToolsKeepAdbConnectionWithoutRefreshingStaticDetails() {
        const auto home = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        const auto tool = manager->acquireMonitoring(DeviceManager::MonitoringMode::Full,
                                                     DeviceManager::AdbDetails::OnDemand);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        const int initialQueries = commandCount("adb", "shell");
        const int initialLists = commandCount("adb", "devices");
        setting("ro.product.device.value", "updated");
        QTest::qWait(DEVICE_INFO_REFRESH_INTERVAL + DEVICE_CHECK_INTERVAL + 100);
        QVERIFY(commandCount("adb", "devices") > initialLists);
        QCOMPARE(commandCount("adb", "shell"), initialQueries);

        DeviceCheckWindow detailsPage;
        detailsPage.show();
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot("updated"), 4000);
        QCOMPARE(commandCount("adb", "shell"), initialQueries + 1);
        detailsPage.hide();
        setting("adb.devices", "List of devices attached\nsecond\tdevice\n");
        QTRY_COMPARE(manager->deviceSnapshot().targetSerial, QStringLiteral("second"));
        QTRY_COMPARE(manager->deviceSnapshot().model, QStringLiteral("Model B"));
    }
    void connectionOnlyRetriesAnEmptyAdbSnapshot() {
        setting("batch.output", "");
        const auto home = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        QTRY_VERIFY(manager->deviceSnapshot().ready);
        QVERIFY(manager->deviceSnapshot().model.isEmpty());
        setting("batch.output", QJsonValue(QJsonValue::Undefined));
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot(), 15000);
    }
    void polledInfoRefreshesAfterReplacementPauseAndExpiry() {
        manager->ensureAdbOnlyMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseAdbOnlyMonitoring(); });
        QTRY_VERIFY_WITH_TIMEOUT(!extendedText(manager->deviceSnapshot()).isEmpty(), 6000);
        QTRY_VERIFY(!manager->m_information->active());
        setting("adb.devices", "List of devices attached\nsecond\tdevice\n");
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot("beta"), 5000);
        QTRY_VERIFY(!manager->m_information->active());
        manager->pauseMonitoring();
        setting("ro.product.device.value", "gamma");
        manager->resumeMonitoring();
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot("gamma"), 3000);
        QTRY_VERIFY(!manager->m_information->active());
        setting("ro.product.device.value", "delta");
        QTest::qWait(500);
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot("gamma"));
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot("delta"), 12000);
    }
    void slowAdbSlotIsNotRestartedByPolling() {
        setting("ro.boot.slot_suffix.delay", 1300);
        DeviceCheckWindow window;
        QSignalSpy spy(manager, &DeviceManager::deviceSnapshotUpdated);
        window.show();
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot(), 6000);
        QTRY_COMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));
        QCOMPARE(window.slotValueLabel->text(), QStringLiteral("A"));
        QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));
        QCOMPARE(window.deviceSerialLabel->text(), QStringLiteral("first"));
        QCOMPARE(manager->deviceSerial(), QString("first"));
        QCOMPARE(queryCount("__ORANGE_INFO_PROPS__"), 1);
        for (const auto &args : spy) QVERIFY(!args.at(0).value<DeviceManager::DeviceSnapshot>().codename.contains("orange"));
        for (const QString &record : audit()) if (record.contains("getprop")) {
            const auto args = QJsonDocument::fromJson(record.toUtf8()).array();
            QCOMPARE(args.at(1).toString(), QString("-s")); QCOMPARE(args.at(2).toString(), QString("first"));
        }
    }
    void slowFastbootSlotIsNotRestartedByPolling() {
        setting("mode", "fastboot"); setting("current-slot.delay", 1300);
        DeviceCheckWindow window;
        window.show();
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot(), 6000);
        QTRY_COMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));
        QCOMPARE(window.slotValueLabel->text(), QStringLiteral("A"));
        QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));
        QCOMPARE(queryCount("product"), 1);
    }
    void adbProbeFailuresKeepSelectionAndSnapshot_data() {
        QTest::addColumn<bool>("full");
        QTest::addColumn<QString>("failure");
        for (bool full : {false, true})
            for (const QString &failure : QStringList{"exit-error", "version-conflict", "daemon-error", "malformed", "start-failed", "timeout"})
                QTest::newRow(qPrintable(QString::number(full) + "-" + failure)) << full << failure;
    }
    void adbProbeFailuresKeepSelectionAndSnapshot() {
        QFETCH(bool, full); QFETCH(QString, failure);
        manager->m_probe->scope = full ? DeviceProbe::Scope::AdbAndFastboot : DeviceProbe::Scope::AdbOnly;
        manager->setDetectedDevices(DeviceManager::ADB, {"first", "second"});
        QVERIFY(manager->selectDevice("second"));
        QTRY_VERIFY(!manager->m_information->active());
        const QString info = compact(manager->deviceSnapshot());
        const QString extended = extendedText(manager->deviceSnapshot());
        QSignalSpy listSpy(manager, &DeviceManager::deviceListChanged);
        QSignalSpy modeSpy(manager, &DeviceManager::deviceModeChanged);
        QSignalSpy selectionSpy(manager, &DeviceManager::deviceSelectionChanged);
        setting("adb.devices", failure == "malformed" ? "error: protocol fault" : "List of devices attached\n");
        setting("adb.devices.code", failure == "exit-error" || failure == "version-conflict" || failure == "daemon-error" ? 1 : 0);
        setting("adb.devices.stderr", failure == "version-conflict"
            ? "adb server version (41) doesn't match this client (39); killing..."
            : failure == "daemon-error" ? "cannot connect to daemon at tcp:5037" : "error: closed");
        if (failure == "start-failed") unavailable = true;
        if (failure == "timeout") setting("adb.devices.delay", 10000);
        // 即使另一台设备出现在 Fastboot，也不能因 ADB 失败改选到它。
        setting("fastboot.devices", "other\tfastboot\n");
        for (int i = 0; i < 4; ++i) {
            manager->checkDeviceStatus();
            if (failure == "timeout") {
                QTRY_COMPARE(commandCount("adb", "devices"), i + 1);
                QVERIFY(QMetaObject::invokeMethod(manager->m_probe->watchdog, "timeout", Qt::DirectConnection));
                QTRY_COMPARE(manager->m_probe->adbProcess->state(), QProcess::NotRunning);
            }
            QTRY_VERIFY(!manager->m_probe->active());
            QCOMPARE(manager->currentMode(), DeviceManager::ADB);
            QCOMPARE(manager->deviceSerial(), QString("second"));
            QCOMPARE(manager->deviceSerials(), QStringList({"first", "second"}));
            QCOMPARE(compact(manager->deviceSnapshot()), info);
            QCOMPARE(extendedText(manager->deviceSnapshot()), extended);
            QCOMPARE(manager->m_probe->adbMissStreak, 0);
        }
        QCOMPARE(listSpy.size(), 0); QCOMPARE(modeSpy.size(), 0); QCOMPARE(selectionSpy.size(), 0);
        QVERIFY(!manager->detectionWarning().isEmpty());
        if (failure == "version-conflict") QVERIFY(manager->detectionWarning().contains(QStringLiteral("版本冲突")));
        if (failure == "daemon-error") QVERIFY(manager->detectionWarning().contains(QStringLiteral("端口占用")));
        unavailable = false;
        setting("adb.devices.delay", 0); setting("adb.devices.code", 0); setting("adb.devices.stderr", "");
        setting("adb.devices", "List of devices attached\nfirst\tdevice\nsecond\tdevice\n");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QVERIFY(manager->detectionWarning().isEmpty());
        QCOMPARE(manager->deviceSerial(), QString("second"));
    }
    void adbEmptyProbesRequireThreeSuccessfulMisses_data() {
        QTest::addColumn<bool>("full"); QTest::addColumn<bool>("otherDevice");
        for (bool full : {false, true}) for (bool other : {false, true})
            QTest::newRow(qPrintable(QString::number(full) + "-" + QString::number(other))) << full << other;
    }
    void adbEmptyProbesRequireThreeSuccessfulMisses() {
        QFETCH(bool, full); QFETCH(bool, otherDevice);
        manager->m_probe->scope = full ? DeviceProbe::Scope::AdbAndFastboot : DeviceProbe::Scope::AdbOnly;
        select(); QTRY_VERIFY(!manager->m_information->active());
        setting("adb.devices", otherDevice ? "List of devices attached\nsecond\tdevice\n" : "List of devices attached\n");
        for (int i = 1; i <= 2; ++i) {
            manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
            QCOMPARE(manager->currentMode(), DeviceManager::ADB);
            QCOMPARE(manager->deviceSerial(), QString("first"));
            QCOMPARE(manager->m_probe->adbMissStreak, i);
        }
        setting("adb.devices.code", 1);
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->m_probe->adbMissStreak, 0);
        setting("adb.devices.code", 0);
        for (int i = 1; i <= 3; ++i) {
            manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
            if (i < 3) QCOMPARE(manager->deviceSerial(), QString("first"));
        }
        QCOMPARE(manager->currentMode(), otherDevice ? DeviceManager::ADB : DeviceManager::None);
        QCOMPARE(manager->deviceSerial(), otherDevice ? QString("second") : QString());
    }
    void adbSuccessfulPresenceResetsMisses() {
        manager->m_probe->scope = DeviceProbe::Scope::AdbOnly;
        select(); QTRY_VERIFY(!manager->m_information->active());
        setting("adb.devices", "List of devices attached\n");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->m_probe->adbMissStreak, 1);
        setting("adb.devices", "List of devices attached\nfirst\tdevice\n");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->m_probe->adbMissStreak, 0);
    }
    void adbFailureStillAllowsConfirmedFastbootTransition() {
        manager->m_probe->scope = DeviceProbe::Scope::AdbAndFastboot;
        select(); QTRY_VERIFY(!manager->m_information->active());
        setting("adb.devices.code", 1);
        setting("fastboot.devices", "first\tfastboot\n");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QCOMPARE(manager->deviceSerial(), QString("first"));
    }
    void adbFailureWarningAppearsAndClearsInFooter() {
        manager->m_probe->scope = DeviceProbe::Scope::AdbOnly;
        select(); QTRY_VERIFY(!manager->m_information->active());
        DeviceCheckWindow window;
        setting("adb.devices.code", 1);
        setting("adb.devices.stderr", "cannot connect to daemon at tcp:5037");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(window.footLabel->text(), manager->detectionWarning());
        QCOMPARE(window.footLabel->toolTip(), manager->detectionWarning());
        setting("adb.devices.code", 0); setting("adb.devices.stderr", "");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QVERIFY(window.footLabel->toolTip().isEmpty());
        QCOMPARE(window.footLabel->text(), QStringLiteral("双击设备卡片可查看完整设备信息"));
    }
    void batchUsesOneSerialBoundShellAndKeepsIndependentFailures() {
        setting("getprop.code", 1);
        setting("uname.code", 1);
        setting("uname.value", "error: permission denied");
        select(DeviceManager::ADB, "second"); QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(commandCount("adb", "shell"), 1);
        const auto args = QJsonDocument::fromJson(audit().constFirst().toUtf8()).array();
        QCOMPARE(args.at(1).toString(), QString("-s"));
        QCOMPARE(args.at(2).toString(), QString("second"));
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot(QStringLiteral("未知"), QStringLiteral("未知"), QStringLiteral("未知")));
        const QString info = extendedText(manager->deviceSnapshot());
        QVERIFY(info.contains(QStringLiteral("内核版本：未知\n")));
        QVERIFY(!info.contains("permission denied"));
        QVERIFY(info.contains(QStringLiteral("SELinux：宽容模式")));
        QVERIFY(info.contains("#1 SMP"));
    }
    void incompleteBatchOutputDoesNotBecomeValidProperties() {
        setting("batch.output", "__ORANGE_INFO_PROPS__\n[ro.product.device]: [wrong]\n");
        select(); QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot(QStringLiteral("未知"), QStringLiteral("未知"), QStringLiteral("未知")));
        QCOMPARE(commandCount("adb", "shell"), 1);
    }
    void fastbootEmptyProbesAreDebouncedBeforeDisconnect() {
        setting("mode", "fastboot");
        manager->setDetectedDevice(DeviceManager::Fastboot, "first");
        manager->m_snapshot.ready = true;
        manager->m_snapshot.codename = QStringLiteral("sentinel");
        QSignalSpy modeSpy(manager, &DeviceManager::deviceModeChanged);
        QSignalSpy listSpy(manager, &DeviceManager::deviceListChanged);
        setting("fastboot.devices", "");

        for (int i = 1; i <= 2; ++i) {
            manager->checkDeviceStatus();
            QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active(), 5000);
            QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
            QCOMPARE(manager->deviceSerial(), QString("first"));
            QCOMPARE(manager->deviceSnapshot().codename, QStringLiteral("sentinel"));
            QCOMPARE(manager->m_probe->fastbootMissStreak, i);
        }
        QCOMPARE(modeSpy.count(), 0);
        QCOMPARE(listSpy.count(), 0);
        QCOMPARE(commandCount("fastboot", "getvar"), 0);

        manager->checkDeviceStatus();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active(), 5000);
        QCOMPARE(manager->currentMode(), DeviceManager::None);
        QVERIFY(basicText(manager->deviceSnapshot()).isEmpty());
        QCOMPARE(manager->m_probe->fastbootMissStreak, 0);
        QCOMPARE(modeSpy.count(), 1);
        QCOMPARE(listSpy.count(), 1);
    }
    void fastbootMissStreakResetsAfterSuccessfulProbe() {
        setting("mode", "fastboot");
        manager->setDetectedDevice(DeviceManager::Fastboot, "first");
        setting("fastboot.devices", "");
        for (int i = 1; i <= 2; ++i) {
            manager->checkDeviceStatus();
            QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active(), 5000);
            QCOMPARE(manager->m_probe->fastbootMissStreak, i);
        }
        setting("fastboot.devices", "first\tfastboot\n");
        manager->checkDeviceStatus();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active(), 5000);
        QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QCOMPARE(manager->m_probe->fastbootMissStreak, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_information->active(), 6000);

        setting("fastboot.devices", "");
        for (int i = 1; i <= 2; ++i) {
            manager->checkDeviceStatus();
            QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active(), 5000);
            QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
            QCOMPARE(manager->m_probe->fastbootMissStreak, i);
        }
        manager->checkDeviceStatus();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_probe->active(), 5000);
        QCOMPARE(manager->currentMode(), DeviceManager::None);
    }
    void fastbootInfoQuerySuppressesDeviceProbes() {
        setting("mode", "fastboot");
        setting("product.delay", 2500);
        select(DeviceManager::Fastboot, "first");
        QTRY_VERIFY_WITH_TIMEOUT(manager->m_information->active() && manager->m_information->step == 0, 3000);
        const int adbDevices = commandCount("adb", "devices");
        const int fastbootDevices = commandCount("fastboot", "devices");
        manager->checkDeviceStatus();
        QTest::qWait(300);
        QVERIFY(!manager->m_probe->active());
        QCOMPARE(commandCount("adb", "devices"), adbDevices);
        QCOMPARE(commandCount("fastboot", "devices"), fastbootDevices);
        QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_information->active(), 6000);
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot("alpha"));
    }
    void slotFailuresAndEmptyValues_data() {
        QTest::addColumn<QString>("value"); QTest::addColumn<int>("exitCode"); QTest::addColumn<QString>("expected");
        QTest::newRow("failed-empty") << "" << 1 << QStringLiteral("未知");
        QTest::newRow("failed-output") << "_a" << 1 << QStringLiteral("未知");
        QTest::newRow("successful-empty") << "" << 0 << QStringLiteral("未知");
        QTest::newRow("bare-letter") << "a" << 0 << QStringLiteral("未知");
        QTest::newRow("valid-b") << "_b" << 0 << "b";
        QTest::newRow("invalid") << "orange" << 0 << QStringLiteral("未知");
        QTest::newRow("multiline") << "_a\n_b" << 0 << QStringLiteral("未知");
    }
    void slotFailuresAndEmptyValues() {
        QFETCH(QString, value); QFETCH(int, exitCode); QFETCH(QString, expected);
        setting("ro.boot.slot_suffix.value", value); setting("getprop.code", exitCode);
        select(); QTRY_COMPARE(compact(manager->deviceSnapshot()), exitCode == 0 ? snapshot("alpha", expected)
            : snapshot(QStringLiteral("未知"), expected, QStringLiteral("未知")));
    }
    void fastbootOnlyParsesExactFields() {
        setting("product.value", "(bootloader) product: beta\nunrelated: yes\nFinished. Total time: 0.1s");
        setting("current-slot.value", "(bootloader) current-slot: b");
        setting("unlocked.value", "other-unlocked: yes\n(bootloader) unlocked: no");
        setting("unlocked.stdout", true);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta", "b", QStringLiteral("未解锁")));
        setting("unlocked.value", "other: yes"); manager->updateDeviceInfo();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta", "b", QStringLiteral("未知")));
        setting("unlocked.value", "getvar:unlocked FAILED (remote: 'unlocked: yes')");
        setting("unlocked.code", 1); manager->updateDeviceInfo();
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot("beta", "b", QStringLiteral("未知")));
    }
    void adbUnlockValues_data() {
        QTest::addColumn<QString>("unlocked"); QTest::addColumn<QString>("flashLocked");
        QTest::addColumn<int>("code"); QTest::addColumn<QString>("expected");
        QTest::newRow("primary-unlocked-wins") << "1" << "1" << 0 << QStringLiteral("已解锁");
        QTest::newRow("primary-locked-wins") << "0" << "0" << 0 << QStringLiteral("未解锁");
        QTest::newRow("fallback-unlocked") << "" << "0" << 0 << QStringLiteral("已解锁");
        QTest::newRow("fallback-locked") << "unsupported" << "1" << 0 << QStringLiteral("未解锁");
        QTest::newRow("verified-boot-does-not-substitute") << "" << "" << 0 << QStringLiteral("未知");
        QTest::newRow("failed") << "1" << "0" << 1 << QStringLiteral("未知");
    }
    void adbUnlockValues() {
        QFETCH(QString, unlocked); QFETCH(QString, flashLocked); QFETCH(int, code); QFETCH(QString, expected);
        setting("ro.boot.unlocked.value", unlocked);
        setting("ro.boot.flash.locked.value", flashLocked);
        setting("getprop.code", code);
        select(); QTRY_COMPARE(compact(manager->deviceSnapshot()), code == 0 ? snapshot("alpha", "a", expected)
            : snapshot(QStringLiteral("未知"), QStringLiteral("未知"), expected));
    }
    void fastbootOemUnlockValues_data() {
        QTest::addColumn<QString>("oemOutput"); QTest::addColumn<int>("oemExitCode");
        QTest::addColumn<QString>("getvarValue"); QTest::addColumn<QString>("expected");
        QTest::newRow("oem-unlocked-wins") << "(bootloader) Device unlocked: true" << 0
            << "no" << QStringLiteral("已解锁");
        QTest::newRow("oem-locked-wins") << "Device unlocked: false" << 0
            << "yes" << QStringLiteral("未解锁");
        QTest::newRow("oem-only") << "Device unlocked: true" << 0 << "" << QStringLiteral("已解锁");
        QTest::newRow("unrelated-field") << "(bootloader) Device critical unlocked: true" << 0
            << "no" << QStringLiteral("未解锁");
        QTest::newRow("failed-oem-output") << "Device unlocked: true" << 1
            << "no" << QStringLiteral("未解锁");
        QTest::newRow("unsupported") << "FAILED (remote: 'unknown command')" << 1
            << "" << QStringLiteral("未知");
    }
    void fastbootOemUnlockValues() {
        QFETCH(QString, oemOutput); QFETCH(int, oemExitCode); QFETCH(QString, getvarValue); QFETCH(QString, expected);
        setting("device-info.value", oemOutput); setting("device-info.code", oemExitCode);
        setting("unlocked.value", "(bootloader) unlocked: " + getvarValue);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("alpha", "a", expected));
        QCOMPARE(commandCount("fastboot", "getvar"), 1);
        QCOMPARE(commandCount("fastboot", "oem"), 0);
        QVERIFY(audit().contains(QStringLiteral(
            "[\"fastboot\",\"-s\",\"first\",\"getvar\",\"product\",\"getvar\",\"current-slot\","
            "\"getvar\",\"unlocked\",\"oem\",\"device-info\"]")));
    }
    void adbUsesVioletIdentityAndVersionSources_data() {
        QTest::addColumn<QString>("codename"); QTest::addColumn<QString>("displayId");
        QTest::addColumn<QString>("incremental"); QTest::addColumn<QString>("expected");
        QTest::newRow("uppercase") << "Alpha" << "display" << "incremental" << "display";
        QTest::newRow("lowercase") << "alpha" << "display" << "incremental" << "incremental";
        QTest::newRow("empty-codename") << "" << "display" << "incremental" << "";
        QTest::newRow("no-version-fallback") << "alpha" << "display" << "" << "";
    }
    void adbUsesVioletIdentityAndVersionSources() {
        QFETCH(QString, codename); QFETCH(QString, displayId); QFETCH(QString, incremental); QFETCH(QString, expected);
        setting("getprop.value", QStringLiteral("[ro.serialno]: [physical-serial]\n"
            "[ro.product.model]: [Model number]\n[ro.product.marketname]: [Marketing name]\n"
            "[ro.product.device]: [%1]\n[ro.product.odm.device]: [odm]\n"
            "[ro.build.version.release]: [17]\n[ro.build.display.id]: [%2]\n"
            "[ro.build.version.incremental]: [%3]\n").arg(codename, displayId, incremental));
        select();
        QTRY_VERIFY(manager->deviceSnapshot().ready);
        const auto result = manager->deviceSnapshot();
        QCOMPARE(result.serial, QStringLiteral("first"));
        QCOMPARE(result.model, QStringLiteral("Model number"));
        QCOMPARE(result.codename, codename);
        QCOMPARE(result.androidVersion, QStringLiteral("17"));
        QCOMPARE(result.versionInfo, expected);
        QCOMPARE(commandCount("adb", "shell"), 1);
    }
    void adbUsesCpuHardwareAndKernelBuildLine() {
        setting("proc.version.value", "Linux version 6.1 #2 SMP no timestamp\nignored");
        setting("proc.cpuinfo.value", "processor: SM9999\nHardware : Mediatek mt6989\nHardware : SM8888");
        setting("getenforce.value", "permissive");
        select();
        QTRY_VERIFY(manager->deviceSnapshot().ready);
        QCOMPARE(manager->deviceSnapshot().cpu, QStringLiteral("MT6989"));
        QCOMPARE(manager->deviceSnapshot().buildDate, QStringLiteral("#2 SMP no timestamp"));
        QCOMPARE(manager->deviceSnapshot().selinux, QStringLiteral("Permissive"));
        setting("proc.cpuinfo.value", "processor: SM9999\nHardware : Generic");
        setting("proc.version.code", 1); setting("getenforce.value", "unexpected");
        manager->updateDeviceInfo();
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(manager->deviceSnapshot().cpu, QStringLiteral("kalama"));
        QVERIFY(manager->deviceSnapshot().buildDate.isEmpty());
        QVERIFY(manager->deviceSnapshot().selinux.isEmpty());
    }
    void adbCpuFallback_data() {
        QTest::addColumn<QString>("board"); QTest::addColumn<QString>("platform");
        QTest::addColumn<QString>("hardware"); QTest::addColumn<int>("cpuExitCode");
        QTest::addColumn<QString>("expected");
        QTest::newRow("no-hardware-line") << "kalama" << "sm8650" << "qcom" << 0 << "kalama";
        QTest::newRow("cpuinfo-failed") << "" << "sm8650" << "qcom" << 1 << "sm8650";
        QTest::newRow("hardware-property") << "" << "" << "qcom" << 0 << "qcom";
        QTest::newRow("no-chip-or-platform") << "" << "" << "" << 0 << "";
    }
    void adbCpuFallback() {
        QFETCH(QString, board); QFETCH(QString, platform); QFETCH(QString, hardware);
        QFETCH(int, cpuExitCode); QFETCH(QString, expected);
        setting("getprop.value", QStringLiteral("[ro.product.board]: [%1]\n[ro.board.platform]: [%2]\n"
            "[ro.hardware]: [%3]\n[ro.product.cpu.abi]: [arm64-v8a]\n").arg(board, platform, hardware));
        setting("proc.cpuinfo.value", cpuExitCode == 0 ? "processor: 0" : "Hardware: SM9999");
        setting("proc.cpuinfo.code", cpuExitCode);
        select();
        QTRY_VERIFY(manager->deviceSnapshot().ready);
        QCOMPARE(manager->deviceSnapshot().cpu, expected);
        QCOMPARE(commandCount("adb", "shell"), 1);
    }
    void serialSelectionIsStableAndRejectsOfflineDevices() {
        manager->m_probe->scope = DeviceProbe::Scope::AdbOnly;
        manager->setDetectedDevice(DeviceManager::ADB, "second");
        setting("adb.devices", "List of devices attached\ndevice-offline\toffline\nfirst\tdevice\nsecond\tdevice\n");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->deviceSerial(), QString("second"));
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        setting("adb.devices", "List of devices attached\nfirst\tdevice\nsecond\tunauthorized\n");
        manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->deviceSerial(), QString("first")); QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        setting("adb.devices", "List of devices attached\ndevice-offline\toffline\nsecond\tunauthorized\n");
        for (int i = 0; i < 3; ++i) {
            manager->checkDeviceStatus(); QTRY_VERIFY(!manager->m_probe->active());
        }
        QCOMPARE(manager->currentMode(), DeviceManager::None); QVERIFY(compact(manager->deviceSnapshot()).isEmpty());
    }
    void adbLongListingParsesModelsAndKeepsExplicitSelection() {
        manager->m_probe->scope = DeviceProbe::Scope::AdbOnly;
        setting("adb.devices",
                "List of devices attached\n"
                "serial-a\tdevice product:alpha model:Phone_A device:alpha transport_id:1\n"
                "serial-b\tdevice product:beta model:Phone_B device:beta transport_id:2\n");
        manager->checkDeviceStatus();
        QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->deviceSerial(), QString("serial-a"));
        QCOMPARE(manager->deviceDisplayName(), QString("Phone A"));
        const auto entries = manager->deviceEntries();
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries.at(0).serial, QString("serial-a"));
        QCOMPARE(entries.at(1).model, QString("Phone B"));
        QVERIFY(entries.at(1).isOperable());

        QVERIFY(manager->selectDevice("serial-b"));
        QCOMPARE(manager->deviceSerial(), QString("serial-b"));
        QCOMPARE(manager->deviceDisplayName(), QString("Phone B"));
        QCOMPARE(manager->operableDeviceSerial(), QString("serial-b"));
        QSignalSpy selectionSpy(manager, &DeviceManager::deviceSelectionChanged);
        manager->checkDeviceStatus();
        QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->deviceSerial(), QString("serial-b"));
        QCOMPARE(selectionSpy.size(), 0);

        // 目标消失后回退到其余在线设备；离线设备只展示、不可选择。
        setting("adb.devices",
                "List of devices attached\n"
                "serial-a\tdevice product:alpha model:Phone_A device:alpha transport_id:1\n"
                "serial-b\toffline\n");
        manager->checkDeviceStatus();
        QTRY_VERIFY(!manager->m_probe->active());
        QCOMPARE(manager->deviceSerial(), QString("serial-a"));
        QCOMPARE(selectionSpy.size(), 1);
        QString error;
        QVERIFY(!manager->selectDevice("serial-b", &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(manager->deviceSerial(), QString("serial-a"));
    }
    void timeoutAndFailedStartPublishUnknownThenRecover() {
        setting("ro.boot.slot_suffix.delay", 5000); manager->m_information->stepTimer->setInterval(300);
        select(); QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot(QStringLiteral("未知"), QStringLiteral("未知"), QStringLiteral("未知")));
        QTRY_VERIFY(!manager->m_information->active());
        manager->m_information->stepTimer->setInterval(5000);
        setting("ro.boot.slot_suffix.delay", 0); manager->updateDeviceInfo();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QTRY_VERIFY(!manager->m_information->active());
        unavailable = true; manager->updateDeviceInfo();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot(QStringLiteral("未知"), QStringLiteral("未知"), QStringLiteral("未知")));
        QTRY_VERIFY(!manager->m_information->active());
        unavailable = false; manager->updateDeviceInfo(); QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
    }
    void fastbootWatchdogAllowsLateResponse() {
        qputenv("ORANGE_DEVICE_INFO_TIMEOUT_MS", "150");
        const auto clearTimeout = qScopeGuard([] { qunsetenv("ORANGE_DEVICE_INFO_TIMEOUT_MS"); });
        setting("product.delay", 750);
        select(DeviceManager::Fastboot);
        QTRY_VERIFY(manager->m_information->waitingForFastbootResponse);
        QVERIFY(!manager->m_information->released());
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QVERIFY(!manager->m_information->waitingForFastbootResponse);
        QCOMPARE(queryCount("product"), 1);
    }
    void openCmdPopulatesFastbootInfoAfterModeSwitch_data() {
        QTest::addColumn<bool>("runCommand");
        QTest::newRow("idle-prompt") << false;
        QTest::newRow("after-fastboot-command") << true;
    }
    void openCmdPopulatesFastbootInfoAfterModeSwitch() {
        QFETCH(bool, runCommand);
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Full);
        QTRY_VERIFY(manager->deviceSnapshot().ready && manager->currentMode() == DeviceManager::ADB);
        QObject owner;
        QVERIFY(manager->beginConsoleSession(&owner));
        QProcess command;
        if (runCommand) {
            setting("version.delay", 1800);
            command.setWorkingDirectory(fixturePath);
            command.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "getvar", "version"});
            QTRY_VERIFY(manager->m_console->externalPaused());
        }
        setting("mode", "fastboot");
        setting("product.value", "product: fuxi");
        if (runCommand) {
            manager->checkDeviceStatus();
            QVERIFY(manager->paused());
            QCOMPARE(queryCount("product"), 0);
            QTRY_COMPARE(command.state(), QProcess::NotRunning);
            QCOMPARE(command.exitCode(), 0);
        }
        QTRY_COMPARE(manager->deviceSnapshot().mode, DeviceManager::Fastboot);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("fuxi"));
        QCOMPARE(queryCount("product"), 1);
        QVERIFY(manager->consoleSessionActive());
    }
    void cmdAwaitsNonProductQueryAndSuppressesNewBatches() {
        setting("current-slot.delay", 550);
        select(DeviceManager::Fastboot);
        QTRY_COMPARE(queryCount("current-slot"), 1);
        QObject owner;
        QVERIFY(manager->beginConsoleSession(&owner));
        bool ready = false;
        manager->whenConsoleInformationReady(&owner, [&](bool ok) { ready = ok; });
        QVERIFY(!ready);
        QTRY_VERIFY(ready);
        manager->updateDeviceInfo();
        QCOMPARE(queryCount("current-slot"), 1);
        QVERIFY(manager->m_information->released());
        manager->endConsoleSession(&owner);
        manager->updateDeviceInfo();
        QTRY_COMPARE(queryCount("current-slot"), 2);
    }
    void consoleOpenDoesNotPauseDetectionOrBlockResume() {
        manager->setDetectedDevice(DeviceManager::Fastboot, "first");
        QObject owner;
        QVERIFY(manager->beginConsoleSession(&owner));
        QVERIFY(manager->consoleSessionActive());
        QVERIFY(!manager->paused());
        QVERIFY(!manager->beginConsoleSession(&owner));
        manager->resumeMonitoring();
        QVERIFY(!manager->paused());
        manager->endConsoleSession(&owner);
        QVERIFY(!manager->consoleSessionActive());
        QVERIFY(!manager->paused());
        manager->endConsoleSession(&owner);
        QVERIFY(!manager->consoleSessionActive());
        QVERIFY(!manager->paused());
    }
    void consoleSessionEndsWhenOwnerDestroyed() {
        manager->setDetectedDevice(DeviceManager::Fastboot, "first");
        QObject *owner = new QObject;
        QVERIFY(manager->beginConsoleSession(owner));
        QVERIFY(manager->consoleSessionActive());
        delete owner;
        QTRY_VERIFY(!manager->consoleSessionActive());
        QVERIFY(!manager->paused());
    }
    void consoleOwnerDestroyedWhileExternalToolRuns_data() {
        QTest::addColumn<bool>("releaseLeaseFirst");
        QTest::newRow("lease-before-manual") << true;
        QTest::newRow("manual-before-lease") << false;
    }
    void consoleOwnerDestroyedWhileExternalToolRuns() {
        QFETCH(bool, releaseLeaseFirst);
        setting("mode", "fastboot");
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Full);
        QTRY_COMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QTRY_VERIFY(!manager->m_probe->active() && !manager->m_information->active());

        auto consoleOwner = std::make_unique<QObject>();
        QVERIFY(manager->beginConsoleSession(consoleOwner.get()));
        setting("fastboot.devices.delay", 3000);
        QProcess external;
        external.setWorkingDirectory(fixturePath);
        external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"),
                                   "devices", "owner-destroyed"});
        QVERIFY(external.waitForStarted(3000));
        QTRY_VERIFY(manager->externalFastbootRunning());
        manager->onConsoleToolWatch();
        QVERIFY(manager->paused());
        consoleOwner.reset();
        QVERIFY(!manager->consoleSessionActive());
        QVERIFY(manager->m_console->watchTimer->isActive());

        QObject operationOwner;
        QVERIFY(DeviceOperationLease::acquire(&operationOwner));
        const auto releaseOperation = qScopeGuard([&] { DeviceOperationLease::release(&operationOwner); });
        manager->setManualPause(true);
        QTRY_VERIFY_WITH_TIMEOUT(!manager->externalFastbootRunning(), 5000);
        QVERIFY(external.waitForFinished(1000) || external.state() == QProcess::NotRunning);
        QTRY_VERIFY(!manager->m_console->externalPaused());
        QVERIFY(!manager->m_console->watchTimer->isActive());
        QVERIFY(manager->paused());
        QVERIFY(manager->manuallyPaused());
        const int probes = commandCount("fastboot", "devices");
        if (releaseLeaseFirst) {
            DeviceOperationLease::release(&operationOwner);
            manager->resumeMonitoring();
        } else {
            manager->setManualPause(false);
        }
        QVERIFY(manager->paused());
        QTest::qWait(1100);
        QCOMPARE(commandCount("fastboot", "devices"), probes);
        setting("fastboot.devices.delay", 0);
        if (releaseLeaseFirst) manager->setManualPause(false);
        else {
            DeviceOperationLease::release(&operationOwner);
            manager->resumeMonitoring();
        }
        QVERIFY(!manager->paused());
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("fastboot", "devices") > probes, 3000);
    }
    void repeatedPauseKeepsNewDrainAndWaitersIndependent() {
        setting("ro.product.model.delay", 600);
        select();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        QSignalSpy snapshots(manager, &DeviceManager::deviceSnapshotUpdated);
        manager->pauseMonitoring();
        manager->resumeMonitoring();
        manager->pauseMonitoring();
        QVERIFY(manager->draining());
        int first = 0, second = 0, cancelled = 0;
        auto cancelledOwner = std::make_unique<QObject>();
        manager->whenChannelsReady(cancelledOwner.get(), [&](bool) { ++cancelled; });
        manager->whenChannelsReady(this, [&](bool ready) { QVERIFY(ready); ++first; });
        manager->whenChannelsReady(this, [&](bool ready) { QVERIFY(ready); ++second; });
        cancelledOwner.reset();
        QTRY_COMPARE(first, 1);
        QTRY_COMPARE(second, 1);
        QVERIFY(manager->paused());
        QVERIFY(!manager->draining());
        QVERIFY(!manager->m_information->active());
        QCOMPARE(cancelled, 0);
        QCOMPARE(snapshots.count(), 0);
        QCOMPARE(commandCount("adb", "shell"), 1);
        QTest::qWait(100);
        QCOMPARE(first, 1);
        QCOMPARE(second, 1);
        manager->resumeMonitoring();
        setting("ro.product.model.delay", 0);
        manager->updateDeviceInfo();
        QTRY_VERIFY(manager->deviceSnapshot().ready);
        QCOMPARE(commandCount("adb", "shell"), 2);
    }
    void pauseInvalidatesPendingInformationContinuation() {
        setting("ro.product.model.delay", 5000);
        select();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        QSignalSpy snapshots(manager, &DeviceManager::deviceSnapshotUpdated);
        QVERIFY(QMetaObject::invokeMethod(manager->m_information->stepTimer, "timeout", Qt::DirectConnection));
        QCOMPARE(manager->m_information->state, DeviceInformationQuery::State::WaitingForPrevious);
        manager->pauseMonitoring();
        manager->resumeMonitoring();
        QTRY_VERIFY(!manager->draining());
        // The timeout continuation must not publish the old partial query when
        // polling resumes. The new query is still blocked inside getprop.
        QCOMPARE(snapshots.count(), 0);
        QTRY_COMPARE(commandCount("adb", "shell"), 2);
        QCOMPARE(snapshots.count(), 0);
        manager->pauseMonitoring();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->draining(), 4000);
    }
    void externalFastbootWithoutConsoleDefersNewQueries() {
        setting("mode", "fastboot");
        select(DeviceManager::Fastboot);
        QTRY_VERIFY(!manager->m_information->active());
        setting("fastboot.devices.delay", 5000);
        QProcess external;
        external.setWorkingDirectory(fixturePath);
        external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "devices"});
        QVERIFY(external.waitForStarted(3000));
        QTRY_VERIFY(manager->externalFastbootRunning());
        QVERIFY(!manager->consoleSessionActive());
        const int initialQueries = commandCount("fastboot", "getvar");
        manager->updateDeviceInfo();
        manager->checkDeviceStatus();
        QTRY_VERIFY(!manager->m_information->active());
        QTRY_VERIFY(!manager->m_probe->active());
        bool finished = false;
        manager->probeTargetPresence(DeviceManager::Fastboot, "first", this,
            [&finished](DeviceManager::TargetPresence presence, const QString &) {
                finished = true;
                QCOMPARE(presence, DeviceManager::TargetPresence::Unknown);
            });
        QVERIFY(finished);
        QCOMPARE(commandCount("fastboot", "getvar"), initialQueries);
        // The fixture sleeps for 5 seconds before reporting the external command's result.
        QVERIFY(external.waitForFinished(8000));
        manager->updateDeviceInfo();
        QTRY_VERIFY(commandCount("fastboot", "getvar") > initialQueries);
        QTRY_VERIFY(!manager->m_information->active());
    }
    void externalFastbootStartingDuringAdbDefersEnumeration() {
#ifndef Q_OS_WIN
        QSKIP("External Fastboot detection is Windows-specific.");
#else
        setting("mode", "none");
        const QString releaseAdb = fixturePath + "/release-adb";
        const QString releaseExternal = fixturePath + "/release-external-fastboot";
        setting("adb.devices.wait-for", "release-adb");
        setting("fastboot.devices.external-during-adb.wait-for", "release-external-fastboot");
        // This test controls the CLI fallback's first probe and stops its periodic trigger.
        qputenv("ADB_SERVER_SOCKET", "tcp:0");
        auto monitoring = manager->acquireMonitoring(DeviceManager::MonitoringMode::Connection);
        auto *probe = manager->m_probe;
        probe->pollTimer->stop();
        QTRY_COMPARE(commandCount("adb", "devices"), 1);
        QCOMPARE(probe->phase, DeviceProbe::Phase::Adb);

        QProcess external;
        const auto releaseHelpers = qScopeGuard([&] {
            save(releaseAdb, {});
            save(releaseExternal, {});
        });
        external.setWorkingDirectory(fixturePath);
        external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "devices", "external-during-adb"});
        QTRY_COMPARE(commandCount("fastboot", "devices"), 1);
        QVERIFY(manager->externalFastbootRunning());
        QVERIFY(!manager->consoleSessionActive());
        const int snapshots = manager->m_console->processSnapshots;
        QVERIFY(save(releaseAdb, {}));
        QTRY_VERIFY(!probe->active());
        QCOMPARE(manager->m_console->processSnapshots, snapshots + 1);
        QCOMPARE(commandCount("fastboot", "devices"), 1);
        QCOMPARE(probe->fastbootProcess->state(), QProcess::NotRunning);

        QVERIFY(save(releaseExternal, {}));
        QTRY_COMPARE(external.state(), QProcess::NotRunning);
        QCOMPARE(external.exitCode(), 0);
        manager->checkDeviceStatus();
        QTRY_COMPARE(commandCount("fastboot", "devices"), 2);
        QTRY_VERIFY(!probe->active());
#endif
    }
    void consoleFastbootActivityPausesAndResumesDetection() {
        setting("mode", "fastboot");
        manager->ensureMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseFullModeMonitoring(); });
        QTRY_COMPARE_WITH_TIMEOUT(manager->currentMode(), DeviceManager::Fastboot, 5000);
        QTRY_VERIFY(!manager->paused());
        QTRY_VERIFY(!manager->m_probe->active());
        QTRY_VERIFY(!manager->m_information->active());

        QObject owner;
        QVERIFY(manager->beginConsoleSession(&owner));
        QVERIFY(!manager->paused());
        // 仅打开 CMD 时检测继续。
        const int idleCommands = commandCount("fastboot", "devices");
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("fastboot", "devices") > idleCommands, 4000);
        QVERIFY(!manager->paused());

        // 通过 cmd.exe 包装启动“外部”fastboot：父进程不是本应用，watcher 应暂停检测。
        setting("fastboot.devices.delay", 1500);
        QProcess external;
        external.setWorkingDirectory(fixturePath);
        external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"),
                                   "devices", "external"});
        QVERIFY(external.waitForStarted(3000));
        QTRY_VERIFY_WITH_TIMEOUT(manager->paused(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(audit().filter(QStringLiteral("\"external\"")).size() == 1, 3000);
        // A process already launching when the watcher pauses monitoring may
        // not have written its audit row yet. Start the stable interval after
        // those owned probes have drained and the external helper is running.
        QTRY_VERIFY_WITH_TIMEOUT(!manager->draining(), 3000);
        const int commandsDuring = commandCount("fastboot", "devices");
        QTest::qWait(900);
        QCOMPARE(commandCount("fastboot", "devices"), commandsDuring);

        QVERIFY(external.waitForFinished(5000));
        setting("fastboot.devices.delay", 0);
        QTRY_VERIFY_WITH_TIMEOUT(!manager->paused(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("fastboot", "devices") > commandsDuring, 5000);
        manager->endConsoleSession(&owner);
    }
    void manualPauseStopsPollingAndKeepsSnapshot() {
        DeviceCheckWindow window;
        window.show();
        QTRY_COMPARE_WITH_TIMEOUT(compact(manager->deviceSnapshot()), snapshot(), 6000);
        QTRY_COMPARE_WITH_TIMEOUT(window.codenameValueLabel->text(), QStringLiteral("ALPHA"), 3000);
        QTRY_VERIFY(!manager->m_information->active());
        QVERIFY(!window.detectionPauseButton->isHidden());

        window.detectionPauseButton->click();
        QVERIFY(manager->manuallyPaused());
        QVERIFY(manager->paused());
        QCOMPARE(window.detectionPauseButton->text(), QStringLiteral("恢复检测"));
        QCOMPARE(window.modePillLabel->text(), QStringLiteral("检测已暂停"));
        QCOMPARE(window.deviceLinkLabel->text(), QStringLiteral("USB · 检测已暂停"));
        QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));
        QCOMPARE(window.slotValueLabel->text(), QStringLiteral("A"));
        QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));
        QCOMPARE(window.flashNoteLabel->text(),
                 QStringLiteral("检测已暂停，仍可执行设备操作"));
        QCOMPARE(window.footLabel->text(),
                 QStringLiteral("检测已暂停 · 点“恢复检测”继续刷新"));

        QTRY_VERIFY(manager->channelsReleased());
        const int adbDevices = commandCount("adb", "devices");
        const int infoQueries = queryCount("__ORANGE_INFO_PROPS__");
        QTest::qWait(2500);
        QCOMPARE(commandCount("adb", "devices"), adbDevices);
        QCOMPARE(queryCount("__ORANGE_INFO_PROPS__"), infoQueries);
        QCOMPARE(compact(manager->deviceSnapshot()), snapshot());
        QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));

        window.detectionPauseButton->click();
        QVERIFY(!manager->manuallyPaused());
        QVERIFY(!manager->paused());
        QCOMPARE(window.detectionPauseButton->text(), QStringLiteral("暂停检测"));
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("adb", "devices") > adbDevices, 4000);
    }
    void manualPauseSurvivesLeaseAndConsole() {
        manager->ensureAdbOnlyMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseAdbOnlyMonitoring(); });
        QTRY_COMPARE_WITH_TIMEOUT(manager->currentMode(), DeviceManager::ADB, 5000);

        manager->setManualPause(true);
        QVERIFY(manager->manuallyPaused());
        QVERIFY(manager->paused());
        QObject owner;
        QString error;
        QVERIFY2(DeviceOperationLease::acquire(&owner, &error), qPrintable(error));
        manager->resumeMonitoring();
        QVERIFY(manager->paused());
        DeviceOperationLease::release(&owner);
        manager->resumeMonitoring();
        QVERIFY2(manager->paused(), "lease release must not clear manual pause");
        QVERIFY(manager->manuallyPaused());

        QVERIFY(manager->beginConsoleSession(&owner));
        manager->endConsoleSession(&owner);
        QVERIFY2(manager->paused(), "console end must not clear manual pause");
        QVERIFY(manager->manuallyPaused());

        const int pausedCommands = commandCount("adb", "devices");
        QTest::qWait(1200);
        QCOMPARE(commandCount("adb", "devices"), pausedCommands);

        manager->setManualPause(false);
        QVERIFY(!manager->manuallyPaused());
        QVERIFY(!manager->paused());
        QTRY_VERIFY_WITH_TIMEOUT(commandCount("adb", "devices") > pausedCommands, 4000);
    }
    void staleProbeDoesNotOverwriteAfterModeChange() {
        setting("adb.devices", "List of devices attached\n");
        setting("adb.devices.delay", 900);
        manager->ensureMonitoring();
        const auto monitoring = qScopeGuard([this] { manager->releaseFullModeMonitoring(); });
        QTRY_COMPARE_WITH_TIMEOUT(commandCount("adb", "devices"), 1, 3000);
        manager->m_probe->pollTimer->stop();
        manager->setDetectedDevice(DeviceManager::Fastboot, "other");
        QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QTest::qWait(1400);
        QCOMPARE(manager->currentMode(), DeviceManager::Fastboot);
        QCOMPARE(manager->deviceSerial(), QString("other"));
        QVERIFY(!manager->m_probe->active());
    }
    void unknownDetailsFallbackOnlyFillsEmptySnapshot() {
        manager->setDetectedDevice(DeviceManager::Fastboot, "first");
        manager->m_snapshot.ready = false;
        manager->m_information->state = DeviceInformationQuery::State::Idle;
        manager->publishUnknownDetailsFallback();
        QCOMPARE(basicText(manager->deviceSnapshot()),
                 QStringLiteral("设备代号：未知\n活动分区：未知\n解锁状态：未知"));
        manager->m_snapshot.ready = true;
        manager->m_snapshot.codename = QStringLiteral("sentinel");
        manager->publishUnknownDetailsFallback();
        QCOMPARE(manager->deviceSnapshot().codename, QStringLiteral("sentinel"));
    }
    void canceledGenerationCannotPublishForReplacement() {
        setting("ro.product.device.delay", 1200); select();
        QTRY_COMPARE(manager->m_information->process->state(), QProcess::Running);
        manager->setDetectedDevice(DeviceManager::None, QString());
        QTest::qWait(1400); QVERIFY(compact(manager->deviceSnapshot()).isEmpty());
        setting("ro.product.device.delay", 0); select(DeviceManager::ADB, "second");
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        QTRY_VERIFY(!manager->m_information->active());
        setting("ro.boot.slot_suffix.delay", 1200); manager->updateDeviceInfo();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        select(DeviceManager::Fastboot, "third"); QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        QTest::qWait(1400); QCOMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
    }
    void pauseStopAndResumeDiscardIncompleteSnapshots() {
        setting("ro.boot.verifiedbootstate.delay", 1200); select(); QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        QSignalSpy spy(manager, &DeviceManager::deviceSnapshotUpdated);
        manager->pauseMonitoring(); QTest::qWait(1400); QCOMPARE(spy.count(), 0);
        manager->resumeMonitoring(); setting("ro.boot.verifiedbootstate.delay", 0); manager->updateDeviceInfo();
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot());
        QTRY_VERIFY(!manager->m_information->active());
        setting("ro.product.device.delay", 1200); manager->updateDeviceInfo();
        manager->stopMonitoring(); QTest::qWait(1400); QCOMPARE(compact(manager->deviceSnapshot()), snapshot());
    }
    void slowModelAndVersionIgnoreRepeatedRefresh_data() {
        QTest::addColumn<QString>("slowProperty");
        QTest::newRow("model") << "ro.product.model";
        QTest::newRow("version") << "ro.build.version.release";
    }
    void slowModelAndVersionIgnoreRepeatedRefresh() {
        QFETCH(QString, slowProperty); setting(slowProperty + ".delay", 1300);
        DeviceInfoWindow window;
        QTRY_VERIFY(manager->m_information->active());
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        const auto generation = manager->m_information->generation;
        for (int i = 0; i < 3; ++i) {
            window.onDeviceInfoUpdated(manager->deviceSnapshot());
            manager->updateDeviceInfo();
        }
        QCOMPARE(manager->m_information->generation, generation);
        QTRY_COMPARE_WITH_TIMEOUT(window.versionLabel->text(), QStringLiteral("系统版本: Android 16"), 5000);
        QCOMPARE(window.modelLabel->text(), QStringLiteral("手机型号: Model A"));
        QCOMPARE(window.codenameLabel->text(), QStringLiteral("手机代号: ALPHA"));
        QCOMPARE(window.slotLabel->text(), QStringLiteral("活动分区: A"));
        QCOMPARE(window.unlockLabel->text(), QStringLiteral("解锁状态: 已解锁"));
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(commandCount("adb", "shell"), 1);
        QCOMPARE(queryCount("__ORANGE_INFO_PROPS__"), 1);
    }
    void projectionReplacementAndDisconnectRejectStaleResults() {
        setting("ro.build.version.release.delay", 1300);
        DeviceInfoWindow window; QTRY_VERIFY(manager->m_information->active());
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        freezePolling(); setting("ro.build.version.release.delay", 0);
        select(DeviceManager::ADB, "second");
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 17"));
        QCOMPARE(window.modelLabel->text(), QStringLiteral("手机型号: Model B"));
        QCOMPARE(window.codenameLabel->text(), QStringLiteral("手机代号: BETA"));
        QTest::qWait(1500); QCOMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 17"));
        manager->setDetectedDevice(DeviceManager::None, QString());
        QVERIFY(!manager->m_information->active());
        QTest::qWait(300); QVERIFY(window.modelLabel->text().contains(QStringLiteral("未检测")));
    }
    void projectionFailedStartTimeoutAndRetry() {
        DeviceInfoWindow window;
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 16"));
        freezePolling(); unavailable = true; manager->updateDeviceInfo();
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 未知"));
        QVERIFY(manager->deviceSnapshot().androidVersion.isEmpty());
        unavailable = false; manager->updateDeviceInfo();
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 16"));
        manager->m_information->stepTimer->setInterval(300); setting("ro.product.model.delay", 5000);
        manager->updateDeviceInfo();
        QTRY_COMPARE(window.modelLabel->text(), QStringLiteral("手机型号: 未知"));
        setting("ro.product.model.delay", 0); manager->updateDeviceInfo();
        QTRY_COMPARE(window.modelLabel->text(), QStringLiteral("手机型号: Model A"));
        setting("getprop.code", 1); manager->updateDeviceInfo();
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 未知"));
    }
    void projectionVersionTimeoutAndMultilineAreUnknown() {
        DeviceInfoWindow window;
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 16"));
        freezePolling(); manager->m_information->stepTimer->setInterval(300);
        setting("ro.build.version.release.delay", 5000); manager->updateDeviceInfo();
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 未知"));
        setting("ro.build.version.release.delay", 0); setting("ro.build.version.release.value", "16\nerror");
        manager->updateDeviceInfo(); QTRY_VERIFY(!manager->m_information->active());
        QVERIFY(manager->deviceSnapshot().androidVersion.isEmpty());
        QCOMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 未知"));
        setting("ro.build.version.release.value", "16"); manager->updateDeviceInfo();
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 16"));
    }
    void projectionUsesSharedQueryDuringLease() {
        setting("ro.product.model.delay", 1300);
        DeviceInfoWindow window; QTRY_VERIFY(manager->m_information->active());
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        freezePolling();
        QObject owner; QVERIFY(DeviceOperationLease::acquire(&owner));
        manager->pauseMonitoring();
        QTRY_VERIFY(!manager->draining());
        QVERIFY(!manager->m_information->active());
        const int queries = commandCount("adb", "shell");
        window.onDeviceInfoUpdated(manager->deviceSnapshot());
        QTest::qWait(200);
        QCOMPARE(commandCount("adb", "shell"), queries);
        setting("ro.product.model.delay", 0); DeviceOperationLease::release(&owner);
        manager->resumeMonitoring(); manager->updateDeviceInfo();
        QTRY_COMPARE(window.versionLabel->text(), QStringLiteral("系统版本: Android 16"));
    }
    void detectionPanelLayout_data() {
        QTest::addColumn<int>("menuHeight");
        QTest::addColumn<int>("mode");
        for (int height : {360, 400, 480}) {
            for (int mode : {int(DeviceManager::None), int(DeviceManager::ADB), int(DeviceManager::Fastboot)}) {
                const QByteArray name = QByteArray::number(height) + '-' + QByteArray::number(mode);
                QTest::newRow(name.constData()) << height << mode;
            }
        }
    }
    void detectionPanelLayout() {
        QFETCH(int, menuHeight);
        QFETCH(int, mode);
        // Offscreen Qt does not discover Windows fonts; use an installed CJK font for layout checks.
        if (QGuiApplication::platformName() == "offscreen") {
            QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
            QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyhbd.ttc");
        }
        manager->pauseMonitoring();
        manager->m_currentMode = DeviceManager::DeviceMode(mode);
        DeviceCheckWindow window;
        window.setPosition(500, 100, menuHeight);
        window.onDeviceInfoUpdated(details());
        window.show();
        QCoreApplication::processEvents();

        const int height = 406;
        QCOMPARE(window.size(), QSize(UIHelper::DrawerWidth, height));
        const QRect menuRect(500, 100, UIHelper::MainMenuWidth, menuHeight);
        QCOMPARE(window.pos(), QPoint(menuRect.left() - UIHelper::DrawerWidth - 12,
                                      menuRect.center().y() - height / 2));
        QCOMPARE(window.property("surfaceRadius").toInt(), 28);
        QCOMPARE(window.property("surfaceOpacity").toDouble(), .72);
        const QMargins margins = window.mainLayout->contentsMargins();
        QCOMPARE(margins.left(), 14); QCOMPARE(margins.top(), 7);
        QCOMPARE(margins.right(), 14); QCOMPARE(margins.bottom(), 10);

        const bool connected = mode != DeviceManager::None;
        QCOMPARE(window.deviceCard->geometry(), QRect(14, 7, 268, 138));
        QCOMPARE(window.connectedState->isVisible(), connected);
        QCOMPARE(window.emptyState->isVisible(), !connected);
        QCOMPARE(window.detailsButton->isVisible(), connected);
        QCOMPARE(window.detectionPauseButton->isVisible(), connected);
        QCOMPARE(window.detectionPauseButton->text(), QStringLiteral("暂停检测"));
        QVERIFY(window.detectionPauseButton->isEnabled());
        QCOMPARE(window.modePillLabel->height(), 20);
        QCOMPARE(window.modePillLabel->font().pixelSize(), 10);
        QCOMPARE(window.modePillLabel->text(), !connected ? QStringLiteral("未连接")
            : mode == int(DeviceManager::Fastboot) ? QStringLiteral("Fastboot 模式")
            : QStringLiteral("ADB 模式"));
        QCOMPARE(window.deviceNameLabel->font().pixelSize(), 14);
        if (connected) {
            QCOMPARE(window.deviceNameLabel->text(), QStringLiteral("ALPHA"));
            QCOMPARE(window.deviceSerialLabel->text(), QStringLiteral("—"));
            QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));
            QCOMPARE(window.slotValueLabel->text(), QStringLiteral("A"));
            QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));
            QCOMPARE(window.deviceLinkLabel->text(),
                     mode == int(DeviceManager::Fastboot) ? QStringLiteral("Fastboot · USB")
                                                         : QStringLiteral("USB · 在线"));
        } else {
            QCOMPARE(window.deviceNameLabel->text(), QStringLiteral("未检测到设备"));
            QCOMPARE(window.deviceLinkLabel->text(), QStringLiteral("等待接入"));
            QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("—"));
        }

        auto *rebootSection = window.findChild<QWidget *>(QStringLiteral("deviceRebootSection"));
        auto *flashSection = window.findChild<QWidget *>(QStringLiteral("deviceFlashSection"));
        QVERIFY(rebootSection);
        QVERIFY(flashSection);
        QCOMPARE(rebootSection->geometry(), QRect(14, 155, 268, 74));
        QCOMPARE(flashSection->geometry(), QRect(14, 239, 268, 62));
        QCOMPARE(window.slotStack->geometry(), QRect(14, 318, 268, 56));
        QCOMPARE(window.footLabel->parentWidget()->geometry(), QRect(14, 381, 268, 15));

        QVector<QPushButton *> buttons{window.executeButton, window.cmdButton,
                                       window.bootButton, window.initBootButton};
        const QStringList texts{"执行重启", "打开 CMD", "刷入 Boot", "刷入 Init_Boot"};
        for (int i = 0; i < buttons.size(); ++i) {
            QCOMPARE(buttons[i]->text(), texts[i]);
            QVERIFY(window.rect().contains(QRect(buttons[i]->mapTo(&window, QPoint()),
                                                buttons[i]->size())));
        }
        QCOMPARE(window.executeButton->size(), QSize(82, 40));
        QCOMPARE(window.rebootSelectButton->geometry().size(), QSize(178, 40));
        QCOMPARE(window.cmdButton->height(), 28);
        QCOMPARE(window.cmdButton->font().pixelSize(), 11);
        QCOMPARE(window.executeButton->font().pixelSize(), 12);
        QCOMPARE(window.bootButton->font().pixelSize(), 12);
        QCOMPARE(window.initBootButton->font().pixelSize(), 12);
        QCOMPARE(window.bootButton->mapTo(&window, QPoint()).y(),
                 window.initBootButton->mapTo(&window, QPoint()).y());
        QCOMPARE(window.rebootSelectButton->mapTo(&window, QPoint()).y(),
                 window.executeButton->mapTo(&window, QPoint()).y());
        QCOMPARE(window.bootButton->height(), 40);

        QCOMPARE(window.executeButton->isEnabled(), connected);
        QCOMPARE(window.rebootSelectButton->isEnabled(), connected);
        QCOMPARE(window.bootButton->isEnabled(), connected);
        QCOMPARE(window.initBootButton->isEnabled(), connected);
        QVERIFY(window.cmdButton->isEnabled());
        QCOMPARE(window.flashNoteLabel->text(), !connected ? QStringLiteral("等待设备接入")
            : mode == int(DeviceManager::Fastboot) ? QStringLiteral("刷写后自动重启")
            : QStringLiteral("选择镜像后刷入"));
        QCOMPARE(window.footLabel->text(), !connected
            ? QStringLiteral("持续检测中 · 设备接入后自动刷新")
            : mode == int(DeviceManager::Fastboot)
                ? QStringLiteral("可刷写 Boot / Init_Boot，或重启到系统")
                : QStringLiteral("双击设备卡片可查看完整设备信息"));
        QCOMPARE(window.slotStack->currentWidget()->objectName(),
                 mode == int(DeviceManager::Fastboot) ? QStringLiteral("deviceSafetyNote")
                                                      : QStringLiteral("deviceDropZone"));
        QVERIFY(!window.isDetailsOpen());

        window.operationInProgress = true;
        window.updateUIForMode(DeviceManager::DeviceMode(mode));
        for (auto button : buttons) QVERIFY(!button->isEnabled());
        if (connected) {
            QCOMPARE(window.modePillLabel->text(), QStringLiteral("执行中"));
            QCOMPARE(window.slotStack->currentWidget()->objectName(),
                     QStringLiteral("deviceOperationProgress"));
            QCOMPARE(window.footLabel->text(), QStringLiteral("完成后将自动恢复设备检测"));
        }
        window.operationInProgress = false;
        window.updateUIForMode(DeviceManager::DeviceMode(mode));
    }
    void detectionCardContainsOnlyRequestedFields() {
        DeviceCheckWindow window;
        window.show();
        QTRY_COMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));
        QCOMPARE(window.slotValueLabel->text(), QStringLiteral("A"));
        QCOMPARE(window.unlockValueLabel->text(), QStringLiteral("已解锁"));
        QVERIFY(!window.deviceCard->findChild<QLabel *>(QStringLiteral("deviceAndroidVersion")));
        QCOMPARE(queryCount("ro.product.model"), 0);
        QCOMPARE(queryCount("ro.build.version.release"), 0);
        QVERIFY(!window.detailsSheet);
    }
    void extendedTimeoutDoesNotReuseRunningProcess_data() {
        QTest::addColumn<QString>("command");
        for (const QString &command : QStringList{"getprop", "uname", "getenforce", "proc.version", "proc.cpuinfo"})
            QTest::newRow(qPrintable(command)) << command;
    }
    void extendedTimeoutDoesNotReuseRunningProcess() {
        QFETCH(QString, command);
        setting(command + ".delay", 10000);
        select();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), command.toUtf8());
        QVERIFY(QMetaObject::invokeMethod(manager->m_information->stepTimer, "timeout", Qt::DirectConnection));
        QTRY_VERIFY_WITH_TIMEOUT(!manager->m_information->active(), 12000);
        const QString info = extendedText(manager->deviceSnapshot());
        const bool propsReady = command != "getprop";
        const bool kernelReady = propsReady && command != "uname";
        const bool buildDateReady = command == "proc.cpuinfo";
        const bool selinuxReady = command == "proc.version" || buildDateReady;
        QVERIFY(info.contains(QStringLiteral("设备代号：") +
            (propsReady ? QStringLiteral("ALPHA") : QStringLiteral("未知")) + '\n'));
        QVERIFY(info.contains(QStringLiteral("内核版本：") +
            (kernelReady ? QStringLiteral("6.1.0-orange") : QStringLiteral("未知")) + '\n'));
        QVERIFY(info.contains(QStringLiteral("SELinux：") +
            (selinuxReady ? QStringLiteral("宽容模式") : QStringLiteral("未知"))));
        QVERIFY(info.contains(QStringLiteral("构建日期：") +
            (buildDateReady ? QStringLiteral("#1 SMP Tue Oct 6 10:00:00 CST 2026") : QStringLiteral("未知")) + '\n'));
        QCOMPARE(manager->deviceSnapshot().cpu, propsReady ? QStringLiteral("kalama") : QString());
        QTest::qWait(200);
        QCOMPARE(extendedText(manager->deviceSnapshot()), info);
        QTRY_COMPARE(manager->m_information->process->state(), QProcess::NotRunning);
        QCOMPARE(commandCount("adb", "shell"), 1);
    }
    void failedExtendedPropertiesDoNotReusePreviousSnapshot_data() {
        QTest::addColumn<bool>("replacement");
        QTest::addColumn<bool>("timeout");
        QTest::newRow("failed-refresh") << false << false;
        QTest::newRow("failed-replacement") << true << false;
        QTest::newRow("timeout-refresh") << false << true;
        QTest::newRow("timeout-replacement") << true << true;
    }
    void failedExtendedPropertiesDoNotReusePreviousSnapshot() {
        QFETCH(bool, replacement);
        QFETCH(bool, timeout);
        select();
        QTRY_VERIFY(!manager->m_information->active());
        QVERIFY(extendedText(manager->deviceSnapshot()).contains(QStringLiteral("版本信息：OrangeOS-16")));
        if (timeout) {
            setting("getprop.delay", 10000);
        } else {
            setting("getprop.code", 1);
        }
        select(DeviceManager::ADB, replacement ? "second" : "first");
        if (timeout) {
            QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
            QTRY_COMPARE(manager->m_information->process->state(), QProcess::Running);
            QTRY_COMPARE(queryCount("__ORANGE_INFO_PROPS__"), 2);
            QVERIFY(QMetaObject::invokeMethod(manager->m_information->stepTimer, "timeout", Qt::DirectConnection));
        }
        QTRY_VERIFY(!manager->m_information->active());
        const QString info = extendedText(manager->deviceSnapshot());
        QVERIFY(info.contains(QStringLiteral("设备代号：未知\n")));
        QVERIFY(info.contains(QStringLiteral("设备序列号：") + (replacement ? "second" : "first") + '\n'));
        QVERIFY(info.contains(QStringLiteral("设备名称：未知\n")));
        QVERIFY(info.contains(QStringLiteral("安卓版本：未知\n")));
        QVERIFY(info.contains(QStringLiteral("版本信息：未知\n")));
        QVERIFY(!info.contains("OrangeOS-16"));
        QTRY_COMPARE(manager->m_information->process->state(), QProcess::NotRunning);
    }
    void replacingTargetDuringExternalFastbootCheckQueriesOnlyReplacement() {
        manager->setDetectedDevices(DeviceManager::ADB, {"first", "second"});
        QCOMPARE(manager->deviceSerial(), QStringLiteral("first"));
        manager->updateDeviceInfo();
        QCOMPARE(manager->m_information->state, DeviceInformationQuery::State::CheckingExternalFastboot);
        QVERIFY(manager->selectDevice("second"));

        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        QCOMPARE(manager->deviceSnapshot().targetSerial, QStringLiteral("second"));
        QCOMPARE(commandCount("adb", "shell"), 1);
        const QStringList commands = audit();
        QCOMPARE(commands.size(), 1);
        const auto arguments = QJsonDocument::fromJson(commands.constFirst().toUtf8()).array();
        QCOMPARE(arguments.at(1).toString(), QStringLiteral("-s"));
        QCOMPARE(arguments.at(2).toString(), QStringLiteral("second"));
    }
    void canceledExtendedQueryCannotPublishForReplacement() {
        setting("uname.delay", 1000);
        select();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("uname"));
        QTRY_COMPARE(manager->m_information->process->state(), QProcess::Running);
        QSignalSpy spy(manager, &DeviceManager::deviceSnapshotUpdated);
        setting("uname.delay", 0);
        select(DeviceManager::ADB, "second");
        QTRY_VERIFY(!manager->m_information->active());
        const QString info = extendedText(manager->deviceSnapshot());
        QVERIFY(info.contains(QStringLiteral("设备代号：BETA\n")));
        QTest::qWait(1100);
        QCOMPARE(extendedText(manager->deviceSnapshot()), info);
        for (const auto &args : spy)
            QVERIFY(args.at(0).value<DeviceManager::DeviceSnapshot>().codename != QStringLiteral("alpha"));
    }
    void replacingDeviceWhileAdbOutputIsBeingParsed() {
        setting("getprop.delay", 1000);
        select();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getprop"));
        auto *query = manager->m_information;
        bool replaced = false;
        QObject observer;
        QSignalSpy snapshots(manager, &DeviceManager::deviceSnapshotUpdated);
        connect(query->process, &QProcess::finished, &observer, [&] {
            QCOMPARE(query->state, DeviceInformationQuery::State::ParsingAdb);
            replaced = true;
            select(DeviceManager::ADB, "second");
        });
        QTRY_VERIFY(replaced);
        QTRY_COMPARE(compact(manager->deviceSnapshot()), snapshot("beta"));
        for (const auto &arguments : snapshots) {
            const auto value = arguments.front().value<DeviceManager::DeviceSnapshot>();
            if (value.ready) QCOMPARE(value.targetSerial, QStringLiteral("second"));
        }
    }
    void snapshotObserverReceivesAtomicFieldsAndCanPause() {
        QObject observer;
        DeviceManager::DeviceSnapshot received;
        int completed = 0;
        connect(manager, &DeviceManager::deviceSnapshotUpdated, &observer,
                [this, &received, &completed](const DeviceManager::DeviceSnapshot &value) {
            if (!value.ready) return;
            received = value; ++completed;
            QVERIFY(!manager->m_information->active());
            manager->pauseMonitoring();
        });
        select();
        QTRY_VERIFY(manager->paused());
        QCOMPARE(completed, 1);
        QCOMPARE(received.targetSerial, QStringLiteral("first"));
        QCOMPARE(received.mode, DeviceManager::ADB);
        QCOMPARE(received.codename, QStringLiteral("alpha"));
        QCOMPARE(received.model, QStringLiteral("Model A"));
        QCOMPARE(received.androidVersion, QStringLiteral("16"));
        QCOMPARE(received.kernelVersion, QStringLiteral("6.1.0-orange"));
        QCOMPARE(commandCount("adb", "shell"), 1);
        QTRY_COMPARE(manager->m_information->process->state(), QProcess::NotRunning);
    }
    void snapshotObserverCanStartReplacementQuery() {
        QObject observer;
        bool replaced = false;
        connect(manager, &DeviceManager::deviceSnapshotUpdated, &observer,
                [this, &replaced](const DeviceManager::DeviceSnapshot &value) {
            if (replaced || !value.ready) return;
            replaced = true;
            select(DeviceManager::ADB, "second");
            // Reentrant invalidation must not mutate the signal argument.
            QCOMPARE(value.targetSerial, QStringLiteral("first"));
            QCOMPARE(value.model, QStringLiteral("Model A"));
        });
        select();
        QTRY_VERIFY(replaced);
        QTRY_COMPARE(manager->deviceSnapshot().codename, QStringLiteral("beta"));
        QTRY_VERIFY(!manager->m_information->active());
        QCOMPARE(manager->deviceSnapshot().targetSerial, QStringLiteral("second"));
    }
    void missingSnapshotFieldsUseEmptyValues() {
        setting("getprop.code", 1); setting("uname.code", 1);
        setting("getenforce.code", 1); setting("proc.version.code", 1); setting("proc.cpuinfo.code", 1);
        select(); QTRY_VERIFY(!manager->m_information->active());
        const auto s = manager->deviceSnapshot();
        QVERIFY(s.ready);
        QCOMPARE(s.targetSerial, QStringLiteral("first"));
        QVERIFY(s.model.isEmpty()); QVERIFY(s.codename.isEmpty());
        QVERIFY(s.androidVersion.isEmpty()); QVERIFY(s.kernelVersion.isEmpty());
        QVERIFY(s.selinux.isEmpty()); QVERIFY(s.cpu.isEmpty());
        QCOMPARE(s.slot, DeviceManager::Slot::Unknown);
        QCOMPARE(s.unlockState, DeviceManager::UnlockState::Unknown);
    }
    void queuedSnapshotCannotOverwriteReplacementTarget() {
        manager->pauseMonitoring();
        manager->setDetectedDevices(DeviceManager::ADB, {"first", "second"});
        DeviceCheckWindow window;
        auto first = details();
        first.model = QStringLiteral("旧设备：型号");
        window.onDeviceInfoUpdated(first);
        QCOMPARE(window.deviceNameLabel->text(), first.model);
        QVERIFY(QMetaObject::invokeMethod(&window, "onDeviceInfoUpdated", Qt::QueuedConnection,
                                          Q_ARG(DeviceManager::DeviceSnapshot, first)));
        QVERIFY(manager->selectDevice("second"));
        QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("获取中…"));
        auto second = details();
        second.model = QStringLiteral("新设备：型号");
        second.codename = QStringLiteral("beta");
        window.onDeviceInfoUpdated(second);
        QCoreApplication::sendPostedEvents(&window, QEvent::MetaCall);
        QCOMPARE(window.deviceNameLabel->text(), second.model);
        QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("BETA"));
        QCOMPARE(window.deviceSerialLabel->text(), QStringLiteral("second"));
        QCOMPARE(commandCount("adb", "shell"), 0);
    }
    void targetPresenceUsesSharedListingRules_data() {
        QTest::addColumn<int>("mode"); QTest::addColumn<QString>("listing");
        QTest::addColumn<int>("expected");
        const auto present = int(DeviceManager::TargetPresence::Present);
        const auto absent = int(DeviceManager::TargetPresence::Absent);
        QTest::newRow("adb-online") << int(DeviceManager::ADB) << "List of devices attached\nfirst\tdevice model:Model_A\n" << present;
        QTest::newRow("adb-unauthorized") << int(DeviceManager::ADB) << "List of devices attached\nfirst\tunauthorized\n" << absent;
        QTest::newRow("adb-offline") << int(DeviceManager::ADB) << "List of devices attached\nfirst\toffline\nother\tdevice\n" << absent;
        QTest::newRow("fastboot-online") << int(DeviceManager::Fastboot) << "first\tfastboot\nfirst\tfastboot\n" << present;
        QTest::newRow("fastboot-other") << int(DeviceManager::Fastboot) << "other\tfastboot\n" << absent;
    }
    void targetPresenceUsesSharedListingRules() {
        QFETCH(int, mode); QFETCH(QString, listing); QFETCH(int, expected);
        setting(mode == DeviceManager::ADB ? "adb.devices" : "fastboot.devices", listing);
        bool done = false;
        manager->probeTargetPresence(DeviceManager::DeviceMode(mode), "first", this,
            [&](DeviceManager::TargetPresence presence, const QString &) {
                QCOMPARE(int(presence), expected); done = true;
            });
        QTRY_VERIFY(done);
    }
    void pausedExtendedQueryCannotAdvanceAndResumesCleanly() {
        setting("getenforce.delay", 1000);
        select();
        QTRY_COMPARE(load(fixturePath + "/batch-stage.txt"), QByteArray("getenforce"));
        QTRY_COMPARE(manager->m_information->process->state(), QProcess::Running);
        QSignalSpy spy(manager, &DeviceManager::deviceSnapshotUpdated);
        manager->pauseMonitoring();
        QTest::qWait(1100);
        QCOMPARE(spy.count(), 0);
        QCOMPARE(commandCount("adb", "shell"), 1);
        QVERIFY(!manager->m_information->active());
        setting("getenforce.delay", 0);
        manager->resumeMonitoring();
        manager->updateDeviceInfo();
        QTRY_VERIFY(!manager->m_information->active());
        QVERIFY(extendedText(manager->deviceSnapshot()).contains(QStringLiteral("SELinux：宽容模式")));
    }
    void detectionPopupShowsExtendedDetailsAndTogglesClosed_data() {
        QTest::addColumn<bool>("longKernel");
        QTest::newRow("normal") << false;
        QTest::newRow("wrapped-kernel") << true;
    }
    void detectionPopupShowsExtendedDetailsAndTogglesClosed() {
        QFETCH(bool, longKernel);
        if (longKernel) setting("uname.value", "6.1.0-android14-" + QString("orange-g1234567890-").repeated(4));
        DeviceCheckWindow window;
        QVERIFY(!window.detailsSheet);
        window.showDeviceDetails();
        QVERIFY(!window.detailsSheet);
        window.show();
        QTRY_COMPARE(window.codenameValueLabel->text(), QStringLiteral("ALPHA"));
        QTRY_COMPARE(window.deviceNameLabel->text(), QStringLiteral("Model A"));
        QVERIFY(!window.detailsSheet);
        QTest::mouseDClick(window.deviceCard, Qt::LeftButton);
        QTRY_VERIFY(window.isDetailsOpen());
        auto *const sheet = window.detailsSheet;
        QVERIFY(sheet->isVisible());
        QCOMPARE(sheet->geometry(), window.rect());
        QCOMPARE(window.detailsPanel->geometry(), QRect(0, 28, 296, 378));
        QCOMPARE(window.detailsSubLabel->text(), QStringLiteral("first · ADB 模式"));
        QCOMPARE(window.detailsValueLabels.size(), 12);
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("设备序列号"))->text(),
                 QStringLiteral("first"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("设备名称"))->text(),
                 QStringLiteral("Model A"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("设备代号"))->text(),
                 QStringLiteral("ALPHA"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("安卓版本"))->text(),
                 QStringLiteral("16"));
        QTRY_COMPARE(window.detailsValueLabels.value(QStringLiteral("版本信息"))->text(),
                     QStringLiteral("OrangeOS-16"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("SELinux"))->text(),
                 QStringLiteral("宽容模式"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("解锁状态"))->text(),
                 QStringLiteral("已解锁"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("A/B 分区"))->text(),
                 QStringLiteral("A"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("CPU 代号"))->text(),
                 QStringLiteral("SM8650"));
        QCOMPARE(window.detailsValueLabels.value(QStringLiteral("操作系统"))->text(),
                 QStringLiteral("Android 16"));
        const QString kernel = window.detailsValueLabels.value(QStringLiteral("内核版本"))->text();
        QVERIFY2(longKernel ? kernel.size() > 30 : kernel == QStringLiteral("6.1.0-orange"),
                 qPrintable(kernel));
        QVERIFY(!window.detailsValueLabels.contains(QStringLiteral("设备型号")));
        QVERIFY(!window.detailsValueLabels.contains(QStringLiteral("系统版本")));
        QVERIFY(!window.detailsValueLabels.contains(QStringLiteral("CPU 厂商")));
        QVERIFY(!window.detailsValueLabels.contains(QStringLiteral("CPU 名称")));
        for (auto *value : window.detailsValueLabels)
            QVERIFY(value->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));
        QTRY_VERIFY(window.detailsScrollArea->verticalScrollBar()->maximum() > 0);
        const QStringList hints{QStringLiteral("全部信息可见 · 可选中复制"),
                                QStringLiteral("已到底部 · 可选中复制"),
                                QStringLiteral("向下滚动 · 可选中复制"),
                                QStringLiteral("继续滚动 · 可选中复制")};
        QVERIFY(hints.contains(window.detailsScrollHint->text()));
        const QString snapshotDir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (!snapshotDir.isEmpty()) {
            QVERIFY(QDir().mkpath(snapshotDir));
            QVERIFY(window.grab().save(snapshotDir
                + (longKernel ? "/device-details-sheet-long.png" : "/device-details-sheet.png")));
        }

        QTest::mouseClick(window.detailsCloseButton, Qt::LeftButton);
        QTRY_VERIFY(!window.isDetailsOpen());
        QTest::mouseClick(window.detailsButton, Qt::LeftButton);
        QTRY_VERIFY(window.isDetailsOpen());
        QCOMPARE(window.detailsSheet, sheet);
        QTest::keyClick(window.detailsCloseButton, Qt::Key_Escape);
        QTRY_VERIFY(!window.isDetailsOpen());
        QTest::mouseClick(window.detailsButton, Qt::LeftButton);
        QTRY_VERIFY(window.isDetailsOpen());
        QTest::mouseClick(window.detailsSheet, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
        QTRY_VERIFY(!window.isDetailsOpen());
    }
    void detectionReplacementShowsFetchingNotOldDevice() {
        DeviceCheckWindow window;
        window.show();
        QTRY_COMPARE(window.deviceNameLabel->text(), QStringLiteral("Model A"));
        freezePolling();
        setting("ro.product.device.delay", 500); select(DeviceManager::ADB, "second");
        QCOMPARE(window.deviceNameLabel->text(), QStringLiteral("获取中…"));
        QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("获取中…"));
        QTRY_COMPARE(window.deviceNameLabel->text(), QStringLiteral("Model B"));
        QTRY_COMPARE(window.codenameValueLabel->text(), QStringLiteral("BETA"));
        manager->setDetectedDevice(DeviceManager::None, QString());
        QCOMPARE(window.deviceNameLabel->text(), QStringLiteral("未检测到设备"));
        QCOMPARE(window.codenameValueLabel->text(), QStringLiteral("—"));
        QCOMPARE(window.deviceLinkLabel->text(), QStringLiteral("等待接入"));
    }
    void detectionStateSnapshots() {
        const QString snapshotDir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (snapshotDir.isEmpty()) QSKIP("ORANGE_UI_SNAPSHOT_DIR not set");
        if (QGuiApplication::platformName() == "offscreen") {
            QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
            QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyhbd.ttc");
        }
        QVERIFY(QDir().mkpath(snapshotDir));
        manager->pauseMonitoring();
        manager->setDetectedDevice(DeviceManager::None, QString());
        DeviceCheckWindow window;
        window.show();
        QTest::qWait(80);
        const auto clearFocus = [&window]() {
            if (QWidget *focused = QApplication::focusWidget()) focused->clearFocus();
            QCoreApplication::processEvents();
        };

        QCOMPARE(window.modePillLabel->text(), QStringLiteral("未连接"));
        QCOMPARE(window.slotStack->currentWidget()->objectName(), QStringLiteral("deviceDropZone"));
        clearFocus();
        QVERIFY(window.grab().save(snapshotDir + "/device-state-disconnected.png"));

        manager->setDetectedDevice(DeviceManager::ADB, "first");
        window.onDeviceInfoUpdated(details());
        QCoreApplication::processEvents();
        QCOMPARE(window.modePillLabel->text(), QStringLiteral("ADB 模式"));
        QCOMPARE(window.deviceNameLabel->text(), QStringLiteral("ALPHA"));
        QCOMPARE(window.slotValueLabel->text(), QStringLiteral("A"));
        QCOMPARE(window.slotStack->currentWidget()->objectName(), QStringLiteral("deviceDropZone"));
        clearFocus();
        QVERIFY(window.grab().save(snapshotDir + "/device-state-adb.png"));

        window.openRebootPopup(false);
        QCoreApplication::processEvents();
        QVERIFY(window.rebootPopup->isVisible());
        QCOMPARE(window.rebootPopup->size(), QSize(268, 134));
        QCOMPARE(window.rebootOptionButtons.size(), 4);
        clearFocus();
        QVERIFY(window.grab().save(snapshotDir + "/device-state-reboot-menu.png"));
        window.closeRebootPopup(false);

        manager->setDetectedDevice(DeviceManager::Fastboot, "first");
        window.onDeviceInfoUpdated(details());
        QCoreApplication::processEvents();
        QCOMPARE(window.modePillLabel->text(), QStringLiteral("Fastboot 模式"));
        QCOMPARE(window.slotStack->currentWidget()->objectName(), QStringLiteral("deviceSafetyNote"));
        clearFocus();
        QVERIFY(window.grab().save(snapshotDir + "/device-state-fastboot.png"));

        manager->setDetectedDevice(DeviceManager::ADB, "first");
        window.onDeviceInfoUpdated(details());
        QVERIFY(window.beginOperation());
        window.fileTransfer.files = {QStringLiteral("boot.img"), QStringLiteral("vendor_boot.img")};
        window.fileTransfer.next = 0;
        window.updateUIForMode(manager->currentMode());
        QCOMPARE(window.modePillLabel->text(), QStringLiteral("传输中"));
        QCOMPARE(window.slotStack->currentWidget()->objectName(), QStringLiteral("deviceTransferProgress"));
        QCOMPARE(window.transferCountLabel->text(), QStringLiteral("正在传输 1 / 2"));
        QCOMPARE(window.transferPercentLabel->text(), QStringLiteral("50%"));
        QCOMPARE(window.transferNameLabel->text(), QStringLiteral("boot.img"));
        clearFocus();
        QVERIFY(window.grab().save(snapshotDir + "/device-state-transfer.png"));

        window.fileTransfer.files.clear();
        window.operationLabelText = QStringLiteral("正在重启到 Fastboot…");
        window.updateUIForMode(manager->currentMode());
        QCOMPARE(window.modePillLabel->text(), QStringLiteral("执行中"));
        QCOMPARE(window.slotStack->currentWidget()->objectName(),
                 QStringLiteral("deviceOperationProgress"));
        QCOMPARE(window.operationLabel->text(), QStringLiteral("正在重启到 Fastboot…"));
        clearFocus();
        QVERIFY(window.grab().save(snapshotDir + "/device-state-operation.png"));
        window.finishOperation();
    }
};

// Fake helpers read only their own TEMP fixture. No USB, shell, network or flashing.
int fakeFastbootQuery(QCoreApplication &app, const QJsonObject &object,
                      const QStringList &args, bool second) {
    QStringList keys;
    for (qsizetype i = 0; i < args.size(); i += 2) {
        const auto verb = args.at(i);
        const auto key = args.value(i + 1);
        if (key.isEmpty() || (verb != "getvar" && (verb != "oem" || i + 2 != args.size()))) return 91;
        keys.append(key);
    }
    if (keys.isEmpty()) return 91;

    const QHash<QString, QString> defaults{
        {"product", second ? "product: beta" : "product: alpha"},
        {"current-slot", "current-slot: a"},
        {"unlocked", "unlocked: yes"},
        {"device-info", "OKAY [  0.001s]"}
    };
    std::function<void(qsizetype)> run;
    run = [&](qsizetype index) {
        const QString key = keys.at(index);
        const auto value = object.value(key + ".value").toString(defaults.value(key));
        const int code = object.value(key + ".code").toInt();
        FILE *stream = object.value(key + ".stdout").toBool() ? stdout : stderr;
        QTimer::singleShot(object.value(key + ".delay").toInt(), &app, [&, index, value, code, stream] {
            std::fprintf(stream, "%s\n", value.toLocal8Bit().constData());
            std::fflush(stream);
            if (index + 1 == keys.size()) app.exit(code);
            else run(index + 1);
        });
    };
    QTimer::singleShot(0, &app, [&] { run(0); });
    return app.exec();
}

int helperMain(QCoreApplication &app) {
    fixturePath = app.applicationDirPath();
    const QString base = QFileInfo(app.applicationFilePath()).baseName();
    QStringList args = app.arguments().mid(1);
    QJsonArray record; record.append(base); for (const auto &arg : args) record.append(arg);
    if (!save(fixturePath + "/command-" + QUuid::createUuid().toString(QUuid::Id128) + ".json", QJsonDocument(record).toJson(QJsonDocument::Compact))) return 90;
    if (base == "scrcpy") return 0;
    QString serial = "first";
    if (args.value(0) == "-s") { serial = args.value(1); args = args.mid(2); }
    const auto object = config();
    if (args.value(0) == "devices") {
#ifdef Q_OS_WIN
        const auto recordCpu = qScopeGuard([&] {
            if (qEnvironmentVariableIsSet("ORANGE_MEASURE_POLLING")) {
                save(fixturePath + "/probe-cpu-" + QUuid::createUuid().toString(QUuid::Id128) + ".txt",
                     QByteArray::number(cpuMicroseconds()));
            }
        });
#endif
        QString output;
        if (object.contains(base + ".devices")) {
            output = object.value(base + ".devices").toString();
        } else {
            const QString mode = object.value("mode").toString("adb");
            if (base == "adb") {
                output = QStringLiteral("List of devices attached\n");
                if (mode == "adb") output += QStringLiteral("first\tdevice\n");
            } else if (mode == "fastboot") {
                output = QStringLiteral("first\tfastboot\n");
            }
        }
        // Slow probes let tests prove that late results are discarded after a
        // pause or a mode switch instead of overwriting the newer state.
        const int delay = object.value(base + ".devices.delay").toInt();
        const int code = object.value(base + ".devices.code").toInt();
        const QByteArray errors = object.value(base + ".devices.stderr").toString().toLocal8Bit();
        std::fprintf(stderr, "%s", errors.constData());
        const QString gateKey = base + ".devices" + (base == "fastboot" ? "." + args.value(1) : QString());
        const QString releaseFile = object.value(gateKey + ".wait-for").toString();
        if (!releaseFile.isEmpty()) {
            const QString releasePath = fixturePath + "/" + releaseFile;
            QTimer gate;
            QObject::connect(&gate, &QTimer::timeout, &app, [&] {
                if (!QFile::exists(releasePath)) return;
                std::printf("%s", output.toLocal8Bit().constData());
                app.exit(code);
            });
            gate.start(10);
            QTimer::singleShot(5000, &app, [&] { app.exit(94); });
            return app.exec();
        }
        if (delay > 0) {
            QTimer::singleShot(delay, &app, [&app, output, code]() {
                std::printf("%s", output.toLocal8Bit().constData());
                app.exit(code);
            });
            return app.exec();
        }
        std::printf("%s", output.toLocal8Bit().constData());
        return code;
    }
    const bool second = serial != "first";
    if (base == "fastboot") return fakeFastbootQuery(app, object, args, second);
    if (base == "adb" && args.value(0) == "shell"
        && args.value(1).contains("__ORANGE_INFO_PROPS__")) {
        if (object.contains("batch.output")) {
            std::printf("%s", object.value("batch.output").toString().toLocal8Bit().constData());
            return object.value("batch.code").toInt();
        }
        QString props;
        const QList<QPair<QString, QString>> defaults = {
            {"ro.serialno", serial}, {"ro.product.model", second ? "Model B" : "Model A"},
            {"ro.product.device", second ? "beta" : "alpha"},
            {"ro.build.version.release", second ? "17" : "16"}, {"ro.boot.verifiedbootstate", "orange"},
            {"ro.boot.unlocked", "1"}, {"ro.boot.flash.locked", ""},
            {"ro.build.version.incremental", second ? "OrangeOS-17" : "OrangeOS-16"},
            {"ro.build.date", "Mon Oct  6 10:00:00 CST 2026"}, {"ro.boot.slot_suffix", "_a"},
            {"ro.soc.manufacturer", "Qualcomm"}, {"ro.board.platform", "sm8650"},
            {"ro.product.board", "kalama"}, {"ro.boot.selinux", "Enforcing"}
        };
        int propsDelay = object.value("getprop.delay").toInt();
        for (const auto &item : defaults) {
            const QString value = object.value(item.first + ".value").toString(item.second);
            props += "[" + item.first + "]: [" + value + "]\n";
            propsDelay = qMax(propsDelay, object.value(item.first + ".delay").toInt());
        }
        props = object.value("getprop.value").toString(props);
        const QStringList keys{"getprop", "uname", "getenforce", "proc.version", "proc.cpuinfo"};
        const QStringList markers{"PROPS", "KERNEL", "SELINUX", "VERSION", "CPU"};
        const QStringList values{props, object.value("uname.value").toString("6.1.0-orange"),
            object.value("getenforce.value").toString("Permissive"),
            object.value("proc.version.value").toString("Linux version 6.1.0-orange #1 SMP Tue Oct 6 10:00:00 CST 2026"),
            object.value("proc.cpuinfo.value").toString("processor: 0\nHardware : Qualcomm SM8650")};
        std::function<void(int)> run;
        run = [&](int step) {
            if (step == keys.size()) { std::puts("__ORANGE_INFO_END__"); app.exit(0); return; }
            const QString key = keys.at(step);
            save(fixturePath + "/batch-stage.txt", key.toUtf8());
            std::printf("__ORANGE_INFO_%s__\n", markers.at(step).toLatin1().constData());
            std::fflush(stdout);
            const int delay = step == 0 ? propsDelay : object.value(key + ".delay").toInt();
            QTimer::singleShot(delay, &app, [&, step, key] {
                std::printf("%s\n__ORANGE_INFO_STATUS__%d\n", values.at(step).toLocal8Bit().constData(),
                            object.value(key + ".code").toInt());
                std::fflush(stdout);
                run(step + 1);
            });
        };
        QTimer::singleShot(0, &app, [&] { run(0); });
        return app.exec();
    }

    QString key = args.value(2);
    QString value;
    if (base == "adb" && args.value(0) == "shell" && args.value(1) == "getprop" && args.size() == 2) {
        key = "getprop";
        value = QStringLiteral(
            "[ro.serialno]: [%1]\n[ro.product.model]: [%2]\n[ro.product.device]: [%3]\n"
            "[ro.build.version.release]: [%4]\n[ro.boot.verifiedbootstate]: [orange]\n"
            "[ro.build.display.id]: [OrangeOS-%4]\n[ro.build.date]: [Mon Oct  6 10:00:00 CST 2026]\n"
            "[ro.boot.slot_suffix]: [_a]\n[ro.soc.manufacturer]: [Qualcomm]\n"
            "[ro.board.platform]: [sm8650]\n[ro.product.board]: [kalama]\n[ro.boot.selinux]: [Enforcing]\n")
            .arg(serial, second ? "Model B" : "Model A", second ? "beta" : "alpha", second ? "17" : "16");
    } else if (base == "adb" && args.value(0) == "shell" && args.value(1) == "uname") {
        key = "uname"; value = "6.1.0-orange";
    } else if (base == "adb" && args.value(0) == "shell" && args.value(1) == "getenforce") {
        key = "getenforce"; value = "Permissive";
    } else if (base == "adb" && args.value(0) == "shell" && args.value(1) == "cat") {
        key = "proc.version"; value = "Linux version 6.1.0-orange #1 SMP Tue Oct 6 10:00:00 CST 2026";
    } else if (key == "ro.product.device") value = second ? "beta" : "alpha";
    else if (key == "ro.product.model") value = second ? "Model B" : "Model A";
    else if (key == "ro.build.version.release") value = second ? "17" : "16";
    else if (key == "ro.boot.slot_suffix") value = "_a";
    else if (key == "ro.boot.verifiedbootstate") value = "orange";
    value = object.value(key + ".value").toString(value);
    const int delay = object.value(key + ".delay").toInt();
    const int code = object.value(key + ".code").toInt();
    QTimer::singleShot(delay, &app, [&app, value, code]() {
        const QByteArray bytes = value.toLocal8Bit();
        std::fprintf(stdout, "%s\n", bytes.constData());
        app.exit(code);
    });
    return app.exec();
}
int main(int argc, char **argv) {
    const QString base = QFileInfo(QString::fromLocal8Bit(argv[0])).baseName();
    if (base == "adb" || base == "fastboot" || base == "scrcpy") {
        QCoreApplication app(argc, argv); return helperMain(app);
    }
    QApplication app(argc, argv); app.setQuitOnLastWindowClosed(false);
    DeviceInformationTests tests; return QTest::qExec(&tests, argc, argv);
}
#include "deviceinformationtests.moc"
