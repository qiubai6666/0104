#include "apptheme.h"
#include "partitiontablemodel.h"
#include "visualflashtable.h"
#include "visualflashtypes.h"

#include <QApplication>
#include <QFile>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtTest>

class VisualFlashTests : public QObject
{
    Q_OBJECT

private slots:
    void formatsBytes();
    void classifiesProtection();
    void validatesNamesAndPaths();
    void blocksWrites();
    void blocksAdbUnsafeWrites();
    void frpWriteBlockedButEraseAllowed();
    void frpDetectionIsExact();
    void detectsStreamErrorLines();
    void detectsSparseMagic();
    void parsesFastbootTable();
    void parsesAdbTable();
    void parsesAdbTableWithoutMounts();
    void rejectsIncompleteAdbOutput();
    void parsesFastbootProgressLines();
    void computesWeightedPercent();
    void ignoredNamesAndBackupScope();
    void modelTracksSelectionAndStatus();
    void proxyFiltersByNameAndImage();
    void lightAppearanceIsReadable();
};

void VisualFlashTests::formatsBytes()
{
    QCOMPARE(VisualFlash::formatBytes(0), QStringLiteral("--"));
    QCOMPARE(VisualFlash::formatBytes(512), QStringLiteral("512 B"));
    QCOMPARE(VisualFlash::formatBytes(1536), QStringLiteral("1.50 KiB"));
    QCOMPARE(VisualFlash::formatBytes(1024LL * 1024 * 1024), QStringLiteral("1.00 GiB"));
}

void VisualFlashTests::classifiesProtection()
{
    QVERIFY(VisualFlash::hardBlockedPartition(QStringLiteral("frp")));
    QVERIFY(VisualFlash::hardBlockedPartition(QStringLiteral("prog_firehose_ddr")));
    QVERIFY(VisualFlash::hardBlockedPartition(QStringLiteral("gpt_main0")));
    QVERIFY(!VisualFlash::hardBlockedPartition(QStringLiteral("boot_a")));

    QVERIFY(VisualFlash::softProtectedPartition(QStringLiteral("userdata")));
    QVERIFY(VisualFlash::softProtectedPartition(QStringLiteral("modemst1")));
    QVERIFY(VisualFlash::softProtectedPartition(QStringLiteral("oplusstanvbk_b")));
    QVERIFY(!VisualFlash::softProtectedPartition(QStringLiteral("boot_a")));

    // userdata 属于软保护，不进入硬禁；frp 两者都不是软保护。
    QVERIFY(!VisualFlash::hardBlockedPartition(QStringLiteral("userdata")));
    QVERIFY(!VisualFlash::softProtectedPartition(QStringLiteral("frp")));

    VisualFlash::PartitionEntry entry;
    entry.name = QStringLiteral("persist");
    VisualFlash::applyProtection(&entry);
    QVERIFY(entry.softProtected);
    QVERIFY(!entry.hardBlocked);
    QVERIFY(entry.note.contains(QStringLiteral("保护分区")));

    VisualFlash::PartitionEntry frp;
    frp.name = QStringLiteral("frp");
    VisualFlash::applyProtection(&frp);
    QVERIFY(frp.hardBlocked);
    QVERIFY(frp.note.contains(QStringLiteral("不允许写入")));
    QVERIFY(frp.note.contains(QStringLiteral("仅可回读或擦除")));
    QVERIFY(frp.note.contains(QStringLiteral("二次确认")));

    VisualFlash::PartitionEntry misc;
    misc.name = QStringLiteral("misc");
    VisualFlash::applyProtection(&misc);
    QVERIFY(misc.hardBlocked);
    QVERIFY(misc.note.contains(QStringLiteral("不允许写入或擦除")));
    QVERIFY(!misc.note.contains(QStringLiteral("二次确认")));
}

void VisualFlashTests::validatesNamesAndPaths()
{
    QVERIFY(VisualFlash::validPartitionName(QStringLiteral("boot_a")));
    QVERIFY(!VisualFlash::validPartitionName(QStringLiteral("boot a")));
    QVERIFY(!VisualFlash::validPartitionName(QStringLiteral("boot;rm -rf")));
    QVERIFY(!VisualFlash::validPartitionName(QString()));

    QVERIFY(VisualFlash::validBlockPath(QStringLiteral("/dev/block/by-name/boot_a"),
                                        QStringLiteral("boot_a")));
    QVERIFY(VisualFlash::validBlockPath(
        QStringLiteral("/dev/block/bootdevice/by-name/boot_a"), QStringLiteral("boot_a")));
    QVERIFY(!VisualFlash::validBlockPath(QStringLiteral("/dev/block/by-name/boot_b"),
                                         QStringLiteral("boot_a")));
    QVERIFY(!VisualFlash::validBlockPath(QStringLiteral("/tmp/boot_a"),
                                         QStringLiteral("boot_a")));
}

void VisualFlashTests::blocksWrites()
{
    QVector<VisualFlash::PartitionEntry> items;
    QVERIFY(!VisualFlash::writeBlockedReason(items, true, VisualFlash::Transport::Fastboot,
                                             VisualFlash::Operation::Write)
                 .isEmpty());

    VisualFlash::PartitionEntry boot;
    boot.name = QStringLiteral("boot_a");
    VisualFlash::applyProtection(&boot);
    items.append(boot);
    QVERIFY(VisualFlash::writeBlockedReason(items, true, VisualFlash::Transport::Fastboot,
                                            VisualFlash::Operation::Write)
                .isEmpty());

    VisualFlash::PartitionEntry data;
    data.name = QStringLiteral("userdata");
    VisualFlash::applyProtection(&data);
    items.append(data);
    const QString protectedReason =
        VisualFlash::writeBlockedReason(items, true, VisualFlash::Transport::Fastboot,
                                        VisualFlash::Operation::Write);
    QVERIFY(protectedReason.contains(QStringLiteral("userdata")));
    QVERIFY(protectedReason.contains(QStringLiteral("保护分区")));
    QVERIFY(VisualFlash::writeBlockedReason(items, false, VisualFlash::Transport::Fastboot,
                                            VisualFlash::Operation::Write)
                .isEmpty());

    QVector<VisualFlash::PartitionEntry> hardOnly;
    VisualFlash::PartitionEntry frp;
    frp.name = QStringLiteral("frp");
    VisualFlash::applyProtection(&frp);
    hardOnly.append(frp);
    const QString hardReason =
        VisualFlash::writeBlockedReason(hardOnly, false, VisualFlash::Transport::Fastboot,
                                        VisualFlash::Operation::Write);
    QVERIFY(hardReason.contains(QStringLiteral("frp")));
    QVERIFY(hardReason.contains(QStringLiteral("不允许写入")));
    QVERIFY(hardReason.contains(QStringLiteral("仅可回读或擦除")));
}

void VisualFlashTests::blocksAdbUnsafeWrites()
{
    VisualFlash::PartitionEntry super;
    super.name = QStringLiteral("super");
    super.blockPath = QStringLiteral("/dev/block/by-name/super");
    VisualFlash::applyProtection(&super);
    const QVector<VisualFlash::PartitionEntry> superItems{super};
    QVERIFY(VisualFlash::writeBlockedReason(superItems, false, VisualFlash::Transport::Fastboot,
                                            VisualFlash::Operation::Write)
                .isEmpty());
    const QString superReason =
        VisualFlash::writeBlockedReason(superItems, false, VisualFlash::Transport::Adb,
                                        VisualFlash::Operation::Write);
    QVERIFY(superReason.contains(QStringLiteral("super")));
    QVERIFY(superReason.contains(QStringLiteral("Fastboot")));

    VisualFlash::PartitionEntry boot;
    boot.name = QStringLiteral("boot_a");
    boot.mounted = true;
    VisualFlash::applyProtection(&boot);
    const QVector<VisualFlash::PartitionEntry> bootItems{boot};
    QVERIFY(VisualFlash::writeBlockedReason(bootItems, true, VisualFlash::Transport::Fastboot,
                                            VisualFlash::Operation::Write)
                .isEmpty());
    QVERIFY(VisualFlash::writeBlockedReason(bootItems, true, VisualFlash::Transport::Adb,
                                            VisualFlash::Operation::Write)
                .contains(QStringLiteral("挂载")));

    VisualFlash::PartitionEntry data;
    data.name = QStringLiteral("userdata");
    data.mounted = true;
    VisualFlash::applyProtection(&data);
    const QString mountedReason = VisualFlash::writeBlockedReason(
        QVector<VisualFlash::PartitionEntry>{data}, true, VisualFlash::Transport::Adb,
        VisualFlash::Operation::Write);
    QVERIFY(mountedReason.contains(QStringLiteral("挂载")));
    QVERIFY(!mountedReason.contains(QStringLiteral("属于保护分区")));
}

void VisualFlashTests::frpWriteBlockedButEraseAllowed()
{
    VisualFlash::PartitionEntry frp;
    frp.name = QStringLiteral("frp");
    frp.blockPath = QStringLiteral("/dev/block/by-name/frp");
    VisualFlash::applyProtection(&frp);
    const QVector<VisualFlash::PartitionEntry> frpItems{frp};

    for (const auto transport :
         {VisualFlash::Transport::Adb, VisualFlash::Transport::Fastboot}) {
        const QString writeReason = VisualFlash::writeBlockedReason(
            frpItems, false, transport, VisualFlash::Operation::Write);
        QVERIFY(writeReason.contains(QStringLiteral("不允许写入")));
        QVERIFY(VisualFlash::writeBlockedReason(frpItems, false, transport,
                                                VisualFlash::Operation::Erase)
                    .isEmpty());
        QVERIFY(VisualFlash::writeBlockedReason(frpItems, true, transport,
                                                VisualFlash::Operation::Erase)
                    .isEmpty());
    }

    VisualFlash::PartitionEntry mountedFrp = frp;
    mountedFrp.mounted = true;
    QVERIFY(VisualFlash::writeBlockedReason(QVector<VisualFlash::PartitionEntry>{mountedFrp},
                                            false, VisualFlash::Transport::Adb,
                                            VisualFlash::Operation::Erase)
                .contains(QStringLiteral("挂载")));
    QVERIFY(VisualFlash::writeBlockedReason(QVector<VisualFlash::PartitionEntry>{mountedFrp},
                                            false, VisualFlash::Transport::Fastboot,
                                            VisualFlash::Operation::Erase)
                .isEmpty());

    VisualFlash::PartitionEntry data;
    data.name = QStringLiteral("userdata");
    VisualFlash::applyProtection(&data);
    const QString mixedReason = VisualFlash::writeBlockedReason(
        QVector<VisualFlash::PartitionEntry>{frp, data}, true, VisualFlash::Transport::Adb,
        VisualFlash::Operation::Erase);
    QVERIFY(mixedReason.contains(QStringLiteral("userdata")));
    QVERIFY(mixedReason.contains(QStringLiteral("保护分区")));
    QVERIFY(!mixedReason.contains(QStringLiteral("frp")));

    VisualFlash::PartitionEntry misc;
    misc.name = QStringLiteral("misc");
    VisualFlash::applyProtection(&misc);
    const QString writeMixed = VisualFlash::writeBlockedReason(
        QVector<VisualFlash::PartitionEntry>{frp, misc}, false,
        VisualFlash::Transport::Fastboot, VisualFlash::Operation::Write);
    QVERIFY(writeMixed.contains(QStringLiteral("misc")));
    QVERIFY(writeMixed.contains(QStringLiteral("frp")));
    QVERIFY(writeMixed.contains(QStringLiteral("仅可回读或擦除")));
    QVERIFY(writeMixed.contains(QStringLiteral("仅支持回读")));
    const QString eraseMixed = VisualFlash::writeBlockedReason(
        QVector<VisualFlash::PartitionEntry>{frp, misc}, false,
        VisualFlash::Transport::Fastboot, VisualFlash::Operation::Erase);
    QVERIFY(eraseMixed.contains(QStringLiteral("misc")));
    QVERIFY(!eraseMixed.contains(QStringLiteral("frp")));

    for (const QString &name : {QStringLiteral("gpt_main0"), QStringLiteral("misc"),
                                QStringLiteral("prog_firehose_ddr"),
                                QStringLiteral("super_empty"), QStringLiteral("payload")}) {
        VisualFlash::PartitionEntry entry;
        entry.name = name;
        VisualFlash::applyProtection(&entry);
        QVERIFY2(!VisualFlash::writeBlockedReason(QVector<VisualFlash::PartitionEntry>{entry},
                                                  false, VisualFlash::Transport::Fastboot,
                                                  VisualFlash::Operation::Erase)
                      .isEmpty(),
                 qPrintable(name));
    }
}

void VisualFlashTests::frpDetectionIsExact()
{
    QVERIFY(VisualFlash::frpPartition(QStringLiteral("frp")));
    QVERIFY(VisualFlash::frpPartition(QStringLiteral("FRP")));
    QVERIFY(VisualFlash::frpPartition(QStringLiteral("frp_b")));
    QVERIFY(!VisualFlash::frpPartition(QStringLiteral("frp_tool")));
    QVERIFY(!VisualFlash::frpPartition(QStringLiteral("boot")));
    QVERIFY(!VisualFlash::frpPartition(QString()));

    VisualFlash::PartitionEntry frp;
    frp.name = QStringLiteral("frp");
    VisualFlash::PartitionEntry boot;
    boot.name = QStringLiteral("boot_a");
    QVERIFY(VisualFlash::containsFrp(QVector<VisualFlash::PartitionEntry>{boot, frp}));
    QVERIFY(!VisualFlash::containsFrp(QVector<VisualFlash::PartitionEntry>{boot}));
    QVERIFY(!VisualFlash::containsFrp(QVector<VisualFlash::PartitionEntry>{}));
}

void VisualFlashTests::detectsStreamErrorLines()
{
    QVERIFY(VisualFlash::streamErrorLine(QString()).isEmpty());
    QVERIFY(VisualFlash::streamErrorLine(
                QStringLiteral("dd: error writing '/dev/block/by-name/boot_a': "
                               "Input/output error"))
                .contains(QStringLiteral("Input/output error")));
    QVERIFY(VisualFlash::streamErrorLine(
                QStringLiteral("dd: writing '/dev/block/by-name/boot_a': I/O error"))
                .contains(QStringLiteral("I/O error")));
    QVERIFY(VisualFlash::streamErrorLine(
                QStringLiteral("dd: writing '/dev/block/by-name/boot_a': "
                               "No space left on device"))
                .contains(QStringLiteral("No space left")));
    QVERIFY(VisualFlash::streamErrorLine(
                QStringLiteral("FAILED (remote: 'Partition not found')"))
                .contains(QStringLiteral("FAILED")));
    QCOMPARE(VisualFlash::streamErrorLine(
                 QStringLiteral("first line\nNo such file\nPermission denied")),
             QStringLiteral("No such file"));

    QVERIFY(VisualFlash::streamErrorLine(
                QStringLiteral("2+0 records in\n2+0 records out\n"
                               "16 bytes (16 B) copied, 0.001 s, 16 kB/s"))
                .isEmpty());
    QVERIFY(VisualFlash::streamErrorLine(
                QStringLiteral("OKAY\nSending 'boot' (16 KB)\nWriting 'boot'\n"
                               "Erasing 'boot'"))
                .isEmpty());
    QVERIFY(VisualFlash::streamErrorLine(QStringLiteral("adb: warning: something"))
                .isEmpty());
    QVERIFY(VisualFlash::streamErrorLine(QStringLiteral("0 errors")).isEmpty());
}

void VisualFlashTests::detectsSparseMagic()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString raw = directory.filePath(QStringLiteral("boot.img"));
    QFile rawFile(raw);
    QVERIFY(rawFile.open(QIODevice::WriteOnly));
    rawFile.write(QByteArray("ANDROID!", 8));
    rawFile.close();
    QVERIFY(!VisualFlash::isSparseImage(raw));

    const QString sparse = directory.filePath(QStringLiteral("system.img"));
    QFile sparseFile(sparse);
    QVERIFY(sparseFile.open(QIODevice::WriteOnly));
    sparseFile.write(QByteArray("\x3A\xFF\x26\xED", 4));
    sparseFile.write(QByteArray(64, '\0'));
    sparseFile.close();
    QVERIFY(VisualFlash::isSparseImage(sparse));

    const QString named = directory.filePath(QStringLiteral("vendor.img.sparse"));
    QFile namedFile(named);
    QVERIFY(namedFile.open(QIODevice::WriteOnly));
    namedFile.write(QByteArray("ANDROID!", 8));
    namedFile.close();
    QVERIFY(VisualFlash::isSparseImage(named));
}

void VisualFlashTests::parsesFastbootTable()
{
    const QString output = QStringLiteral(
        "(bootloader) product: marble\n"
        "(bootloader) current-slot: b\n"
        "(bootloader) unlocked: yes\n"
        "(bootloader) is-userspace: no\n"
        "(bootloader) partition-size:boot_a: 0x6000000\n"
        "(bootloader) partition-type:boot_a: raw\n"
        "(bootloader) has-slot:boot_a: yes\n"
        "(bootloader) partition-size:boot_b: 0x6000000\n"
        "(bootloader) partition-type:boot_b: raw\n"
        "(bootloader) partition-size:super: 0x40000000\n"
        "(bootloader) partition-type:super: raw\n"
        "(bootloader) is-logical:system_a: yes\n"
        "(bootloader) partition-size:system_a: 0x20000000\n"
        "(bootloader) partition-type:system_a: raw\n");

    const VisualFlash::TableSnapshot table =
        VisualFlash::parseFastbootTable(QStringLiteral("abc123"), output);
    QCOMPARE(table.serial, QStringLiteral("abc123"));
    QCOMPARE(table.product, QStringLiteral("marble"));
    QCOMPARE(table.currentSlot, QStringLiteral("b"));
    QCOMPARE(table.mode, QStringLiteral("Fastboot"));
    QVERIFY(table.unlocked);
    QVERIFY(table.unlockKnown);
    QCOMPARE(table.partitions.size(), 4);

    for (const auto &entry : table.partitions) {
        if (entry.name == QStringLiteral("boot_a")) {
            QCOMPARE(entry.bytes, qint64(0x6000000));
            QCOMPARE(entry.slot, QStringLiteral("a"));
            QCOMPARE(entry.type, QStringLiteral("raw"));
            QVERIFY(!entry.logical);
        } else if (entry.name == QStringLiteral("super")) {
            QCOMPARE(entry.slot, QStringLiteral("-"));
            QVERIFY(!entry.logical);
            // super 是逻辑分区的容器，名称本身不在保护名单里。
            QVERIFY(!entry.hardBlocked);
        } else if (entry.name == QStringLiteral("system_a")) {
            QVERIFY(entry.logical);
            QCOMPARE(entry.bytes, qint64(0x20000000));
        }
    }

    const VisualFlash::TableSnapshot empty =
        VisualFlash::parseFastbootTable(QStringLiteral("abc123"), QString());
    QVERIFY(empty.partitions.isEmpty());
    QVERIFY(!empty.warnings.isEmpty());
}

void VisualFlashTests::parsesAdbTable()
{
    const QString output = QStringLiteral(
        "__QF_SLOT__\n"
        "\n"
        "__QF_PRODUCT__\n"
        "marble\n"
        "__QF_LOCKED__\n"
        "0\n"
        "__QF_LS__\n"
        "__QF_ROOT=/dev/block/by-name\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 boot_a -> /dev/block/sde12\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 super -> /dev/block/sde20\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 system_a -> /dev/block/dm-0\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 persist -> /dev/block/sda3\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 userdata -> /dev/block/sda4\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 slot_metadata -> /dev/block/sde3\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 sda -> /dev/block/sda\n"
        "__QF_PROC__\n"
        "major minor  #blocks  name\n"
        "\n"
        " 259        0    4194304 sde\n"
        " 259       12     524288 sde12\n"
        " 259       20   20971520 sde20\n"
        " 253        0   10485760 dm-0\n"
        "   8        3      32768 sda3\n"
        "   8        4    8388608 sda4\n"
        "__QF_MOUNTS__\n"
        "/dev/block/dm-0 /system ext4 rw,seclabel,relatime 0 0\n"
        "/dev/block/sda3 /mnt/vendor/persist ext4 rw,seclabel,relatime 0 0\n"
        "/dev/block/dm-4 /data f2fs rw,seclabel,relatime 0 0\n"
        "tmpfs /mnt/vendor tmpfs rw 0 0\n");

    VisualFlash::TableSnapshot table;
    QString error;
    QVERIFY2(VisualFlash::parseAdbTable(output, &table, &error), qPrintable(error));
    QCOMPARE(table.mode, QStringLiteral("ADB"));
    QCOMPARE(table.product, QStringLiteral("marble"));
    QCOMPARE(table.partitions.size(), 5);
    QVERIFY(table.unlockKnown);
    QVERIFY(table.unlocked);
    // slot_metadata 与整盘节点 sda 被过滤，但仍会留下提示。
    QVERIFY(table.warnings.filter(QStringLiteral("已忽略")).size() == 1);
    QVERIFY(table.warnings.join(QStringLiteral("\n")).contains(QStringLiteral("挂载")));
    QVERIFY(VisualFlash::adbTableScript().contains(QStringLiteral("__QF_MOUNTS__")));
    QVERIFY(VisualFlash::adbTableScript().contains(QStringLiteral("/proc/mounts")));

    for (const auto &entry : table.partitions) {
        if (entry.name == QStringLiteral("boot_a")) {
            QCOMPARE(entry.bytes, qint64(524288) * 1024);
            QCOMPARE(entry.blockPath, QStringLiteral("/dev/block/by-name/boot_a"));
            QCOMPARE(entry.slot, QStringLiteral("a"));
            QVERIFY(!entry.logical);
            QVERIFY(!entry.mounted);
        } else if (entry.name == QStringLiteral("system_a")) {
            QVERIFY(entry.logical);
            QCOMPARE(entry.bytes, qint64(10485760) * 1024);
            QVERIFY(entry.mounted);
        } else if (entry.name == QStringLiteral("persist")) {
            QVERIFY(entry.softProtected);
            QVERIFY(entry.mounted);
        } else if (entry.name == QStringLiteral("userdata")) {
            QVERIFY(entry.softProtected);
            QCOMPARE(entry.bytes, qint64(8388608) * 1024);
            // /data 常来自 dm-4，只能靠挂载点映射到 userdata。
            QVERIFY(entry.mounted);
        } else if (entry.name == QStringLiteral("super")) {
            QVERIFY(!entry.mounted);
        }
    }
}

void VisualFlashTests::parsesAdbTableWithoutMounts()
{
    const QString output = QStringLiteral(
        "__QF_SLOT__\n"
        "a\n"
        "__QF_PRODUCT__\n"
        "marble\n"
        "__QF_LOCKED__\n"
        "0\n"
        "__QF_LS__\n"
        "__QF_ROOT=/dev/block/by-name\n"
        "lrwxrwxrwx 1 root root 16 1970-01-01 00:00 boot_a -> /dev/block/sde12\n"
        "__QF_PROC__\n"
        "major minor  #blocks  name\n"
        "\n"
        " 259       12     524288 sde12\n");

    VisualFlash::TableSnapshot table;
    QString error;
    QVERIFY2(VisualFlash::parseAdbTable(output, &table, &error), qPrintable(error));
    QVERIFY(!table.partitions.isEmpty());
    for (const auto &entry : table.partitions) QVERIFY(!entry.mounted);
    QVERIFY(table.warnings.join(QStringLiteral("\n")).contains(QStringLiteral("无法确认")));
}

void VisualFlashTests::rejectsIncompleteAdbOutput()
{
    VisualFlash::TableSnapshot table;
    QString error;
    QVERIFY(!VisualFlash::parseAdbTable(QStringLiteral("__QF_PRODUCT__\nmarble\n"), &table,
                                        &error));
    QVERIFY(!error.isEmpty());

    const QString emptyListing = QStringLiteral(
        "__QF_SLOT__\na\n__QF_PRODUCT__\nmarble\n__QF_LS__\n__QF_ROOT=/dev/block/by-name\n"
        "__QF_PROC__\nmajor minor #blocks name\n");
    QVERIFY(!VisualFlash::parseAdbTable(emptyListing, &table, &error));
    QVERIFY(error.contains(QStringLiteral("by-name")));
}

void VisualFlashTests::parsesFastbootProgressLines()
{
    const auto sending = VisualFlash::parseFastbootLine(
        QStringLiteral("Sending 'boot_a' (98304 KB)                        OKAY [  2.345s]"));
    QVERIFY(sending.kind == VisualFlash::FastbootLine::Sending);
    QCOMPARE(sending.partition, QStringLiteral("boot_a"));
    QCOMPARE(sending.bytes, qint64(98304) * 1024);

    const auto writing = VisualFlash::parseFastbootLine(
        QStringLiteral("Writing 'boot_a'                                   OKAY [  0.456s]"));
    QVERIFY(writing.kind == VisualFlash::FastbootLine::Writing);

    const auto erasing =
        VisualFlash::parseFastbootLine(QStringLiteral("Erasing 'userdata'  OKAY [ 0.1s]"));
    QVERIFY(erasing.kind == VisualFlash::FastbootLine::Erasing);

    const auto failed = VisualFlash::parseFastbootLine(
        QStringLiteral("FAILED (remote: 'Partition not found')"));
    QVERIFY(failed.kind == VisualFlash::FastbootLine::Failed);
    QVERIFY(failed.detail.contains(QStringLiteral("Partition not found")));

    const auto sparse = VisualFlash::parseFastbootLine(
        QStringLiteral("Sending sparse 'super' 1/3 (262140 KB)  OKAY [ 6.2s]"));
    QVERIFY(sparse.kind == VisualFlash::FastbootLine::Sending);
    QCOMPARE(sparse.partition, QStringLiteral("super"));

    const auto okay = VisualFlash::parseFastbootLine(QStringLiteral("OKAY [  0.001s]"));
    QVERIFY(okay.kind == VisualFlash::FastbootLine::Okay);
}

void VisualFlashTests::computesWeightedPercent()
{
    QCOMPARE(VisualFlash::weightedPercent(0, 100, 100, 0.5), 50);
    QCOMPARE(VisualFlash::weightedPercent(100, 100, 100, 1.0), 99);  // 只在成功后由界面置 100
    QCOMPARE(VisualFlash::weightedPercent(50, 100, 100, 0.0), 50);
    QCOMPARE(VisualFlash::weightedPercent(0, 0, 0, 0.5), -1);
}

void VisualFlashTests::ignoredNamesAndBackupScope()
{
    // 参考规则：名字含 slot、或整盘节点 sda..sdf 都不算分区。
    QVERIFY(VisualFlash::ignoredPartitionName(QStringLiteral("slot_metadata")));
    QVERIFY(VisualFlash::ignoredPartitionName(QStringLiteral("ffu_slot")));
    QVERIFY(VisualFlash::ignoredPartitionName(QStringLiteral("sda")));
    QVERIFY(VisualFlash::ignoredPartitionName(QStringLiteral("SDF")));
    QVERIFY(!VisualFlash::ignoredPartitionName(QStringLiteral("boot_a")));
    QVERIFY(!VisualFlash::ignoredPartitionName(QStringLiteral("sdg")));  // 只排除 sda..sdf
    QVERIFY(!VisualFlash::ignoredPartitionName(QStringLiteral("system")));

    VisualFlash::PartitionEntry boot;
    boot.name = QStringLiteral("boot_a");
    VisualFlash::PartitionEntry logical;
    logical.name = QStringLiteral("system");
    logical.logical = true;
    VisualFlash::PartitionEntry userdata;
    userdata.name = QStringLiteral("UserData");

    // backupItems 只负责剔除 userdata；slot/整盘节点在解析阶段已被过滤。
    QStringList skipped;
    const QVector<VisualFlash::PartitionEntry> items =
        VisualFlash::backupItems({boot, logical, userdata}, &skipped);
    QCOMPARE(items.size(), 2);
    QCOMPARE(skipped, QStringList{QStringLiteral("UserData")});
    QCOMPARE(items.first().name, QStringLiteral("boot_a"));
}

void VisualFlashTests::modelTracksSelectionAndStatus()
{
    QVector<VisualFlash::PartitionEntry> entries;
    auto make = [](const QString &name, qint64 bytes) {
        VisualFlash::PartitionEntry entry;
        entry.name = name;
        entry.bytes = bytes;
        entry.blockPath = QStringLiteral("/dev/block/by-name/") + name;
        VisualFlash::applyProtection(&entry);
        return entry;
    };
    entries << make(QStringLiteral("boot_a"), 64 * 1024 * 1024);
    entries << make(QStringLiteral("userdata"), 8LL * 1024 * 1024 * 1024);
    entries << make(QStringLiteral("frp"), 512 * 1024);

    PartitionTableModel model;
    model.setEntries(entries);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.columnCount(), int(PartitionTableModel::ColumnCount));

    const QModelIndex name = model.index(0, PartitionTableModel::NameColumn);
    QCOMPARE(name.data(Qt::DisplayRole).toString(), QStringLiteral("boot_a"));
    QCOMPARE(model.index(0, PartitionTableModel::SizeColumn).data(Qt::DisplayRole).toString(),
             QStringLiteral("64.00 MiB"));
    QCOMPARE(model.index(0, PartitionTableModel::SlotColumn).data(Qt::DisplayRole).toString(),
             QStringLiteral("a"));
    QCOMPARE(model.index(2, PartitionTableModel::SlotColumn).data(Qt::DisplayRole).toString(),
             QStringLiteral("-"));
    // frp 可擦不可写；绑定镜像清空 note 后，兜底 tooltip 仍要说明可擦除。
    QVERIFY(model.index(2, PartitionTableModel::SelectColumn)
                .data(Qt::ToolTipRole)
                .toString()
                .contains(QStringLiteral("擦除")));
    model.setImage(2, QStringLiteral("/tmp/frp.img"));
    QVERIFY(model.index(2, PartitionTableModel::SelectColumn)
                .data(Qt::ToolTipRole)
                .toString()
                .contains(QStringLiteral("擦除")));
    QVERIFY(!model.index(0, PartitionTableModel::SelectColumn)
                 .data(Qt::ToolTipRole)
                 .toString()
                 .contains(QStringLiteral("擦除")));

    QSignalSpy changed(&model, &PartitionTableModel::selectionChanged);
    QVERIFY(model.setData(model.index(0, PartitionTableModel::SelectColumn), Qt::Checked,
                          Qt::CheckStateRole));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(model.selectedCount(), 1);
    QCOMPARE(model.selectedBytes(), qint64(64 * 1024 * 1024));

    model.setAllSelected(true);
    QCOMPARE(model.selectedCount(), 3);
    QVERIFY(model.overallCheckState() == Qt::Checked);
    model.setAllSelected(false);
    QVERIFY(model.overallCheckState() == Qt::Unchecked);

    model.setImage(0, QStringLiteral("/tmp/boot.img"));
    QCOMPARE(model.index(0, PartitionTableModel::ImageColumn)
                 .data(Qt::DisplayRole)
                 .toString(),
             QStringLiteral("boot.img"));
    // 未绑定镜像时给可点击提示，而不是空白单元格。
    QCOMPARE(model.index(1, PartitionTableModel::ImageColumn)
                 .data(Qt::DisplayRole)
                 .toString(),
             QStringLiteral("双击选择镜像"));
    model.setData(model.index(0, PartitionTableModel::SelectColumn), Qt::Checked,
                  Qt::CheckStateRole);
    QCOMPARE(model.boundCount(), 1);

    model.setStatus(QStringLiteral("boot_a"), VisualFlash::RowStatus::Failed,
                    QStringLiteral("设备断开"));
    QCOMPARE(model.index(0, PartitionTableModel::StatusColumn).data(Qt::DisplayRole).toString(),
             QStringLiteral("失败"));
    QVERIFY(model.index(0, PartitionTableModel::StatusColumn).data(Qt::ToolTipRole).toString()
                .contains(QStringLiteral("设备断开")));

    model.resetStatuses();
    QCOMPARE(model.index(0, PartitionTableModel::StatusColumn).data(Qt::DisplayRole).toString(),
             QStringLiteral("待命"));
}

void VisualFlashTests::proxyFiltersByNameAndImage()
{
    QVector<VisualFlash::PartitionEntry> entries;
    for (const QString &name : {QStringLiteral("boot_a"), QStringLiteral("super"),
                                QStringLiteral("vendor_a")}) {
        VisualFlash::PartitionEntry entry;
        entry.name = name;
        entry.bytes = 1024;
        VisualFlash::applyProtection(&entry);
        entries.append(entry);
    }
    PartitionTableModel model;
    model.setEntries(entries);
    PartitionFilterProxy proxy;
    proxy.setSourceModel(&model);

    QCOMPARE(proxy.rowCount(), 3);
    proxy.setSearchText(QStringLiteral("BOOT"));
    QCOMPARE(proxy.rowCount(), 1);
    proxy.setSearchText(QStringLiteral("vendor.img"));
    QCOMPARE(proxy.rowCount(), 0);
    model.setImage(2, QStringLiteral("/tmp/vendor.img"));
    proxy.setSearchText(QStringLiteral("vendor.img"));
    QCOMPARE(proxy.rowCount(), 1);
    proxy.setSearchText(QString());
    QCOMPARE(proxy.rowCount(), 3);
}

void VisualFlashTests::lightAppearanceIsReadable()
{
    // 深色主题下 Qt 会下发深色调色板；本项目界面按浅色设计，必须显式锁回浅色，
    // 否则未设色的表格/日志/输入框会出现白底白字。
    applyLightAppearance(*qApp);
    const QPalette palette = QApplication::palette();
    QVERIFY(palette.color(QPalette::Base).lightness() > 200);
    QVERIFY(palette.color(QPalette::Text).lightness() < 128);
    QVERIFY(palette.color(QPalette::WindowText).lightness() < 128);
    QVERIFY(palette.color(QPalette::ButtonText).lightness() < 128);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QVERIFY(QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Light);
#endif
}

QTEST_MAIN(VisualFlashTests)
#include "visualflashtests.moc"
