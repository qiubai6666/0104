#include "fastbootdiagnostics.h"
#include "deviceoperationlease.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using namespace FastbootDiagnostics;
class FastbootDiagnosticsTests : public QObject {
    Q_OBJECT
private slots:
    void classifiesFailure_data() {
        QTest::addColumn<QString>("output");
        QTest::addColumn<int>("expected");
        QTest::newRow("windows-121") << "FAILED (AdbWriteEndpointSync failed: semaphore timeout (121))" << int(FailureKind::UsbTimeout121);
        QTest::newRow("chinese-121") << QStringLiteral("FAILED (AdbWriteEndpointSync failed: 信号灯超时时间已到 (121))") << int(FailureKind::UsbTimeout121);
        QTest::newRow("windows-name") << "ERROR_SEM_TIMEOUT" << int(FailureKind::UsbTimeout121);
        QTest::newRow("other-usb") << "FAILED (AdbWriteEndpointSync failed: unknown error (31))" << int(FailureKind::TransportFailure);
        QTest::newRow("read-error") << "FAILED (status read failed)" << int(FailureKind::TransportFailure);
        QTest::newRow("waiting") << "< waiting for any device >" << int(FailureKind::TransportFailure);
        const QString recovered = "< waiting for TEST-SERIAL >\r\n"
            "Sending 'modem_a' (358400 KB)                      OKAY [  8.834s]\r\n"
            "Writing 'modem_a'                                  OKAY [  0.270s]\r\n"
            "Finished. Total time: 9.548s\r\n";
        QTest::newRow("waiting-then-success") << recovered << int(FailureKind::None);
        QTest::newRow("repeated-waiting-then-success") << "< waiting for any device >\n" + recovered << int(FailureKind::None);
        QTest::newRow("waiting-then-okay-only") << "< waiting for any device >\nSending 'modem_a' OKAY\n" << int(FailureKind::TransportFailure);
        QTest::newRow("success-then-waiting") << recovered + "< waiting for any device >\n" << int(FailureKind::TransportFailure);
        QTest::newRow("waiting-then-remote-failure") << "< waiting for any device >\nFAILED (remote: 'denied')\nFinished. Total time: 0.1s\n" << int(FailureKind::CommandFailure);
        QTest::newRow("waiting-with-usb-error") << "AdbWriteEndpointSync failed (121)\n" + recovered << int(FailureKind::UsbTimeout121);
        QTest::newRow("waiting-success-then-usb-error") << recovered + "FAILED (status read failed)\n" << int(FailureKind::TransportFailure);
        QTest::newRow("missing-var") << "FAILED (remote: 'GetVar Variable Not found')" << int(FailureKind::CommandFailure);
        QTest::newRow("remote-storage-error") << "FAILED (remote: 'failed to write partition')" << int(FailureKind::CommandFailure);
        QTest::newRow("remote-timeout-message") << "FAILED (remote: 'semaphore timeout (121)')" << int(FailureKind::CommandFailure);
        QTest::newRow("remote-then-usb") << "FAILED (remote: 'unsupported')\nFAILED (status read failed)" << int(FailureKind::TransportFailure);
        QTest::newRow("remote-then-121") << "FAILED (remote: 'unsupported')\nAdbWriteEndpointSync failed (121)" << int(FailureKind::UsbTimeout121);
        QTest::newRow("not-error-121") << "product: phone121\nFinished. Total time: 0.121s" << int(FailureKind::None);
        QTest::newRow("success") << "Sending 'init_boot' OKAY\nWriting 'init_boot' OKAY\nFinished." << int(FailureKind::None);
    }
    void classifiesFailure() {
        QFETCH(QString, output); QFETCH(int, expected);
        QCOMPARE(int(classify(output)), expected);
        QCOMPARE(isTransportFailure(output), expected == int(FailureKind::UsbTimeout121) || expected == int(FailureKind::TransportFailure));
    }
    void distinguishesApplicationAndStartErrors() {
        QCOMPARE(classify(QString(), true), FailureKind::AppTimeout);
        QCOMPARE(classify(QString(), false, true), FailureKind::StartFailure);
        QCOMPARE(classify(QString(), false, false, 1), FailureKind::CommandFailure);
        QCOMPARE(classify(QString(), false, false, 0, false), FailureKind::CommandFailure);
        QCOMPARE(classify(QString()), FailureKind::None);
    }
    void recoveredWaitStillRequiresSuccessfulExit() {
        const QString output = "< waiting for any device >\nSending 'modem_a' OKAY\n"
            "Writing 'modem_a' OKAY\nFinished. Total time: 0.1s\n";
        QCOMPARE(classify(output, false, false, 1), FailureKind::CommandFailure);
        QCOMPARE(classify(output, false, false, 0, false), FailureKind::CommandFailure);
        QCOMPARE(classify(output, true), FailureKind::AppTimeout);
        QCOMPARE(classify(output, false, true), FailureKind::StartFailure);
    }
    void recordsFirstFailureAndRedactsImagePath() {
        QTemporaryDir directory(QDir::tempPath() + "/fastboot-diagnostics-XXXXXX");
        QVERIFY(directory.isValid());
        const QByteArray old = qgetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
        const auto restore = qScopeGuard([old] { if (old.isNull()) qunsetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH"); else qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", old); });
        const QString path = directory.filePath("logs/device-channel.log");
        qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", path.toUtf8());
        CommandTrace trace;
        trace.source = "monitor"; trace.serial = "test-serial";
        trace.arguments = {"-s", "test-serial", "flash", "init_boot", "C:/private/rom/boot.img"};
        trace.pid = 123; trace.elapsedMs = 5070; trace.exitCode = 1;
        trace.reason = failureName(FailureKind::UsbTimeout121);
        trace.output = "AdbWriteEndpointSync failed (121)";
        record(trace);
        recordEvent("flash", "test-serial", "stopped-after-monitor-fault");
        flush();
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject first = QJsonDocument::fromJson(file.readLine()).object();
        QCOMPARE(first["reason"].toString(), QString("usb-timeout-121"));
        QCOMPARE(first["pid"].toInt(), 123);
        QCOMPARE(first["elapsedMs"].toInt(), 5070);
        QVERIFY(first["command"].toString().endsWith("boot.img"));
        QVERIFY(!first["command"].toString().contains("private"));
        QVERIFY(first["output"].toString().contains("(121)"));
        QCOMPARE(QJsonDocument::fromJson(file.readLine()).object()["reason"].toString(), QString("stopped-after-monitor-fault"));
    }
    void rotatesBoundedLogAndRetainsFaultOutputEnds() {
        QTemporaryDir directory(QDir::tempPath() + "/fastboot-log-XXXXXX");
        QVERIFY(directory.isValid());
        const QByteArray old = qgetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH");
        const auto restore = qScopeGuard([old] { if (old.isNull()) qunsetenv("ORANGE_DEVICE_CHANNEL_LOG_PATH"); else qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", old); });
        const QString path = directory.filePath("device-channel.log");
        qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", path.toUtf8());
        { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QVERIFY(file.resize(2 * 1024 * 1024)); }
        CommandTrace trace;
        trace.source = "test"; trace.reason = "usb-timeout-121";
        trace.output = "first-error-121\n" + QString(40000, 'x') + "\nlast-output";
        record(trace);
        flush();
        QVERIFY(QFileInfo::exists(path + ".1"));
        QVERIFY(QFileInfo(path).size() < 40000);
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
        const QString output = QJsonDocument::fromJson(file.readLine()).object()["output"].toString();
        QVERIFY(output.startsWith("first-error-121"));
        QVERIFY(output.endsWith("last-output"));
        QVERIFY(output.contains("truncated"));
    }
    void drainsOnExitAndKeepsThePathAndOrderOfEachEvent() {
        QTemporaryDir directory(QDir::tempPath() + "/fastboot-log-exit-XXXXXX");
        QVERIFY(directory.isValid());
        const QString firstPath = directory.filePath("first/device-channel.log");
        const QString secondPath = directory.filePath("second/device-channel.log");
        QProcess child;
        const QDateTime before = QDateTime::currentDateTimeUtc();
        child.start(QCoreApplication::applicationFilePath(), {"--record-on-exit", firstPath, secondPath});
        QVERIFY2(child.waitForFinished(10000), qPrintable(child.errorString()));
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        const QDateTime after = QDateTime::currentDateTimeUtc();

        for (const QString &path : {firstPath, secondPath}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            for (int reason = path == firstPath ? 0 : 1; reason < 128; reason += 2) {
                const auto entry = QJsonDocument::fromJson(file.readLine()).object();
                QCOMPARE(entry.value("reason").toString(), QString::number(reason));
                const auto time = QDateTime::fromString(entry.value("time").toString(), Qt::ISODateWithMs);
                QVERIFY(time.isValid());
                QVERIFY(time >= before && time <= after);
            }
            QVERIFY(file.atEnd());
        }
    }
    void commandCheckIsSharedAndKindAware() {
        DeviceOperationLease::setCommandCheck([](DeviceOperationLease::OperationKind kind) {
            return kind == DeviceOperationLease::OperationKind::Fastboot ? QString("terminal-busy") : QString();
        });
        const auto restore = qScopeGuard([] { DeviceOperationLease::setCommandCheck({}); });
        QCOMPARE(DeviceOperationLease::commandError(), QString("terminal-busy"));
        QVERIFY(DeviceOperationLease::commandError(DeviceOperationLease::OperationKind::Generic).isEmpty());
    }
};
int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    const QStringList arguments = application.arguments();
    if (arguments.size() == 4 && arguments[1] == "--record-on-exit") {
        for (int reason = 0; reason < 128; ++reason) {
            qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", arguments[2 + (reason % 2)].toUtf8());
            recordEvent("test", "serial", QString::number(reason));
        }
        return 0;
    }
    FastbootDiagnosticsTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "fastbootdiagnosticstests.moc"
