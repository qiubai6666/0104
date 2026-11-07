#include <QtTest>
#include <QApplication>
#include <QComboBox>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkProxy>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtEndian>
#include <cstdio>
#include "rootplan.h"
#include "rootservice.h"
#include "rootwindow.h"
#include "resourceextractor.h"
#include "processmanager.h"
#include "deviceoperationlease.h"

namespace {
QString fixture;
bool put(const QString &file, const QByteArray &bytes) {
    QFile f(file); return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}
QByteArray read(const QString &file) { QFile f(file); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }
Root::Device mockDevice() {
    Root::Device d; d.serial = "mock-serial"; d.codename = "mock"; d.abi = "arm64-v8a";
    d.kernel = "6.1.75-android14-11-gabcdef"; d.kmi = "android14-6.1"; d.slot = "a";
    d.fingerprint = "mock/device/mock:14/TEST/1:user/release-keys"; d.partitions = {"boot_a", "init_boot_a"}; return d;
}
QString ResourceDirectory() { return qEnvironmentVariable("ORANGE_ROOT_FIXTURE"); }
}
QString ResourceExtractor::getResourcePath() { return ResourceDirectory(); }
QString ResourceExtractor::getAdbPath() { return ResourceDirectory() + "/adb.exe"; }
QString ResourceExtractor::getFastbootPath() { return ResourceDirectory() + "/fastboot.exe"; }
QString ResourceExtractor::getNeilImagePath() { return {}; }

class RootTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void cleanup();
    void managerSupport();
    void kernelKmi();
    void kernelVersionParsing_data();
    void kernelVersionParsing();
    void kernelMismatchDetails();
    void imageGeometry();
    void partitionSelection();
    void metadataAndSuperKey();
    void flashGuards();
    void lkmRejectsInvalidPayloads();
    void identifyAndFastbootCache_data();
    void identifyAndFastbootCache();
    void fastbootNeedsSameDeviceCache();
    void completedWorkflow_data();
    void completedWorkflow();
    void directFlash_data();
    void directFlash();
    void refusesUnsafeFlash_data();
    void refusesUnsafeFlash();
    void cancellationAndLease();
    void compactUi();
    void nativeMagiskPatch();
    void nativeLkmPatch_data();
    void nativeLkmPatch();
    void nativeAPatchToolCompatibility();
private:
    void stage(RootService &service, DeviceManager::DeviceMode mode);
    std::unique_ptr<QTemporaryDir> directory;
};
void RootTests::initTestCase()
{
    QCoreApplication::setOrganizationName("OrangeToolsTests");
    QCoreApplication::setApplicationName("RootTests");
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 1));
    DeviceOperationLease::setIdleCheck([] { return !ProcessManager::hasActiveDeviceProcesses(); });
    DeviceOperationLease::setReadyCheck([](QObject *context, DeviceOperationLease::ReadyCallback next) {
        DeviceManager::instance()->whenChannelsReady(context, std::move(next));
    });
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, [](bool held) {
        if (held) DeviceManager::instance()->pauseMonitoring(); else DeviceManager::instance()->resumeMonitoring();
    });
}
void RootTests::init()
{
    directory.reset(new QTemporaryDir(QDir::tempPath() + "/root-tests-XXXXXX")); QVERIFY(directory->isValid());
    fixture = directory->path(); qputenv("ORANGE_ROOT_FIXTURE", fixture.toUtf8());
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixture + "/adb.exe"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), fixture + "/fastboot.exe"));
    QVERIFY(put(fixture + "/mode", "none"));
    qputenv("ORANGE_DEVICE_CHANNEL_LOG_PATH", (fixture + "/device-channel.log").toUtf8());
}
void RootTests::cleanup()
{
    QVERIFY(!DeviceOperationLease::busyFor());
    DeviceManager::instance()->stopMonitoring();
    bool drained = false;
    DeviceManager::instance()->whenChannelsReady(this, [&drained](bool) { drained = true; });
    QTRY_VERIFY_WITH_TIMEOUT(drained, 5000);
    ProcessManager::stopAllProcessesAsync(this, [] {});
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasActiveDeviceProcesses(), 5000);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    directory.reset();
}
void RootTests::managerSupport()
{
    QVERIFY(Root::manager("alpha.apk").supported());
    QCOMPARE(Root::manager("APatch_11282_e8e4651_HEAD-release-signed.apk").family, Root::Family::APatch);
    QCOMPARE(Root::manager("KernelSU_v3.3.1_32680-release.apk").tag, QString("v3.3.1"));
    QVERIFY(Root::manager("SukiSU_v4.3.0-r2_41150-release.apk").supported());
    for (const auto &name : {"KernelSU_v3.3.1-24-g528bafc5_32704-release.apk", "KernelSU_Next_v3.4.2.apk", "vivoiqooksu.apk", "../alpha.apk", "unknown.apk"})
        QVERIFY2(!Root::manager(name).supported(), name);
}
void RootTests::kernelKmi()
{
    QCOMPARE(Root::kmi("6.1.75-android14-11-gabcdef"), QString("android14-6.1"));
    QCOMPARE(Root::kmi("5.10.198-android12-9-gabc"), QString("android12-5.10"));
    QVERIFY(Root::kmi("5.15.148-vendor").isEmpty());
    QVERIFY(Root::kmi("Linux version 6.1.75").isEmpty());
}
void RootTests::kernelVersionParsing_data()
{
    QTest::addColumn<QByteArray>("image");
    QTest::addColumn<bool>("matches");
    const QByteArray banner("Linux version 5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987 (build-user@build-host) (Android clang) #1 SMP PREEMPT\n");
    const QByteArray format("Linux version %s (%s)");
    QTest::newRow("stock-banner") << banner << true;
    QTest::newRow("fuxi-format-before-banner") << (QByteArray(32, '\0') + format + '\0' + QByteArray(64, '\0') + banner + '\0') << true;
    QTest::newRow("format-after-banner") << (banner + '\0' + format + '\0') << true;
    QTest::newRow("duplicate-same-banner") << (banner + '\0' + banner) << true;
    QTest::newRow("format-only") << format << false;
    QTest::newRow("missing-banner") << QByteArray(128, '\0') << false;
    QTest::newRow("incomplete-version") << QByteArray("Linux version 5.15 (build-user)") << false;
    QTest::newRow("no-build-banner") << QByteArray("Linux version 5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987") << false;
    QTest::newRow("different-version") << QByteArray("Linux version 5.15.180-android13-8-00021-g6f2f96be86b9-ab13729987 (build-user)") << false;
    QTest::newRow("same-kmi-different-suffix") << QByteArray("Linux version 5.15.178-android13-8-00021-g111111111111-ab13729987 (build-user)") << false;
    QTest::newRow("ambiguous-banners") << (banner + '\0' + QByteArray("Linux version 6.1.75-android14-11-gabcdef (build-user)")) << false;
}
void RootTests::kernelVersionParsing()
{
    QFETCH(QByteArray, image); QFETCH(bool, matches);
    QString error;
    QCOMPARE(Root::kernelMatches(image, "5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987", &error), matches);
    QCOMPARE(error.isEmpty(), matches);
}
void RootTests::kernelMismatchDetails()
{
    const QString device = "5.15.178-android13-8-00021-g6f2f96be86b9-ab13729987";
    const QString rom = "5.15.180-android13-8-00021-g6f2f96be86b9-ab13729987";
    QString error;
    QVERIFY(!Root::kernelMatches("Linux version " + rom.toLatin1() + " (build-user)", device, &error));
    QVERIFY(error.contains(device));
    QVERIFY(error.contains(rom));
}
void RootTests::imageGeometry()
{
    QByteArray bytes(4096, 0); bytes.replace(0, 8, "ANDROID!");
    const auto word = [&bytes](int offset, quint32 value) { qToLittleEndian(value, reinterpret_cast<uchar *>(bytes.data() + offset)); };
    word(40, 4); word(12, 4096);
    Root::BootHeader h; QString error;
    QVERIFY(Root::bootHeader(bytes, 8192, &h, &error));
    QCOMPARE(h.kernelSize, quint32(0)); QCOMPARE(h.ramdiskSize, quint32(4096));
    QVERIFY(!Root::bootHeader(bytes, 8191, &h, &error));
    word(40, 8); QVERIFY(!Root::bootHeader(bytes, 8192, &h, &error));
    word(40, 0); word(36, 1234); QVERIFY(!Root::bootHeader(bytes, 8192, &h, &error));
    QVERIFY(!Root::bootHeader("ANDROID!", 8192, &h, &error));
}
void RootTests::partitionSelection()
{
    QString error;
    QCOMPARE(Root::selectPartition(Root::Family::Magisk, {"boot", "init_boot"}, {"boot_a", "init_boot_a"}, &error), QString("init_boot"));
    QCOMPARE(Root::selectPartition(Root::Family::APatch, {"boot", "init_boot"}, {"boot_a", "init_boot_a"}, &error), QString("boot"));
    QCOMPARE(Root::selectPartition(Root::Family::KernelSU, {"boot"}, {"boot_a"}, &error), QString("boot"));
    QVERIFY(Root::selectPartition(Root::Family::Magisk, {"boot", "init_boot"}, {"boot_a"}, &error).isEmpty());
    QVERIFY(Root::selectPartition(Root::Family::APatch, {"init_boot"}, {}, &error).isEmpty());
}
void RootTests::metadataAndSuperKey()
{
    const auto d = mockDevice(); QString error;
    QVERIFY(Root::metadataMatches({{"pre-device", "other|mock"}, {"post-build", d.fingerprint}}, d, &error));
    QVERIFY(!Root::metadataMatches({{"post-build", "other-build"}}, d, &error));
    QVERIFY(!Root::metadataMatches({{"pre-device", "different"}}, d, &error));
    QVERIFY(Root::validSuperKey("Abcdef123456"));
    for (const auto &key : {"su", "123456789", "abcdefghij", "Abcd123!", "Abcd 123"}) QVERIFY(!Root::validSuperKey(key));
}
void RootTests::flashGuards()
{
    const auto d = mockDevice(); QString target, error;
    QVERIFY(Root::flashTarget(d.serial, d.codename, d, "init_boot", "no", "0x800000", 4096, &target, &error));
    QCOMPARE(target, QString("init_boot"));
    QVERIFY(Root::flashTarget(d.serial, d.codename, d, "boot", "no", {}, 4096, &target, &error));
    QCOMPARE(target, QString("boot"));
    QVERIFY(!Root::flashTarget("other", d.codename, d, "init_boot", "no", "0x800000", 4096, &target, &error));
    QVERIFY(!Root::flashTarget(d.serial, "other", d, "init_boot", "no", "0x800000", 4096, &target, &error));
    QVERIFY(!Root::flashTarget(d.serial, d.codename, d, "init_boot", "yes", "0x800000", 4096, &target, &error));
    for (const auto &size : {"4095", "0", "invalid"})
        QVERIFY(!Root::flashTarget(d.serial, d.codename, d, "init_boot", "no", size, 4096, &target, &error));
    QCOMPARE(Root::fastbootValue("(bootloader) partition-size:init_boot_a: 0x800000\r\nFinished. Total time: 0.1s", "partition-size:init_boot_a"), QString("0x800000"));
    QVERIFY(Root::fastbootValue("(bootloader) partition-size:init_boot: \r\nFinished. Total time: 0.1s", "partition-size:init_boot").isEmpty());
}
void RootTests::identifyAndFastbootCache_data()
{
    QTest::addColumn<QByteArray>("reportedLocked");
    QTest::newRow("unlocked") << QByteArray("0");
    QTest::newRow("hidden-bl") << QByteArray("1");
    QTest::newRow("unknown-bl") << QByteArray();
}
void RootTests::identifyAndFastbootCache()
{
    QFETCH(QByteArray, reportedLocked);
    QVERIFY(put(fixture + "/adb-locked", reportedLocked));
    QVERIFY(put(fixture + "/mode", "adb"));
    RootService service; QSignalSpy done(&service, &RootService::finished);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 10000);
    service.inspect(); QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
    QVERIFY(done.first().first().toBool()); QCOMPARE(service.device().kernel, mockDevice().kernel);
    QVERIFY(service.device().partitions.contains("init_boot_a"));
    QCOMPARE(service.m_cache.value("mock-serial").fingerprint, mockDevice().fingerprint);
    const auto data = read(fixture + "/commands"); QVERIFY(data.contains("-s mock-serial shell"));
    QVERIFY(!data.contains("ro.boot.flash.locked"));
    QVERIFY(!data.contains("flash "));
}
void RootTests::lkmRejectsInvalidPayloads()
{
    Root::PrepareOptions o; o.manager = Root::manager("KernelSU_v3.3.1_32680-release.apk"); o.device = mockDevice();
    QVERIFY(put(fixture + "/kernelsu.ko", "<html>download error</html>"));
    bool refused = false;
    try { Root::patchImage(o, {}, fixture + "/unused.img", fixture, fixture + "/patch", std::make_shared<Root::TaskState>()); }
    catch (const QString &error) { refused = error.contains("ARM64 ELF"); }
    QVERIFY(refused); QVERIFY(!QFileInfo::exists(fixture + "/patch/patched.img"));
}
void RootTests::stage(RootService &service, DeviceManager::DeviceMode mode)
{
    QVERIFY(put(fixture + "/mode", mode == DeviceManager::ADB ? "adb" : "fastboot"));
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), mode, 10000);
    service.m_cache.insert("mock-serial", mockDevice());
    QVERIFY(service.begin(false));
    QVERIFY(put(fixture + "/patched.img", QByteArray(8192, 'p')));
    service.m_result.directory = fixture;
    service.m_result.partition = "init_boot";
    service.m_result.patched = fixture + "/patched.img";
    service.m_result.apk = fixture + "/alpha.apk";
    QVERIFY(put(service.m_result.apk, "mock-apk"));
    service.m_result.apkHash = QCryptographicHash::hash(read(service.m_result.apk), QCryptographicHash::Sha256).toHex();
    service.m_result.patchedHash = QCryptographicHash::hash(read(fixture + "/patched.img"), QCryptographicHash::Sha256).toHex();
}
void RootTests::fastbootNeedsSameDeviceCache()
{
    QVERIFY(put(fixture + "/mode", "fastboot"));
    RootService service; QSignalSpy done(&service, &RootService::finished);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::Fastboot, 10000);
    QVERIFY(!service.begin(false)); QCOMPARE(done.size(), 1);
    service.m_cache.insert("different-device", mockDevice());
    QVERIFY(!service.begin(false)); QCOMPARE(done.size(), 2);
    QVERIFY(!DeviceOperationLease::busyFor());
    QVERIFY(!read(fixture + "/commands").contains("flash "));
}
void RootTests::completedWorkflow_data()
{
    QTest::addColumn<int>("mode"); QTest::addColumn<bool>("userspace");
    QTest::addColumn<QByteArray>("reportedUnlocked");
    QTest::newRow("adb-reboot") << int(DeviceManager::ADB) << false << QByteArray("yes");
    QTest::newRow("fastboot-direct") << int(DeviceManager::Fastboot) << false << QByteArray("yes");
    QTest::newRow("fastbootd-transition") << int(DeviceManager::Fastboot) << true << QByteArray("yes");
    QTest::newRow("adb-hidden-bl") << int(DeviceManager::ADB) << false << QByteArray("no");
    QTest::newRow("fastboot-hidden-bl") << int(DeviceManager::Fastboot) << false << QByteArray("no");
    QTest::newRow("fastboot-unknown-bl") << int(DeviceManager::Fastboot) << false << QByteArray();
    QTest::newRow("fastboot-unsupported-bl-query") << int(DeviceManager::Fastboot) << false << QByteArray("unsupported");
}
void RootTests::completedWorkflow()
{
    QFETCH(int, mode); QFETCH(bool, userspace); QFETCH(QByteArray, reportedUnlocked);
    QVERIFY(put(fixture + "/adb-locked", "1"));
    QVERIFY(put(fixture + "/fastboot-unlocked", reportedUnlocked));
    if (userspace) QVERIFY(put(fixture + "/userspace", "yes"));
    RootService service; stage(service, DeviceManager::DeviceMode(mode));
    bool ready = false;
    DeviceOperationLease::whenReady(&service, [&ready](bool ok) { ready = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(ready, 5000);
    // Ignore general device-information polling before the exclusive Root job.
    QVERIFY(put(fixture + "/commands", {}));
    QByteArray commands;
    connect(&service, &RootService::finished, this, [&commands] { commands = read(fixture + "/commands"); });
    QSignalSpy done(&service, &RootService::finished);
    service.enterFastboot();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
    QVERIFY2(done.first().first().toBool(), qPrintable(done.first().at(1).toString()));
    QVERIFY(commands.contains("fastboot -s mock-serial flash init_boot "));
    QVERIFY(commands.contains("adb -s mock-serial install -r"));
    QCOMPARE(commands.count("flash init_boot "), 1);
    QVERIFY(!commands.contains("ro.boot.flash.locked"));
    QVERIFY(!commands.contains("getvar unlocked"));
    QVERIFY(!commands.contains("getvar has-slot:"));
    QVERIFY(!commands.contains("getvar current-slot"));
    if (mode == int(DeviceManager::ADB)) QVERIFY(commands.contains("adb -s mock-serial reboot bootloader"));
    if (userspace) QVERIFY(commands.contains("fastboot -s mock-serial reboot bootloader"));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::directFlash_data()
{
    QTest::addColumn<QByteArray>("scenario"); QTest::addColumn<QString>("partition"); QTest::addColumn<bool>("success");
    for (const auto &s : {"size-unsupported", "size-empty", "slot-changed"})
        QTest::newRow(s) << QByteArray("direct-") + s << QString("init_boot") << true;
    QTest::newRow("boot-target") << QByteArray("direct-boot") << QString("boot") << true;
    for (const auto &s : {"size-usb", "size-denied", "size-zero", "size-invalid"})
        QTest::newRow(s) << QByteArray("direct-") + s << QString("init_boot") << false;
}
void RootTests::directFlash()
{
    QFETCH(QByteArray, scenario); QFETCH(QString, partition); QFETCH(bool, success);
    const auto mode = scenario == "direct-slot-changed" ? DeviceManager::ADB : DeviceManager::Fastboot;
    RootService service; stage(service, mode);
    bool ready = false;
    DeviceOperationLease::whenReady(&service, [&ready](bool ok) { ready = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(ready, 5000);
    QVERIFY(put(fixture + "/scenario", scenario));
    service.m_result.partition = partition;
    QVERIFY(put(fixture + "/commands", {}));
    QByteArray commands;
    connect(&service, &RootService::finished, this, [&commands] { commands = read(fixture + "/commands"); });
    QSignalSpy done(&service, &RootService::finished); service.enterFastboot();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 25000);
    QVERIFY2(done.first().first().toBool() == success, qPrintable(done.first().at(1).toString()));
    if (success) {
        QVERIFY2(commands.contains(("getvar partition-size:" + partition + '\n').toUtf8()), commands.constData());
        QVERIFY(commands.contains(("fastboot -s mock-serial flash " + partition + ' ').toUtf8()));
        QCOMPARE(commands.count("fastboot -s mock-serial flash "), 1);
        QVERIFY(commands.contains("adb -s mock-serial install -r"));
        QVERIFY(!commands.contains("flash init_boot_a"));
        QVERIFY(!commands.contains("flash init_boot_b"));
        QVERIFY(!commands.contains("flash boot_a"));
        QVERIFY(!commands.contains("flash boot_b"));
    } else {
        QVERIFY2(!commands.contains("fastboot -s mock-serial flash "), commands.constData());
        QVERIFY(!commands.contains("install -r"));
        QVERIFY(!commands.contains("fastboot -s mock-serial reboot"));
    }
    QVERIFY(!commands.contains("ro.boot.flash.locked"));
    QVERIFY(!commands.contains("getvar unlocked"));
    QVERIFY(!commands.contains("getvar has-slot:"));
    QVERIFY(!commands.contains("getvar current-slot"));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::refusesUnsafeFlash_data()
{
    QTest::addColumn<QByteArray>("scenario");
    for (const auto &s : {"wrong-serial", "wrong-product", "small-partition", "tampered", "failed-flash", "failed-locked-flash", "failed-locked-flash-zero-exit", "failed-install"}) QTest::newRow(s) << QByteArray(s);
}
void RootTests::refusesUnsafeFlash()
{
    QFETCH(QByteArray, scenario);
    QVERIFY(put(fixture + "/scenario", scenario));
    RootService service; stage(service, DeviceManager::Fastboot);
    if (scenario == "tampered") QVERIFY(put(fixture + "/patched.img", "replaced"));
    QSignalSpy done(&service, &RootService::finished); service.enterFastboot();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 25000);
    QVERIFY(!done.first().first().toBool());
    const auto commands = read(fixture + "/commands");
    QCOMPARE(commands.count("flash init_boot "), scenario.startsWith("failed-") ? 1 : 0);
    if (scenario.startsWith("failed-") && scenario != "failed-install") {
        QVERIFY(!commands.contains("install -r"));
        QVERIFY(!commands.contains("fastboot -s mock-serial reboot"));
    }
    if (scenario.startsWith("failed-locked-flash")) {
        QVERIFY(done.first().at(1).toString().contains("FAILED (remote: 'Flashing is not allowed in Lock State')"));
        QCOMPARE(read(fixture + "/mode"), QByteArray("fastboot"));
        QVERIFY(!service.m_flashed);
    }
    QVERIFY(!commands.contains("getvar has-slot:"));
    QVERIFY(!commands.contains("getvar current-slot"));
    QVERIFY(!commands.contains("getvar unlocked"));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::cancellationAndLease()
{
    RootService service; stage(service, DeviceManager::Fastboot);
    QSignalSpy done(&service, &RootService::finished);
    service.m_critical = true; service.cancel(); QVERIFY(service.busy()); QVERIFY(!service.m_task->cancel.load());
    service.m_critical = false; service.cancel();
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
    QVERIFY(!read(fixture + "/commands").contains("flash "));
    QVERIFY(!DeviceOperationLease::busyFor());
}
void RootTests::compactUi()
{
    QWidget host; host.resize(296, 452);
    auto *layout = new QVBoxLayout(&host); layout->setContentsMargins(0, 0, 0, 0); layout->setSpacing(0);
    auto *header = new QLabel(QStringLiteral("‹    Root 工具"), &host); header->setFixedHeight(46); header->setContentsMargins(16, 0, 0, 0); layout->addWidget(header);
    auto *window = new RootWindow(&host); layout->addWidget(window, 1);
    host.show(); QTest::qWait(100);
    window->m_service->catalogReady({Root::manager("alpha.apk"), Root::manager("KernelSU_v3.3.1_32680-release.apk"), Root::manager("APatch_11282_e8e4651_HEAD-release-signed.apk"), Root::manager("vivoiqooksu.apk")}, {});
    window->m_url->setText("https://example.com/ota.zip");
    QCOMPARE(host.size(), QSize(296, 452));
    QVERIFY(window->height() <= 406);
    QVERIFY(window->m_start->geometry().bottom() < window->height());
    QVERIFY(window->m_output->geometry().right() < window->width());
    QVERIFY(!window->m_start->isEnabled());
    window->m_managers->setCurrentIndex(2); QVERIFY(!window->m_keyButton->isHidden());
    window->m_managers->setCurrentIndex(0); QVERIFY(window->m_keyButton->isHidden());
    const QString screenshot = qEnvironmentVariable("ORANGE_ROOT_SCREENSHOT");
    if (!screenshot.isEmpty()) QVERIFY(host.grab().save(screenshot));
    window->m_pages->setCurrentWidget(window->m_logsPage); QVERIFY(window->dismissOverlay()); QVERIFY(!window->dismissOverlay());
}
void RootTests::nativeMagiskPatch()
{
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for the native tool integration fixture");
    const QString work = fixture + "/stock"; QVERIFY(QDir().mkpath(work)); QVERIFY(put(work + "/init", "stock-init"));
    QProcess cpio; cpio.setWorkingDirectory(work); cpio.start(tools + "/magiskboot/magiskboot.exe", {"cpio", "ramdisk.cpio", "add 0750 init init"});
    QVERIFY(cpio.waitForFinished(10000)); QCOMPARE(cpio.exitCode(), 0);
    const QByteArray ramdisk = read(work + "/ramdisk.cpio"); QVERIFY(!ramdisk.isEmpty());
    QByteArray header(4096, 0); header.replace(0, 8, "ANDROID!");
    qToLittleEndian(quint32(ramdisk.size()), reinterpret_cast<uchar *>(header.data() + 12));
    qToLittleEndian(quint32(1584), reinterpret_cast<uchar *>(header.data() + 20));
    qToLittleEndian(quint32(4), reinterpret_cast<uchar *>(header.data() + 40));
    QByteArray image = header + ramdisk; while (image.size() % 4096) image += '\0';
    QVERIFY(put(fixture + "/init_boot.img", image));
    // APK resources are downloaded separately by the task, then extracted only
    // into its private TEMP folder. No real device or ROM is involved.
    Root::PrepareOptions o; o.manager = Root::manager("alpha.apk"); o.device = mockDevice();
    Root::PatchTools t; t.magiskboot = tools + "/magiskboot/magiskboot.exe";
    auto state = std::make_shared<Root::TaskState>();
    try {
        const QString output = Root::patchImage(o, t, fixture + "/init_boot.img", tools + "/alpha-resources", fixture + "/patch", state);
        QVERIFY(QFileInfo(output).size() > 4096); QVERIFY(read(output) != image);
        QVERIFY(put(tools + "/synthetic-init-boot.img", image));
        // Repatching must reject a Magisk ramdisk.
        bool refused = false;
        try { Root::patchImage(o, t, output, tools + "/alpha-resources", fixture + "/again", state); } catch (const QString &) { refused = true; }
        QVERIFY(refused);
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
}
void RootTests::nativeLkmPatch_data()
{
    QTest::addColumn<QString>("family"); QTest::newRow("kernelsu") << QString("ksu"); QTest::newRow("sukisu") << QString("suki");
}
void RootTests::nativeLkmPatch()
{
    QFETCH(QString, family);
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for native LKM integration");
    Root::PrepareOptions o; o.manager = Root::manager(family == "ksu" ? "KernelSU_v3.3.1_32680-release.apk" : "SukiSU_v4.3.0-r2_41150-release.apk"); o.device = mockDevice();
    Root::PatchTools t; t.ksud = tools + "/ksud.exe";
    try {
        const QString output = Root::patchImage(o, t, tools + "/synthetic-init-boot.img", tools + '/' + family + "-resources", fixture + "/patch", std::make_shared<Root::TaskState>());
        QVERIFY(QFileInfo(output).size() > 4096);
        const QString verify = fixture + "/verify"; QVERIFY(QDir().mkpath(verify));
        QProcess unpack; unpack.setWorkingDirectory(verify); unpack.start(tools + "/magiskboot/magiskboot.exe", {"unpack", output});
        QVERIFY(unpack.waitForFinished(10000)); QCOMPARE(unpack.exitCode(), 0);
        unpack.start(tools + "/magiskboot/magiskboot.exe", {"cpio", "ramdisk.cpio", "extract kernelsu.ko extracted.ko", "extract init extracted.init"});
        QVERIFY(unpack.waitForFinished(10000)); QCOMPARE(unpack.exitCode(), 0);
        QCOMPARE(read(verify + "/extracted.ko"), read(tools + '/' + family + "-resources/kernelsu.ko"));
        QCOMPARE(read(verify + "/extracted.init"), read(tools + '/' + family + "-resources/ksuinit"));
    } catch (const QString &error) { QFAIL(qPrintable(error)); }
}
void RootTests::nativeAPatchToolCompatibility()
{
    const QString tools = qEnvironmentVariable("ORANGE_ROOT_HOST_TOOLS");
    if (tools.isEmpty()) QSKIP("Set ORANGE_ROOT_HOST_TOOLS for KernelPatch compatibility checks");
    QProcess version; version.start(tools + "/kptools-d09/win/kptools.exe", {"-v"});
    QVERIFY(version.waitForFinished(10000)); QCOMPARE(version.exitCode(), 0);
    const auto hostVersion = version.readAllStandardOutput().trimmed();
    version.start(tools + "/kptools-d09/win/kptools.exe", {"-v", "-k", tools + "/kpimg"});
    QVERIFY(version.waitForFinished(10000)); QCOMPARE(version.exitCode(), 0);
    QCOMPARE(version.readAllStandardOutput().trimmed(), hostVersion);
    Root::PrepareOptions o; o.manager = Root::manager("APatch_11282.apk"); o.superKey = "TestKey123";
    Root::PatchTools t; t.kptools = tools + "/kptools-d09/win/kptools.exe";
    bool refused = false;
    try { Root::patchImage(o, t, tools + "/synthetic-init-boot.img", tools, fixture + "/invalid-kernel", std::make_shared<Root::TaskState>()); }
    catch (const QString &) { refused = true; }
    QVERIFY(refused); QVERIFY(!QFileInfo::exists(fixture + "/invalid-kernel/patched.img"));
}

int helper(QCoreApplication &application)
{
    const QString root = QCoreApplication::applicationDirPath();
    const QString base = QFileInfo(QCoreApplication::applicationFilePath()).baseName();
    QStringList args = application.arguments().mid(1);
    { QFile log(root + "/commands"); if (log.open(QIODevice::Append)) log.write((base + ' ' + args.join(' ') + '\n').toUtf8()); }
    if (args.value(0) == "-s") { args.removeFirst(); args.removeFirst(); }
    const auto scenario = read(root + "/scenario");
    if (args.value(0) == "devices") {
        const auto mode = read(root + "/mode");
        if (base == "adb") { std::puts("List of devices attached"); if (mode == "adb") std::puts("mock-serial\tdevice"); }
        else if (mode == "fastboot") std::puts("mock-serial\tfastboot");
        return 0;
    }
    if (base == "fastboot" && args.value(0) == "getvar") {
        const QString key = args.value(1);
        const QByteArray unlocked = QFileInfo::exists(root + "/fastboot-unlocked") ? read(root + "/fastboot-unlocked") : QByteArray("yes");
        if (key == "unlocked" && unlocked == "unsupported") {
            std::fputs("FAILED (remote: unknown variable)\n", stderr); return 1;
        }
        if (scenario.startsWith("direct-size-") && key.startsWith("partition-size:")) {
            if (scenario == "direct-size-empty") {
                std::fprintf(stderr, "(bootloader) %s: \nFinished. Total time: 0.001s\n", qPrintable(key)); return 0;
            }
            if (scenario == "direct-size-unsupported") {
                std::fputs("FAILED (remote: 'GetVar Variable Not found')\nFinished. Total time: 0.006s\n", stderr); return 1;
            }
            if (scenario == "direct-size-usb") {
                std::fputs("FAILED (Status read failed (Too many links))\n", stderr); return 1;
            }
            if (scenario == "direct-size-denied") {
                std::fputs("FAILED (remote: 'permission denied')\n", stderr); return 1;
            }
        }
        QMap<QString, QString> variables{{"is-userspace", read(root + "/userspace") == "yes" ? "yes" : "no"}, {"serialno", scenario == "wrong-serial" ? "replacement" : "mock-serial"},
            {"product", scenario == "wrong-product" ? "other" : "mock"}, {"unlocked", QString::fromUtf8(unlocked)},
            {"current-slot", scenario == "direct-slot-changed" ? "b" : "a"}, {"has-slot:init_boot", "yes"},
            {"partition-size:init_boot", scenario == "small-partition" ? "0x1000" : "0x800000"}, {"partition-size:boot", "0x800000"}};
        if (scenario == "direct-size-zero") variables["partition-size:init_boot"] = "0";
        if (scenario == "direct-size-invalid") variables["partition-size:init_boot"] = "invalid";
        std::fprintf(stderr, "(bootloader) %s: %s\nFinished. Total time: 0.001s\n", qPrintable(key), qPrintable(variables.value(key)));
        return 0;
    }
    if (base == "fastboot" && args.value(0) == "flash") {
        if (scenario == "failed-flash") { std::fputs("FAILED (remote: write failure)\n", stderr); return 1; }
        if (scenario.startsWith("failed-locked-flash")) {
            std::fputs("FAILED (remote: 'Flashing is not allowed in Lock State')\n", stderr);
            return scenario.endsWith("zero-exit") ? 0 : 1;
        }
        std::fprintf(stderr, "Sending '%s' OKAY\nWriting '%s' OKAY\nFinished. Total time: 0.1s\n", qPrintable(args.value(1)), qPrintable(args.value(1))); return 0;
    }
    if (args.value(0) == "reboot") {
        put(root + "/mode", args.value(1) == "bootloader" ? "fastboot" : "adb");
        put(root + "/userspace", "no"); return 0;
    }
    if (base == "adb" && args.value(0) == "shell") {
        if (args.join(' ').contains("__ROOT_KERNEL__")) {
            const auto d = mockDevice();
            QString text = "__ROOT_KERNEL__\n" + d.kernel + "\n__ROOT_ABI__\narm64-v8a\n__ROOT_PRODUCT__\nmock\n__ROOT_BUILD__\n" + d.fingerprint + "\n__ROOT_SLOT__\n" + (scenario == "direct-slot-changed" ? "_b\n" : "_a\n");
            if (args.join(' ').contains("ro.boot.flash.locked")) {
                const QByteArray locked = QFileInfo::exists(root + "/adb-locked") ? read(root + "/adb-locked") : QByteArray("0");
                text += "__ROOT_LOCKED__\n" + QString::fromUtf8(locked) + '\n';
            }
            text += "__ROOT_PARTITIONS__\nboot_a\ninit_boot_a\n__ROOT_END__\n";
            std::fputs(text.toUtf8().constData(), stdout);
        } else if (args.contains("sys.boot_completed")) std::puts("1");
        return 0;
    }
    if (args.value(0) == "install") {
        std::puts(scenario == "failed-install" ? "Failure [INSTALL_FAILED]" : "Success"); return 0;
    }
    return 0;
}
int main(int argc, char **argv)
{
    const QString base = QFileInfo(QString::fromLocal8Bit(argv[0])).baseName();
    if (base == "adb" || base == "fastboot") { QCoreApplication app(argc, argv); return helper(app); }
    QApplication app(argc, argv); app.setQuitOnLastWindowClosed(false);
    RootTests tests; return QTest::qExec(&tests, argc, argv);
}
#include "roottests.moc"
