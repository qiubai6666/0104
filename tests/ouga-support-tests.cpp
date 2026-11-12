#include "ouga-tests.h"

Partition OugaTests::image(const QString &name,
                  const QByteArray &bytes) {
    QString f = dir + "/" + name + ".img";
    put(f, bytes);
    Partition p;
    QString e;
    if (!OugaPackage::inspect(name, f, &p, &e))
      qFatal("Fixture error: %s", qPrintable(e));
    return p;
  }

Partition OugaTests::miscImage() {
    Partition p;
    p.name = "misc";
    p.path = dir + "/misc.img";
    const QByteArray bytes(512, 'm');
    if (!put(p.path, bytes)) qFatal("Unable to create misc fixture");
    p.bytes = p.expandedBytes = bytes.size();
    p.sha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    return p;
  }

QVector<Partition> OugaTests::images() {
    QVector<Partition> ps;
    for (const QString n :
         {"boot", "system", "my_company", "my_preload", "modem", "persist"})
      ps << image(n);
    return ps;
  }

QVector<Partition> OugaTests::cowCapacityImages() {
    return {image("system", QByteArray(2 * 1024 * 1024, 's')),
            image("my_company", QByteArray(1024 * 1024, 'c')),
            image("my_preload", QByteArray(1024 * 1024, 'p')),
            image("boot")};
  }

Options OugaTests::options(FlashMode mode,
                  Platform platform) {
    Options o;
    o.mode = mode;
    o.packagePlatform = platform;
    o.clearData = false;
    o.autoReboot = false;
    return o;
  }

Device OugaTests::standardFbdDevice(Platform platform, const QString &slot,
                           int modemLayout) {
    // 0: no selected modem; 1: physical A/B modem; 2: slotless modem.
    Device device = fixtureDevice(platform, slot);
    for (const QString suffix : {"a", "b"}) {
      device.partitions.insert("modem_backup_" + suffix);
      device.sizes["modem_backup_" + suffix] = 1024 * 1024;
      if (modemLayout != 1) {
        device.partitions.remove("modem_" + suffix);
        device.sizes.remove("modem_" + suffix);
      }
    }
    if (modemLayout == 2) {
      device.partitions.insert("modem");
      device.sizes["modem"] = 1024 * 1024;
    }
    return device;
  }

QVector<Partition> OugaTests::standardFbdImages(const QString &slot, int modemLayout) {
    // Sale FBD uses literal table names; full-package suffixes have separate routing tests.
    Q_UNUSED(slot);
    QVector<Partition> ps = {image("system", QByteArray(128, 's')),
                             image("modem_backup", QByteArray(96, 'r')),
                             image("boot", QByteArray(64, 'b')),
                             image("persist", QByteArray(32, 'p'))};
    if (modemLayout)
      ps << image("modem", QByteArray(48, 'm'));
    return ps;
  }

QStringList OugaTests::standardFbdCommands(FlashMode mode, Platform platform,
                                  const QString &slot, int modemLayout,
                                  bool clearData, bool autoReboot) {
    // oujiaflash.cs: full packages resolve slotless targets; sale FBD only
    // matches suffixed ordinary partitions and defers every modem-like image.
    const bool sale = mode == FlashMode::AfterSalesFastbootd;
    const bool deferred = modemLayout && platform == Platform::Qualcomm && modemLayout == 1;
    QStringList expected = {"delete-logical-partition system_a-cow"};
    if (sale) {
      expected << "flash boot_" + slot << "flash system_" + slot << "reboot bootloader";
      // modem_backup occurs first in the selected list, before modem.
      expected << "flash modem_a" << "flash modem_b";
      if (modemLayout) expected << "flash modem_a" << "flash modem_b";
      if (clearData || autoReboot) expected << "reboot fastboot";
    } else {
      expected << "flash persist";
      if (modemLayout && !deferred)
        expected << (modemLayout == 2 ? "flash modem" : "flash modem_" + slot);
      expected << "flash boot_" + slot << "flash modem_backup_" + slot
               << "flash system_" + slot;
      if (deferred)
        expected << "reboot bootloader" << "flash modem_a" << "flash modem_b"
                 << "reboot fastboot";
    }
    if (mode == FlashMode::Normal)
      expected << "erase frp";
    if (clearData) {
      expected << "erase userdata" << "erase metadata";
      if (platform == Platform::Qualcomm || mode == FlashMode::AfterSalesFastbootd)
        expected << "-w";
      if (mode == FlashMode::AfterSalesFastbootd)
        expected << "erase frp";
    }
    if (autoReboot)
      expected << "reboot";
    return expected;
  }

void OugaTests::configure(OugaFlashService &s) {
    OugaFlashService::Timing t;
    t.pollMs = 1;
    // Leave room for Windows scheduler jitter while keeping waits injected.
    t.modeTimeoutMs = 1500;
    t.stableWindowMs = 1000;
    t.waitScale = 0;
    t.readTimeoutMs = 10;
    s.setTiming(t);
    s.configure(dir + "/fake-fastboot.exe", dir + "/logs");
  }

void OugaTests::initTestCase() {
    testRoot = qEnvironmentVariable("ORANGE_TEST_ARTIFACTS");
    QVERIFY2(!testRoot.isEmpty(),
             "Run only with an isolated TEMP artifact directory");
    testRoot = QDir::fromNativeSeparators(testRoot);
    QVERIFY(QDir().mkpath(testRoot));
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("OrangeToolsTest");
    QCoreApplication::setApplicationName("OugaTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       testRoot + "/settings");
  }

void OugaTests::init() {
    dir = testRoot + "/" + QString::fromLatin1(QTest::currentTestFunction()) +
          "-" + QUuid::createUuid().toString(QUuid::Id128);
    QVERIFY(QDir().mkpath(dir));
    testResourceDirectory = dir + "/nonexistent-tools";
    DeviceOperationLease::setIdleCheck({});
    DeviceOperationLease::setCommandCheck({});
    DeviceOperationLease::setReadyCheck({});
  }

void OugaTests::cleanup() {
    DeviceOperationLease::setCommandCheck({});
    DeviceOperationLease::setReadyCheck({});
    QVERIFY2(!DeviceOperationLease::owner(), "Leaked device lease");
  }

QStringList OugaTests::criticalImages(Platform platform) {
    return platform == Platform::Qualcomm
        ? QStringList{"boot", "dtbo", "init_boot", "modem", "recovery",
                      "vbmeta", "vbmeta_system", "vbmeta_vendor", "vendor_boot"}
        : QStringList{"boot", "dtbo", "init_boot", "lk", "vbmeta",
                      "vbmeta_system", "vbmeta_vendor", "vendor_boot"};
  }

QVector<Partition> OugaTests::repairImages(Platform platform) {
    QVector<Partition> ps;
    for (const QString &name : criticalImages(platform)) ps << image(name);
    // Neither source enumeration nor UI selection order should affect writes.
    std::reverse(ps.begin(), ps.end());
    return ps;
  }

Device OugaTests::repairDevice(Platform platform, const QString &start, int layout) {
    auto device = fixtureDevice(platform, start, false);
    for (const QString &name : criticalImages(platform)) {
      if (layout == 0 || (layout == 2 && name != "boot" && name != "modem" && name != "lk")) continue;
      device.partitions.remove(name + "_a");
      device.partitions.remove(name + "_b");
      device.sizes.remove(name + "_a");
      device.sizes.remove(name + "_b");
      device.partitions.insert(name);
      device.sizes[name] = 1024 * 1024;
      device.variables["has-slot:" + name] = "no";
    }
    return device;
  }

QStringList OugaTests::repairCommands(Platform platform, int) {
    QStringList cmds;
    for (const QString &name : criticalImages(platform))
      cmds << "flash " + name + "_a" << "flash " + name + "_b";
    return cmds << "reboot fastboot";
  }

QStringList OugaTests::repairTrace(const FakeRunner &runner) {
    QStringList out;
    for (const QString &cmd : runner.trace)
      if (!cmd.startsWith("getvar ") && cmd != "devices")
        out << (cmd.startsWith("flash ") ? cmd.section(' ', 0, 1) : cmd);
    return out;
  }

Device OugaTests::afterSalesDevice(Platform platform, const QString &start,
                          int largerSlot, bool slotless) {
    Device device = fixtureDevice(platform, start, false);
    if (largerSlot == 1) device.sizes["system_a"] += 1024;
    if (largerSlot == 2) device.sizes["system_b"] += 1024;
    for (const QString name : {"modem_backup", "abl"})
      for (const QString slot : {"a", "b"}) {
        device.partitions.insert(name + "_" + slot);
        device.sizes[name + "_" + slot] = 1024 * 1024;
      }
    if (slotless)
      for (const QString name : {"boot", "modem", "modem_backup"}) {
        for (const QString slot : {"a", "b"}) {
          device.partitions.remove(name + "_" + slot);
          device.sizes.remove(name + "_" + slot);
        }
        device.partitions.insert(name);
        device.sizes[name] = 1024 * 1024;
        device.variables["has-slot:" + name] = "no";
      }
    return device;
  }

QVector<Partition> OugaTests::afterSalesImages(Platform platform) {
    QVector<Partition> ps;
    for (const QString &name : criticalImages(platform))
      ps << image(name, QByteArray(64, 'c'));
    if (platform == Platform::MediaTek)
      ps << image("modem", QByteArray(32, 'm'));
    ps << image("modem_backup", QByteArray(96, 'b'))
       << image("abl", QByteArray(128, 'a'))
       << image("system", QByteArray(512, 's'))
       << image("super", superBytes());
    return ps;
  }

QStringList OugaTests::afterSalesCommands(Platform platform, const QString &finalSlot,
                                 bool slotless, bool clear, bool reboot) {
    QStringList cmds;
    for (const QString &name : criticalImages(platform)) {
      cmds << "flash " + name + "_a" << "flash " + name + "_b";
    }
    cmds << "reboot fastboot" << "delete-logical-partition system_a-cow";
    if (platform == Platform::MediaTek && !slotless)
      cmds << "flash modem_a" << "flash modem_b";
    if (!slotless) cmds << "flash modem_backup_a" << "flash modem_backup_b";
    cmds << "flash abl_a" << "flash abl_b" << "getvar all"
         << "set_active " + finalSlot;
    if (clear) {
      cmds << "erase userdata" << "erase metadata";
      cmds << "-w" << "erase frp";
    }
    if (reboot) cmds << "reboot";
    return cmds;
  }
