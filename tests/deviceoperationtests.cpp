#include "fixtures/process-test-support.h"
#include <QtTest>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QPixmap>
#include <QFontInfo>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QWindow>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QThread>
#include <QSemaphore>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include "devicecheckwindow.h"
#include "device-flash-controller.h"
#include "screencastcontroller.h"
#include "wirelesscastwindow.h"
#include "menuwidget.h"
#include "repairwindow.h"
#include "tool-workspace-window.h"
#include "payloadwindow.h"
#include "payload-zip-model.h"
#include <QListView>
#include <QAbstractItemModelTester>
#include "img-extraction-service.h"
#include "uihelper.h"
#include "ougapackage.h"
#include "configwindow.h"
#include <QLineEdit>
#include <QDragMoveEvent>
#include <QCheckBox>
#include <QLabel>
#include "devicemanager.h"
#include "processmanager.h"
#include "application-shutdown.h"
#include "screen-scaling.h"
#include "scaled-window-content.h"
#include "resourceextractor.h"
#include "shellcommand.h"
#include "ougaflashwindow.h"
#include "xiaomiflashwindow.h"
#include "visualflashwindow.h"
#include "visualflashservice.h"
#include "visualflashtable.h"
#include "partitiontablemodel.h"
#include "openlistwindow.h"
#include "openlistinstaller.h"
#include "deviceoperationlease.h"
#include "externallauncher.h"
#include <QSettings>
#include <QUuid>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QNetworkProxy>
#include <QPushButton>
#include <QHeaderView>
#include <QTableView>
#include <QLockFile>
#include <QVBoxLayout>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QPlainTextEdit>
#include <QRadioButton>
#include <QHash>
#include <QSet>
#include <QtEndian>
#include <zlib.h>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

class ScopedFlashTimeouts
{
public:
    ScopedFlashTimeouts()
    {
        set("ORANGE_FASTBOOT_PROBE_TIMEOUT_MS", "800");
        set("ORANGE_FASTBOOT_SETTLE_MS", "50");
        set("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", "1200");
        set("ORANGE_FASTBOOT_REAPPEAR_TIMEOUT_MS", "5000");
        set("ORANGE_FASTBOOT_REAPPEAR_CONFIRMED_GRACE_MS", "300");
        set("ORANGE_FASTBOOT_REAPPEAR_GRACE_MS", "1200");
        set("ORANGE_FLASH_IDLE_TIMEOUT_MS", "5000");
        set("ORANGE_FLASH_TOTAL_TIMEOUT_MS", "15000");
        set("ORANGE_FASTBOOT_WRITE_DELAY_MS", "20");
        set("ORANGE_FASTBOOT_RECOVERY_SETTLE_MS", "20");
        set("ORANGE_FASTBOOT_RECOVERY_STABLE_MS", "20");
        set("ORANGE_SYSTEM_RECOVERY_ADB_TIMEOUT_MS", "3000");
        set("ORANGE_SYSTEM_RECOVERY_FASTBOOT_TIMEOUT_MS", "3000");
        set("ORANGE_SYSTEM_RECOVERY_STABLE_MS", "20");
        set("ORANGE_ADB_REBOOT_TIMEOUT_MS", "1200");
    }
    ~ScopedFlashTimeouts()
    {
        for (auto it = m_previous.constBegin(); it != m_previous.constEnd(); ++it) {
            if (m_wasSet.contains(it.key())) qputenv(it.key().constData(), it.value());
            else qunsetenv(it.key().constData());
        }
    }
    void set(const char *name, const QByteArray &value)
    {
        const QByteArray key(name);
        if (!m_previous.contains(key)) {
            m_previous.insert(key, qgetenv(name));
            if (qEnvironmentVariableIsSet(name)) m_wasSet.insert(key);
        }
        qputenv(name, value);
    }
private:
    QHash<QByteArray, QByteArray> m_previous;
    QSet<QByteArray> m_wasSet;
};

namespace {
QString fixturePath;
QString fastbootOverride;
QString adbOverride;
QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
bool putFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
void zipLe16(QByteArray &b, int at, quint16 v)
{
    qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
void zipLe32(QByteArray &b, int at, quint32 v)
{
    qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
// Stored-only OTA ZIP with correct central-directory CRC values; the UI test
// only needs the generic ZIP mode, real DEFLATE is covered by OugaTests.
QByteArray storedZip(const QVector<QPair<QByteArray, QByteArray>> &entries)
{
    QByteArray out, cd;
    for (const auto &entry : entries) {
        const quint32 crc = quint32(crc32(crc32(0L, Z_NULL, 0),
            reinterpret_cast<const Bytef *>(entry.second.constData()),
            uInt(entry.second.size())));
        QByteArray local(30, 0);
        zipLe32(local, 0, 0x04034b50);
        zipLe16(local, 4, 20);
        zipLe16(local, 6, 0x800);
        zipLe32(local, 14, crc);
        zipLe32(local, 18, quint32(entry.second.size()));
        zipLe32(local, 22, quint32(entry.second.size()));
        zipLe16(local, 26, quint16(entry.first.size()));
        QByteArray central(46, 0);
        zipLe32(central, 0, 0x02014b50);
        zipLe16(central, 4, 20);
        zipLe16(central, 6, 20);
        zipLe16(central, 8, 0x800);
        zipLe32(central, 16, crc);
        zipLe32(central, 20, quint32(entry.second.size()));
        zipLe32(central, 24, quint32(entry.second.size()));
        zipLe16(central, 28, quint16(entry.first.size()));
        zipLe32(central, 42, quint32(out.size()));
        cd += central + entry.first;
        out += local + entry.first + entry.second;
    }
    QByteArray end(22, 0);
    zipLe32(end, 0, 0x06054b50);
    zipLe16(end, 8, quint16(entries.size()));
    zipLe16(end, 10, quint16(entries.size()));
    zipLe32(end, 12, quint32(cd.size()));
    zipLe32(end, 16, quint32(out.size()));
    return out + cd + end;
}
QByteArray payloadTestImage()
{
    QByteArray image(8192, 0);
    for (int i = 0; i < image.size(); ++i)
        image[i] = char((i * 31 + 7) & 0xff);
    return image;
}
QByteArray payloadVarint(quint64 value)
{
    QByteArray out;
    while (value >= 0x80) {
        out.append(char((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.append(char(value));
    return out;
}
QByteArray payloadField(int field, const QByteArray &data)
{
    QByteArray out = payloadVarint(quint64(field) << 3 | 2);
    out += payloadVarint(quint64(data.size()));
    out += data;
    return out;
}
QByteArray payloadVarintField(int field, quint64 value)
{
    return payloadVarint(quint64(field) << 3) + payloadVarint(value);
}
QByteArray payloadWithImage(const QByteArray &name, const QByteArray &image)
{
    const QByteArray hash =
        QCryptographicHash::hash(image, QCryptographicHash::Sha256);
    QByteArray info = payloadVarintField(1, quint64(image.size()));
    info += payloadField(2, hash);
    QByteArray extent = payloadVarintField(1, 0);
    extent += payloadVarintField(2, quint64(image.size() / 4096));
    QByteArray operation = payloadVarintField(1, 0); // REPLACE
    operation += payloadVarintField(2, 0);          // data_offset
    operation += payloadVarintField(3, quint64(image.size()));
    operation += payloadField(6, extent);
    operation += payloadField(8, hash);
    QByteArray partition = payloadField(1, name) + payloadField(7, info);
    partition += payloadField(8, operation);
    QByteArray manifest = payloadVarintField(3, 4096);
    manifest += payloadField(13, partition);
    QByteArray header(24, 0);
    header.replace(0, 4, "CrAU");
    qToBigEndian<quint64>(2, reinterpret_cast<uchar *>(header.data() + 4));
    qToBigEndian<quint64>(quint64(manifest.size()),
                          reinterpret_cast<uchar *>(header.data() + 12));
    return header + manifest + image;
}

class PayloadRangeServer : public QTcpServer
{
public:
    explicit PayloadRangeServer(const QByteArray &bytes) : source(bytes)
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket *socket = nextPendingConnection();
                auto input = std::make_shared<QByteArray>();
                auto handled = std::make_shared<bool>(false);
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this,
                        [this, socket, input, handled] {
                    *input += socket->readAll();
                    if (*handled || !input->contains("\r\n\r\n"))
                        return;
                    *handled = true;
                    const auto match = QRegularExpression(
                        "Range: bytes=([0-9]+)-([0-9]+)",
                        QRegularExpression::CaseInsensitiveOption)
                        .match(QString::fromLatin1(*input));
                    if (!match.hasMatch()) {
                        socket->write("HTTP/1.1 400 Bad Request\r\n"
                                      "Content-Length: 0\r\n\r\n");
                        socket->disconnectFromHost();
                        return;
                    }
                    const quint64 begin = match.captured(1).toULongLong();
                    const quint64 end = match.captured(2).toULongLong();
                    if (begin > end || end >= quint64(source.size())) {
                        socket->write("HTTP/1.1 416 Range Not Satisfiable\r\n"
                                      "Content-Length: 0\r\n\r\n");
                        socket->disconnectFromHost();
                        return;
                    }
                    const QByteArray body =
                        source.mid(qsizetype(begin), qsizetype(end - begin + 1));
                    QByteArray header =
                        "HTTP/1.1 206 Partial Content\r\nConnection: close\r\n";
                    header += "Content-Range: bytes " + QByteArray::number(begin) +
                              "-" + QByteArray::number(end) + "/" +
                              QByteArray::number(source.size()) + "\r\n";
                    header += "ETag: \"fixture\"\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n";
                    socket->write(header + body);
                    socket->disconnectFromHost();
                });
            }
        });
        if (!listen(QHostAddress::LocalHost, 0))
            qFatal("Payload Range fixture cannot listen");
    }
    QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/payload.bin")
                        .arg(serverPort()));
    }

private:
    QByteArray source;
};
}

// 测试专用链接替身：所有业务进程只能启动隔离目录内的本测试程序副本。
QString ResourceExtractor::getResourcePath() { return fixturePath; }
QString ResourceExtractor::getAdbPath()
{
    return adbOverride.isEmpty() ? fixturePath + "/adb.exe" : adbOverride;
}
QString ResourceExtractor::getFastbootPath()
{
    return fastbootOverride.isEmpty() ? fixturePath + "/fastboot.exe" : fastbootOverride;
}
QString ResourceExtractor::getNeilImagePath() { return fixturePath + "/Neil.jpg"; }

class DeviceOperationTests : public QObject
{
    Q_OBJECT
public:
    static int exitHelper(QApplication &application, const QStringList &arguments);
private slots:
    void uniqueTargetReboot_data();
    void uniqueTargetReboot();
    void rebootFailureWhileStillInFastbootReportsDecodedAdvice();
    void rebootFailureWithDeviceGoneIsSilent_data();
    void rebootFailureWithDeviceGoneIsSilent();
    void rebootFailureWithUnverifiedStateExplains();
    void postFlashRebootFailureWithDeviceGoneIsSilent();
    void multipleDevicesUseSelectedTarget_data();
    void multipleDevicesUseSelectedTarget();
    void physicalTargetChangeStopsOperation_data();
    void physicalTargetChangeStopsOperation();
    void physicalDisconnectStopsFileBatch();
    void externalLauncherDetectsKinds();
    void externalLauncherReportsMissingFile();
    void configRejectsUnsafeInputs();
    void configTimeoutRetryRestoresButton();
    void configExistingExeWithoutHashCanLaunch();
    void configRejectsInvalidCachedExe();
    void configEntriesUseIndependentDirectories();
    void configZipExtractsToIsolatedDirectory();
    void configDestroyDuringLookupDoesNotLaunch();
    void managedToolShutdownCancelsBusiness_data();
    void managedToolShutdownCancelsBusiness();
    void initTestCase();
    void init();
    void payloadShortcutHasNoBootFilters();
    void payloadExtractionKeepsOldImageOnFailure();
    void payloadExtractionReplacesVerifiedImage();
    void payloadExtractionRejectsHashMismatch();
    void payloadExtractionCancelsWithoutPublishing();
    void payloadExtractionWarnsWhenSourceCannotBeVerified();
    void payloadExtractionRejectsMissingPartition();
    void payloadRemoteExtractionReplacesVerifiedImage();
    void payloadRemoteHashMismatchKeepsOldImage();
    void payloadZipModeSwitchesAndDownloads();
    void payloadRemoteZipModeListsEntries();
    void payloadLocalProbeRemainsResponsiveAndCapturesInputs();
    void payloadLocalProbeCancellation_data();
    void payloadLocalProbeCancellation();
    void payloadZipModelTracksSelection();
    void payloadLargeZipBuildYieldsAndPreservesSelection();
    void payloadZipBuildCancellation_data();
    void payloadZipBuildCancellation();
    void payloadWindowRendersNativeSurface();
    void ougaSingleWindowAndLease();
    void toolWorkspaceTabsKeepToolState();
    void wholeUiScalingPreservesToolLayouts();
    void toolWorkspaceProtectsHiddenFlashTask();
    void toolWorkspaceAllowsBackgroundOpenList();
    void toolWorkspaceProtectsRetainedPage();
    void xiaomiMenuAndSingleWindow();
    void repairToolsEmbeddedPage_data();
    void repairToolsEmbeddedPage();
    void hiddenEmbeddedPageReturnsHome();
    void visualFlashMenuAndSingleWindow();
    void visualFlashLogKeepsPartitionResultsInOrder();
    void visualFlashReadbackRunsAndFinishes();
    void visualFlashReadbackStopsAsynchronously_data();
    void visualFlashReadbackStopsAsynchronously();
    void visualFlashAdbWriteSucceeds();
    void visualFlashAdbWriteFailsOnStderr();
    void visualFlashAdbEraseFrpSucceeds();
    void visualFlashFastbootEraseFrpSucceeds();
    void visualFlashFastbootTableRejectsTransportErrors_data();
    void visualFlashFastbootTableRejectsTransportErrors();
    void visualFlashFastbootBlocksLaterCommands_data();
    void visualFlashFastbootBlocksLaterCommands();
    void visualFlashFastbootTransportFailureStopsBatch_data();
    void visualFlashFastbootTransportFailureStopsBatch();
    void visualFlashRejectsUnsafeAdbWrite_data();
    void visualFlashRejectsUnsafeAdbWrite();
    void visualFlashFrpEraseRequiresDoubleConfirm();
    void visualFlashEraseWithoutFrpKeepsSingleConfirm();
    void visualFlashRejectsChangedTarget();
    void visualFlashModalRejectsChangedTable();
    void visualFlashReadbackKeepsExistingFile_data();
    void visualFlashReadbackKeepsExistingFile();
    void installationFailureIsNotSuccess_data();
    void installationFailureIsNotSuccess();
    void repairTimeoutRestoresControls_data();
    void repairTimeoutRestoresControls();
    void imgExtractionStopsSafely_data();
    void imgExtractionStopsSafely();
    void imgExtractionServiceProcessesResults_data();
    void imgExtractionServiceProcessesResults();
    void imgExtractionServiceDisposesRunningCommand();
    void imgExtractionRejectsEmptySerial_data();
    void imgExtractionRejectsEmptySerial();
    void imgExtractionIgnoresConcurrentStart();
    void imgExtractionPullingCanDestroyService();
    void imgExtractionFinishedCanRestart();
    void imgExtractionPullingTimeoutCanRestart();
    void instanceLockExcludesOtherProcess();
    void openListMenuAndSingleWindow();
    void openListApplicationExit_data();
    void openListApplicationExit();
    void cleanup();
    void repeatedActionsKeepRunningFlash();
    void windowCloseCannotInterruptFlash();
    void menuToggleAndExitCannotInterruptFlash();
    void repairMenuCanHideAndResume_data();
    void repairMenuCanHideAndResume();
    void destructionRestoresMonitoring();
    void hiddenDeviceCheckDoesNotKeepFastbootMonitoring();
    void hiddenDeviceCheckRetainsMonitoringUntilOperationEnds();
    void hiddenVisualFlashDefersAutomaticRead();
    void successfulFlashAndRebootRestoreMonitoring();
    void openCmdWithoutDeviceOrLease();
    void cmdWindowKeepsDetectionAndAllowsOperations();
    void cmdWindowKeepsAdbTransferAvailable();
    void cmdSessionKeepsLastDetailsAndRejectsDuplicate();
    void cmdSessionSurvivesHideAndDestruction();
    void cmdWindowLeaseReleaseResumesDetection();
    void secondWindowCannotOpenCmd();
    void failedStartRestoresMonitoring();
    void waitTimeoutReleasesOperation();
    void fastbootDelayRemainsExclusive();
    void legacyWaitWorksWithApplicationLease();
    void manualPauseAllowsFastbootWait();
    void flashTransportFailureRecoversAndRetries();
    void flashTransportErrorsAreNotAll121();
    void flashDiagnosticsKeepFirstFailure();
    void interruptedMonitorPreventsFlash();
    void externalFastbootBlocksLaterCommands_data();
    void externalFastbootBlocksLaterCommands();
    void flashSystemRecoveryAfterQuickRetryFails();
    void flashSystemRecoveryTolerates121Delivery();
    void flashSystemRecoveryNoAdbShowsManualSteps();
    void flashBlockedWhileExternalFastbootRuns();
    void flashPreflightHangSkipsWrite();
    void flashWatchdogTimesOut();
    void flashWithoutFinishedFails();
    void flashRemoteLockedDoesNotRetry();
    void flashNoInfiniteRetry();
    void flashManualRetryRunsAgain();
    void flashWaitsForPreflight();
    void flashSuspendsUsbCastAndResumesOnAdb();
    void flashControllerRequiresLease();
    void flashControllerRestartIgnoresOldWork_data();
    void flashControllerRestartIgnoresOldWork();
    void flashControllerIgnoresStaleConfirmations();
    void flashControllerCancelWaitsForProcess();
    void flashControllerStopsPresenceProbe_data();
    void flashControllerStopsPresenceProbe();
    void menuStartsMonitoringWithoutOtherWindows();
    void repairStartsMonitoringWithoutOtherWindows();
    void droppedFilesReachSharedStorage();
    void onlyDeviceDetectionTransfersFiles_data();
    void onlyDeviceDetectionTransfersFiles();
    void deviceDropOverChildCopiesFile();
    void submenuTransferSurvivesSwitchAndRejectsSecondDrop();
    void submenuDropRechecksModeAndLease_data();
    void submenuDropRechecksModeAndLease();
    void unrelatedWindowsAndFoldersDoNotTransfer();
    void invalidDropsAreRejected_data();
    void invalidDropsAreRejected();
    void dropRechecksModeAndLease();
    void transferFailures_data();
    void transferFailures();
    void failedTransferStartReleasesOperation();
    void transferHideAndRepeatedDrop();
    void transferDestructionDoesNotStartNextFile();
    void transferDeviceChangeStopsBatch_data();
    void transferDeviceChangeStopsBatch();
    void rootQuoting_data();
    void rootQuoting();
    void apkCommandsQuoteInstallAndCleanup();
    void moduleCommandsQuoteInstallAndCleanup_data();
    void moduleCommandsQuoteInstallAndCleanup();
private:
    void awaitFastboot(DeviceCheckWindow &window);
    void awaitAdb(DeviceCheckWindow &window);
    bool awaitFlashStarted(DeviceCheckWindow &window);
    bool writeFakeCmdBat();
    int deviceCommandCount() const;
    int scrcpyCommandCount() const;
    bool dropFiles(QWidget &window, const QList<QUrl> &urls);
    QList<QJsonArray> pushes() const;
    QString lastMessage;
    QString audit() const {
        QString result;
        // 配置工具在 config-tools/<编号> 内启动，审计文件需递归收集。
        QDirIterator it(fixturePath, {"command-*.json"}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            result += QString::fromUtf8(readFile(it.next())) + '\n';
        return result;
    }
    std::unique_ptr<QTemporaryDir> fixture;
    QTimer messageCloser;
    int messages = 0;
};

void DeviceOperationTests::uniqueTargetReboot_data()
{
    QTest::addColumn<bool>("adb");
    QTest::newRow("adb") << true;
    QTest::newRow("fastboot") << false;
}

void DeviceOperationTests::uniqueTargetReboot()
{
    QFETCH(bool, adb);
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QJsonArray command{adb ? "adb" : "fastboot", "-s", "mock-serial", "reboot"};
    QVERIFY(audit().contains(QString::fromUtf8(QJsonDocument(command).toJson(QJsonDocument::Compact))));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::rebootFailureWhileStillInFastbootReportsDecodedAdvice()
{
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-stay"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QTRY_COMPARE(messages, 1);
    // fastboot 的 UTF-8 错误文本必须按 UTF-8 解码，不能再出现 GBK 乱码。
    QVERIFY(lastMessage.contains(QStringLiteral("信号灯超时时间已到")));
    QVERIFY(lastMessage.contains(QStringLiteral("121")));
    QVERIFY(lastMessage.contains(QStringLiteral("仍停留在 Fastboot")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::rebootFailureWithDeviceGoneIsSilent_data()
{
    uniqueTargetReboot_data();
}

void DeviceOperationTests::rebootFailureWithDeviceGoneIsSilent()
{
    QFETCH(bool, adb);
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-reboot"));
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    // 传输报错但设备已经离开原模式：视为重启已生效，不再弹“重启失败”。
    QTest::qWait(200);
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::rebootFailureWithUnverifiedStateExplains()
{
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-stay-unverified"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.onRebootButtonClicked();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("未能确认设备状态")));
    QVERIFY(lastMessage.contains(QStringLiteral("信号灯超时时间已到")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::postFlashRebootFailureWithDeviceGoneIsSilent()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "fail-reboot"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 15000);
    QTest::qWait(200);
    QCOMPARE(messages, 0);
    QVERIFY(audit().contains(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
    QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::multipleDevicesUseSelectedTarget_data()
{
    uniqueTargetReboot_data();
}

void DeviceOperationTests::multipleDevicesUseSelectedTarget()
{
    ScopedFlashTimeouts timeouts;
    QFETCH(bool, adb);
    QVERIFY(putFile(fixturePath + "/mode.txt", adb ? "adb" : "fastboot"));
    QVERIFY(putFile(fixturePath + "/multiple.txt", "yes"));
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    DeviceCheckWindow window;
    window.show();
    QTRY_COMPARE(DeviceManager::instance()->deviceSerials().size(), 2);
    QCOMPARE(DeviceManager::instance()->deviceSerial(), QString("mock-serial"));
    QVERIFY(!DeviceManager::instance()->hasUniqueOperableDevice());

    window.onRebootButtonClicked();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QByteArray reboot = QJsonDocument(QJsonArray{
        adb ? "adb" : "fastboot", "-s", "mock-serial", "reboot"}).toJson(QJsonDocument::Compact);
    QTRY_VERIFY(audit().contains(QString::fromUtf8(reboot)));
    QVERIFY(!audit().contains("other-device"));
    QVERIFY(!DeviceOperationLease::owner());

    // ADB 目标刷写需要先重启到 bootloader；另一台手机仍在线时也必须等待
    // 原目标进入 Fastboot，而不是把目标切换或放弃操作。
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(),
                              DeviceManager::ADB, 5000);
    if (adb) {
        QVERIFY(window.beginOperation());
        window.pendingFlashPartition = "boot";
        window.pendingFlashImage = "boot.img";
        QProcess *process = window.createOperationProcess();
        QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         &window, [&window, process](int code, QProcess::ExitStatus status) {
            window.releaseOperationProcess(process);
            if (code == 0 && status == QProcess::NormalExit) window.waitForFastbootMode();
            else window.finishOperation();
        });
        window.startDeviceCommand(process, DeviceManager::ADB, {"reboot", "bootloader"});
        QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 8000);
        QTRY_VERIFY(audit().contains(
            "[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
        QVERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
        QVERIFY(!audit().contains("other-device"));
        QVERIFY(!DeviceOperationLease::owner());
        QTRY_COMPARE(DeviceManager::instance()->currentMode(), DeviceManager::ADB);
    }

    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "success"));
    const QString path = fixturePath + "/multi-target.txt";
    QVERIFY(putFile(path, "contents"));
    QVERIFY(window.transferFiles({path}));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 5000);
    QVERIFY(pushes().contains(QJsonArray{"adb", "-s", "mock-serial", "push", path,
                                       "/sdcard/multi-target.txt"}));
    QVERIFY(!DeviceOperationLease::owner());

    // 维修工具仍要求唯一设备，避免其自身命令落到非预期手机。
    if (adb) {
        RepairWindow repair;
        QVERIFY(!repair.beginAdbOperation());
        QVERIFY(repair.operationSerial.isEmpty());
    }
}

void DeviceOperationTests::physicalTargetChangeStopsOperation_data()
{
    QTest::addColumn<bool>("adb");
    QTest::addColumn<QString>("change");
    for (bool adb : {true, false}) {
        for (const QString &change : {QString("serial"), QString("none"), QString("multiple")})
            QTest::newRow(qPrintable((adb ? QString("adb-") : QString("fastboot-")) + change)) << adb << change;
    }
}

void DeviceOperationTests::physicalTargetChangeStopsOperation()
{
    QFETCH(bool, adb);
    QFETCH(QString, change);
    const bool extraDevice = change == "multiple";
    DeviceCheckWindow window;
    if (adb) awaitAdb(window); else awaitFastboot(window);
    DeviceManager::instance()->pauseMonitoring();
    if (change == "serial") QVERIFY(putFile(fixturePath + "/serial.txt", "another-device"));
    else if (change == "none") QVERIFY(putFile(fixturePath + "/mode.txt", "none"));
    else QVERIFY(putFile(fixturePath + "/multiple.txt", "yes"));
    // Cached UI data intentionally still points to the original device.
    QCOMPARE(DeviceManager::instance()->uniqueDeviceSerial(), QString("mock-serial"));
    window.onRebootButtonClicked();
    QTRY_VERIFY(!window.isOperationInProgress());
    const QByteArray reboot = QJsonDocument(QJsonArray{
        adb ? "adb" : "fastboot", "-s", "mock-serial", "reboot"}).toJson(QJsonDocument::Compact);
    if (extraDevice) {
        // 新插入另一台设备不等于目标改变：复用原序列号继续本次操作。
        QVERIFY(audit().contains(QString::fromUtf8(reboot)));
        QVERIFY(!audit().contains("other-device"));
        QVERIFY(!DeviceOperationLease::owner());
        return;
    }
    QVERIFY(!audit().contains("\"reboot\""));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!lastMessage.isEmpty());
    if (adb) {
        DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "mock-serial");
        DeviceManager::instance()->pauseMonitoring();
        RepairWindow repair;
        QVERIFY(repair.beginAdbOperation());
        repair.repairProcess = ProcessManager::createProcess(&repair);
        repair.startAdbCommand({"reboot"});
        QTRY_VERIFY(repair.operationSerial.isEmpty());
        QVERIFY(repair.buttons[RepairWindow::UsbFix]->isEnabled());
        QVERIFY(!DeviceOperationLease::owner());
        QVERIFY(!audit().contains("\"reboot\""));
    }
}

void DeviceOperationTests::physicalDisconnectStopsFileBatch()
{
    DeviceCheckWindow window;
    awaitAdb(window);
    const QString first = fixturePath + "/first.txt";
    const QString second = fixturePath + "/second.txt";
    QVERIFY(putFile(first, "first"));
    QVERIFY(putFile(second, "second"));
    QVERIFY(putFile(fixturePath + "/push-behavior.txt", "disconnect-after-first"));
    QVERIFY(window.transferFiles({first, second}));
    QTRY_VERIFY(!window.isOperationInProgress());
    QCOMPARE(pushes().size(), 1);
    QVERIFY(!DeviceOperationLease::owner());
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
    window.downloadFile(5);
    window.downloadFile(5); // Duplicate requests while lookup is pending are ignored.
    QCOMPARE(window.activeDownloadPaths.size(), 1);
    QVERIFY(!window.buttons[4]->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(appDir + "/payload/target-started.txt"), 10000);

    const QJsonArray expected{"7z", "x", "-y", "-bd", "-sccUTF-8",
        "-o" + QDir::toNativeSeparators(appDir), "--",
        QDir::toNativeSeparators(toolDir + "/target.zip")};
    QVERIFY2(audit().contains(QString::fromUtf8(
                 QJsonDocument(expected).toJson(QJsonDocument::Compact))),
             qPrintable(audit()));
    QCOMPARE(audit().count(QString::fromUtf8(QJsonDocument(expected).toJson(QJsonDocument::Compact))), 1);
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

void DeviceOperationTests::initTestCase()
{
    // All UI tests are offline, including lazily-opened Openlist pages.
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 1));
    QCoreApplication::setOrganizationName("OrangeToolsTests");
    QCoreApplication::setApplicationName("DeviceOperationTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::tempPath()+"/settings");
    DeviceOperationLease::setIdleCheck([] {
        return !ProcessManager::hasActiveDeviceProcesses();
    });
    DeviceOperationLease::setReadyCheck([](QObject *context, DeviceOperationLease::ReadyCallback done) {
        DeviceManager::instance()->whenChannelsReady(context, std::move(done));
    });
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, [](bool held) {
        if (held) DeviceManager::instance()->pauseMonitoring();
        else DeviceManager::instance()->resumeMonitoring();
    });
}

void DeviceOperationTests::payloadShortcutHasNoBootFilters()
{
    PayloadWindow window;
    // 2026-10 需求：boot / init_boot 复选（支持双选）+ 自定义分区名，默认不勾选。
    auto *boot = window.findChild<QCheckBox *>(QStringLiteral("PayloadBootCheck"));
    auto *initBoot = window.findChild<QCheckBox *>(QStringLiteral("PayloadInitBootCheck"));
    QVERIFY(boot);
    QVERIFY(initBoot);
    QVERIFY(!boot->isChecked());
    QVERIFY(!initBoot->isChecked());
    QVERIFY(window.findChild<QLineEdit *>(QStringLiteral("PayloadCustomPartitionsEdit")));
    bool describesOutput = false;
    for (auto label : window.findChildren<QLabel *>())
        describesOutput |= label->text().contains(QStringLiteral("输出路径"));
    QVERIFY(describesOutput);
}

void DeviceOperationTests::payloadExtractionKeepsOldImageOnFailure()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));
    QVERIFY(putFile(output.path() + "/boot.img.partial", "old-partial"));
    QVERIFY(putFile(fixturePath + "/payload-behavior.txt", "fail"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QCOMPARE(readFile(output.path() + "/boot.img.partial"), QByteArray("old-partial"));
    QVERIFY2(lastMessage.contains(QStringLiteral("退出码")) ||
                 lastMessage.contains(QStringLiteral("失败")),
             qPrintable(lastMessage));
    QVERIFY(QDir(output.path())
                .entryList({QStringLiteral(".payload-stage-*")},
                           QDir::Dirs | QDir::Hidden)
                .isEmpty());
}

void DeviceOperationTests::payloadExtractionReplacesVerifiedImage()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString manifestError;
    QVERIFY2(OugaPackage::payloadManifest(fixturePath + "/payload.bin", &entries,
                                          &delta, &manifestError, &layout),
             qPrintable(manifestError));
    QCOMPARE(entries.size(), 1);
    QVERIFY(putFile(output.path() + "/boot.img", "old-boot-image"));

    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadExtractionRejectsHashMismatch()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));
    QVERIFY(putFile(fixturePath + "/payload-behavior.txt", "badhash"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QVERIFY2(lastMessage.contains(QStringLiteral("校验失败")), qPrintable(lastMessage));
}

void DeviceOperationTests::payloadExtractionCancelsWithoutPublishing()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));
    QVERIFY(putFile(fixturePath + "/payload-behavior.txt", "hang"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    auto *cancel = window.findChild<QPushButton *>("PayloadCancelButton");
    QVERIFY(extract);
    QVERIFY(cancel);
    extract->click();
    QTRY_VERIFY_WITH_TIMEOUT(!extract->isEnabled(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(audit().contains(QStringLiteral("payload-dumper-go")), 5000);
    // 提取工具仍在运行时，正式旧镜像不能被预先删除或截断。
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    cancel->click();

    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasActiveDeviceProcesses(), 5000);
    QVERIFY(QDir(output.path())
                .entryList({QStringLiteral(".payload-stage-*")},
                           QDir::Dirs | QDir::Hidden)
                .isEmpty());
}

void DeviceOperationTests::payloadExtractionWarnsWhenSourceCannotBeVerified()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", "not-a-payload"));
    QVERIFY(putFile(output.path() + "/boot.img", "old-boot-image"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY2(lastMessage.contains(QStringLiteral("未能核验")), qPrintable(lastMessage));
}

void DeviceOperationTests::payloadExtractionRejectsMissingPartition()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-system-image");
    QVERIFY(putFile(output.path() + "/system.img", old));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("system");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_VERIFY(lastMessage.contains(QStringLiteral("没有所请求的分区")));
    QCOMPARE(readFile(output.path() + "/system.img"), old);
    QVERIFY(!audit().contains(QStringLiteral("payload-dumper-go")));
}

void DeviceOperationTests::payloadRemoteExtractionReplacesVerifiedImage()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    PayloadRangeServer server(payloadWithImage("boot", image));
    QVERIFY(putFile(output.path() + "/boot.img", "old-boot-image"));

    const QNetworkProxy previousProxy = QNetworkProxy::applicationProxy();
    struct ProxyRestore {
        QNetworkProxy proxy;
        ~ProxyRestore() { QNetworkProxy::setApplicationProxy(proxy); }
    } restore{previousProxy};
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(server.url().toString());
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadRemoteHashMismatchKeepsOldImage()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QByteArray payload = payloadWithImage("boot", image);
    QVERIFY(!payload.isEmpty());
    payload[payload.size() - 1] = char(payload.at(payload.size() - 1) ^ 0xff);
    PayloadRangeServer server(payload);
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));

    const QNetworkProxy previousProxy = QNetworkProxy::applicationProxy();
    struct ProxyRestore {
        QNetworkProxy proxy;
        ~ProxyRestore() { QNetworkProxy::setApplicationProxy(proxy); }
    } restore{previousProxy};
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(server.url().toString());
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();
    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 15000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QVERIFY2(lastMessage.contains(QStringLiteral("校验失败")), qPrintable(lastMessage));
}

void DeviceOperationTests::payloadZipModeSwitchesAndDownloads()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray boot(64 * 1024, 'b');
    const QByteArray abl(4096, 'a');
    QVERIFY(putFile(fixturePath + "/ota.zip",
        storedZip({{QByteArray("boot.img"), boot},
                   {QByteArray("firmware-update/abl.elf"), abl}})));

    // 按控制中心抽屉的真实尺寸嵌入，核对列表在 296×452 面板内的排版。
    QWidget host;
    host.setFixedSize(UIHelper::ControlCenterWidth, UIHelper::ControlCenterHeight);
    auto *hostLayout = new QVBoxLayout(&host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    PayloadWindow window(&host);
    hostLayout->addWidget(&window, 1);
    host.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/ota.zip");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_COMPARE_WITH_TIMEOUT(extract->text(), QStringLiteral("开始下载"), 10000);
    QTRY_VERIFY(window.findChild<QPushButton *>("PayloadZipSelectAll")->isEnabled());
    auto *zipPanel = window.findChild<QWidget *>("PayloadZipPanel");
    QVERIFY(zipPanel && zipPanel->isVisible());
    QVERIFY(!extract->isEnabled());
    auto *list = window.findChild<QListView *>("PayloadZipList");
    QVERIFY(list);
    QCOMPARE(list->model()->rowCount(), 2);
    const QModelIndex second = list->model()->index(1, 0);
    QTRY_VERIFY(!list->visualRect(second).isEmpty());
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualRect(second).center());
    QVERIFY(extract->isEnabled());
    QTest::qWait(30);
    const QString snapshotDir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshotDir));
        QVERIFY(host.grab().save(snapshotDir + "/payload-zip-mode.png"));
    }
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/firmware-update/abl.elf"), abl);
    QVERIFY(!QFile::exists(output.path() + "/boot.img"));
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadRemoteZipModeListsEntries()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray boot(2048, 'b');
    const QByteArray abl(1024, 'a');
    PayloadRangeServer server(storedZip(
        {{QByteArray("boot.img"), boot},
         {QByteArray("firmware-update/abl.elf"), abl}}));

    const QNetworkProxy previousProxy = QNetworkProxy::applicationProxy();
    struct ProxyRestore {
        QNetworkProxy proxy;
        ~ProxyRestore() { QNetworkProxy::setApplicationProxy(proxy); }
    } restore{previousProxy};
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(server.url().toString());
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    // No partition is selected: the first click probes the source and must
    // switch to the entry list instead of reporting a missing payload.
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(extract->text(), QStringLiteral("开始下载"), 15000);
    QTRY_VERIFY(window.findChild<QPushButton *>("PayloadZipSelectAll")->isEnabled());
    QVERIFY(lastMessage.isEmpty());
    auto *list = window.findChild<QListView *>("PayloadZipList");
    QVERIFY(list);
    QCOMPARE(list->model()->rowCount(), 2);
    QTRY_VERIFY(!list->visualRect(list->model()->index(0, 0)).isEmpty());
    for (int row = 0; row < 2; ++row)
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          list->visualRect(list->model()->index(row, 0)).center());
    QVERIFY(extract->isEnabled());
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QCOMPARE(readFile(output.path() + "/boot.img"), boot);
    QCOMPARE(readFile(output.path() + "/firmware-update/abl.elf"), abl);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadLocalProbeRemainsResponsiveAndCapturesInputs()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    auto entered = QSharedPointer<std::atomic_int>::create(0);
    auto gate = QSharedPointer<QSemaphore>::create();
    PayloadWindow::setLocalProbeHookForTest([entered, gate] {
        entered->fetch_add(1);
        gate->tryAcquire(1, 5000);
    });
    const auto release = qScopeGuard([gate] {
        gate->release(10);
        PayloadWindow::setLocalProbeHookForTest({});
    });
    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/payload.bin");
    auto *targets = window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit");
    targets->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    int beats = 0;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, &window, [&] { ++beats; });
    heartbeat.start(1);
    QElapsedTimer clickTime;
    clickTime.start();
    extract->click();
    QVERIFY2(clickTime.elapsed() < 1000, "Local preflight blocked the click handler");
    QTRY_COMPARE(entered->load(), 1);
    QTRY_VERIFY(beats >= 2);
    QVERIFY(!extract->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(&window, "onExtractClicked", Qt::DirectConnection));
    QCOMPARE(entered->load(), 1);
    targets->setText("vendor"); // An active task must retain its original selection.
    QSignalSpy finished(&window, &QDialog::finished);
    gate->release();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY(!QFile::exists(output.path() + "/vendor.img"));
    QCOMPARE(entered->load(), 1);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadLocalProbeCancellation_data()
{
    QTest::addColumn<QString>("action");
    QTest::newRow("change-source") << QString("change-source");
    QTest::newRow("close") << QString("close");
    QTest::newRow("destroy") << QString("destroy");
}

void DeviceOperationTests::payloadLocalProbeCancellation()
{
    QFETCH(QString, action);
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", payloadTestImage())));
    QVERIFY(putFile(fixturePath + "/next.zip", storedZip({{"next.img", "next"}})));
    auto entered = QSharedPointer<std::atomic_bool>::create(false);
    auto gate = QSharedPointer<QSemaphore>::create();
    PayloadWindow::setLocalProbeHookForTest([entered, gate] {
        entered->store(true);
        gate->tryAcquire(1, 5000);
    });
    const auto release = qScopeGuard([gate] {
        gate->release(10);
        PayloadWindow::setLocalProbeHookForTest({});
    });
    std::unique_ptr<PayloadWindow> window(new PayloadWindow);
    window->show();
    auto *source = window->findChild<QLineEdit *>("PayloadUrlEdit");
    source->setText(fixturePath + "/payload.bin");
    window->findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window->findChild<QPushButton *>("PayloadExtractButton");
    extract->click();
    QTRY_VERIFY(entered->load());
    auto *watcher = window->findChild<QFutureWatcherBase *>();
    QVERIFY(watcher);
    const auto future = static_cast<QFutureWatcher<PayloadExtractionResult> *>(watcher)->future();
    if (action == "change-source") source->setText(fixturePath + "/next.zip");
    else if (action == "close") window->close();
    else window.reset();
    gate->release();
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 5000);
    if (window) {
        QTRY_VERIFY(extract->isEnabled());
        QCOMPARE(window->findChild<QListView *>("PayloadZipList")->model()->rowCount(), 0);
        if (action == "close") QVERIFY(!window->isVisible());
    }
    QVERIFY(!audit().contains(QStringLiteral("payload-dumper-go")));
    QVERIFY(!QFile::exists(output.path() + "/boot.img"));
    QVERIFY(lastMessage.isEmpty());
    if (action == "change-source") {
        PayloadWindow::setLocalProbeHookForTest({});
        extract->click();
        QTRY_VERIFY(window->findChild<QPushButton *>("PayloadZipSelectAll")->isEnabled());
        auto *model = window->findChild<QListView *>("PayloadZipList")->model();
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 0).data(Qt::AccessibleTextRole).toString(), QStringLiteral("next.img"));
    }
}

void DeviceOperationTests::payloadLargeZipBuildYieldsAndPreservesSelection()
{
    constexpr int entryCount = 4096;
    QVector<QPair<QByteArray, QByteArray>> entries;
    for (int i = 0; i < entryCount; ++i)
        entries.append({QByteArray("folder/item-") + QByteArray::number(i) + ".img", "data"});
    QVERIFY(putFile(fixturePath + "/large.zip", storedZip(entries)));
    QWidget host;
    host.setFixedSize(UIHelper::ControlCenterWidth, UIHelper::ControlCenterHeight);
    auto *layout = new QVBoxLayout(&host);
    PayloadWindow window(&host);
    layout->addWidget(&window);
    host.show();
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    auto *all = window.findChild<QPushButton *>("PayloadZipSelectAll");
    auto *clear = window.findChild<QPushButton *>("PayloadZipClear");
    auto *panel = window.findChild<QWidget *>("PayloadZipPanel");
    auto *list = window.findChild<QListView *>("PayloadZipList");
    QVERIFY(list);
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/large.zip");
    bool inputDelivered = false;
    QTimer::singleShot(0, &window, [&] { inputDelivered = true; });
    extract->click();
    QTRY_VERIFY(inputDelivered);
    QTRY_VERIFY_WITH_TIMEOUT(panel->isVisible() && all->isEnabled(), 30000);
    QCOMPARE(list->model()->rowCount(), entryCount);
    QCOMPARE(window.findChildren<QWidget *>("PayloadZipRow").size(), 0);
    QVERIFY(list->uniformItemSizes());
    QVERIFY(!extract->isEnabled()); QVERIFY(!clear->isEnabled());
    all->click();
    QVERIFY(extract->isEnabled()); QVERIFY(clear->isEnabled());
    QVERIFY(window.findChild<QLabel *>("PayloadZipCount")->text().contains("4096"));
    QVERIFY(window.findChild<QLabel *>("PayloadZipTotal")->text().contains("16.0 KB"));
    const QModelIndex last = list->model()->index(entryCount - 1, 0);
    list->scrollTo(last);
    QTRY_VERIFY(list->viewport()->rect().contains(list->visualRect(last).center()));
    QCOMPARE(last.data(Qt::ToolTipRole).toString(), QString("folder/item-4095.img"));
    QTest::mouseClick(list->viewport(), Qt::RightButton, Qt::NoModifier, list->visualRect(last).center());
    QCOMPARE(last.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualRect(last).center());
    QCOMPARE(last.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
    QVERIFY(window.findChild<QLabel *>("PayloadZipCount")->text().contains("4095"));
    list->setCurrentIndex(last); list->setFocus();
    QTest::keyClick(list, Qt::Key_Space);
    QCOMPARE(last.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    clear->click();
    QVERIFY(!extract->isEnabled()); QVERIFY(!clear->isEnabled()); QVERIFY(all->isEnabled());
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/next.zip");
    QCOMPARE(list->model()->rowCount(), 0);
    QVERIFY(!panel->isVisible());
}

void DeviceOperationTests::payloadZipBuildCancellation_data()
{
    QTest::addColumn<bool>("closeWindow");
    QTest::newRow("change-source") << false;
    QTest::newRow("close") << true;
}

void DeviceOperationTests::payloadZipBuildCancellation()
{
    QFETCH(bool, closeWindow);
    QVector<QPair<QByteArray, QByteArray>> entries;
    for (int i = 0; i < 4096; ++i)
        entries.append({QByteArray("item-") + QByteArray::number(i) + ".img", "data"});
    QVERIFY(putFile(fixturePath + "/large.zip", storedZip(entries)));
    auto entered = QSharedPointer<std::atomic_bool>::create(false);
    auto gate = QSharedPointer<QSemaphore>::create();
    PayloadWindow::setLocalProbeHookForTest([entered, gate] {
        entered->store(true); gate->tryAcquire(1, 5000);
    });
    const auto release = qScopeGuard([gate] {
        gate->release(10); PayloadWindow::setLocalProbeHookForTest({});
    });
    PayloadWindow window;
    window.show();
    auto *source = window.findChild<QLineEdit *>("PayloadUrlEdit");
    auto *list = window.findChild<QListView *>("PayloadZipList");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    source->setText(fixturePath + "/large.zip");
    extract->click();
    QTRY_VERIFY(entered->load());
    QVERIFY(!extract->isEnabled());
    QCOMPARE(list->model()->rowCount(), 0);
    if (closeWindow) window.close();
    else source->setText(fixturePath + "/another.zip");
    gate->release();
    QTRY_VERIFY(extract->isEnabled());
    QCOMPARE(list->model()->rowCount(), 0);
    QVERIFY(!window.findChild<QWidget *>("PayloadZipPanel")->isVisible());
    if (closeWindow) QVERIFY(!window.isVisible());
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadWindowRendersNativeSurface()
{
    if (QGuiApplication::platformName() != QStringLiteral("windows")) {
        qInfo("Native rendering check runs only on the windows platform");
        return;
    }
    PayloadWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 5000));
    QTest::qWait(100);
    const QPixmap shot = window.grab();
    QVERIFY(!shot.isNull());
    QVERIFY2(shot.width() >= UIHelper::DrawerWidth,
             qPrintable(QString("Native payload width: %1").arg(shot.width())));
    QVERIFY(shot.height() >= 200);
    const QString directory = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!directory.isEmpty()) {
        QVERIFY(QDir().mkpath(directory));
        QVERIFY(shot.save(directory + "/payload-safety.png"));
    }
}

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

void DeviceOperationTests::ougaSingleWindowAndLease()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OugaFlash]->click();
    auto first = repair.ougaWindow;
    QVERIFY(first);
    repair.buttons[RepairWindow::OugaFlash]->click();
    QCOMPARE(repair.ougaWindow, first);
    QVERIFY(repair.toolWorkspace);
    QVERIFY(first->parentWidget());
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    QVERIFY(!repair.toolWorkspace->parentWidget());
    int workspaceWindows = 0;
    for (QWidget *widget : QApplication::topLevelWidgets())
        if (qobject_cast<ToolWorkspaceWindow *>(widget)) ++workspaceWindows;
    QCOMPARE(workspaceWindows, 1);
    auto *contentView = static_cast<ScaledWindowContent *>(
        repair.toolWorkspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QVERIFY(QTest::qWaitForWindowExposed(repair.toolWorkspace));
    auto *afterSales = first->findChild<QCheckBox *>("AfterSalesPackageModeCheckBox");
    QVERIFY(afterSales);
    afterSales->setChecked(true);
    const QPoint dropPoint = contentView->viewport()->mapFrom(repair.toolWorkspace,
        contentView->mapFromContent(first, QPoint(2, 2)));
    QMimeData folder;
    folder.setUrls({QUrl::fromLocalFile(fixturePath)});
    QDragEnterEvent enter(dropPoint, Qt::CopyAction, &folder, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(contentView->viewport(), &enter);
    QVERIFY(enter.isAccepted());
    QDragMoveEvent move(dropPoint, Qt::CopyAction, &folder, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(contentView->viewport(), &move);
    QVERIFY(move.isAccepted());
    QDragLeaveEvent leave;
    QApplication::sendEvent(contentView->viewport(), &leave);
    QObject operation(first);
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(DeviceOperationLease::acquire(&operation));
    QVERIFY(repair.hasActiveOugaTask());
    repair.show();
    QVERIFY(repair.close());
    QVERIFY(!repair.isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &operation);
    QVERIFY(!repair.toolWorkspace->closeTool(first));
    repair.toolWorkspace->showMinimized();
    QVERIFY(DeviceOperationLease::busyFor(&repair));
    DeviceOperationLease::release(&operation);
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(repair.toolWorkspace->closeTool(first));
}

void DeviceOperationTests::toolWorkspaceTabsKeepToolState()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QVERIFY(!repair.toolWorkspace);
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    auto *workspace = repair.toolWorkspace;
    QVERIFY(workspace);
    auto *tabs = workspace->findChild<QTabBar *>("toolWorkspaceTabs");
    auto *pages = workspace->findChild<QStackedWidget *>("toolWorkspacePages");
    QVERIFY(tabs);
    QVERIFY(pages);
    QCOMPARE(tabs->count(), 1);
    QVERIFY(!repair.ougaWindow);
    QVERIFY(!repair.openListWindow);
    QVERIFY(!repair.visualWindow);
    auto *xiaomi = repair.xiaomiWindow;
    auto *path = xiaomi->findChild<QLineEdit *>("XiaomiFlashScriptPathTextBox");
    auto *keep = xiaomi->findChild<QRadioButton *>("KeepDataCheckBox");
    auto *log = xiaomi->findChild<QPlainTextEdit *>("XiaomiFlashLogTextBox");
    QVERIFY(path);
    QVERIFY(keep);
    QVERIFY(log);
    auto *contentView = static_cast<ScaledWindowContent *>(
        workspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QVERIFY(QTest::qWaitForWindowExposed(workspace));
    const auto clickContent = [contentView, workspace](QWidget *widget, const QPoint &point) {
        QTest::mouseClick(contentView->viewport(), Qt::LeftButton, Qt::NoModifier,
            contentView->viewport()->mapFrom(workspace, contentView->mapFromContent(widget, point)));
    };
    clickContent(path, path->rect().center());
    QVERIFY(path->hasFocus());
    QTest::keyClicks(contentView, "D:/roms/keep-this-selection");
    clickContent(keep, QPoint(10, keep->height() / 2));
    QVERIFY(keep->isChecked());
    log->appendPlainText("retained log entry");

    repair.buttons[RepairWindow::OugaFlash]->click();
    repair.buttons[RepairWindow::OpenList]->click();
    repair.buttons[RepairWindow::VisualFlash]->click();
    QCOMPARE(repair.toolWorkspace, workspace);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.visualWindow));
    QTRY_COMPARE_WITH_TIMEOUT(repair.visualWindow->m_model->rowCount(), 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!repair.visualWindow->isBusy(), 5000);
    for (QWidget *page : {static_cast<QWidget *>(xiaomi),
                          static_cast<QWidget *>(repair.ougaWindow),
                          static_cast<QWidget *>(repair.openListWindow),
                          static_cast<QWidget *>(repair.visualWindow)}) {
        QVERIFY(!page->isWindow());
        QCOMPARE(page->window()->parentWidget(), static_cast<QWidget *>(workspace));
        QVERIFY(repair.ownsToolWindow(page));
        clickContent(tabs, tabs->tabRect(workspace->indexOf(page)).center());
        QCoreApplication::processEvents();
        QCOMPARE(pages->currentWidget(), page);
        QVERIFY(page->isVisible());
        // Deferred legacy show handlers must not move an embedded page to screen coordinates.
        QCOMPARE(page->pos(), QPoint(0, 0));
        QCOMPARE(page->size(), pages->size());
    }
    QVERIFY(repair.ownsToolWindow(workspace));
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(xiaomi));
    QCOMPARE(path->text(), QString("D:/roms/keep-this-selection"));
    QVERIFY(keep->isChecked());
    QVERIFY(log->toPlainText().contains("retained log entry"));
    const QPointer<XiaomiFlashWindow> retained(xiaomi);
    QWidget *closeSlot = tabs->tabButton(workspace->indexOf(xiaomi), QTabBar::RightSide);
    QVERIFY(closeSlot);
    auto *closeButton = closeSlot->findChild<QToolButton *>();
    QVERIFY(closeButton);
    clickContent(closeButton, closeButton->rect().center());
    QCOMPARE(workspace->indexOf(xiaomi), -1);
    QCOMPARE(tabs->count(), 3);
    QVERIFY(retained);
    QVERIFY(!xiaomi->isVisible());
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(repair.xiaomiWindow, xiaomi);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(xiaomi));
    QCOMPARE(path->text(), QString("D:/roms/keep-this-selection"));
    QVERIFY(keep->isChecked());
    QVERIFY(log->toPlainText().contains("retained log entry"));
    QVERIFY(workspace->close());
    QVERIFY(!workspace->isVisible());
    repair.buttons[RepairWindow::OugaFlash]->click();
    QCOMPARE(repair.toolWorkspace, workspace);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.ougaWindow));
    QVERIFY(workspace->isVisible());
    if (QGuiApplication::platformName() == QStringLiteral("windows")) {
        QVERIFY(QTest::qWaitForWindowExposed(workspace, 5000));
        QTest::qWait(100);
        const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (!snapshots.isEmpty()) {
            QVERIFY(QDir().mkpath(snapshots));
            QVERIFY(workspace->grab().save(snapshots + "/tool-workspace-four-tabs.png"));
        }
    }
}

void DeviceOperationTests::wholeUiScalingPreservesToolLayouts()
{
    QScreen *screen = QGuiApplication::primaryScreen();
    QVERIFY(screen);
    const qreal originalFactor = screen->devicePixelRatio();
    const auto restoreScale = qScopeGuard([screen, originalFactor] {
        ScreenScaling::applyFactor(screen, originalFactor);
    });
    ScreenScaling::applyFactor(screen, 1);
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));

    MenuWidget menu;
    menu.show();
    QVERIFY(QTest::qWaitForWindowExposed(&menu));
    QCOMPARE(menu.size(), QSize(281, 429));
    QCOMPARE(menu.contentView->content()->size(), QSize(296, 452));
    const auto clickMenu = [&menu](QWidget *widget) {
        QTest::mouseClick(menu.contentView->viewport(), Qt::LeftButton, Qt::NoModifier,
            menu.contentView->viewport()->mapFrom(&menu,
                menu.contentView->mapFromContent(widget, widget->rect().center())));
    };
    clickMenu(menu.buttons[MenuWidget::RepairTools]);
    auto *repair = menu.repairWindow;
    QVERIFY(repair);
    QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(repair));
    QTest::keyClick(menu.contentView, Qt::Key_Escape);
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QVERIFY(!menu.isVisible());
    menu.show();
    QVERIFY(QTest::qWaitForWindowExposed(&menu));
    clickMenu(menu.buttons[MenuWidget::RepairTools]);
    QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(repair));
    for (auto action : {RepairWindow::OugaFlash, RepairWindow::XiaomiFlash,
                        RepairWindow::OpenList, RepairWindow::VisualFlash})
        repair->buttons[action]->click();
    auto *workspace = repair->toolWorkspace;
    QVERIFY(workspace);
    auto *tabs = workspace->findChild<QTabBar *>("toolWorkspaceTabs");
    auto *pages = workspace->findChild<QStackedWidget *>("toolWorkspacePages");
    QVERIFY(tabs);
    QVERIFY(pages);
    QCOMPARE(tabs->count(), 4);
    QVERIFY(QTest::qWaitForWindowExposed(workspace));
    auto *contentView = static_cast<ScaledWindowContent *>(
        workspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QCOMPARE(workspace->size(), contentView->content()->size() * 0.90);
    QTRY_COMPARE_WITH_TIMEOUT(repair->visualWindow->m_model->rowCount(), 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!repair->visualWindow->isBusy(), 5000);
    auto *refresh = repair->openListWindow->findChild<QPushButton *>("openListRefresh");
    QVERIFY(refresh);
    // Capture stable content, after the offline listing request finishes.
    QTRY_VERIFY_WITH_TIMEOUT(refresh->isEnabled(), 5000);
    QTest::mouseMove(menu.contentView->viewport(), QPoint(0, 0));
    QTest::qWait(100);

    struct LayoutSnapshot {
        QWidget *root;
        QString name;
        QSize size;
        QHash<QWidget *, QRect> geometry;
        QHash<QWidget *, QFont> font;
        QHash<QWidget *, int> fontPixels;
        QHash<QPushButton *, QSize> icons;
    };
    QList<LayoutSnapshot> layouts;
    const QList<QWidget *> roots = {&menu, &menu, repair->ougaWindow, repair->xiaomiWindow,
                                    repair->openListWindow, repair->visualWindow};
    const QStringList names = {"menu-home", "menu-repair", "ouga", "xiaomi", "openlist", "visual-flash"};
    for (int i = 0; i < roots.size(); ++i) {
        QWidget *root = roots.at(i);
        if (root == &menu) {
            if (i == 0) menu.showHome();
            else menu.buttons[MenuWidget::RepairTools]->click();
        } else {
            QCOMPARE(root->minimumSize(), QSize(779, 656));
            tabs->setCurrentIndex(workspace->indexOf(root));
        }
        QCoreApplication::processEvents();
        QTest::qWait(30);
        LayoutSnapshot baseline;
        baseline.root = root;
        baseline.name = names.at(i);
        baseline.size = root->size();
        for (QWidget *child : root->findChildren<QWidget *>()) {
            if (!child->isVisibleTo(root)) continue;
            baseline.geometry.insert(child, child->geometry());
            baseline.font.insert(child, child->font());
            baseline.fontPixels.insert(child, QFontInfo(child->font()).pixelSize());
            if (auto *button = qobject_cast<QPushButton *>(child))
                baseline.icons.insert(button, button->iconSize());
        }
        layouts.append(baseline);
    }
    const QSize workspaceSize = workspace->size();
    const QRect tabsGeometry = tabs->geometry();
    const QRect pagesGeometry = pages->geometry();
    const auto closeGeometry = [](const QRect &actual, const QRect &expected) {
        return qAbs(actual.x() - expected.x()) <= 1 && qAbs(actual.y() - expected.y()) <= 1
            && qAbs(actual.width() - expected.width()) <= 1
            && qAbs(actual.height() - expected.height()) <= 1;
    };
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty()) QVERIFY(QDir().mkpath(snapshots));
    const QList<QSize> resolutions = {QSize(1366, 768), QSize(1920, 1080),
        QSize(2560, 1440), QSize(3840, 2160), QSize(1920, 1080), QSize(1536, 864)};
    int step = 0;
    for (const QSize &resolution : resolutions) {
        const qreal factor = ScreenScaling::factorForSize(resolution);
        ScreenScaling::applyFactor(screen, factor);
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QVERIFY(qAbs(menu.devicePixelRatioF() - factor) < 0.000001);
        QVERIFY(qAbs(workspace->devicePixelRatioF() - factor) < 0.000001);
        QVERIFY(closeGeometry(QRect(QPoint(), workspace->size()), QRect(QPoint(), workspaceSize)));
        QVERIFY(closeGeometry(tabs->geometry(), tabsGeometry));
        QVERIFY(closeGeometry(pages->geometry(), pagesGeometry));
        QCOMPARE(menu.minimumSize(), QSize(281, 429));
        QCOMPARE(menu.maximumSize(), QSize(281, 429));
#ifdef Q_OS_WIN
        // Check the actual native client, not just Qt's logical geometry.
        for (QWidget *window : {static_cast<QWidget *>(&menu), static_cast<QWidget *>(workspace)}) {
            RECT client;
            QVERIFY(GetClientRect(reinterpret_cast<HWND>(window->winId()), &client));
            QVERIFY(qAbs(int(client.right - client.left) - qRound(window->width() * factor)) <= 1);
            QVERIFY(qAbs(int(client.bottom - client.top) - qRound(window->height() * factor)) <= 1);
            const QSize designSize = window == &menu ? QSize(281, 429) : workspaceSize;
            // Preserve the original screen share at 1080p / 125%, including after
            // scaling back down. Allow fractional native rounding and 1366:768's
            // small departure from 16:9 without accepting a logical-size change.
            QVERIFY(qAbs(qreal(client.right - client.left) / resolution.width()
                - designSize.width() / 1536.0) <= 3.0 / resolution.width());
            QVERIFY(qAbs(qreal(client.bottom - client.top) / resolution.height()
                - designSize.height() / 864.0) <= 3.0 / resolution.height());
        }
#endif
        for (const auto &baseline : layouts) {
            QWidget *root = baseline.root;
            if (root == &menu) {
                if (baseline.name == "menu-home") menu.showHome();
                else menu.buttons[MenuWidget::RepairTools]->click();
                QCoreApplication::processEvents();
            } else {
                tabs->setCurrentIndex(workspace->indexOf(root));
                QCoreApplication::processEvents();
                QTest::qWait(20);
                QCOMPARE(pages->currentWidget(), root);
                QCOMPARE(root->parentWidget(), static_cast<QWidget *>(pages));
            }
            QVERIFY(closeGeometry(QRect(QPoint(), root->size()), QRect(QPoint(), baseline.size)));
            for (auto it = baseline.geometry.cbegin(); it != baseline.geometry.cend(); ++it) {
                QWidget *child = it.key();
                QVERIFY2(closeGeometry(child->geometry(), it.value()),
                         qPrintable(QString("%1/%2 (%3) geometry changed at scale %4: %5,%6 %7x%8, expected %9,%10 %11x%12")
                             .arg(baseline.name, child->objectName(), child->metaObject()->className()).arg(factor)
                             .arg(child->x()).arg(child->y()).arg(child->width()).arg(child->height())
                             .arg(it.value().x()).arg(it.value().y()).arg(it.value().width()).arg(it.value().height())));
                QCOMPARE(child->font(), baseline.font.value(child));
                QCOMPARE(QFontInfo(child->font()).pixelSize(), baseline.fontPixels.value(child));
            }
            for (auto it = baseline.icons.cbegin(); it != baseline.icons.cend(); ++it) {
                QPushButton *button = it.key();
                QCOMPARE(button->iconSize(), it.value());
                if (root == &menu) {
                    const QPoint topLeft = menu.contentView->mapFromContent(button, QPoint());
                    const QPoint bottomRight = menu.contentView->mapFromContent(button, button->rect().bottomRight());
                    QVERIFY2(menu.contentView->viewport()->rect().contains(QRect(topLeft, bottomRight)),
                             qPrintable(baseline.name + '/' + button->objectName()));
                } else {
                    const QRect bounds(button->mapTo(root, QPoint()), button->size());
                    QVERIFY2(root->rect().contains(bounds), qPrintable(baseline.name + '/' + button->objectName()));
                }
            }
            // Tables and logs retain their own scrolling; the page itself stays in the stack.
            for (QWidget *child : root->findChildren<QWidget *>()) {
                if (!qobject_cast<QTableView *>(child) && !qobject_cast<QPlainTextEdit *>(child)) continue;
                for (QWidget *ancestor = child->parentWidget(); ancestor && ancestor != root;
                     ancestor = ancestor->parentWidget())
                    QVERIFY(!qobject_cast<QScrollArea *>(ancestor));
            }
            const QPixmap snapshot = root->grab();
            QVERIFY(qAbs(snapshot.width() - qRound(root->width() * factor)) <= 1);
            QVERIFY(qAbs(snapshot.height() - qRound(root->height() * factor)) <= 1);
            QVERIFY(qAbs(snapshot.devicePixelRatioF() - factor) < 0.000001);
            if (!snapshots.isEmpty())
                QVERIFY(snapshot.save(QString("%1/%2-scale-%3-step-%4.png")
                    .arg(snapshots, baseline.name).arg(qRound(factor * 1000)).arg(step)));
        }
        ++step;
    }
}

void DeviceOperationTests::toolWorkspaceProtectsHiddenFlashTask()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OugaFlash]->click();
    repair.buttons[RepairWindow::OpenList]->click();
    auto *workspace = repair.toolWorkspace;
    auto *pages = workspace->findChild<QStackedWidget *>("toolWorkspacePages");
    QVERIFY(pages);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.openListWindow));
    QVERIFY(!repair.ougaWindow->isVisible());
    QObject operation(repair.ougaWindow);
    QVERIFY(DeviceOperationLease::acquire(&operation));
    const auto release = qScopeGuard([&operation] { DeviceOperationLease::release(&operation); });
    QVERIFY(repair.hasActiveOugaTask());
    QVERIFY(!workspace->closeTool(repair.ougaWindow));
    QVERIFY(!workspace->close());
    QVERIFY(workspace->isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &operation);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.openListWindow));
    DeviceOperationLease::release(&operation);
    QVERIFY(workspace->closeTool(repair.ougaWindow));
    QVERIFY(workspace->close());
}

void DeviceOperationTests::toolWorkspaceAllowsBackgroundOpenList()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OpenList]->click();
    auto *workspace = repair.toolWorkspace;
    auto *page = repair.openListWindow;
    QObject installer(page);
    installer.setProperty(DeviceOperationLease::ApplicationExitExemptProperty, true);
    QVERIFY(DeviceOperationLease::acquire(&installer));
    const auto release = qScopeGuard([&installer] { DeviceOperationLease::release(&installer); });
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(workspace->closeTool(page));
    QVERIFY(!workspace->isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &installer);
    repair.buttons[RepairWindow::OpenList]->click();
    QCOMPARE(repair.openListWindow, page);
    QVERIFY(workspace->close());
    QCOMPARE(DeviceOperationLease::owner(), &installer);
}

void DeviceOperationTests::toolWorkspaceProtectsRetainedPage()
{
    ToolWorkspaceWindow workspace(nullptr);
    auto *page = new QWidget;
    auto *other = new QWidget;
    bool busy = false;
    workspace.openTool(page, QString("retained"), QIcon(), [&busy] { return busy; });
    workspace.openTool(other, QString("visible"), QIcon());
    QVERIFY(workspace.closeTool(page));
    busy = true;
    QVERIFY(!workspace.close());
    QVERIFY(workspace.isVisible());
    busy = false;
    QVERIFY(workspace.close());
}

void DeviceOperationTests::repairToolsEmbeddedPage_data()
{
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

void DeviceOperationTests::repairToolsEmbeddedPage()
{
    QFETCH(bool, dark);
    const QPalette originalPalette = qApp->palette();
    const auto restorePalette = qScopeGuard([originalPalette] { qApp->setPalette(originalPalette); });
    QPalette theme = originalPalette;
    theme.setColor(QPalette::Window, dark ? QColor("#232a30") : QColor("#ffffff"));
    qApp->setPalette(theme);
    const auto visiblePages = [](QStackedWidget *stack) {
        QList<QWidget *> visible;
        for (int i = 0; i < stack->count(); ++i)
            if (stack->widget(i)->isVisible()) visible.append(stack->widget(i));
        return visible;
    };
    MenuWidget menu;
    menu.show();
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{menu.homePage});
    menu.buttons[MenuWidget::RepairTools]->click();
    auto *repair = menu.repairWindow;
    QVERIFY(repair);
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{repair});
    QCOMPARE(repair->buttons.size(), 8);
    QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(repair));
    QCOMPARE(menu.pageTitle->text(), QString("秋白工作室"));
    QCOMPARE(menu.size(), QSize(281, 429));
    QVERIFY(!repair->isWindow());
    QTest::qWait(100);
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshots));
        QVERIFY(menu.grab().save(snapshots + (dark ? "/repair-embedded-dark.png" : "/repair-embedded-light.png")));
    }
    menu.backButton->click();
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{menu.homePage});
    menu.buttons[MenuWidget::RepairTools]->click();
    QCOMPARE(menu.repairWindow, repair);
    QCoreApplication::processEvents();
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{repair});
    menu.backButton->click();
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{menu.homePage});
}

void DeviceOperationTests::hiddenEmbeddedPageReturnsHome()
{
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::RepairTools]->click();
    menu.repairWindow->hide();
    QTRY_COMPARE(menu.pages->currentWidget(), menu.homePage);
    QVERIFY(menu.homePage->isVisible());
    QVERIFY(!menu.header->isVisible());
}

void DeviceOperationTests::xiaomiMenuAndSingleWindow()
{
    RepairWindow repair;
    QCOMPARE(repair.buttons.size(), 8);
    QCOMPARE(repair.buttons[RepairWindow::OpenList]->text(), QString("Openlist"));
    QCOMPARE(int(RepairWindow::OpenList), int(RepairWindow::XiaomiFlash) + 1);
    QCOMPARE(repair.buttons[RepairWindow::OugaFlash]->text(), QString("欧加线刷"));
    QCOMPARE(repair.buttons[RepairWindow::XiaomiFlash]->text(), QString("小米线刷"));
    QCOMPARE(int(RepairWindow::XiaomiFlash), int(RepairWindow::OugaFlash) + 1);
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    auto first = repair.xiaomiWindow;
    QVERIFY(first);
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    QVERIFY(first->isVisible());
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(repair.xiaomiWindow, first);
    QObject operation(first);
    QVERIFY(DeviceOperationLease::acquire(&operation));
    QVERIFY(repair.hasActiveOugaTask());
    repair.show();
    QVERIFY(repair.close());
    QVERIFY(!repair.isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &operation);
    QVERIFY(!repair.toolWorkspace->closeTool(first));
    DeviceOperationLease::release(&operation);
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(repair.toolWorkspace->closeTool(first));
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(repair.xiaomiWindow, first);
    QVERIFY(first->isVisible());
}
void DeviceOperationTests::visualFlashMenuAndSingleWindow()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QCOMPARE(repair.buttons.size(), 8);
    QCOMPARE(repair.buttons[RepairWindow::VisualFlash]->text(), QString("可视刷写"));
    QCOMPARE(int(RepairWindow::VisualFlash), int(RepairWindow::OpenList) + 1);

    repair.buttons[RepairWindow::VisualFlash]->click();
    auto first = repair.visualWindow;
    QVERIFY(first);
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    QVERIFY(first->isVisible());
    QCOMPARE(first->windowTitle(), QString("秋白工作室 · 可视刷写"));

    repair.buttons[RepairWindow::VisualFlash]->click();
    QCOMPARE(repair.visualWindow, first);
    // 表头必须完整落在视口内：固定列 + 拉伸列不能把「本地镜像 / 状态」挤出可见区域。
    auto *table = first->findChild<QTableView *>(QStringLiteral("VisualFlashPartitionTable"));
    QVERIFY(table);
    QVERIFY2(table->horizontalHeader()->length() <= table->viewport()->width() + 1,
             qPrintable(QStringLiteral("表头宽度 %1 超出视口 %2")
                            .arg(table->horizontalHeader()->length())
                            .arg(table->viewport()->width())));

    // 自动读表走伪 adb 的分区表输出；勾选后模型必须能读回 Checked。
    QTRY_VERIFY_WITH_TIMEOUT(table->model()->rowCount() == 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!first->isBusy(), 5000);

    bool systemMounted = false;
    bool bootMounted = true;
    for (const auto &entry : first->m_model->entries()) {
        if (entry.name == QStringLiteral("system")) systemMounted = entry.mounted;
        if (entry.name == QStringLiteral("boot_a")) bootMounted = entry.mounted;
    }
    QVERIFY(systemMounted);
    QVERIFY(!bootMounted);

    // slot_metadata 与整盘节点 sda 在解析阶段被忽略，逻辑分区 system 保留。
    QVERIFY(!first->findChild<QCheckBox *>(QStringLiteral("VisualFlashPhysicalOnlyCheckBox")));

    auto *backupAll = first->findChild<QPushButton *>(
        QStringLiteral("VisualFlashBackupAllButton"));
    QVERIFY(backupAll);
    QVERIFY(backupAll->isEnabled());
    const QModelIndex checkIndex = table->model()->index(0, PartitionTableModel::SelectColumn);
    QVERIFY(table->model()->setData(checkIndex, Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(table->model()->data(checkIndex, Qt::CheckStateRole).toInt(), int(Qt::Checked));

    // operation 是 first 的子对象，必须在其作用域结束后再销毁窗口，
    // 否则 deleteChildren 会重复释放栈上的 QObject。
    {
        QObject operation(first);
        QVERIFY(DeviceOperationLease::acquire(&operation));
        QVERIFY(repair.hasActiveOugaTask());
        QVERIFY(!repair.toolWorkspace->closeTool(first));
        DeviceOperationLease::release(&operation);
    }
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(repair.toolWorkspace->closeTool(first));
    repair.visualWindow = nullptr;
    delete first;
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

void DeviceOperationTests::instanceLockExcludesOtherProcess()
{
    const QString lockPath = fixturePath + "/orange-tools.instance.lock";
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    QVERIFY(lock.tryLock(0));
    QProcess probe;
    probe.setWorkingDirectory(fixturePath);
    probe.start(ResourceExtractor::getAdbPath(), {"--instance-lock-probe", lockPath});
    QVERIFY(probe.waitForFinished(5000));
    QCOMPARE(probe.exitStatus(), QProcess::NormalExit);
    QCOMPARE(probe.exitCode(), 73);
    QVERIFY(QFile::exists(lockPath));
    lock.unlock();
    probe.start(ResourceExtractor::getAdbPath(), {"--instance-lock-probe", lockPath});
    QVERIFY(probe.waitForFinished(5000));
    QCOMPARE(probe.exitCode(), 0);
    QVERIFY(!QFile::exists(lockPath));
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

void DeviceOperationTests::init()
{
    fixture.reset(new QTemporaryDir(QDir::tempPath() + "/OrangeOperationTests-XXXXXX"));
    QVERIFY(fixture->isValid());
    fixture->setAutoRemove(false); // Keep test evidence for manual cleanup.
    fixturePath = fixture->path();
    fastbootOverride.clear();
    adbOverride.clear();
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), ResourceExtractor::getAdbPath()));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), ResourceExtractor::getFastbootPath()));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/scrcpy.exe"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/payload-dumper-go.exe"));
    QFile::remove(fixturePath + "/payload-behavior.txt");
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    QVERIFY(putFile(fixturePath + "/behavior.txt", "hang"));
    messages = 0;
    lastMessage.clear();
    connect(&messageCloser, &QTimer::timeout, this, [this]() {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
            if (auto *message = qobject_cast<QMessageBox *>(widget)) {
                if (message->isVisible()) { ++messages; lastMessage = message->text(); message->accept(); }
            }
        }
    });
    messageCloser.start(10);
}

void DeviceOperationTests::cleanup()
{
    QTRY_VERIFY_WITH_TIMEOUT(!ConfigIoService::hasPendingTasks(), 20000);
    messageCloser.stop();
    disconnect(&messageCloser, nullptr, this, nullptr);
    auto *manager = DeviceManager::instance();
    const bool sessionLeaked = manager->consoleSessionActive();
    if (sessionLeaked) manager->endConsoleSession(nullptr);
    if (manager->manuallyPaused()) manager->setManualPause(false);
    manager->stopMonitoring();
    ProcessTestSupport::stopAllProcesses();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(manager->m_fullModeRefCount, 0);
    // Native tool windows are released after their retained launcher is deleted.
    QTRY_COMPARE(manager->m_adbOnlyRefCount, 0);
    QTRY_COMPARE(manager->m_connectionRefCount, 0);
    manager->m_isPaused = false;
    manager->m_isChecking = false;
    manager->setDetectedDevice(DeviceManager::None, {});
    manager->m_snapshot = {};
    PayloadWindow::setOutputRootForTest(QString());
    PayloadWindow::setLocalProbeHookForTest({});
    fixture.reset();
    QVERIFY2(!sessionLeaked, "CMD console session leaked across tests");
}

void DeviceOperationTests::awaitFastboot(DeviceCheckWindow &window)
{
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::Fastboot, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_isChecking, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->m_infoProcess->state(), QProcess::NotRunning, 5000);
    DeviceManager::instance()->m_checkTimer->stop();
    window.updateUIForMode(DeviceManager::Fastboot);
}

void DeviceOperationTests::awaitAdb(DeviceCheckWindow &window)
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_isChecking, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    DeviceManager::instance()->m_checkTimer->stop();
    window.updateUIForMode(DeviceManager::ADB);
}

bool DeviceOperationTests::awaitFlashStarted(DeviceCheckWindow &window)
{
    // 预检 getvar 会先短暂占用 currentProcess，必须等真正的 flash 阶段，
    // 否则测试会捕获探测进程或在进程切换时解引用空指针。
    const bool reachedFlash = QTest::qWaitFor([this]() {
        return QFile::exists(fixturePath + "/flash-started.txt");
    }, 5000);
    if (!reachedFlash) return false;
    return QTest::qWaitFor([&window]() {
        return window.flashController->currentProcess && window.flashController->currentProcess->state() == QProcess::Running;
    }, 5000);
}

bool DeviceOperationTests::writeFakeCmdBat()
{
    return putFile(fixturePath + "/CMD.bat",
                   "@echo off\r\nping -n 60 127.0.0.1 >nul\r\n");
}

int DeviceOperationTests::deviceCommandCount() const
{
    int count = 0;
    for (const QString &file : QDir(fixturePath).entryList({"command-*.json"}, QDir::Files)) {
        const QJsonArray record = QJsonDocument::fromJson(
            readFile(fixturePath + "/" + file)).array();
        if (record.isEmpty()) continue;
        const QString tool = record.at(0).toString();
        if (tool == QStringLiteral("adb") || tool == QStringLiteral("fastboot")) ++count;
    }
    return count;
}

int DeviceOperationTests::scrcpyCommandCount() const
{
    int count = 0;
    for (const QString &file : QDir(fixturePath).entryList({"command-*.json"}, QDir::Files)) {
        const QJsonArray record = QJsonDocument::fromJson(
            readFile(fixturePath + "/" + file)).array();
        if (!record.isEmpty() && record.at(0).toString() == QStringLiteral("scrcpy")) ++count;
    }
    return count;
}

bool DeviceOperationTests::dropFiles(QWidget &window, const QList<QUrl> &urls)
{
    QMimeData mime;
    mime.setUrls(urls);
    QDragEnterEvent enter(QPoint(30, 80), Qt::CopyAction | Qt::MoveAction, &mime,
                          Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    if (!enter.isAccepted()) return false;
    if (enter.dropAction() != Qt::CopyAction) return false;
    QDropEvent drop(QPointF(30, 80), Qt::CopyAction | Qt::MoveAction, &mime,
                    Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

QList<QJsonArray> DeviceOperationTests::pushes() const
{
    QList<QJsonArray> result;
    for (const QFileInfo &file : QDir(fixturePath).entryInfoList({"command-*.json"}, QDir::Files)) {
        const QJsonArray command = QJsonDocument::fromJson(readFile(file.absoluteFilePath())).array();
        if (command.contains("push")) result.append(command);
    }
    return result;
}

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
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    DeviceManager::instance()->m_checkTimer->stop();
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
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    DeviceManager::instance()->m_checkTimer->stop();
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
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    DeviceManager::instance()->m_checkTimer->stop();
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(DeviceManager::instance()->m_isPaused);
    window.flashController->currentProcess->kill(); // 仅结束本测试的模拟进程，覆盖失败收尾。
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!manager->m_checkTimer->isActive());
    awaitFastboot(window);
    QCOMPARE(manager->m_fullModeRefCount, 1);
    window.show();
    QCOMPARE(manager->m_fullModeRefCount, 1);
    window.hide();
    QCOMPARE(manager->m_fullModeRefCount, 0);
    QVERIFY(!manager->m_checkTimer->isActive());
    const QString before = audit();
    QTest::qWait(1100);
    QCOMPARE(audit(), before);
    window.show();
    QCOMPARE(manager->m_fullModeRefCount, 1);
    QVERIFY(manager->m_checkTimer->isActive());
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
    QVERIFY(!manager->m_checkTimer->isActive());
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
    QVERIFY(DeviceManager::instance()->m_isPaused);
    delete window; // 模拟强制销毁/退出，不能遗留暂停或运行结束回调。
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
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
    QVERIFY(!DeviceManager::instance()->m_isPaused);
    QTRY_VERIFY(messages > 0);
}

void DeviceOperationTests::waitTimeoutReleasesOperation()
{
    DeviceCheckWindow window;
    awaitFastboot(window);
    DeviceManager::instance()->m_currentMode = DeviceManager::ADB;
    QVERIFY(window.beginOperation());
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    window.waitForFastbootMode();
    window.waitCounter = 39;
    QVERIFY(QMetaObject::invokeMethod(window.waitTimer, "timeout", Qt::DirectConnection));
    QVERIFY(!window.isOperationInProgress());
    QVERIFY(!window.waitTimer);
    QVERIFY(window.pendingFlashImage.isEmpty());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::fastbootDelayRemainsExclusive()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    window.waitForFastbootMode();
    QVERIFY(QMetaObject::invokeMethod(window.waitTimer, "timeout", Qt::DirectConnection));
    QVERIFY(!window.waitTimer);
    QVERIFY(window.isOperationInProgress());
    QVERIFY(!window.beginOperation());
    QVERIFY(window.close());
    QVERIFY(!window.isVisible());
    QVERIFY(!window.flashController->currentProcess);
    QTRY_VERIFY_WITH_TIMEOUT(window.flashController->currentProcess && window.flashController->currentProcess->state() == QProcess::Running, 4000);
    QVERIFY(DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::legacyWaitWorksWithApplicationLease()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceCheckWindow window;
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QVERIFY(window.beginOperation());
    QVERIFY(DeviceManager::instance()->m_isPaused);
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    // A completed fake ADB reboot makes the original fixture visible in Fastboot.
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    window.waitForFastbootMode();
    QVERIFY(!DeviceManager::instance()->m_isPaused);
    QVERIFY(DeviceOperationLease::owner() == &window);
    QVERIFY(awaitFlashStarted(window));
    QVERIFY(DeviceManager::instance()->m_isPaused);
    QTRY_VERIFY(audit().contains("[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"boot\",\"boot.img\"]"));
    window.flashController->currentProcess->kill(); // This is the isolated test executable, never a device command.
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::manualPauseAllowsFastbootWait()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceCheckWindow window;
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_isChecking, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_infoQueryActive, 5000);
    auto *manager = DeviceManager::instance();
    // Stop polling before pausing; manual pause must not prevent the mode-wait
    // from restarting read-only polling with its own lease owner.
    manager->m_checkTimer->stop();
    manager->setManualPause(true);
    QVERIFY(manager->manuallyPaused());
    QVERIFY(manager->m_isPaused);
    QVERIFY(window.canAcceptFileTransfer());
    QVERIFY(window.beginOperation());
    QVERIFY(!window.detectionPauseButton->isEnabled());
    window.pendingFlashPartition = "boot";
    window.pendingFlashImage = "boot.img";
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    window.waitForFastbootMode();
    QVERIFY(!manager->m_isPaused);
    QVERIFY(awaitFlashStarted(window));
    QVERIFY(manager->m_isPaused);
    QVERIFY(manager->manuallyPaused());

    const int commandsBefore = deviceCommandCount();
    window.finishOperation();
    QTRY_VERIFY(!window.isOperationInProgress());
    QVERIFY(manager->manuallyPaused());
    QVERIFY2(manager->m_isPaused, "finishOperation must not clear manual pause");
    QTest::qWait(1200);
    QCOMPARE(deviceCommandCount(), commandsBefore);

    manager->setManualPause(false);
    QVERIFY(!manager->m_isPaused);
    QTRY_VERIFY_WITH_TIMEOUT(deviceCommandCount() > commandsBefore, 4000);
}

void DeviceOperationTests::flashTransportErrorsAreNotAll121()
{
    DeviceCheckWindow window;
    window.flashController->pendingFlashPartition = "boot";
    window.flashController->flashStep = DeviceFlashController::FlashStep::Write;
    const auto transport = DeviceFlashController::FlashFailure::Transport;
    const QString disconnected = window.flashController->flashFailureMessage(transport,
        QStringLiteral("AdbWriteEndpointSync failed: device disconnected (31)"), false, false);
    QVERIFY(!disconnected.contains(QStringLiteral("Windows 错误 121")));
    const QString timeout = window.flashController->flashFailureMessage(transport,
        QStringLiteral("AdbWriteEndpointSync failed: (121)"), false, false);
    QVERIFY(timeout.contains(QStringLiteral("Windows 错误 121")));
    const QString appTimeout = window.flashController->flashFailureMessage(transport, QString(), false, true);
    QVERIFY(appTimeout.contains(QStringLiteral("应用已中止等待")));
    const QString waiting = window.flashController->flashFailureMessage(transport,
        QStringLiteral("< waiting for mock-serial >"), false, false);
    QVERIFY(waiting.contains(QStringLiteral("未连接到目标设备")));
}

void DeviceOperationTests::flashDiagnosticsKeepFirstFailure()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "no-adb"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int prompts = 0;
    window.flashRetryPromptForTest = [&prompts]() { return ++prompts == 1; };
    QVERIFY(window.beginOperation());
    window.performFlash("init_boot", "init_boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QVERIFY(window.flashController->firstCommandFailure.contains(QStringLiteral("fastboot flash init_boot")));
    QVERIFY(window.flashController->firstCommandFailure.contains(QStringLiteral("(121)")));
    QVERIFY(window.flashController->firstCommandFailure.contains(QStringLiteral("exit=1")));
    QVERIFY(window.lastFlashPromptTextForTest.contains(QStringLiteral("首次失败记录")));
    QVERIFY(window.lastFlashPromptTextForTest.contains(window.flashController->firstCommandFailure));
}

void DeviceOperationTests::interruptedMonitorPreventsFlash()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    auto *manager = DeviceManager::instance();
    manager->m_checkTimer->stop();
    QVERIFY(putFile(fixturePath + "/getvar-behavior.txt", "hang"));
    manager->updateDeviceInfo();
    QTRY_COMPARE(manager->m_infoProcess->state(), QProcess::Running);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 5000);
    QVERIFY(!QFile::exists(fixturePath + "/flash-started.txt"));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::externalFastbootBlocksLaterCommands_data()
{
    QTest::addColumn<int>("stage");
    QTest::newRow("preflight") << int(DeviceFlashController::FlashStep::ProductProbe);
    QTest::newRow("recovery") << int(DeviceFlashController::FlashStep::RecoveryReboot);
    QTest::newRow("after-write") << int(DeviceFlashController::FlashStep::PostReboot);
}

void DeviceOperationTests::externalFastbootBlocksLaterCommands()
{
    QFETCH(int, stage);
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.flashController->operationInProgress = true;
    window.flashController->taskContext = new QObject(window.flashController);
    window.flashController->operationSerial = window.operationSerial;
    window.flashController->pendingFlashPartition = "boot";
    window.flashController->flashStep = DeviceFlashController::FlashStep(stage);
    QVERIFY(putFile(fixturePath + "/devices-delay-ms.txt", "2000"));
    QProcess external;
    external.setWorkingDirectory(fixturePath);
    external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "devices"});
    QVERIFY(external.waitForStarted(3000));
    QTRY_VERIFY(DeviceManager::instance()->externalFastbootRunning());
    bool advanced = false;
    window.flashController->runFastbootCommand({"reboot"}, 1000, 1000, QString(),
        [&advanced](const DeviceFlashController::FastbootCommandResult &) { advanced = true; });
    QVERIFY(!window.isOperationInProgress());
    QVERIFY(!advanced);
    QVERIFY(!audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!DeviceOperationLease::owner());
    if (stage == int(DeviceFlashController::FlashStep::PostReboot))
        QVERIFY(lastMessage.contains(QStringLiteral("镜像已写入")));
    else
        QVERIFY(lastMessage.contains(QStringLiteral("其他终端")));
    QVERIFY(external.waitForFinished(5000));
}

void DeviceOperationTests::flashTransportFailureRecoversAndRetries()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-second"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("init_boot", "init_boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 2);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashSystemRecoveryAfterQuickRetryFails()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    const int rebootCount = audit().count(QStringLiteral(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]"));
    QCOMPARE(rebootCount, 2);
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashSystemRecoveryTolerates121Delivery()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "deliver-121-once"));
    QVERIFY(putFile(fixturePath + "/adb-reboot-behavior.txt", "deliver-121"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashSystemRecoveryNoAdbShowsManualSteps()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-third"));
    QVERIFY(putFile(fixturePath + "/reboot-behavior.txt", "no-adb"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int prompts = 0;
    window.flashRetryPromptForTest = [&prompts]() { return ++prompts == 1; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 2);
    QCOMPARE(prompts, 2);
    QVERIFY(window.lastFlashPromptTextForTest.contains(QStringLiteral("USB 调试")));
    QVERIFY(!audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashBlockedWhileExternalFastbootRuns()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(putFile(fixturePath + "/devices-delay-ms.txt", "2000"));
    QProcess external;
    external.setWorkingDirectory(fixturePath);
    external.start("cmd.exe", {"/d", "/c", QStringLiteral(".\\fastboot.exe"), "devices"});
    QVERIFY(external.waitForStarted(3000));
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 0);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("其他终端")));
    QVERIFY(external.waitForFinished(5000));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashPreflightHangSkipsWrite()
{
    ScopedFlashTimeouts timeouts;
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(putFile(fixturePath + "/getvar-behavior.txt", "hang-once"));
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("init_boot", "init_boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QVERIFY(readFile(fixturePath + "/getvar-attempts.txt").toInt() >= 2);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QCOMPARE(messages, 0);
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashWatchdogTimesOut()
{
    ScopedFlashTimeouts timeouts;
    timeouts.set("ORANGE_FLASH_IDLE_TIMEOUT_MS", "600");
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("不是设备返回的 121")));
    QVERIFY(!lastMessage.contains(QStringLiteral("USB 写入超时（Windows 错误 121）")));
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(!DeviceManager::instance()->m_isPaused);
}

void DeviceOperationTests::flashWithoutFinishedFails()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "no-finish"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("Finished")));
    QVERIFY(!audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashRemoteLockedDoesNotRetry()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "remote-locked"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QVERIFY(!audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QTRY_COMPARE(messages, 1);
    QVERIFY(lastMessage.contains(QStringLiteral("已解锁")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashNoInfiniteRetry()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "fail-121"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    int prompts = 0;
    window.flashRetryPromptForTest = [&prompts]() { return ++prompts <= 1; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 20000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QCOMPARE(prompts, 2);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashManualRetryRunsAgain()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "succeed-on-fourth"));
    DeviceCheckWindow window;
    awaitFastboot(window);
    window.flashRetryPromptForTest = []() { return true; };
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 30000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 4);
    QVERIFY(audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QVERIFY(audit().contains(QStringLiteral(
        "[\"adb\",\"-s\",\"mock-serial\",\"reboot\",\"bootloader\"]")));
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashWaitsForPreflight()
{
    ScopedFlashTimeouts timeouts;
    timeouts.set("ORANGE_FASTBOOT_PROBE_TIMEOUT_MS", "3000");
    DeviceCheckWindow window;
    awaitFastboot(window);
    QVERIFY(putFile(fixturePath + "/getvar-behavior.txt", "slow"));
    QVERIFY(window.beginOperation());
    window.performFlash("boot", "boot.img");
    QTest::qWait(400);
    QVERIFY(!QFile::exists(fixturePath + "/flash-started.txt"));
    QVERIFY(awaitFlashStarted(window));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QVERIFY(!DeviceOperationLease::owner());
}

void DeviceOperationTests::flashSuspendsUsbCastAndResumesOnAdb()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/behavior.txt", "success"));
    DeviceCheckWindow window;
    awaitAdb(window);
    ScreenCastController cast;
    cast.toggle();
    QTRY_COMPARE(cast.state(), ScreenCastController::Streaming);
    QTRY_COMPARE(scrcpyCommandCount(), 1);

    QVERIFY(window.beginOperation(DeviceOperationLease::OperationKind::Fastboot));
    QTRY_COMPARE(cast.state(), ScreenCastController::WaitingForDevice);
    QCOMPARE(scrcpyCommandCount(), 1);

    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    DeviceManager::instance()->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    window.performFlash("boot", "boot.img");
    QTRY_VERIFY_WITH_TIMEOUT(!window.isOperationInProgress(), 10000);

    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    DeviceManager::instance()->setDetectedDevice(DeviceManager::ADB, "mock-serial");
    QTRY_COMPARE_WITH_TIMEOUT(cast.state(), ScreenCastController::Streaming, 3000);
    QTRY_COMPARE(scrcpyCommandCount(), 2);
    cast.stop();
    QTRY_COMPARE(cast.state(), ScreenCastController::Idle);
}

void DeviceOperationTests::flashControllerRequiresLease()
{
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner, otherOwner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&otherOwner); });
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);

    QVERIFY(!controller.start(&owner, "mock-serial", "boot", "boot.img"));
    QVERIFY(DeviceOperationLease::acquire(&otherOwner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    QVERIFY(!controller.start(&owner, "mock-serial", "boot", "boot.img"));
    QVERIFY(!controller.start(nullptr, "mock-serial", "boot", "boot.img"));
    QVERIFY(!controller.isActive());
    QVERIFY(!controller.currentProcess);
    QCOMPARE(finished.count(), 0);
    QVERIFY(audit().isEmpty());
    QCOMPARE(DeviceOperationLease::owner(), &otherOwner);
}

void DeviceOperationTests::flashControllerRestartIgnoresOldWork_data()
{
    QTest::addColumn<int>("cancelAt");
    QTest::newRow("settle-timer") << 0;
    QTest::newRow("first-progress") << 1;
    QTest::newRow("probe-command-progress") << 2;
    QTest::newRow("write-command-progress") << 3;
}

void DeviceOperationTests::flashControllerRestartIgnoresOldWork()
{
    QFETCH(int, cancelAt);
    ScopedFlashTimeouts timeouts;
    timeouts.set("ORANGE_FASTBOOT_SETTLE_MS", "250");
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);
    bool cancelIssued = false, restarted = false, idleAtFinished = false;
    int completions = 0, probeLabels = 0, writeLabels = 0;
    connect(&controller, &DeviceFlashController::finished, this,
            [&](DeviceFlashController::MessageKind, const QString &, const QString &) {
        if (++completions != 1) return;
        idleAtFinished = !controller.isActive() && !controller.currentProcess;
        // Exercise direct signal reentrancy: the old stack must not mutate this task.
        restarted = controller.start(&owner, "mock-serial", "init_boot", "replacement.img");
    });
    connect(&controller, &DeviceFlashController::progressChanged, this, [&](const QString &text) {
        if (cancelIssued || cancelAt == 0) return;
        if (text == QStringLiteral("正在检查 Fastboot 通道…")) ++probeLabels;
        if (text == QStringLiteral("正在刷入 Boot 分区…")) ++writeLabels;
        if ((cancelAt == 1 && probeLabels == 1)
            || (cancelAt == 2 && probeLabels == 2)
            || (cancelAt == 3 && writeLabels == 2)) {
            cancelIssued = true;
            controller.cancel();
        }
    });

    QVERIFY(controller.start(&owner, "mock-serial", "boot", "obsolete.img"));
    if (cancelAt == 0) {
        QTest::qWait(80); // Let channel drain finish while the settle timer remains pending.
        QVERIFY(controller.isActive());
        QVERIFY(!controller.currentProcess);
        QVERIFY(audit().isEmpty());
        cancelIssued = true;
        controller.cancel();
    }
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 8000);
    QVERIFY(cancelIssued);
    QVERIFY(restarted);
    QVERIFY(idleAtFinished);
    QVERIFY(!controller.isActive());
    QVERIFY(!ProcessManager::hasPendingDeviceReleases());
    const QString commands = audit();
    QVERIFY2(!commands.contains("obsolete.img"), qPrintable(commands));
    QCOMPARE(commands.count(QStringLiteral(
        "[\"fastboot\",\"-s\",\"mock-serial\",\"flash\",\"init_boot\",\"replacement.img\"]")), 1);
    QVERIFY(!commands.contains(QStringLiteral("\"-s\",\"\"")));
    QCOMPARE(DeviceOperationLease::owner(), &owner);
}

void DeviceOperationTests::flashControllerIgnoresStaleConfirmations()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "fail-121"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);
    QList<quint64> requests;
    connect(&controller, &DeviceFlashController::confirmationRequested, this,
            [&](quint64 id, const QString &, const QString &, const QString &, const QString &) {
        requests.append(id);
    });
    QVERIFY(controller.start(&owner, "mock-serial", "boot", "obsolete.img"));
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, 5000);
    const quint64 oldRequest = requests.first();
    controller.cancel();
    QTRY_COMPARE(finished.count(), 1);

    QVERIFY(controller.start(&owner, "mock-serial", "init_boot", "replacement.img"));
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 2, 5000);
    const quint64 currentRequest = requests.last();
    QVERIFY(currentRequest != 0 && currentRequest != oldRequest);
    const QString before = audit();
    controller.confirm(oldRequest, true);
    controller.confirm(oldRequest, false);
    controller.confirm(0, true);
    QTest::qWait(100);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(controller.pendingRequestId, currentRequest);
    QCOMPARE(audit(), before);

    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "success"));
    controller.confirm(currentRequest, true);
    controller.confirm(currentRequest, true);
    controller.confirm(currentRequest, false);
    QVERIFY(controller.isActive());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000);
    QCOMPARE(requests.size(), 2);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 3);
    QCOMPARE(audit().count(QStringLiteral("\"reboot-bootloader\"")), 1);
    QCOMPARE(audit().count(QStringLiteral("\"obsolete.img\"")), 1);
    QCOMPARE(audit().count(QStringLiteral("\"replacement.img\"")), 2);
    QVERIFY(!controller.isActive());
}

void DeviceOperationTests::flashControllerCancelWaitsForProcess()
{
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "hang"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    DeviceFlashController controller;
    QSignalSpy finished(&controller, &DeviceFlashController::finished);
    QVERIFY(controller.start(&owner, "mock-serial", "boot", "boot.img"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(fixturePath + "/flash-started.txt"), 5000);
    QPointer<QProcess> process = controller.currentProcess;
    QVERIFY(process && process->state() == QProcess::Running);
    bool stoppedAtFinished = false;
    connect(&controller, &DeviceFlashController::finished, this,
            [&](DeviceFlashController::MessageKind, const QString &, const QString &) {
        stoppedAtFinished = (!process || process->state() == QProcess::NotRunning)
            && !ProcessManager::hasPendingDeviceReleases();
    });
    controller.cancel();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY(stoppedAtFinished);
    QVERIFY(!controller.isActive());
    QVERIFY(!controller.currentProcess);
    QVERIFY(!controller.taskContext);
    QVERIFY(!audit().contains(QStringLiteral("\"reboot\"")));
    QVERIFY(!audit().contains(QStringLiteral("\"reboot-bootloader\"")));
    QCOMPARE(DeviceOperationLease::owner(), &owner);
}

void DeviceOperationTests::flashControllerStopsPresenceProbe_data()
{
    QTest::addColumn<bool>("destroyController");
    QTest::newRow("cancel") << false;
    QTest::newRow("destroy") << true;
}

void DeviceOperationTests::flashControllerStopsPresenceProbe()
{
    QFETCH(bool, destroyController);
    ScopedFlashTimeouts timeouts;
    QVERIFY(putFile(fixturePath + "/flash-behavior.txt", "fail-121"));
    QVERIFY(putFile(fixturePath + "/devices-delay-ms.txt", "30000"));
    auto *manager = DeviceManager::instance();
    manager->stopMonitoring();
    manager->setDetectedDevice(DeviceManager::Fastboot, "mock-serial");
    QObject owner;
    const auto release = qScopeGuard([&] { DeviceOperationLease::release(&owner); });
    QVERIFY(DeviceOperationLease::acquire(&owner, nullptr,
                                         DeviceOperationLease::OperationKind::Fastboot));
    std::unique_ptr<DeviceFlashController> controller(new DeviceFlashController);
    QSignalSpy finished(controller.get(), &DeviceFlashController::finished);
    connect(controller.get(), &DeviceFlashController::confirmationRequested, this,
            [&](quint64 id, const QString &, const QString &, const QString &, const QString &) {
        controller->confirm(id, true);
    });
    const auto existingProcesses = ProcessManager::managedProcesses();
    QVERIFY(controller->start(&owner, "mock-serial", "boot", "boot.img"));
    QTRY_VERIFY_WITH_TIMEOUT(audit().contains(QStringLiteral("[\"fastboot\",\"devices\"]")), 7000);
    QPointer<QProcess> probe;
    QVERIFY(controller->taskContext);
    // Presence probes outlive their callback context until async disposal finishes.
    for (const QPointer<QProcess> &process : ProcessManager::managedProcesses()) {
        if (process && !existingProcesses.contains(process)
            && process->arguments() == QStringList{QStringLiteral("devices")}) probe = process;
    }
    QVERIFY(probe && probe->state() == QProcess::Running);
    bool stoppedAtFinished = false;
    connect(controller.get(), &DeviceFlashController::finished, this,
            [&](DeviceFlashController::MessageKind, const QString &, const QString &) {
        stoppedAtFinished = (!probe || probe->state() == QProcess::NotRunning)
            && !ProcessManager::hasPendingDeviceReleases();
    });
    if (destroyController) controller.reset();
    else controller->cancel();
    QTRY_VERIFY_WITH_TIMEOUT(!probe || probe->state() == QProcess::NotRunning, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasPendingDeviceReleases(), 5000);
    if (destroyController) QCOMPARE(finished.count(), 0);
    else {
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(stoppedAtFinished);
        QVERIFY(!controller->isActive());
    }
    QTest::qWait(100);
    QCOMPARE(readFile(fixturePath + "/flash-attempts.txt").toInt(), 1);
    QCOMPARE(audit().count(QStringLiteral("[\"fastboot\",\"devices\"]")), 1);
    QVERIFY(!audit().contains(QStringLiteral("[\"fastboot\",\"-s\",\"mock-serial\",\"reboot\"]")));
}

void DeviceOperationTests::menuStartsMonitoringWithoutOtherWindows()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    MenuWidget menu;
    QVERIFY(!menu.deviceCheckWindow);
    QVERIFY(menu.screenCastController);
    QVERIFY(DeviceManager::instance()->m_checkTimer->isActive());
    QCOMPARE(DeviceManager::instance()->m_connectionRefCount, 1);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QVERIFY(!audit().contains("\"fastboot\""));
}

void DeviceOperationTests::repairStartsMonitoringWithoutOtherWindows()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QVERIFY(DeviceManager::instance()->m_checkTimer->isActive());
    QCOMPARE(DeviceManager::instance()->m_adbOnlyRefCount, 1);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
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
    for (const QString &cmd : {"pm install -r ", "rm -f "}) {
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

void DeviceOperationTests::payloadZipModelTracksSelection()
{
    PayloadZipModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    OugaZipEntry first, second, empty;
    first.name = "firmware/boot.img"; first.uncompressed = 4096;
    second.name = "init_boot.img"; second.uncompressed = 2048;
    empty.name = "empty";
    model.setEntries({first, second, empty});
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.index(0).data(Qt::ToolTipRole).toString(), first.name);
    QCOMPARE(model.index(0).data(PayloadZipModel::DirectoryRole).toString(), QString("firmware/"));
    QCOMPARE(model.index(0).data(PayloadZipModel::SizeTextRole).toString(), QString("4.0 KB"));
    QSignalSpy changed(&model, &PayloadZipModel::selectionChanged);
    QVERIFY(model.setData(model.index(1), Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(model.checkedCount(), 1); QCOMPARE(model.checkedBytes(), quint64(2048));
    QVERIFY(!model.setData(model.index(1), Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(changed.size(), 1);
    model.setAllChecked(true);
    QCOMPARE(model.checkedCount(), 3); QCOMPARE(model.checkedBytes(), quint64(6144));
    QCOMPARE(model.checkedNames(), QStringList({first.name, second.name, empty.name}));
    QVERIFY(model.setData(model.index(0), Qt::Unchecked, Qt::CheckStateRole));
    QCOMPARE(model.checkedCount(), 2); QCOMPARE(model.checkedBytes(), quint64(2048));
    model.setAllChecked(false);
    QCOMPARE(model.checkedCount(), 0); QCOMPARE(model.checkedBytes(), quint64(0));
    QVERIFY(model.checkedNames().isEmpty());
    model.setAllChecked(true);
    first.name = "replacement.img"; first.uncompressed = 17;
    model.setEntries({first});
    QCOMPARE(model.rowCount(), 1); QCOMPARE(model.checkedCount(), 0);
    QCOMPARE(model.checkedBytes(), quint64(0));
    QCOMPARE(model.index(0).data().toString(), first.name);
    QVERIFY(!model.setData({}, Qt::Checked, Qt::CheckStateRole));
    model.setEntries({});
    model.setAllChecked(true);
    QCOMPARE(model.checkedCount(), 0);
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
        return QFile::copy(application.applicationFilePath(), target) ? 0 : 93;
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

#include "deviceoperationtests.moc"
