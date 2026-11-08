#include "rootcatalog.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <cstring>
#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#endif

namespace {
constexpr qsizetype MaximumEnvelope = 2 * 1024 * 1024;
constexpr qint64 MaximumAsset = 128 * 1024 * 1024;
const QString CloudRoot = QStringLiteral("/A秋白工作室/Root管理器/auto-resources/");
bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}
bool integer(const QJsonValue &value, qint64 minimum, qint64 maximum)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    return std::isfinite(number) && std::floor(number) == number && number >= minimum && number <= maximum;
}
bool text(const QString &value, int maximum = 128)
{
    if (value.isEmpty() || value.size() > maximum || value != value.trimmed()) return false;
    for (const QChar ch : value) if (ch.unicode() < 0x20 || ch.unicode() == 0x7f) return false;
    return true;
}
bool component(const QString &value)
{
    if (!text(value) || value == "." || value == ".." || value.endsWith('.') || value.endsWith(' ')) return false;
    static const QRegularExpression unsafe(QStringLiteral("[\\\\/:*?\"<>|%]"));
    static const QRegularExpression reserved(QStringLiteral("^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\\.|$)"), QRegularExpression::CaseInsensitiveOption);
    return !unsafe.match(value).hasMatch() && !reserved.match(value).hasMatch();
}
QDateTime utc(const QJsonValue &value)
{
    if (!value.isString()) return {};
    const QString string = value.toString();
    if (!string.endsWith('Z') && !string.endsWith("+00:00")) return {};
    QDateTime result = QDateTime::fromString(string, Qt::ISODateWithMs);
    if (!result.isValid()) result = QDateTime::fromString(string, Qt::ISODate);
    return result;
}
QByteArray unbase64(const QJsonValue &value)
{
    if (!value.isString()) return {};
    const QByteArray encoded = value.toString().toLatin1();
    static const QRegularExpression alphabet(QStringLiteral("^[A-Za-z0-9_-]+$"));
    if (encoded.size() > MaximumEnvelope || !alphabet.match(value.toString()).hasMatch()) return {};
    const QByteArray decoded = QByteArray::fromBase64(encoded, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    return decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) == encoded ? decoded : QByteArray();
}
bool officialUrl(const QString &address)
{
    const QUrl url(address, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.host() != "github.com" ||
        !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() || (url.port() != -1 && url.port() != 443)) return false;
    const QStringList parts = url.path(QUrl::FullyDecoded).split('/', Qt::SkipEmptyParts);
    static const QSet<QString> repositories{
        "topjohnwu/Magisk", "tiann/KernelSU", "SukiSU-Ultra/SukiSU-Ultra", "bmax121/APatch",
        "bmax121/KernelPatch", "PinNaCode/magiskboot_build"};
    if (parts.size() < 6 || !repositories.contains(parts[0] + '/' + parts[1]) ||
        parts[2] != "releases" || parts[3] != "download") return false;
    for (const auto &part : parts) if (!component(part)) return false;
    return true;
}
bool asset(const QJsonValue &value, QString *error)
{
    if (!value.isObject()) return fail(error, QStringLiteral("资源清单缺少文件信息"));
    const QJsonObject object = value.toObject();
    const QString name = object.value("name").toString();
    static const QRegularExpression digest(QStringLiteral("^[0-9a-f]{64}$"));
    const QString path = object.value("cloudPath").toString();
    if (!component(name) || !digest.match(object.value("sha256").toString()).hasMatch() ||
        !integer(object.value("size"), 1, MaximumAsset)) return fail(error, QStringLiteral("资源文件名、大小或 SHA-256 无效"));
    if (!path.startsWith(CloudRoot) || path.size() > 1024 || path.contains("//"))
        return fail(error, QStringLiteral("资源云端路径超出自动分发目录"));
    const QStringList parts = path.mid(CloudRoot.size()).split('/');
    if (parts.size() < 3 || parts.last() != name || parts[parts.size() - 2] != object.value("sha256").toString())
        return fail(error, QStringLiteral("资源云端路径与文件名或 SHA-256 不一致"));
    for (const QString &part : parts) if (!component(part)) return fail(error, QStringLiteral("资源云端路径包含无效片段"));
    if (object.contains("officialUrl") && !officialUrl(object.value("officialUrl").toString()))
        return fail(error, QStringLiteral("资源备用下载地址不是已允许的官方 HTTPS 发布地址"));
    return true;
}
Root::Family family(const QString &name)
{
    if (name == "magisk") return Root::Family::Magisk;
    if (name == "kernelsu") return Root::Family::KernelSU;
    if (name == "sukisu") return Root::Family::SukiSU;
    if (name == "apatch") return Root::Family::APatch;
    return Root::Family::Unsupported;
}
QString title(const QString &name)
{
    if (name == "magisk") return "Magisk";
    if (name == "kernelsu") return "KernelSU";
    if (name == "sukisu") return "SukiSU";
    if (name == "apatch") return "APatch";
    return name;
}
bool lkm(const QString &name) { return name == "kernelsu" || name == "sukisu"; }
bool compatible(const QJsonObject &set, const QString &kmi)
{
    return !lkm(set.value("family").toString()) || kmi.isEmpty() || set.value("modules").toObject().contains(kmi);
}
bool newer(const QJsonObject &left, const QJsonObject &right)
{
    // A tool-only refresh creates a new mirrored set for an older APK. Android's
    // version code keeps that refresh from replacing a newer manager build.
    const auto va = left.value("versionCode").toString().toULongLong(), vb = right.value("versionCode").toString().toULongLong();
    if (va != vb) return va > vb;
    const auto a = utc(left.value("publishedAt")), b = utc(right.value("publishedAt"));
    if (a != b) return a > b;
    return left.value("id").toString() > right.value("id").toString();
}
Root::Manager managerFor(const QJsonObject &set)
{
    Root::Manager manager;
    const QString type = set.value("family").toString();
    const auto file = set.value("files").toObject().value("manager").toObject();
    manager.family = family(type);
    manager.name = file.value("name").toString();
    manager.path = file.value("cloudPath").toString();
    manager.version = set.value("version").toString();
    manager.versionCode = set.value("versionCode").toString();
    manager.channel = set.value("channel").toString();
    manager.tag = set.value("source").toObject().value("tag").toString(set.value("id").toString());
    manager.title = title(type) + ' ' + manager.version + QStringLiteral(" · ") + manager.versionCode + QStringLiteral(" · ") + manager.channel;
    manager.resourceSet = set;
    return manager;
}
bool verifyRsa(const QByteArray &bytes, const QByteArray &signature, const QJsonObject &key)
{
#ifdef Q_OS_WIN
    const QByteArray modulus = unbase64(key.value("modulus"));
    const QByteArray exponent = unbase64(key.value("exponent"));
    if (modulus.size() < 256 || modulus.size() > 512 || modulus[0] == 0 ||
        exponent.isEmpty() || exponent.size() > 8 || exponent[0] == 0 ||
        !(quint8(exponent.back()) & 1) || signature.size() != modulus.size()) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_RSA_ALGORITHM, nullptr, 0) < 0) return false;
    BCRYPT_RSAKEY_BLOB header{};
    header.Magic = BCRYPT_RSAPUBLIC_MAGIC;
    header.BitLength = ULONG(modulus.size() * 8);
    header.cbPublicExp = ULONG(exponent.size());
    header.cbModulus = ULONG(modulus.size());
    QByteArray blob(sizeof(header), 0);
    std::memcpy(blob.data(), &header, sizeof(header)); blob += exponent; blob += modulus;
    bool valid = false;
    if (BCryptImportKeyPair(algorithm, nullptr, BCRYPT_RSAPUBLIC_BLOB, &handle,
            reinterpret_cast<PUCHAR>(blob.data()), ULONG(blob.size()), 0) >= 0) {
        QByteArray hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
        BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
        valid = BCryptVerifySignature(handle, &padding, reinterpret_cast<PUCHAR>(hash.data()), ULONG(hash.size()),
            reinterpret_cast<PUCHAR>(const_cast<char *>(signature.constData())), ULONG(signature.size()), BCRYPT_PAD_PKCS1) >= 0;
        BCryptDestroyKey(handle);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return valid;
#else
    Q_UNUSED(bytes) Q_UNUSED(signature) Q_UNUSED(key)
    return false;
#endif
}
}

bool Root::Catalog::verifyEnvelope(const QByteArray &envelope, const QJsonObject &trustedKeys,
                                  qint64 highestSequence, QJsonObject *catalog, QString *error, const QDateTime &now)
{
    if (catalog) *catalog = {};
    if (error) error->clear();
    if (envelope.isEmpty() || envelope.size() > MaximumEnvelope) return fail(error, QStringLiteral("自动资源清单大小无效"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(envelope, &parseError);
    const QJsonObject object = document.object();
    if (parseError.error != QJsonParseError::NoError || !document.isObject() || object.value("algorithm").toString() != "RS256")
        return fail(error, QStringLiteral("自动资源清单格式或签名算法无效"));
    const auto keys = trustedKeys.value("keys").toArray();
    if (keys.isEmpty()) return fail(error, QStringLiteral("自动追更尚未配置受信任的签名公钥"));
    const QString id = object.value("keyId").toString();
    QJsonObject key;
    int matches = 0;
    for (const auto &candidate : keys) if (candidate.toObject().value("id").toString() == id) { key = candidate.toObject(); ++matches; }
    if (!component(id) || matches != 1) return fail(error, QStringLiteral("自动资源清单签名公钥不受信任"));
    const QByteArray payload = unbase64(object.value("payload")), signature = unbase64(object.value("signature"));
    if (payload.isEmpty() || signature.isEmpty() || !verifyRsa(payload, signature, key))
        return fail(error, QStringLiteral("自动资源清单签名校验失败"));
    const auto content = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !content.isObject()) return fail(error, QStringLiteral("已签名资源清单不是有效 JSON"));
    if (!validatePayload(content.object(), highestSequence, error, now)) return false;
    if (catalog) *catalog = content.object();
    return true;
}

bool Root::Catalog::validateTrustedKeys(const QJsonObject &trustedKeys, QString *error)
{
    if (error) error->clear();
    if (!trustedKeys.value("keys").isArray() || trustedKeys.value("keys").toArray().size() > 16)
        return fail(error, QStringLiteral("受信任签名公钥配置无效"));
    QSet<QString> ids;
    for (const auto &value : trustedKeys.value("keys").toArray()) {
        const auto key = value.toObject();
        const QString id = key.value("id").toString();
        const auto modulus = unbase64(key.value("modulus")), exponent = unbase64(key.value("exponent"));
        if (!value.isObject() || !component(id) || ids.contains(id) || modulus.size() < 256 || modulus.size() > 512 ||
            modulus[0] == 0 || exponent.isEmpty() || exponent.size() > 8 || exponent[0] == 0 ||
            !(quint8(exponent.back()) & 1) || (exponent.size() == 1 && quint8(exponent[0]) < 3))
            return fail(error, QStringLiteral("受信任签名公钥格式无效或标识重复"));
        ids.insert(id);
    }
    return true;
}

bool Root::Catalog::compatibleTools(const QJsonObject &set, QString *error)
{
    if (error) error->clear();
    const QString type = set.value("family").toString();
    if (family(type) == Family::Unsupported || !set.value("files").isObject())
        return fail(error, QStringLiteral("自动资源集工具配置无效"));
    const auto files = set.value("files").toObject();
    static const QMap<QString, QString> approved{
        {"magiskboot", "c46497e35823cf1336a0b3b3b224fd7e08b084476544ba8a8c2515b9de664808"},
        {"ksud", "c259b0111a4fc6ab21f0f1a6d56b66cf87b377e3f87325340c8221fff904b88f"},
        {"kptools", "a65fbd0acb34a2e1e775184a50275437496669ce48cd1541b954d9336a194bd6"}};
    QStringList required{"magiskboot"};
    if (lkm(type)) required << "ksud";
    if (type == "apatch") required << "kptools";
    for (const auto &role : required)
        if (!files.contains(role)) return fail(error, QStringLiteral("自动资源集缺少已验证的 %1 引擎").arg(role));
    for (auto it = approved.begin(); it != approved.end(); ++it)
        if (files.contains(it.key()) && files.value(it.key()).toObject().value("sha256").toString() != it.value())
            return fail(error, QStringLiteral("云端 %1 引擎未经此程序验证，请保留当前已验证工具").arg(it.key()));
    return true;
}

bool Root::Catalog::validatePayload(const QJsonObject &catalog, qint64 highestSequence, QString *error, const QDateTime &now)
{
    if (error) error->clear();
    if (!integer(catalog.value("schema"), 1, 1)) return fail(error, QStringLiteral("自动资源清单版本不受支持，请更新程序"));
    if (!integer(catalog.value("sequence"), 1, 9007199254740991LL) ||
        catalog.value("sequence").toInteger() < highestSequence) return fail(error, QStringLiteral("自动资源清单序号无效或发生回退"));
    const QDateTime published = utc(catalog.value("publishedAt")), expires = utc(catalog.value("expiresAt"));
    if (!now.isValid() || !published.isValid() || !expires.isValid() || published > now.addSecs(300) || expires <= now || expires <= published)
        return fail(error, QStringLiteral("自动资源清单已过期或发布时间无效"));
    if (!catalog.value("sets").isArray() || catalog.value("sets").toArray().size() > 256)
        return fail(error, QStringLiteral("自动资源清单资源集数量无效"));
    QSet<QString> ids;
    static const QRegularExpression versionCode(QStringLiteral("^[0-9]{1,18}$"));
    static const QRegularExpression kmi(QStringLiteral("^android[0-9]{1,2}-[0-9]{1,2}\\.[0-9]{1,2}$"));
    static const QMap<QString, QString> sources{{"magisk", "topjohnwu/Magisk"}, {"kernelsu", "tiann/KernelSU"},
        {"sukisu", "SukiSU-Ultra/SukiSU-Ultra"}, {"apatch", "bmax121/APatch"}};
    const QSet<QString> channels{"stable", "dev", "beta", "canary"};
    for (const QJsonValue &value : catalog.value("sets").toArray()) {
        if (!value.isObject()) return fail(error, QStringLiteral("自动资源集格式无效"));
        const auto set = value.toObject();
        const QString id = set.value("id").toString(), type = set.value("family").toString();
        const auto created = utc(set.value("publishedAt"));
        if (!component(id) || ids.contains(id) || !sources.contains(type) || !text(set.value("version").toString()) ||
            !versionCode.match(set.value("versionCode").toString()).hasMatch() || !channels.contains(set.value("channel").toString()) ||
            !created.isValid() || created > published.addSecs(300) ||
            set.value("source").toObject().value("repo").toString() != sources.value(type))
            return fail(error, QStringLiteral("自动资源集身份、版本或官方来源无效"));
        ids.insert(id);
        if (!set.value("files").isObject()) return fail(error, QStringLiteral("自动资源集缺少配套文件"));
        const QJsonObject files = set.value("files").toObject();
        QStringList required{"manager", "magiskboot"};
        if (lkm(type)) required << "ksud" << "init";
        if (type == "apatch") required << "kptools";
        for (const auto &role : required) if (!files.contains(role)) return fail(error, QStringLiteral("自动资源集缺少 %1 配套文件").arg(role));
        const QSet<QString> roles{"manager", "magiskboot", "ksud", "kptools", "init"};
        for (auto it = files.begin(); it != files.end(); ++it)
            if (!roles.contains(it.key()) || !asset(it.value(), error)) return fail(error, error && !error->isEmpty() ? *error : QStringLiteral("自动资源集文件角色无效"));
        if (!compatibleTools(set, error)) return false;
        if (!files.value("manager").toObject().value("name").toString().endsWith(".apk", Qt::CaseInsensitive))
            return fail(error, QStringLiteral("自动资源集管理器不是 APK"));
        if (lkm(type)) {
            if (!set.value("modules").isObject() || set.value("modules").toObject().isEmpty() || set.value("modules").toObject().size() > 128)
                return fail(error, QStringLiteral("LKM 资源集缺少内核模块"));
            const auto modules = set.value("modules").toObject();
            for (auto it = modules.begin(); it != modules.end(); ++it)
                if (!kmi.match(it.key()).hasMatch() || !asset(it.value(), error))
                    return fail(error, error && !error->isEmpty() ? *error : QStringLiteral("LKM 内核标识无效"));
        } else if (set.contains("modules") && (!set.value("modules").isObject() || !set.value("modules").toObject().isEmpty()))
            return fail(error, QStringLiteral("此管理器不应包含 LKM 模块"));
        if (type == "apatch" && !text(set.value("kpVersion").toString(), 64))
            return fail(error, QStringLiteral("APatch 资源集缺少匹配的 KernelPatch 版本"));
    }
    return true;
}

QString Root::Catalog::familyName(Family value)
{
    if (value == Family::Magisk) return "magisk";
    if (value == Family::KernelSU) return "kernelsu";
    if (value == Family::SukiSU) return "sukisu";
    if (value == Family::APatch) return "apatch";
    return {};
}
QJsonObject Root::Catalog::selectSet(const QJsonObject &catalog, const QString &type, const QString &deviceKmi,
                                    const QString &id, QString *error)
{
    if (error) error->clear();
    QJsonObject best;
    for (const auto &value : catalog.value("sets").toArray()) {
        const auto set = value.toObject();
        if (set.value("family").toString() != type || (!id.isEmpty() && set.value("id").toString() != id) || !compatible(set, deviceKmi)) continue;
        if (best.isEmpty() || newer(set, best)) best = set;
    }
    if (best.isEmpty()) fail(error, lkm(type) && !deviceKmi.isEmpty() ?
        QStringLiteral("云端没有适配 %1 的完整 %2 修补资源").arg(deviceKmi, title(type)) :
        QStringLiteral("云端没有可用的 %1 修补资源").arg(title(type)));
    return best;
}
QJsonObject Root::Catalog::selectSet(const QJsonObject &catalog, Family type, const QString &deviceKmi,
                                    const QString &id, QString *error)
{
    return selectSet(catalog, familyName(type), deviceKmi, id, error);
}
QList<Root::Manager> Root::Catalog::managers(const QJsonObject &catalog, const QString &deviceKmi, bool automaticEntries)
{
    QList<Manager> result;
    for (const QString type : {"magisk", "kernelsu", "sukisu", "apatch"}) {
        QList<QJsonObject> sets;
        for (const auto &value : catalog.value("sets").toArray()) if (value.toObject().value("family").toString() == type) sets << value.toObject();
        if (sets.isEmpty()) continue;
        std::stable_sort(sets.begin(), sets.end(), newer);
        if (automaticEntries) {
            QString error;
            const auto chosen = selectSet(catalog, type, deviceKmi, {}, &error);
            Manager manager = managerFor(chosen.isEmpty() ? sets.first() : chosen);
            manager.automatic = true; manager.automaticType = type; manager.path = "auto:" + type;
            manager.title = title(type) + QStringLiteral(" · 自动（最新兼容） · ") + manager.version + QStringLiteral(" · ") + manager.channel;
            manager.reason = error;
            result << manager;
        }
        for (const auto &set : sets) {
            Manager manager = managerFor(set);
            if (!compatible(set, deviceKmi)) manager.reason = QStringLiteral("此版本没有 %1 内核模块").arg(deviceKmi);
            result << manager;
        }
    }
    return result;
}
