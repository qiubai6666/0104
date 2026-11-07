#include "rootworker.h"
#include "ougapackage.h"
#include "ougapayloadextractor.h"
#include "ougaziparchive.h"
#include "openlistservice.h"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QThread>

namespace {
const QString api = QStringLiteral("http://62.234.117.45:5244");
const QString ksuRelease = QStringLiteral("https://github.com/tiann/KernelSU/releases/download/v3.3.1/");
QString readText(const QString &file) { QFile f(file); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString(); }
QByteArray digest(const QString &file, QCryptographicHash::Algorithm algorithm = QCryptographicHash::Sha256) {
    QFile f(file); if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(algorithm);
    return hash.addData(&f) ? hash.result().toHex() : QByteArray();
}
void require(bool ok, const QString &message) { if (!ok) throw message; }
void check(const std::shared_ptr<Root::TaskState> &s) { require(!s->cancel.load(), QStringLiteral("已取消")); }
void save(const QString &path, const QByteArray &bytes) {
    QSaveFile f(path); require(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit(), QStringLiteral("无法保存 %1").arg(QFileInfo(path).fileName()));
}
void requireArm64Elf(const QString &path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), QStringLiteral("修补资源不可读"));
    const QByteArray elf = file.read(20);
    require(elf.size() == 20 && elf.startsWith(QByteArray("\x7f" "ELF", 4)) && elf[4] == 2 && elf[5] == 1 &&
        uchar(elf[18]) == 0xb7 && elf[19] == 0, QStringLiteral("修补资源不是有效的 ARM64 ELF"));
}

// A bounded streaming download, with explicit redirects and cancellation. Only
// the configured visitor API can use HTTP; binary redirects must remain HTTPS.
QByteArray transferOnce(const QUrl &initial, const QByteArray &post, const QString &file,
                    const std::shared_ptr<Root::TaskState> &state)
{
    QNetworkAccessManager network;
    QUrl url = initial;
    for (int redirect = 0; redirect <= 5; ++redirect) {
        check(state);
        require(OpenListService::https(url) && url.userInfo().isEmpty(), QStringLiteral("下载地址不安全"));
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/124.0.0.0 Safari/537.36");
        request.setRawHeader("Accept-Encoding", "identity");
        request.setTransferTimeout(30000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        auto *reply = post.isEmpty() ? network.get(request) : network.post(request, post);
        reply->setReadBufferSize(256 * 1024);
        QSaveFile output(file);
        if (!file.isEmpty()) require(output.open(QIODevice::WriteOnly), QStringLiteral("无法创建下载文件"));
        QByteArray bytes;
        qint64 received = 0;
        QString error;
        const qint64 maximum = file.isEmpty() ? 2 * 1024 * 1024 : 128 * 1024 * 1024;
        const auto consume = [&] {
            const QByteArray chunk = reply->readAll();
            received += chunk.size();
            if (received > maximum) error = QStringLiteral("下载超过大小限制");
            else if (file.isEmpty()) bytes += chunk;
            else if (output.write(chunk) != chunk.size()) error = QStringLiteral("下载文件写入失败");
            if (!error.isEmpty()) reply->abort();
        };
        QEventLoop loop;
        QTimer timer;
        QElapsedTimer elapsed; elapsed.start();
        QObject::connect(reply, &QNetworkReply::readyRead, &loop, consume);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
            if (state->cancel.load() || elapsed.elapsed() > 300000) {
                error = state->cancel.load() ? QStringLiteral("已取消") : QStringLiteral("下载总时间超时"); reply->abort();
            }
        });
        timer.start(100);
        if (!reply->isFinished()) loop.exec();
        consume(); timer.stop();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 300 && status < 400 && post.isEmpty()) {
            url = url.resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
            output.cancelWriting(); delete reply;
            require(url.scheme() == "https", QStringLiteral("下载重定向降级，已停止"));
            continue;
        }
        if (error.isEmpty() && (reply->error() != QNetworkReply::NoError || status != 200))
            error = QStringLiteral("下载失败（HTTP %1）：%2").arg(status).arg(reply->errorString());
        const auto expected = reply->header(QNetworkRequest::ContentLengthHeader);
        if (error.isEmpty() && expected.isValid() && expected.toLongLong() != received)
            error = QStringLiteral("下载文件长度不完整");
        delete reply;
        require(error.isEmpty(), error);
        if (!file.isEmpty()) require(received > 0 && output.commit(), QStringLiteral("无法保存完整下载"));
        return bytes;
    }
    throw QStringLiteral("下载重定向次数过多");
}
QByteArray transfer(const QUrl &url, const QByteArray &post, const QString &file,
                    const std::shared_ptr<Root::TaskState> &state)
{
    for (int attempt = 0; ; ++attempt) {
        try { return transferOnce(url, post, file, state); }
        catch (const QString &) {
            check(state);
            if (attempt >= 2) throw;
            QThread::msleep(300);
        }
    }
}
QJsonObject apiGet(const Root::Manager &manager, const std::shared_ptr<Root::TaskState> &state)
{
    const QString path = Root::managerPath(manager);
    require(!path.isEmpty(), QStringLiteral("管理器云端路径无效"));
    const QByteArray post = QJsonDocument(QJsonObject{{"path", path}, {"password", ""}}).toJson(QJsonDocument::Compact);
    const auto document = QJsonDocument::fromJson(transfer(QUrl(api + "/api/fs/get"), post, {}, state)).object();
    require(document.value("code").toInt() == 200, QStringLiteral("云端 APK 下载信息不可用"));
    const auto data = document.value("data").toObject();
    require(data.value("name").toString() == manager.name && !data.value("is_dir").toBool(), QStringLiteral("云端文件发生变化"));
    return data;
}
QString command(const QString &tool, const QStringList &args, const QString &work,
                const std::shared_ptr<Root::TaskState> &state, int *exit = nullptr)
{
    check(state);
    QProcess process;
    process.setWorkingDirectory(work);
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("KEEPVERITY", "true"); environment.insert("KEEPFORCEENCRYPT", "true");
    environment.insert("PATCHVBMETAFLAG", "false");
    // MSYS path conversion otherwise corrupts native Windows image arguments.
    environment.insert("MSYS2_ARG_CONV_EXCL", "*");
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(tool, args);
    require(process.waitForStarted(5000), QStringLiteral("修补工具无法启动：%1").arg(QFileInfo(tool).fileName()));
    QElapsedTimer elapsed; elapsed.start();
    QByteArray output;
    while (!process.waitForFinished(100)) {
        output += process.readAll();
        if (state->cancel.load() || elapsed.elapsed() > 180000 || output.size() > 4 * 1024 * 1024) {
            process.kill(); process.waitForFinished(5000);
            throw state->cancel.load() ? QStringLiteral("已取消") : QStringLiteral("修补工具超时或输出异常");
        }
    }
    output += process.readAll();
    const int code = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    if (exit) *exit = code;
    // Do not print arguments/output: KernelPatch can echo the SuperKey.
    else require(code == 0, QStringLiteral("%1 执行失败（%2）").arg(QFileInfo(tool).fileName()).arg(code));
    return QString::fromUtf8(output);
}
QString unzip(const QString &file, const QString &output, const QStringList &names,
              const std::shared_ptr<Root::TaskState> &state)
{
    auto reader = QSharedPointer<OugaLocalFileReader>::create(file);
    QVector<OugaZipEntry> entries, selected;
    quint64 offset = 0; QString error;
    require(reader->valid() && OugaZipArchive::list(*reader, &entries, &offset, &error) == OugaZipArchive::List::Ok,
            QStringLiteral("APK/工具 ZIP 结构无效：%1").arg(error));
    for (const auto &name : names) {
        int count = 0;
        for (const auto &entry : entries) if (entry.name == name) {
            require(entry.uncompressed <= 32 * 1024 * 1024, QStringLiteral("APK 资源过大")); selected << entry; ++count;
        }
        require(count == 1, QStringLiteral("APK/工具缺少或重复资源 %1").arg(name));
    }
    error = OugaZipArchive::extract(reader, selected, offset, output, state->cancel, {});
    require(error.isEmpty(), error);
    return output;
}
Root::PatchTools prepareTools(const Root::PrepareOptions &o, const QString &work,
                             const std::shared_ptr<Root::TaskState> &state)
{
    Root::PatchTools tools;
    const QString zip = work + "/magiskboot.zip";
    transfer(QUrl("https://github.com/PinNaCode/magiskboot_build/releases/download/last-ci/magiskboot-e159716-release-windows-mingw-w64-ucrt-x86_64-standalone.zip"), {}, zip, state);
    require(digest(zip) == "c46497e35823cf1336a0b3b3b224fd7e08b084476544ba8a8c2515b9de664808", QStringLiteral("magiskboot 工具校验失败"));
    unzip(zip, work + "/tools", {"magiskboot.exe"}, state);
    tools.magiskboot = work + "/tools/magiskboot.exe";
    if (o.manager.family == Root::Family::KernelSU || o.manager.family == Root::Family::SukiSU) {
        tools.ksud = work + "/tools/ksud.exe";
        transfer(QUrl(ksuRelease + "ksud-x86_64-pc-windows-gnu.exe"), {}, tools.ksud, state);
        require(digest(tools.ksud) == "c259b0111a4fc6ab21f0f1a6d56b66cf87b377e3f87325340c8221fff904b88f", QStringLiteral("ksud 工具校验失败"));
    } else if (o.manager.family == Root::Family::APatch) {
        const QString archive = work + "/kptools.7z";
        transfer(QUrl("https://github.com/bmax121/KernelPatch/releases/download/0.13.9/kptools-msys2-win.7z"), {}, archive, state);
        require(digest(archive) == "a65fbd0acb34a2e1e775184a50275437496669ce48cd1541b954d9336a194bd6", QStringLiteral("kptools 工具校验失败"));
        command(o.sevenZip, {"x", archive, "-o" + work + "/tools/kp", "-y"}, work, state);
        tools.kptools = work + "/tools/kp/win/kptools.exe";
    }
    return tools;
}
void extractImages(const Root::PrepareOptions &o, const QString &output,
                   QStringList *images, const std::shared_ptr<Root::TaskState> &state)
{
    QString error;
    auto reader = OugaHttpRangeReader::create(o.source, &state->cancel, &error);
    require(bool(reader), error);
    QVector<OugaZipEntry> zip;
    quint64 cd = 0;
    const auto kind = OugaZipArchive::list(*reader, &zip, &cd, &error);
    require(kind != OugaZipArchive::List::Other, error.isEmpty() ? QStringLiteral("远程 ZIP 结构无效") : error);
    for (const auto &entry : zip) if (entry.name == "META-INF/com/android/metadata") {
        require(entry.uncompressed <= 128 * 1024, QStringLiteral("OTA 元数据过大"));
        error = OugaZipArchive::extract(reader, {entry}, cd, output, state->cancel, {});
        require(error.isEmpty(), error);
        QMap<QString, QString> metadata;
        for (const auto &line : readText(output + '/' + entry.name).split('\n')) {
            const int equals = line.indexOf('=');
            if (equals > 0) metadata.insert(line.left(equals).trimmed(), line.mid(equals + 1).trimmed());
        }
        require(Root::metadataMatches(metadata, o.device, &error), error);
    }
    QVector<OugaPayloadEntry> manifest;
    OugaPayloadLayout layout; bool delta = false;
    const auto progress = [state](quint64 done, quint64 total) {
        if (total) state->report(15 + int(done * 30 / total), QStringLiteral("按需提取镜像 %1%").arg(done * 100 / total));
    };
    if (OugaPackage::payloadManifest(*reader, &manifest, &delta, &error, &layout)) {
        QVector<OugaPayloadEntry> selected;
        for (const auto &entry : manifest) if (entry.name == "boot" || (entry.name == "init_boot" && o.manager.family != Root::Family::APatch)) {
            require(entry.size > 0 && entry.size <= 512ull * 1024 * 1024 && !entry.requiresOldImage,
                    QStringLiteral("所需镜像是增量数据、为空或超出大小限制"));
            selected << entry; *images << entry.name;
        }
        require(images->contains("boot"), QStringLiteral("ROM 缺少 boot，无法核对内核"));
        require(OugaPayloadExtractor::supported(selected, *images, layout), QStringLiteral("此 Payload 包含不支持的提取操作"));
        OugaPayloadExtractor::Callbacks callbacks; callbacks.progress = progress;
        error = OugaPayloadExtractor::extract(reader, layout, selected, output, qMin(4, qMax(1, QThread::idealThreadCount())), state->cancel, callbacks);
        require(error.isEmpty(), error);
        for (const auto &entry : selected) if (!entry.hash.isEmpty())
            require(QByteArray::fromHex(digest(output + '/' + entry.name + ".img")) == entry.hash, QStringLiteral("Payload 镜像 SHA-256 校验失败"));
    } else {
        require(kind == OugaZipArchive::List::Ok, error);
        // Do not silently accept a broken/compressed payload as a raw-image ZIP.
        for (const auto &entry : zip) require(!entry.name.endsWith("payload.bin"), error);
        QVector<OugaZipEntry> selected;
        for (const QString &name : {QStringLiteral("boot"), QStringLiteral("init_boot")}) {
            if (name == "init_boot" && o.manager.family == Root::Family::APatch) continue;
            QVector<OugaZipEntry> candidates;
            for (const auto &entry : zip) if (entry.name == name + ".img" || entry.name == "images/" + name + ".img") candidates << entry;
            require(candidates.size() <= 1, QStringLiteral("ZIP 包含多个 %1 镜像").arg(name));
            if (candidates.isEmpty()) continue;
            require(candidates.first().uncompressed > 0 && candidates.first().uncompressed <= 512ull * 1024 * 1024, QStringLiteral("镜像大小无效"));
            selected << candidates.first(); *images << name;
        }
        require(images->contains("boot"), QStringLiteral("ZIP 没有可核对内核的 boot.img"));
        OugaZipArchive::Callbacks callbacks; callbacks.progress = progress;
        error = OugaZipArchive::extract(reader, selected, cd, output, state->cancel, callbacks);
        require(error.isEmpty(), error);
        for (const auto &entry : selected) if (entry.name.startsWith("images/"))
            require(QFile::rename(output + '/' + entry.name, output + '/' + QFileInfo(entry.name).fileName()), QStringLiteral("无法保存原始镜像"));
    }
}
void imageHeader(const QString &file, Root::BootHeader *header)
{
    QFile image(file); QString error;
    require(image.open(QIODevice::ReadOnly), QStringLiteral("镜像不可读"));
    require(Root::bootHeader(image.read(4096), quint64(image.size()), header, &error), error);
}
void validateKernel(const Root::PrepareOptions &o, const Root::PatchTools &tools,
                    const QString &boot, const QString &work,
                    const std::shared_ptr<Root::TaskState> &state)
{
    require(QDir().mkpath(work), QStringLiteral("无法创建内核检查目录"));
    command(tools.magiskboot, {"unpack", boot}, work, state);
    QFile kernel(work + "/kernel");
    require(kernel.open(QIODevice::ReadOnly) && kernel.size() <= 512 * 1024 * 1024, QStringLiteral("boot 中没有有效内核"));
    const QByteArray bytes = kernel.readAll();
    QString error;
    require(Root::kernelMatches(bytes, o.device.kernel, &error), error);
}
}

void Root::TaskState::report(int value, const QString &text)
{
    QMutexLocker guard(&mutex);
    percent = value;
    if (status != text) {
        status = text;
        if (messages.size() < 200) messages << text;
    }
}

QString Root::patchImage(const PrepareOptions &o, const PatchTools &tools, const QString &original,
                        const QString &apk, const QString &work, const std::shared_ptr<TaskState> &state)
{
    require(QDir().mkpath(work), QStringLiteral("无法创建修补目录"));
    const QString patched = work + "/patched.img";
    if (o.manager.family == Family::KernelSU || o.manager.family == Family::SukiSU) {
        require(!o.device.kmi.isEmpty(), QStringLiteral("内核没有可识别的 GKI KMI，不能使用 LKM 修补"));
        requireArm64Elf(apk + "/kernelsu.ko");
        requireArm64Elf(apk + "/ksuinit");
        command(tools.ksud, {"boot-patch", "-b", original, "-m", apk + "/kernelsu.ko", "-i", apk + "/ksuinit",
            "--kmi", o.device.kmi, "--out", work, "--out-name", "patched.img"}, work, state);
    } else if (o.manager.family == Family::APatch) {
        require(validSuperKey(o.superKey), QStringLiteral("APatch SuperKey 需要 8–63 位字母和数字"));
        command(tools.kptools, {"unpack", original}, work, state);
        const QString config = command(tools.kptools, {"-i", "kernel", "-f"}, work, state);
        require(config.contains("CONFIG_KALLSYMS=y") && config.contains("CONFIG_KALLSYMS_ALL=y"), QStringLiteral("APatch 需要内核启用 KALLSYMS 和 KALLSYMS_ALL"));
        const QString info = command(tools.kptools, {"-i", "kernel", "-l"}, work, state);
        require(info.contains("patched=false"), QStringLiteral("原始内核已修补或状态无法确认"));
        const QString toolVersion = command(tools.kptools, {"-v"}, work, state).trimmed();
        const QString kpVersion = command(tools.kptools, {"-v", "-k", apk + "/assets/kpimg"}, work, state).trimmed();
        require(toolVersion == kpVersion, QStringLiteral("APK 的 KernelPatch 版本与 Windows 工具不匹配"));
        require(QFile::rename(work + "/kernel", work + "/kernel.original"), QStringLiteral("无法备份内核"));
        command(tools.kptools, {"-p", "-i", "kernel.original", "-S", o.superKey, "-k", apk + "/assets/kpimg", "-o", "kernel"}, work, state);
        require(command(tools.kptools, {"-i", "kernel", "-l"}, work, state).contains("patched=true"), QStringLiteral("KernelPatch 未确认修补成功"));
        command(tools.kptools, {"repack", original}, work, state);
        require(QFile::rename(work + "/new-boot.img", patched), QStringLiteral("APatch 没有生成修补镜像"));
    } else if (o.manager.family == Family::Magisk) {
        command(tools.magiskboot, {"unpack", original}, work, state);
        require(QFileInfo(work + "/ramdisk.cpio").size() > 0, QStringLiteral("该镜像没有 ramdisk，此设备布局暂不支持 Magisk 自动修补"));
        int status = -1;
        command(tools.magiskboot, {"cpio", "ramdisk.cpio", "test"}, work, state, &status);
        require(status == 0, QStringLiteral("原始 ramdisk 已修补或不受支持"));
        require(QFile::copy(work + "/ramdisk.cpio", work + "/ramdisk.orig"), QStringLiteral("无法备份 ramdisk"));
        const QString script = readText(apk + "/assets/boot_patch.sh");
        require(script.contains("overlay.d/sbin/magisk.xz") && script.contains("overlay.d/sbin/init-ld.xz"), QStringLiteral("此 Magisk APK 的修补格式尚未适配"));
        const bool stub = script.contains("overlay.d/sbin/stub.xz");
        for (const auto &item : {qMakePair(QString("lib/arm64-v8a/libmagiskinit.so"), QString("magiskinit")),
                                 qMakePair(QString("lib/arm64-v8a/libmagisk.so"), QString("magisk")),
                                 qMakePair(QString("lib/arm64-v8a/libinit-ld.so"), QString("init-ld"))}) {
            requireArm64Elf(apk + '/' + item.first);
            require(QFile::copy(apk + '/' + item.first, work + '/' + item.second), QStringLiteral("无法准备 Magisk 文件"));
        }
        if (stub) require(QFile::copy(apk + "/assets/stub.apk", work + "/stub.apk"), QStringLiteral("APK 缺少 stub.apk"));
        QStringList payloads{"magisk", "init-ld"}; if (stub) payloads << "stub.apk";
        for (const auto &payload : payloads) command(tools.magiskboot, {"compress=xz", payload, payload == "stub.apk" ? "stub.xz" : payload + ".xz"}, work, state);
        save(work + "/config", "KEEPVERITY=true\nKEEPFORCEENCRYPT=true\nRECOVERYMODE=false\nSHA1=" + digest(original, QCryptographicHash::Sha1) + '\n');
        QStringList args{"cpio", "ramdisk.cpio", "add 0750 init magiskinit", "mkdir 0750 overlay.d", "mkdir 0750 overlay.d/sbin",
                         "add 0644 overlay.d/sbin/magisk.xz magisk.xz", "add 0644 overlay.d/sbin/init-ld.xz init-ld.xz"};
        if (stub) args << "add 0644 overlay.d/sbin/stub.xz stub.xz";
        args << "patch" << "backup ramdisk.orig" << "mkdir 000 .backup" << "add 000 .backup/.magisk config";
        command(tools.magiskboot, args, work, state);
        command(tools.magiskboot, {"cpio", "ramdisk.cpio", "test"}, work, state, &status);
        require(status == 1, QStringLiteral("Magisk ramdisk 标记验证失败"));
        // Preserve the original kernel/DTBs byte-for-byte; no vendor-specific
        // kernel modifications or AVB-disable flags are applied automatically.
        for (const auto &component : {"kernel", "kernel_dtb", "dtb", "extra"})
            if (QFileInfo::exists(work + '/' + component)) require(QFile::remove(work + '/' + component), QStringLiteral("无法保留原始镜像组件"));
        command(tools.magiskboot, {"repack", original, patched}, work, state);
    } else throw QStringLiteral("管理器未适配");
    BootHeader before, after;
    imageHeader(original, &before); imageHeader(patched, &after);
    require(before.version == after.version && before.osVersion == after.osVersion && digest(original) != digest(patched), QStringLiteral("修补镜像校验失败"));
    return patched;
}

Root::Prepared Root::prepare(const PrepareOptions &o, const std::shared_ptr<TaskState> &state)
{
    Prepared result; result.directory = o.directory;
    try {
        require(o.manager.supported(), o.manager.reason);
        require(!managerPath(o.manager).isEmpty(), QStringLiteral("管理器云端路径无效"));
        require(o.device.abi == "arm64-v8a", QStringLiteral("目前仅适配 arm64-v8a 设备"));
        require(QDir().mkpath(o.directory), QStringLiteral("无法创建备份目录"));
        QTemporaryDir staging(o.directory + "/.work-XXXXXX");
        require(staging.isValid(), QStringLiteral("无法创建工作目录"));
        const QString work = staging.path();
        state->report(10, QStringLiteral("解析 ROM 并检查版本"));
        const QString imagesDirectory = o.directory + "/original";
        require(QDir().mkpath(imagesDirectory), QStringLiteral("无法创建镜像备份目录"));
        QStringList images;
        extractImages(o, imagesDirectory, &images, state);
        QString error;
        result.partition = selectPartition(o.manager.family, images, o.device.partitions, &error);
        require(!result.partition.isEmpty(), error);
        for (const auto &image : images) { BootHeader header; imageHeader(imagesDirectory + '/' + image + ".img", &header); }
        result.original = imagesDirectory + '/' + result.partition + ".img";
        BootHeader header; imageHeader(result.original, &header);
        require(header.ramdiskSize || o.manager.family == Family::APatch, QStringLiteral("所选镜像不包含 ramdisk"));
        require(result.partition != "init_boot" || (!header.kernelSize && header.version == 4), QStringLiteral("init_boot 镜像布局无效"));
        state->report(46, QStringLiteral("下载并校验 Windows 修补工具"));
        const PatchTools tools = prepareTools(o, work, state);
        validateKernel(o, tools, imagesDirectory + "/boot.img", work + "/kernel-check", state);
        state->report(50, QStringLiteral("从秋白目录下载管理器 APK"));
        const auto metadata = apiGet(o.manager, state);
        result.apk = o.directory + '/' + o.manager.name;
        transfer(QUrl(metadata.value("raw_url").toString()), {}, result.apk, state);
        const QString hash = OpenListService::sha256(metadata);
        require(hash.isEmpty() || hash.toLatin1() == digest(result.apk), QStringLiteral("APK SHA-256 与云端元数据不一致"));
        const QString apk = work + "/apk";
        QJsonObject lkm;
        if (o.manager.family == Family::Magisk)
            unzip(result.apk, apk, {"assets/boot_patch.sh", "assets/stub.apk", "lib/arm64-v8a/libmagiskinit.so", "lib/arm64-v8a/libmagisk.so", "lib/arm64-v8a/libinit-ld.so"}, state);
        else if (o.manager.family == Family::APatch)
            unzip(result.apk, apk, {"assets/kpimg"}, state);
        else {
            LkmRelease release;
            require(lkmRelease(o.manager, &release, &error), error);
            unzip(result.apk, apk, {"AndroidManifest.xml"}, state);
            require(QFileInfo(apk + "/AndroidManifest.xml").size() > 0, QStringLiteral("APK 的 AndroidManifest.xml 为空"));
            if (!release.managerAsset.isEmpty()) {
                const QString official = work + "/official.apk";
                transfer(QUrl(release.baseUrl + release.managerAsset), {}, official, state);
                require(digest(result.apk) == digest(official), QStringLiteral("云端 APK 与对应官方发布版本不同，未混用模块"));
            }
            state->report(54, QStringLiteral("使用 %1 %2 LKM 修补资源").arg(o.manager.family == Family::KernelSU ? "KernelSU" : "SukiSU", release.tag));
            require(QDir().mkpath(apk), QStringLiteral("无法创建模块目录"));
            // Keep the module and init on the same patch-payload release.
            transfer(QUrl(release.baseUrl + "lkm-aarch64-" + o.device.kmi + "_kernelsu.ko"), {}, apk + "/kernelsu.ko", state);
            transfer(QUrl(release.baseUrl + "ksuinit-aarch64"), {}, apk + "/ksuinit", state);
            lkm = {{"tag", release.tag}, {"moduleSha256", QString::fromLatin1(digest(apk + "/kernelsu.ko"))},
                   {"initSha256", QString::fromLatin1(digest(apk + "/ksuinit"))}};
        }
        state->report(58, QStringLiteral("在电脑上脱机修补 %1").arg(result.partition));
        const QString patched = patchImage(o, tools, result.original, apk, work + "/patch", state);
        result.patched = o.directory + '/' + result.partition + "-patched.img";
        require(QFile::copy(patched, result.patched), QStringLiteral("无法保存修补镜像"));
        result.originalHash = digest(result.original); result.patchedHash = digest(result.patched); result.apkHash = digest(result.apk);
        QJsonObject manifest{{"serial", o.device.serial}, {"kernel", o.device.kernel}, {"kmi", o.device.kmi},
            {"fingerprint", o.device.fingerprint}, {"partition", result.partition}, {"slot", o.device.slot},
            {"manager", o.manager.name}, {"managerPath", managerPath(o.manager)}, {"originalSha256", QString::fromLatin1(result.originalHash)},
            {"patchedSha256", QString::fromLatin1(result.patchedHash)}, {"apkSha256", QString::fromLatin1(result.apkHash)}};
        if (!lkm.isEmpty()) manifest.insert("lkm", lkm);
        save(o.directory + "/manifest.json", QJsonDocument(manifest).toJson());
        state->report(66, QStringLiteral("原镜像和修补镜像已保存，准备检查 Fastboot"));
    } catch (const QString &error) { result.error = OpenList::redact(error); }
    return result;
}
