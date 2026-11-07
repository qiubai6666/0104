#include "rootplan.h"
#include <QRegularExpression>
#include <QtEndian>

namespace {
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
quint32 word(const QByteArray &bytes, int offset) {
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(bytes.constData() + offset));
}
}
Root::Manager Root::manager(const QString &filename)
{
    Manager result;
    result.name = filename;
    result.title = filename;
    if (!filename.endsWith(".apk", Qt::CaseInsensitive) || filename.contains('/') || filename.contains('\\'))
        result.reason = QStringLiteral("不是有效的 APK 文件名");
    else if (filename.startsWith("KernelSU_Next", Qt::CaseInsensitive) || filename.startsWith("vivoiqoo", Qt::CaseInsensitive))
        result.reason = QStringLiteral("此分支尚未适配 Windows 修补引擎");
    else if (filename == "alpha.apk" || filename.startsWith("Magisk", Qt::CaseInsensitive)) {
        result.family = Family::Magisk; result.title = "Magisk · " + filename;
    } else if (filename.startsWith("APatch_", Qt::CaseInsensitive)) {
        result.family = Family::APatch; result.title = "APatch · " + filename;
    } else {
        const auto stable = QRegularExpression("^KernelSU_v(3\\.3\\.1)_32680-release\\.apk$").match(filename);
        const auto suki = QRegularExpression("^SukiSU_v(4\\.3\\.0-r2)_41150-release\\.apk$").match(filename);
        if (stable.hasMatch()) {
            result.family = Family::KernelSU; result.tag = 'v' + stable.captured(1);
            result.title = "KernelSU " + stable.captured(1);
        } else if (suki.hasMatch()) {
            result.family = Family::SukiSU; result.tag = 'v' + suki.captured(1);
            result.title = "SukiSU " + suki.captured(1);
        } else result.reason = QStringLiteral("尚无与此 APK 对应且已适配的修补工具，请选择受支持版本");
    }
    return result;
}
QString Root::kmi(const QString &kernel)
{
    const auto match = QRegularExpression("^(\\d+\\.\\d+)\\.\\d+[^\\s]*?-?(android\\d+)(?:[-_].*)?$").match(kernel.trimmed());
    return match.hasMatch() ? match.captured(2) + '-' + match.captured(1) : QString();
}
bool Root::kernelMatches(const QByteArray &image, const QString &deviceKernel, QString *error)
{
    const QByteArray marker("Linux version ");
    const QRegularExpression release("^([0-9]+\\.[0-9]+\\.[0-9]+[^\\s\\x00()]{0,128})[ \\t]+\\(");
    QString version;
    qsizetype offset = 0;
    while ((offset = image.indexOf(marker, offset)) >= 0) {
        offset += marker.size();
        // Kernels also contain printf templates such as "Linux version %s (%s)".
        // Only a numeric release followed by the build banner is an identity.
        const auto match = release.match(QString::fromLatin1(image.mid(offset, 256)));
        if (!match.hasMatch()) continue;
        const QString candidate = match.captured(1);
        if (!version.isEmpty() && version != candidate)
            return fail(error, QStringLiteral("ROM 内核包含多个不同版本，无法确定：%1 / %2").arg(version, candidate));
        version = candidate;
    }
    if (version.isEmpty())
        return fail(error, QStringLiteral("无法读取 ROM 内核版本，停止修补；设备内核：%1").arg(deviceKernel));
    if (version != deviceKernel)
        return fail(error, QStringLiteral("ROM 内核与当前设备不同，请使用当前系统的完整安装包\n设备内核：%1\n镜像内核：%2").arg(deviceKernel, version));
    return true;
}
bool Root::bootHeader(const QByteArray &header, quint64 imageSize, BootHeader *result, QString *error)
{
    if (header.size() < 48 || !header.startsWith("ANDROID!")) return fail(error, QStringLiteral("不是标准 Android boot/init_boot 镜像"));
    BootHeader h;
    h.version = word(header, 40); h.kernelSize = word(header, 8);
    if (h.version > 4) return fail(error, QStringLiteral("不支持此 Boot Header 版本"));
    h.ramdiskSize = word(header, h.version >= 3 ? 12 : 16);
    h.osVersion = word(header, h.version >= 3 ? 16 : 44);
    const quint64 page = h.version >= 3 ? 4096 : word(header, 36);
    if (page < 512 || page > 65536 || (page & (page - 1)) || imageSize < page)
        return fail(error, QStringLiteral("镜像页大小或长度无效"));
    const quint64 minimum = page + ((quint64(h.kernelSize) + page - 1) / page) * page + h.ramdiskSize;
    if (minimum > imageSize || (!h.kernelSize && !h.ramdiskSize))
        return fail(error, QStringLiteral("镜像组件越界或为空"));
    if (result) *result = h;
    return true;
}
QString Root::selectPartition(Family family, const QStringList &images, const QStringList &partitions, QString *error)
{
    QString chosen;
    const bool deviceInitBoot = partitions.contains("init_boot") || partitions.contains("init_boot_a") || partitions.contains("init_boot_b");
    if (family != Family::APatch && deviceInitBoot && !images.contains("init_boot")) {
        fail(error, QStringLiteral("设备具有 init_boot，但安装包缺少对应镜像")); return {};
    }
    if (family == Family::APatch) chosen = "boot";
    else if (images.contains("init_boot")) chosen = "init_boot";
    else chosen = "boot";
    if (!images.contains(chosen)) {
        fail(error, QStringLiteral("安装包缺少 %1 镜像").arg(chosen)); return {};
    }
    if (!partitions.isEmpty() && !partitions.contains(chosen) && !partitions.contains(chosen + "_a") && !partitions.contains(chosen + "_b")) {
        fail(error, QStringLiteral("设备分区表没有 %1，与安装包不匹配").arg(chosen)); return {};
    }
    return chosen;
}
QString Root::fastbootValue(const QString &output, const QString &key)
{
    const QRegularExpression re("(?:^|[\\r\\n])\\s*(?:\\(bootloader\\)\\s*)?" +
        QRegularExpression::escape(key) + ":\\s*([^\\r\\n]*)", QRegularExpression::CaseInsensitiveOption);
    const auto match = re.match(output);
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}
bool Root::flashTarget(const QString &serial, const QString &product, const Device &device,
    const QString &partition, const QString &slot, const QString &hasSlot,
    const QString &userspace, const QString &size,
    quint64 imageSize, QString *target, QString *error)
{
    if (serial != device.serial || serial.isEmpty()) return fail(error, QStringLiteral("Fastboot 序列号与识别的设备不同"));
    if (product.isEmpty() || product != device.codename) return fail(error, QStringLiteral("Fastboot 产品代号与 Android 设备不匹配"));
    if (userspace != "no" && userspace != "false") return fail(error, QStringLiteral("设备未处于已确认的 Bootloader Fastboot"));
    QString name = partition;
    if (hasSlot == "yes") {
        if (slot != "a" && slot != "b") return fail(error, QStringLiteral("无法确定当前槽位"));
        if (!device.slot.isEmpty() && device.slot != slot) return fail(error, QStringLiteral("当前槽位在任务中发生变化"));
        name += '_' + slot;
    } else if (hasSlot != "no" || !slot.isEmpty() || !device.slot.isEmpty())
        return fail(error, QStringLiteral("槽位与分区布局不一致"));
    bool ok = false;
    const quint64 bytes = size.startsWith("0x", Qt::CaseInsensitive) ? size.mid(2).toULongLong(&ok, 16) : size.toULongLong(&ok, 10);
    if (!ok || !bytes || !imageSize || imageSize > bytes) return fail(error, QStringLiteral("分区大小未知或修补镜像超出分区"));
    if (target) *target = name;
    return true;
}
bool Root::metadataMatches(const QMap<QString, QString> &metadata, const Device &device, QString *error)
{
    if (metadata.contains("pre-device") && !metadata.value("pre-device").split('|').contains(device.codename))
        return fail(error, QStringLiteral("ROM 机型与设备代号不匹配"));
    if (metadata.contains("post-build") && metadata.value("post-build") != device.fingerprint)
        return fail(error, QStringLiteral("ROM 版本与当前系统不同，请使用当前版本完整包"));
    return true;
}
bool Root::validSuperKey(const QString &key)
{
    return QRegularExpression("^(?=.*[A-Za-z])(?=.*[0-9])[A-Za-z0-9]{8,63}$").match(key).hasMatch();
}
