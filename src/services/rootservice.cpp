#include "rootservice.h"
#include "rootcatalog.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "resourceextractor.h"
#include "ougapackage.h"
#include "openlistservice.h"
#include "fastbootdiagnostics.h"
#include "asyncprocess.h"
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace {
const QString catalogRoot = QStringLiteral("/A秋白工作室/Root管理器/root管理器");
bool managerFolder(const QString &name) {
    const QString type = name.toLower();
    return type == "alpha" || type == "magisk" || type == "apatch" || type == "kernelsu" || type == "sukisu";
}
const QString identifyScript = QStringLiteral(
    "echo __ROOT_KERNEL__; uname -r\n"
    "echo __ROOT_ABI__; getprop ro.product.cpu.abi\n"
    "echo __ROOT_PRODUCT__; getprop ro.product.device\n"
    "echo __ROOT_BUILD__; getprop ro.build.fingerprint\n"
    "echo __ROOT_SLOT__; getprop ro.boot.slot_suffix\n"
    "echo __ROOT_PARTITIONS__; ls /dev/block/by-name 2>/dev/null; ls /dev/block/bootdevice/by-name 2>/dev/null\n"
    "echo __ROOT_END__\n");
QString field(const QString &text, const QString &name) {
    const auto match = QRegularExpression("(?:^|\\n)__ROOT_" + name + "__\\r?\\n([\\s\\S]*?)(?=__ROOT_)").match(text);
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}
bool validUrl(const QUrl &url) {
    return url.isValid() && (url.scheme() == "http" || url.scheme() == "https") && !url.host().isEmpty() && url.userInfo().isEmpty();
}
bool unsupportedVariable(const QString &text) {
    static const QRegularExpression rejection(
        "FAILED\\s*\\(remote:[^\\r\\n]*(?:unknown variable|variable not found|variable not supported|unsupported variable|not supported|not implemented)",
        QRegularExpression::CaseInsensitiveOption);
    return !text.startsWith(QStringLiteral("设备命令超时：")) &&
        FastbootDiagnostics::classify(text) == FastbootDiagnostics::FailureKind::CommandFailure &&
        rejection.match(text).hasMatch();
}
}
RootService::RootService(QObject *parent) : QObject(parent)
{
    if (m_autoCatalog.configured()) m_catalogUrl = m_autoCatalog.resourceApi().resolved(QUrl("/api/fs/list"));
    connect(&m_autoCatalog, &RootCatalogClient::ready, this, [this](const QJsonObject &catalog, const QString &) {
        m_verifiedCatalog = catalog;
        m_autoCatalogDone = true;
        finishCombinedCatalog();
    });
    DeviceManager::instance()->ensureMonitoring();
    connect(DeviceManager::instance(), &DeviceManager::deviceSelectionChanged, this, &RootService::deviceChanged);
    connect(DeviceManager::instance(), &DeviceManager::deviceSnapshotUpdated, this, &RootService::deviceChanged);
    connect(&m_progressTimer, &QTimer::timeout, this, &RootService::flushWorkerMessages);
    m_progressTimer.setInterval(120);
    connect(&m_watcher, &QFutureWatcher<Root::Prepared>::finished, this, [this] {
        m_preparing = false;
        if (!m_busy) return;
        m_progressTimer.stop(); flushWorkerMessages();
        m_result = m_watcher.result();
        if (!m_result.error.isEmpty() || m_task->cancel.load()) {
            finish(m_task->cancel.load() ? QStringLiteral("已取消") : m_result.error); return;
        }
        enterFastboot();
    });
}
RootService::~RootService()
{
    if (m_task) m_task->cancel.store(true);
    if (m_watcher.isRunning()) m_watcher.waitForFinished();
    if (m_process) { disconnect(m_process, nullptr, this, nullptr); AsyncProcess::dispose(m_process); }
    DeviceOperationLease::release(this);
    DeviceManager::instance()->resumeMonitoring();
    DeviceManager::instance()->releaseFullModeMonitoring();
}
Root::Device RootService::device() const
{
    return m_busy ? m_options.device : m_cache.value(DeviceManager::instance()->deviceSerial());
}
void RootService::refreshCatalog()
{
    if (m_listing || m_busy || !m_manualCatalogDone || !m_autoCatalogDone) return;
    ++m_catalogGeneration;
    m_catalogItems.clear(); m_catalogHint.clear();
    m_catalogFolders.clear(); m_catalogFolderIndex = -1;
    m_catalogEntryCount = 0; m_catalogDirectoryTotal = -1; m_catalogCanRefresh = true;
    m_manualCatalogDone = false;
    m_autoCatalogDone = false;
    m_manualCatalogError.clear();
    m_autoCatalog.refresh();
    requestCatalogPage({}, 1, true);
}
void RootService::requestCatalogPage(const QString &folder, int page, bool forceRefresh)
{
    const quint64 generation = m_catalogGeneration;
    QNetworkRequest request(m_catalogUrl);
    request.setTransferTimeout(20000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    const QString path = folder.isEmpty() ? catalogRoot : catalogRoot + '/' + folder;
    const QJsonObject body{{"path", path}, {"password", ""},
        {"page", page}, {"per_page", 100}, {"refresh", forceRefresh}};
    auto *reply = m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_listing = reply; reply->setReadBufferSize(1024 * 1024 + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply] { if (reply->bytesAvailable() > 1024 * 1024) reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, folder, path, page, forceRefresh] {
        reply->deleteLater();
        if (generation != m_catalogGeneration) return;
        m_listing = nullptr;
        const QByteArray bytes = reply->readAll();
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(bytes, &parseError);
        const auto object = document.object();
        if (page == 1 && forceRefresh && object.value("code").toInt() == 403 &&
            object.value("message").toString().contains("Refresh without permission", Qt::CaseInsensitive)) {
            m_catalogHint = QStringLiteral("云端未授权强制刷新，列表可能受服务器缓存影响");
            m_catalogCanRefresh = false;
            requestCatalogPage(folder, 1, false); return;
        }
        QString error;
        const auto data = object.value("data").toObject();
        const int total = data.value("total").toInt(-1);
        if (reply->error() != QNetworkReply::NoError || object.value("code").toInt() != 200)
            error = QStringLiteral("目录加载失败，点击刷新重试");
        else if (bytes.size() > 1024 * 1024 || parseError.error != QJsonParseError::NoError || !object.value("data").isObject() ||
                 total < 0 || (!data.value("content").isArray() &&
                 !(data.value("content").isNull() && total == 0)))
            error = QStringLiteral("云端目录数据无效，点击刷新重试");
        else if (total > 1000 || (page == 1 && m_catalogEntryCount > 1000 - total))
            error = QStringLiteral("管理器目录合计超过 1000 项，请整理目录后重试");
        else if (page > 1 && total != m_catalogDirectoryTotal)
            error = QStringLiteral("云端目录分页期间发生变化，点击刷新重试");
        else {
            if (page == 1) { m_catalogEntryCount += total; m_catalogDirectoryTotal = total; }
            const auto content = data.value("content").toArray();
            if (content.size() > 100 || (total == 0 && !content.isEmpty())) {
                finishCatalog(QStringLiteral("云端目录分页数据无效，点击刷新重试")); return;
            }
            if (content.size() < qMin(100, total - (page - 1) * 100)) {
                finishCatalog(QStringLiteral("云端目录分页不完整，点击刷新重试")); return;
            }
            for (const auto &value : content) {
                const auto item = value.toObject(); const QString name = item.value("name").toString();
                if (!OpenList::safeComponent(name)) continue;
                if (folder.isEmpty()) {
                    if (item.value("is_dir").toBool() && managerFolder(name) && !m_catalogFolders.contains(name)) {
                        m_catalogFolders << name;
                        if (m_catalogFolders.size() > 16) { finishCatalog(QStringLiteral("管理器类型文件夹过多，请整理目录后重试")); return; }
                    }
                } else if (!item.value("is_dir").toBool() && name.endsWith(".apk", Qt::CaseInsensitive)) {
                    const QString apkPath = path + '/' + name;
                    if (std::none_of(m_catalogItems.cbegin(), m_catalogItems.cend(), [&apkPath](const Root::Manager &item) { return item.path == apkPath; })) {
                        auto manager = Root::manager(name, folder);
                        manager.path = apkPath;
                        m_catalogItems << manager;
                    }
                }
            }
            if (page * 100 < total) { requestCatalogPage(folder, page + 1, false); return; }
        }
        if (!error.isEmpty()) { finishCatalog(error); return; }
        nextCatalogDirectory();
    });
}
void RootService::nextCatalogDirectory()
{
    if (++m_catalogFolderIndex < m_catalogFolders.size()) {
        m_catalogDirectoryTotal = -1;
        requestCatalogPage(m_catalogFolders[m_catalogFolderIndex], 1, m_catalogCanRefresh);
        return;
    }
    finishCatalog();
}
void RootService::finishCatalog(const QString &error)
{
    const QString folder = m_catalogFolderIndex >= 0 && m_catalogFolderIndex < m_catalogFolders.size() ?
        m_catalogFolders[m_catalogFolderIndex] : QStringLiteral("root管理器");
    m_catalogFolders.clear(); m_catalogFolderIndex = -1;
    m_catalogEntryCount = 0; m_catalogDirectoryTotal = -1;
    if (!error.isEmpty()) {
        m_catalogItems.clear();
        m_manualCatalogError = QStringLiteral("Root 管理器目录 %1：%2").arg(folder, error);
        m_manualCatalogDone = true;
        finishCombinedCatalog();
        return;
    }
    std::stable_sort(m_catalogItems.begin(), m_catalogItems.end(), [](const Root::Manager &a, const Root::Manager &b) { return a.supported() && !b.supported(); });
    m_lastManualCatalog = m_catalogItems;
    m_manualCatalogDone = true;
    finishCombinedCatalog();
}
void RootService::finishCombinedCatalog()
{
    if (!m_manualCatalogDone || !m_autoCatalogDone) return;
    const auto automatic = Root::Catalog::managers(m_verifiedCatalog, device().kmi);
    if (!m_manualCatalogError.isEmpty() && automatic.isEmpty()) {
        emit catalogReady({}, m_manualCatalogError); return;
    }
    if (!m_autoCatalog.hint().isEmpty()) {
        if (!m_catalogHint.isEmpty()) m_catalogHint += '\n';
        m_catalogHint += m_autoCatalog.hint();
    }
    if (!m_manualCatalogError.isEmpty()) m_catalogHint += '\n' + m_manualCatalogError;
    emit catalogReady(automatic + m_lastManualCatalog, {});
}
bool RootService::begin(bool inspection)
{
    if (m_busy) return false;
    QString error;
    const QString serial = DeviceManager::instance()->operableDeviceSerial(&error);
    const auto mode = DeviceManager::instance()->currentMode();
    if (serial.isEmpty() || mode == DeviceManager::None) { emit finished(false, error.isEmpty() ? QStringLiteral("请先连接并选择设备") : error); return false; }
    if ((inspection || m_cache.value(serial).kernel.isEmpty()) && mode != DeviceManager::ADB) {
        emit finished(false, QStringLiteral("Fastboot 无法读取内核。请先连接同一台 ADB 设备完成识别，再切换 Fastboot")); return false;
    }
    if (!DeviceOperationLease::acquire(this, &error, DeviceOperationLease::OperationKind::Fastboot)) { emit finished(false, error); return false; }
    m_initialMode = mode;
    m_options.device = m_cache.value(serial); m_options.device.serial = serial;
    m_busy = true; m_inspection = inspection; m_flashed = false; m_critical = false;
    m_verifying = false;
    m_fastbootTransitions = 0;
    ++m_generation;
    m_task = std::make_shared<Root::TaskState>();
    emit stateChanged();
    return true;
}
void RootService::inspect()
{
    if (!begin(true)) return;
    const auto generation = m_generation;
    DeviceOperationLease::whenReady(this, [this, generation](bool ready) {
        if (!m_busy || generation != m_generation) return;
        if (!ready) { finish(QStringLiteral("后台设备查询未能安全结束")); return; }
        identify([this] { finish(); });
    });
}
void RootService::start(const QUrl &source, const Root::Manager &manager)
{
    if (m_busy) return;
    if (!validUrl(source)) { emit finished(false, QStringLiteral("请粘贴 HTTP(S) ROM ZIP 或 payload.bin 直链")); return; }
    if (!manager.supported()) { emit finished(false, manager.reason); return; }
    if (!manager.resourceSet.isEmpty() || manager.automatic) {
        QString error;
        if (!Root::Catalog::validatePayload(m_verifiedCatalog, 0, &error)) {
            emit finished(false, QStringLiteral("自动资源清单不可用，请刷新后重试：") + error); return;
        }
        const QString family = Root::Catalog::familyName(manager.family);
        if (manager.automatic && manager.automaticType != family) {
            emit finished(false, QStringLiteral("自动管理器类型与资源清单不一致")); return;
        }
        if (!manager.automatic) {
            const auto selected = Root::Catalog::selectSet(m_verifiedCatalog, family, {}, manager.resourceSet.value("id").toString(), &error);
            if (selected.isEmpty() || selected != manager.resourceSet) {
                emit finished(false, QStringLiteral("所选版本已发生变化，请刷新云端后重新选择")); return;
            }
        }
    }
    if (!begin(false)) return;
    m_result = {};
    m_options.source = source; m_options.manager = manager;
    m_options.cloudApi = m_autoCatalog.resourceApi();
    m_taskCatalog = m_verifiedCatalog;
    m_options.sevenZip = QDir(ResourceExtractor::getResourcePath()).filePath("bin/7zip/7z.exe");
    const QString root = m_rootDirectory.isEmpty() ? QDir(OpenList::defaultDownloadRoot()).filePath("Root") : m_rootDirectory;
    if (!OpenList::safeDirectory(root, true)) { finish(QStringLiteral("Root 备份目录不可用或包含链接")); return; }
    m_options.cacheDirectory = QDir(root).filePath("tools-cache");
    m_options.directory = QDir(root).filePath(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-") + QUuid::createUuid().toString(QUuid::Id128).left(8));
    m_result.directory = m_options.directory;
    const auto generation = m_generation;
    DeviceOperationLease::whenReady(this, [this, generation](bool ready) {
        if (!m_busy || generation != m_generation) return;
        if (!ready) { finish(QStringLiteral("后台设备查询未能安全结束")); return; }
        if (m_initialMode == DeviceManager::ADB) identify([this] { prepare(); });
        else prepare();
    });
}
void RootService::identify(std::function<void()> next)
{
    update(3, QStringLiteral("读取所选设备的内核与分区信息"));
    run(DeviceManager::ADB, {"shell", identifyScript}, 15000, [this, next](bool ok, const QString &text) {
        if (!ok) { finish(text); return; }
        Root::Device d; d.serial = m_options.device.serial;
        d.kernel = field(text, "KERNEL"); d.kmi = Root::kmi(d.kernel);
        d.abi = field(text, "ABI"); d.codename = field(text, "PRODUCT"); d.fingerprint = field(text, "BUILD");
        d.slot = field(text, "SLOT"); if (d.slot.startsWith('_')) d.slot.remove(0, 1);
        if (d.slot != "a" && d.slot != "b") d.slot.clear();
        if (!QRegularExpression("^\\d+\\.\\d+\\.\\d+[^\\s]*$").match(d.kernel).hasMatch() ||
            d.codename.isEmpty() || d.fingerprint.isEmpty() || d.abi != "arm64-v8a") {
            finish(QStringLiteral("内核/机型/系统版本信息不足，目前仅支持 arm64-v8a")); return;
        }
        const auto partitions = field(text, "PARTITIONS").split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        for (const auto &partition : partitions)
            if (QRegularExpression("^(boot|init_boot)(_[ab])?$").match(partition).hasMatch()) d.partitions << partition;
        d.partitions.removeDuplicates();
        m_options.device = d; m_cache.insert(d.serial, d);
        emit deviceChanged();
        update(8, QStringLiteral("已识别 %1 · %2").arg(d.codename, d.kmi.isEmpty() ? d.kernel : d.kmi));
        next();
    });
}
void RootService::prepare()
{
    if (m_options.manager.automatic) {
        QString error;
        const auto selected = Root::Catalog::selectSet(m_taskCatalog, m_options.manager.automaticType, m_options.device.kmi, {}, &error);
        if (selected.isEmpty()) { finish(error); return; }
        m_options.manager.resourceSet = selected;
        const auto managerFile = selected.value("files").toObject().value("manager").toObject();
        m_options.manager.name = managerFile.value("name").toString();
        m_options.manager.path = managerFile.value("cloudPath").toString();
        m_options.manager.version = selected.value("version").toString();
        m_options.manager.versionCode = selected.value("versionCode").toString();
        m_options.manager.channel = selected.value("channel").toString();
        update(9, QStringLiteral("使用 %1 · %2（%3）").arg(m_options.manager.automaticType,
            m_options.manager.version, m_options.manager.channel));
    }
    m_preparing = true;
    m_progressTimer.start();
    const auto options = m_options; const auto state = m_task;
    m_watcher.setFuture(QtConcurrent::run([options, state] { return Root::prepare(options, state); }));
}
void RootService::flushWorkerMessages()
{
    if (!m_task) return;
    QStringList messages; QString text; int value;
    { QMutexLocker guard(&m_task->mutex); messages.swap(m_task->messages); text = m_task->status; value = m_task->percent; }
    for (const auto &message : messages) emit log(message);
    if (!text.isEmpty()) emit progress(value, text);
}
void RootService::run(DeviceManager::DeviceMode mode, const QStringList &args, int timeout, Done done)
{
    if (!m_busy) return;
    if (m_task->cancel.load() && !m_critical) { finish(QStringLiteral("已取消")); return; }
    const quint64 generation = m_generation;
    const QString serial = m_options.device.serial;
    m_verifying = true;
    DeviceManager::instance()->verifyOperationTarget(mode, serial, this, [this, generation, serial, mode, args, timeout, done](const QString &error) {
        if (!m_busy || generation != m_generation) return;
        m_verifying = false;
        if (m_task->cancel.load() && !m_critical) { finish(QStringLiteral("已取消")); return; }
        if (!error.isEmpty()) { done(false, error); return; }
        if (mode == DeviceManager::Fastboot) {
            const QString conflict = DeviceOperationLease::commandError(DeviceOperationLease::OperationKind::Fastboot);
            if (!conflict.isEmpty()) { done(false, conflict); return; }
        }
        auto *process = ProcessManager::createProcess(this);
        m_process = process;
        process->setProcessChannelMode(QProcess::MergedChannels);
        process->setWorkingDirectory(ResourceExtractor::getResourcePath());
        auto *timer = new QTimer(process); timer->setSingleShot(true);
        auto output = std::make_shared<QByteArray>();
        auto timedOut = std::make_shared<bool>(false);
        auto ended = std::make_shared<bool>(false);
        const auto completed = [this, process, generation, done, output, timedOut, ended, timer, mode](bool ok, const QString &startError) {
            if (*ended) return;
            *ended = true;
            timer->stop();
            if (process->isOpen()) output->append(process->readAll());
            const QString text = QString::fromLocal8Bit(*output);
            m_process = nullptr; process->deleteLater();
            if (!m_busy || generation != m_generation) return;
            if (m_task->cancel.load() && !m_critical) { finish(QStringLiteral("已取消")); return; }
            const bool success = ok && !*timedOut && (mode != DeviceManager::Fastboot ||
                FastbootDiagnostics::classify(text) == FastbootDiagnostics::FailureKind::None);
            done(success, !startError.isEmpty() ? startError : *timedOut ? QStringLiteral("设备命令超时：%1").arg(text.right(1500)) : text);
        };
        connect(process, &QProcess::readyReadStandardOutput, this, [process, output] {
            output->append(process->readAll()); if (output->size() > 1024 * 1024) process->kill();
        });
        connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [completed](int code, QProcess::ExitStatus status) { completed(code == 0 && status == QProcess::NormalExit, {}); });
        connect(process, &QProcess::errorOccurred, this, [process, completed](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) completed(false, process->errorString());
        });
        connect(timer, &QTimer::timeout, this, [process, timedOut] { *timedOut = true; process->kill(); });
        timer->start(timeout);
        QStringList arguments{"-s", serial}; arguments << args;
        process->start(mode == DeviceManager::ADB ? ResourceExtractor::getAdbPath() : ResourceExtractor::getFastbootPath(), arguments);
    });
}
void RootService::enterFastboot()
{
    if (m_initialMode == DeviceManager::Fastboot) { checkFastboot(); return; }
    update(68, QStringLiteral("自动重启到 Bootloader"));
    run(DeviceManager::ADB, {"shell", identifyScript}, 15000, [this](bool valid, const QString &identity) {
        const auto d = m_options.device;
        if (!valid || field(identity, "KERNEL") != d.kernel || field(identity, "BUILD") != d.fingerprint ||
            field(identity, "PRODUCT") != d.codename) {
            finish(QStringLiteral("提取期间设备的内核或系统发生变化，停止刷写")); return;
        }
        run(DeviceManager::ADB, {"reboot", "bootloader"}, 15000, [this](bool ok, const QString &text) {
        if (!ok) { finish(text); return; }
        waitFor(DeviceManager::Fastboot, 60, [this] { checkFastboot(); });
        });
    });
}
void RootService::waitFor(DeviceManager::DeviceMode mode, int remaining, std::function<void()> next)
{
    if (!m_busy) return;
    if (m_task->cancel.load()) { finish(QStringLiteral("已取消")); return; }
    if (remaining <= 0) { finish(QStringLiteral("等待同一设备切换模式超时；原镜像与修补镜像已保留")); return; }
    const quint64 generation = m_generation;
    m_verifying = true;
    DeviceManager::instance()->probeTargetPresence(mode, m_options.device.serial, this, [this, generation, mode, remaining, next](DeviceManager::TargetPresence presence, const QString &reason) {
        if (!m_busy || generation != m_generation) return;
        m_verifying = false;
        if (m_task->cancel.load()) { finish(QStringLiteral("已取消")); return; }
        if (presence == DeviceManager::TargetPresence::Present) { next(); return; }
        if (presence == DeviceManager::TargetPresence::Unknown) { finish(reason); return; }
        QTimer::singleShot(1000, this, [this, generation, mode, remaining, next] { if (generation == m_generation) waitFor(mode, remaining - 1, next); });
    });
}
void RootService::checkFastboot()
{
    update(72, QStringLiteral("检查 Fastboot 模式与设备身份"));
    run(DeviceManager::Fastboot, {"getvar", "is-userspace"}, 10000, [this](bool ok, const QString &text) {
        const QString userspace = Root::fastbootValue(text, "is-userspace");
        if (!ok || (userspace != "no" && userspace != "yes" && userspace != "false" && userspace != "true")) { finish(QStringLiteral("无法确认 Fastboot/fastbootd 模式：%1").arg(text)); return; }
        if (userspace == "yes" || userspace == "true") {
            if (++m_fastbootTransitions > 1) { finish(QStringLiteral("设备未能退出 fastbootd，停止自动切换")); return; }
            update(73, QStringLiteral("从 fastbootd 切换 Bootloader"));
            run(DeviceManager::Fastboot, {"reboot", "bootloader"}, 15000, [this](bool rebooted, const QString &output) {
                if (!rebooted) { finish(output); return; }
                const auto generation = m_generation;
                QTimer::singleShot(1800, this, [this, generation] { if (m_busy && generation == m_generation) waitFor(DeviceManager::Fastboot, 60, [this] { checkFastboot(); }); });
            }); return;
        }
        m_variables.clear();
        queryVariables({"serialno", "product", "partition-size:" + m_result.partition}, 0, [this] {
            QString error;
            const bool valid = Root::flashTarget(m_variables.value("serialno"), m_variables.value("product"), m_options.device,
                m_result.partition, "no", m_variables.value("partition-size:" + m_result.partition),
                quint64(QFileInfo(m_result.patched).size()), &m_flashTarget, &error);
            if (!valid) { finish(error); return; }
            flash();
        });
    });
}
void RootService::queryVariables(const QStringList &keys, int index, std::function<void()> next)
{
    if (index >= keys.size()) { next(); return; }
    const QString key = keys[index];
    run(DeviceManager::Fastboot, {"getvar", key}, 10000, [this, keys, index, next, key](bool ok, const QString &text) {
        QString value = Root::fastbootValue(text, key);
        if (key == "partition-size:" + m_result.partition && ((ok && value.isEmpty()) || (!ok && unsupportedVariable(text)))) {
            value.clear();
            update(74, QStringLiteral("设备未提供 %1 大小，将由 Fastboot 执行刷入并返回结果").arg(m_result.partition));
        } else if (!ok) { finish(QStringLiteral("无法读取 %1：%2").arg(key, text)); return; }
        m_variables.insert(key, value);
        queryVariables(keys, index + 1, next);
    });
}
void RootService::flash()
{
    // Pass the base partition name to Fastboot so it selects the active slot.
    QString error;
    if (!OpenList::safeDirectory(m_result.directory, false) || QFileInfo(m_result.patched).isSymLink() ||
        OugaPackage::digest(m_result.patched, &error).toHex() != m_result.patchedHash) { finish(QStringLiteral("修补镜像在刷写前发生变化")); return; }
    update(80, QStringLiteral("正在刷入 %1，请勿断开设备").arg(m_flashTarget));
    m_critical = true; emit stateChanged();
    run(DeviceManager::Fastboot, {"flash", m_flashTarget, m_result.patched}, 300000, [this](bool ok, const QString &text) {
        m_critical = false; emit stateChanged();
        if (!ok || !text.contains("OKAY") || !text.contains("Finished.")) {
            finish(QStringLiteral("刷写未确认成功，未自动重试：%1").arg(text)); return;
        }
        m_flashed = true;
        update(90, QStringLiteral("刷写完成，重启并等待 Android"));
        run(DeviceManager::Fastboot, {"reboot"}, 15000, [this](bool rebooted, const QString &output) {
            if (!rebooted) { finish(output); return; }
            waitFor(DeviceManager::ADB, 180, [this] { waitForBoot(90); });
        });
    });
}
void RootService::waitForBoot(int remaining)
{
    if (remaining <= 0) { finish(QStringLiteral("镜像已刷入，等待 Android 完成启动超时；APK 已保留，可开机后安装")); return; }
    run(DeviceManager::ADB, {"shell", "getprop", "sys.boot_completed"}, 10000, [this, remaining](bool ok, const QString &text) {
        if (!ok) { finish(QStringLiteral("镜像已刷入，但 Android 状态查询失败：%1").arg(text)); return; }
        if (text.trimmed() != "1") {
            const auto generation = m_generation;
            QTimer::singleShot(2000, this, [this, generation, remaining] { if (generation == m_generation) waitForBoot(remaining - 1); }); return;
        }
        update(96, QStringLiteral("安装所选 Root 管理器"));
        QString error;
        if (m_result.apkHash.isEmpty() || QFileInfo(m_result.apk).isSymLink() ||
            OugaPackage::digest(m_result.apk, &error).toHex() != m_result.apkHash) {
            finish(QStringLiteral("镜像已刷入，但管理器 APK 在安装前发生变化")); return;
        }
        run(DeviceManager::ADB, {"install", "-r", m_result.apk}, 120000, [this](bool installed, const QString &output) {
            if (!installed || !QRegularExpression("(?:^|[\\r\\n])Success(?:[\\r\\n]|$)").match(output).hasMatch()) {
                finish(QStringLiteral("镜像已刷入，管理器安装失败：%1").arg(output)); return;
            }
            finish();
        });
    });
}
void RootService::cancel()
{
    if (!m_busy || m_critical) return;
    m_task->cancel.store(true);
    if (m_process) m_process->kill();
    else if (!m_preparing && !m_verifying) finish(QStringLiteral("已取消"));
}
void RootService::update(int value, const QString &text) { emit progress(value, text); emit log(text); }
void RootService::finish(const QString &error)
{
    if (!m_busy) return;
    m_progressTimer.stop();
    m_busy = false; m_critical = false; ++m_generation;
    DeviceOperationLease::release(this);
    DeviceManager::instance()->resumeMonitoring();
    emit stateChanged(); emit deviceChanged();
    QString detail = error;
    if (detail.isEmpty()) detail = m_inspection ? QStringLiteral("设备识别完成") : QStringLiteral("已刷入修补镜像并安装管理器；请打开管理器检查 Root 状态");
    else if (m_flashed && !detail.contains(QStringLiteral("已刷入"))) detail = QStringLiteral("镜像已刷入。") + detail;
    update(error.isEmpty() && !m_inspection ? 100 : 0, detail);
    emit finished(error.isEmpty(), detail);
}
