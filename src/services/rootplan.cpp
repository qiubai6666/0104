#include "rootplan.h"
#include "openlistservice.h"
#include <QRegularExpression>
#include <QtEndian>

namespace {
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
quint32 word(const QByteArray &bytes, int offset) {
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(bytes.constData() + offset));
}
Root::Family folderFamily(const QString &folder, QString *title = nullptr) {
    const QString name = folder.toLower();
    Root::Family family = Root::Family::Unsupported;
    QString label;
    if (name == "magisk" || name == "alpha") { family = Root::Family::Magisk; label = name == "alpha" ? "alpha" : "Magisk"; }
    else if (name == "apatch") { family = Root::Family::APatch; label = "APatch"; }
    else if (name == "kernelsu") { family = Root::Family::KernelSU; label = "KernelSU"; }
    else if (name == "sukisu") { family = Root::Family::SukiSU; label = "SukiSU"; }
    if (title) *title = label;
    return family;
}
QString releaseAsset(Root::Family family) {
    return family == Root::Family::SukiSU ? QStringLiteral("SukiSU_v4.3.0-r2_41150-release.apk") : QString();
}
}
Root::Manager Root::manager(const QString &filename, const QString &folder)
{
    Manager result;
    result.name = filename;
    result.title = filename;
    if (!filename.endsWith(".apk", Qt::CaseInsensitive) || !OpenList::safeComponent(filename) || filename.contains(QChar(0x7f))) {
        result.reason = QStringLiteral("不是有效的 APK 文件名");
        return result;
    }
    if (filename.startsWith("KernelSU_Next", Qt::CaseInsensitive) ||
        filename.startsWith("KernelSU-Next", Qt::CaseInsensitive) || filename.startsWith("vivoiqoo", Qt::CaseInsensitive)) {
        result.reason = QStringLiteral("此分支尚未适配 Windows 修补引擎");
        return result;
    }
    if (!folder.isEmpty()) {
        QString title;
        const Family family = folderFamily(folder, &title);
        if (family == Family::Unsupported) {
            result.reason = QStringLiteral("此管理器文件夹尚未适配"); return result;
        }
        const Manager parsed = manager(filename);
        if (parsed.family != Family::Unsupported && parsed.family != family) {
            result.family = family;
            result.reason = QStringLiteral("APK 文件名类型与所在文件夹不同，请放入对应文件夹");
            return result;
        }
        result = parsed;
        result.family = family;
        result.reason.clear();
        result.title = title + QStringLiteral(" · ") + filename;
        if (!result.version.isEmpty())
            result.title = title + ' ' + result.version + QStringLiteral(" · ") + result.versionCode + QStringLiteral(" · ") + result.channel;
        if (family == Family::SukiSU) {
            result.releaseAsset = releaseAsset(family);
            const Manager supported = manager(result.releaseAsset);
            if (!result.version.isEmpty() && (result.version != supported.version ||
                result.versionCode != supported.versionCode || result.channel != supported.channel))
                result.reason = QStringLiteral("此 SukiSU 版本尚未适配 Windows 修补引擎，目前支持 4.3.0-r2 / 41150 release");
            // Renaming an APK does not change the compatible release. The
            // worker verifies its bytes against this fixed official asset.
            result.tag = supported.tag;
        }
        return result;
    }
    static const QRegularExpression named(
        "^(Magisk|alpha|KernelSU|SukiSU|APatch)_v([0-9]+(?:\\.[0-9]+)*(?:[A-Za-z][A-Za-z0-9]*|[-.][A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?)_([0-9]+)-([A-Za-z][A-Za-z0-9-]*)\\.apk$",
        QRegularExpression::CaseInsensitiveOption);
    const auto match = named.match(filename);
    if (match.hasMatch()) {
        const QString family = match.captured(1).toLower();
        QString title;
        if (family == "magisk" || family == "alpha") { result.family = Family::Magisk; title = family == "alpha" ? "alpha" : "Magisk"; }
        else if (family == "apatch") { result.family = Family::APatch; title = "APatch"; }
        else if (family == "kernelsu") { result.family = Family::KernelSU; title = "KernelSU"; }
        else { result.family = Family::SukiSU; title = "SukiSU"; }
        result.version = match.captured(2);
        result.versionCode = match.captured(3);
        result.channel = match.captured(4).toLower();
        result.tag = 'v' + result.version;
        result.releaseAsset = releaseAsset(result.family);
        result.title = title + ' ' + result.version + " · " + result.versionCode + " · " + result.channel;
        if (result.family == Family::SukiSU && filename != "SukiSU_v4.3.0-r2_41150-release.apk")
            result.reason = QStringLiteral("此 SukiSU 版本尚未适配 Windows 修补引擎，目前支持 4.3.0-r2 / 41150 release");
        return result;
    }
    if (filename == "alpha.apk" || filename.startsWith("Magisk", Qt::CaseInsensitive)) {
        result.family = Family::Magisk; result.title = "Magisk · " + filename;
    } else if (filename.startsWith("APatch_", Qt::CaseInsensitive)) {
        result.family = Family::APatch; result.title = "APatch · " + filename;
        const auto legacy = QRegularExpression("^APatch_([0-9]+)(?:[_-].*)?\\.apk$", QRegularExpression::CaseInsensitiveOption).match(filename);
        if (legacy.hasMatch()) result.versionCode = legacy.captured(1);
    } else result.reason = QStringLiteral("尚无与此 APK 对应且已适配的修补工具，请选择受支持版本");
    return result;
}
QString Root::managerPath(const Manager &manager)
{
    if (!OpenList::safeComponent(manager.name) || manager.name.contains(QChar(0x7f)) || !manager.name.endsWith(".apk", Qt::CaseInsensitive)) return {};
    const QString legacyRoot = QStringLiteral("/A秋白工作室/Root管理器/");
    const QString path = manager.path.isEmpty() ? legacyRoot + manager.name : manager.path;
    if (path == legacyRoot + manager.name) return path;
    const QString folderRoot = legacyRoot + QStringLiteral("root管理器/");
    if (!path.startsWith(folderRoot)) return {};
    const auto parts = path.mid(folderRoot.size()).split('/');
    if (parts.size() != 2 || !OpenList::safeComponent(parts[0]) || parts[1] != manager.name ||
        folderFamily(parts[0]) == Family::Unsupported || folderFamily(parts[0]) != manager.family) return {};
    return path;
}
bool Root::lkmRelease(const Manager &manager, LkmRelease *release, QString *error)
{
    if (release) *release = {};
    if (!manager.supported()) return fail(error, manager.reason);
    LkmRelease selected;
    if (manager.family == Family::KernelSU) {
        // The manager is installed separately; the host patch payload keeps its
        // own verified release, independent of the uploaded manager version.
        selected.tag = QStringLiteral("v3.3.1");
        selected.baseUrl = QStringLiteral("https://github.com/tiann/KernelSU/releases/download/v3.3.1/");
    } else if (manager.family == Family::SukiSU) {
        selected.tag = QStringLiteral("v4.3.0-r2");
        selected.baseUrl = QStringLiteral("https://github.com/SukiSU-Ultra/SukiSU-Ultra/releases/download/v4.3.0-r2/");
        selected.managerAsset = releaseAsset(Family::SukiSU);
        if (manager.tag != selected.tag || (!manager.releaseAsset.isEmpty() && manager.releaseAsset != selected.managerAsset))
            return fail(error, QStringLiteral("管理器与已适配的官方修补版本不一致"));
    } else return fail(error, QStringLiteral("此管理器不使用 LKM 修补"));
    if (release) *release = selected;
    return true;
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
QString Root::selectPartition(Family family, const Device &device, QString *error)
{
    QString chosen;
    if (family == Family::APatch) chosen = "boot";
    else {
        const auto version = QRegularExpression("^([0-9]+)\\.([0-9]+)\\.[0-9]+(?:[-+._][^\\s]*)?$").match(device.kernel.trimmed());
        bool majorOk = false, minorOk = false;
        const uint major = version.captured(1).toUInt(&majorOk);
        const uint minor = version.captured(2).toUInt(&minorOk);
        if (!version.hasMatch() || !majorOk || !minorOk) {
            fail(error, QStringLiteral("无法读取内核版本，不能自动选择修补分区")); return {};
        }
        if (major > 5 || (major == 5 && minor >= 15)) chosen = "init_boot";
        else if (major < 5 || (major == 5 && minor <= 10)) chosen = "boot";
        else {
            fail(error, QStringLiteral("内核 5.11–5.14 不在自动分区选择规则内")); return {};
        }
    }
    const QStringList &partitions = device.partitions;
    if (!partitions.isEmpty() && !partitions.contains(chosen) && !partitions.contains(chosen + "_a") && !partitions.contains(chosen + "_b")) {
        fail(error, QStringLiteral("设备分区表没有 %1，与安装包不匹配").arg(chosen)); return {};
    }
    return chosen;
}
QString Root::fastbootValue(const QString &output, const QString &key)
{
    const QRegularExpression re("(?:^|[\\r\\n])\\s*(?:\\(bootloader\\)\\s*)?" +
        QRegularExpression::escape(key) + ":[ \\t]*([^\\r\\n]*)", QRegularExpression::CaseInsensitiveOption);
    const auto match = re.match(output);
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}
bool Root::flashTarget(const QString &serial, const QString &product, const Device &device,
    const QString &partition, const QString &userspace, const QString &size,
    quint64 imageSize, QString *target, QString *error)
{
    if (serial != device.serial || serial.isEmpty()) return fail(error, QStringLiteral("Fastboot 序列号与识别的设备不同"));
    if (product.isEmpty() || product != device.codename) return fail(error, QStringLiteral("Fastboot 产品代号与 Android 设备不匹配"));
    if (userspace != "no" && userspace != "false") return fail(error, QStringLiteral("设备未处于已确认的 Bootloader Fastboot"));
    if (partition != "boot" && partition != "init_boot") return fail(error, QStringLiteral("不支持的 Root 刷写分区"));
    if (!imageSize) return fail(error, QStringLiteral("修补镜像为空"));
    if (!size.isEmpty()) {
        bool ok = false;
        const quint64 bytes = size.startsWith("0x", Qt::CaseInsensitive) ? size.mid(2).toULongLong(&ok, 16) : size.toULongLong(&ok, 10);
        if (!ok || !bytes || imageSize > bytes) return fail(error, QStringLiteral("分区大小无效或修补镜像超出分区"));
    }
    if (target) *target = partition;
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
