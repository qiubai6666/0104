#include "openlistinstaller.h"
#include "openlistservice.h"
#include "processmanager.h"
#include "deviceoperationlease.h"
#include "resourceextractor.h"
#include "shellcommand.h"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>

namespace {
QList<QPointer<OpenListInstaller>> &installers() {
    static QList<QPointer<OpenListInstaller>> instances;
    instances.erase(std::remove_if(instances.begin(), instances.end(),
                                  [](const auto &instance) { return instance.isNull(); }), instances.end());
    return instances;
}
}

OpenListProcessRunner::OpenListProcessRunner(QObject *parent)
    : OugaCommandRunner(parent), m_process(ProcessManager::createProcess(this)) {
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    m_deadline.setSingleShot(true); m_watchdog.setSingleShot(true); m_watchdog.setInterval(120000);
    connect(&m_deadline,&QTimer::timeout,this,[this] {
        m_output += QStringLiteral("\nERROR: 只读检测超时\n"); m_process->kill();
    });
    connect(&m_watchdog,&QTimer::timeout,this,[this] { emit stalled(); });
    ProcessManager::connectBusiness(m_process,&QProcess::readyReadStandardOutput,this,&OpenListProcessRunner::readOutput);
    ProcessManager::connectBusiness(m_process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,
            [this](int code,QProcess::ExitStatus status) { finish(code,status == QProcess::NormalExit); });
    ProcessManager::connectBusiness(m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(-1,false);
    });
}
void OpenListProcessRunner::run(const QString &program,const QStringList &args,int timeout) {
    if (m_running) return;
    m_running = true; m_truncated = false; m_output.clear(); m_decoder.resetState();
    m_process->setWorkingDirectory(QFileInfo(program).absolutePath());
    if (timeout > 0) m_deadline.start(timeout);
    m_watchdog.start(); m_process->start(program,args);
}
void OpenListProcessRunner::readOutput() {
    // adb and Android shell output UTF-8; retain decoder state across byte boundaries.
    const QString text = m_decoder(m_process->readAllStandardOutput());
    if (m_output.size() + text.size() <= 2 * 1024 * 1024) {
        m_output += text;
        if (!text.isEmpty()) emit output(text);
    } else m_truncated = true;
    m_watchdog.start();
}
void OpenListProcessRunner::finish(int code,bool normal) {
    if (!m_running) return;
    readOutput();
    m_running = false; m_deadline.stop(); m_watchdog.stop();
    if (m_truncated) { normal = false; m_output += QStringLiteral("\nERROR: 输出过长，结果无法确认\n"); }
    emit completed(code,normal,m_output);
}
OpenListInstaller::OpenListInstaller(QObject *parent,OugaCommandRunner *runner,const QString &adbPath,const QString &sevenZip)
    : QObject(parent), m_runner(runner ? runner : new OpenListProcessRunner(this)),
      m_adb(adbPath.isEmpty() ? ResourceExtractor::getAdbPath() : adbPath),
      m_sevenZip(sevenZip.isEmpty() ? QDir(ResourceExtractor::getResourcePath()).filePath("bin/7zip/7z.exe") : sevenZip) {
    setProperty(DeviceOperationLease::ApplicationExitExemptProperty, true);
    m_deviceWait.setInterval(100);
    connect(&m_deviceWait, &QTimer::timeout, this, &OpenListInstaller::startDeviceDiscovery);
    connect(m_runner,&OugaCommandRunner::completed,this,&OpenListInstaller::onCompleted);
    connect(m_runner,&OugaCommandRunner::output,this,[this](const QString &text) { streamLog(text); });
    connect(m_runner,&OugaCommandRunner::stalled,this,[this] {
        emit log(m_transferOnly ? QStringLiteral("传输暂时没有新输出，请检查手机连接；不会强制停止传输。") : QStringLiteral("安装器暂时没有新输出，请检查手机授权；不会强制停止安装。"));
    });
    m_applicationShuttingDown = DeviceOperationLease::applicationShuttingDown();
    installers().append(this);
}
bool OpenListInstaller::shuttingDown() const {
    return m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown();
}
void OpenListInstaller::prepareForApplicationShutdown() {
    const auto instances = installers();
    for (const auto &installer : instances) {
        if (!installer) continue;
        installer->m_applicationShuttingDown = true;
        installer->m_deviceWait.stop();
        installer->m_stage = Idle;
        // Do not use finish/end: they can emit completion or start recovery
        // commands. Keep the lease until the actual process has stopped.
        QObject::disconnect(installer->m_runner, nullptr, installer, nullptr);
    }
}
void OpenListInstaller::finishApplicationShutdown() {
    const auto instances = installers();
    for (const auto &installer : instances)
        if (installer && installer->m_applicationShuttingDown)
            DeviceOperationLease::release(installer);
}
void OpenListInstaller::streamLog(const QString &text,bool flush) {
    // Buffer complete lines: process chunks can split UTF-8 text, paths and internal markers.
    if (m_stage != ApkInstall && m_stage != ModuleInstall && m_stage != ApkRootInstall && m_stage != ScriptRun) return;
    if (!text.isEmpty()) m_receivedOutput = true;
    m_logPending += text;
    QStringList lines;
    int newline;
    while ((newline = m_logPending.indexOf('\n')) >= 0) {
        lines.append(m_logPending.left(newline)); m_logPending.remove(0,newline+1);
    }
    if (flush && !m_logPending.isEmpty()) { lines.append(m_logPending); m_logPending.clear(); }
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || line == "Success" || line == "OL_INSTALL_SUCCESS" || line == m_scriptSuccessMarker) continue;
        static const QRegularExpression failureKeywords(
            "\\b(failure|failed|error|abort|aborted|denied|not found)\\b|失败|错误|拒绝",
            QRegularExpression::CaseInsensitiveOption);
        const bool extraction = line.startsWith("Archive:") || line.startsWith("inflating:") || line.startsWith("creating:");
        // 提取行默认视为噪音不展示；只有包含失败关键词的提取行才保留给用户。
        if (extraction && !failureKeywords.match(line).hasMatch()) continue;
        line.replace(m_file,QStringLiteral("[本次安装包]"));
        if (!m_remote.isEmpty()) line.replace(m_remote,QStringLiteral("[手机临时文件]"));
        emit log(OpenList::redact(line));
    }
    // Bound a misbehaving installer's line without exposing a partial path or marker.
    if (m_logPending.size() > 65536) m_logPending.clear();
}
QStringList OpenListInstaller::authorizedDevices(const QString &output) {
    QStringList result;
    const QRegularExpression re("^([^\\s]+)\\s+device(?:\\s|$)");
    for (const QString &line : output.split('\n')) {
        const auto match = re.match(line.trimmed());
        if (match.hasMatch() && !result.contains(match.captured(1))) result.append(match.captured(1));
    }
    return result;
}
bool OpenListInstaller::success(int code,bool normal,const QString &output,bool apk) {
    if (!normal || code != 0) return false;
    if (apk) {
        // APK 安装以 pm 输出为准：必须有 Success 行，且没有 Failure 行；
        // 退出码 0 不足以确认安装结果。
        static const QRegularExpression okLine("(?:^|[\\r\\n])\\s*Success\\s*(?:$|[\\r\\n])");
        return okLine.match(output).hasMatch() && !output.contains(QLatin1String("Failure ["));
    }
    // 其余阶段（push/rm/探测/模块安装/脚本执行）以退出码为准：模块与脚本的
    // 安装命令经常输出 "xxx not found, skip" 之类的正常检查信息，旧逻辑会用
    // 关键词否决一个成功的退出码，导致已装好的模块被误报失败并触发降级推送。
    // ModuleInstall 另有 OL_INSTALL_SUCCESS 标记行校验、ScriptRun 另有
    // m_scriptSuccessMarker 标记行校验，结果无法确认时仍会被拒绝。
    return true;
}
bool OpenListInstaller::validModuleListing(const QString &output) {
    int rootProps = 0;
    for (const QString &line : output.split('\n')) {
        const QString s = line.trimmed();
        if (s == "Path = module.prop") ++rootProps;
        if (s == "Encrypted = +") return false;
        if (s.startsWith("Path = ")) {
            QString path = s.mid(7); path.replace('\\','/');
            if (path.split('/').contains("..") || path.split('/').contains(".") || path.startsWith('/') || path.contains(':')) return false;
        }
    }
    return rootProps == 1;
}
bool OpenListInstaller::validModuleProperties(const QString &output) {
    if (output.size() > 65536) return false;
    QMap<QString,QString> properties;
    for (const auto &line : output.split('\n')) {
        const QString s = line.trimmed(); if (s.startsWith('#')) continue;
        const int eq = s.indexOf('='); if (eq > 0) properties.insert(s.left(eq).trimmed(),s.mid(eq+1).trimmed());
    }
    return QRegularExpression("^[A-Za-z][A-Za-z0-9._-]*$").match(properties.value("id")).hasMatch() && !properties.value("name").isEmpty();
}
bool OpenListInstaller::inspectDevices() {
    if (shuttingDown() || busy()) return false;
    if (DeviceOperationLease::owner() && DeviceOperationLease::owner() != this) {
        emit completed(false,QStringLiteral("其他设备操作尚未结束，请等待后重试。")); return false;
    }
    m_stage = WaitingDevice; m_deviceWaitAttempts = 0;
    startDeviceDiscovery(); return true;
}
void OpenListInstaller::startDeviceDiscovery() {
    if (shuttingDown() || m_stage != WaitingDevice) { m_deviceWait.stop(); return; }
    if (DeviceOperationLease::acquire(this)) {
        m_deviceWait.stop(); command(Discover,m_adb,{"devices"},5000); return;
    }
    if (DeviceOperationLease::owner() || ++m_deviceWaitAttempts >= 50) {
        m_deviceWait.stop(); m_stage = Idle;
        emit completed(false,QStringLiteral("设备通道仍被其他操作占用，请等待后重试。")); return;
    }
    if (!m_deviceWait.isActive()) {
        emit log(QStringLiteral("正在等待设备通道空闲…")); m_deviceWait.start();
    }
}
bool OpenListInstaller::install(const QString &file,const QString &serial) {
    if (shuttingDown() || busy()) return false;
    if (serial.isEmpty() || serial.contains(QRegularExpression("\\s")) || !DeviceOperationLease::acquire(this)) {
        emit completed(false,QStringLiteral("目标设备无效或设备操作被占用，文件已保留：%1").arg(file)); return false;
    }
    m_transferOnly = false;
    m_transferDirectory = false; m_transferPath.clear();
    m_apkRootMode = ShellRoot;
    m_file = file; m_serial = serial; m_module = false; m_script = false; m_scriptSuccessMarker.clear(); m_remoteTouched = false; m_canTransferFailure = false; m_fallbackRemote.clear(); m_managers.clear();
    const QFileInfo info(file);
    if (!info.isFile() || info.isSymLink() || !OpenList::safeDirectory(info.absolutePath(),false)) {
        end(false,QStringLiteral("安装包不可用或路径不安全。")); return false;
    }
    const QString extension = info.suffix().toLower();
    m_module = extension == "zip"; m_script = extension == "sh";
    if (!m_module && !m_script && extension != "apk") {
        end(false,QStringLiteral("此格式不支持安装或执行，请使用“传输到手机”。")); return false;
    }
    if (m_module) {
        QFile archive(file);
        if (!archive.open(QIODevice::ReadOnly) || archive.read(4) != QByteArray("PK\x03\x04",4)) {
            end(false,QStringLiteral("不是有效的 ZIP 模块文件。")); return false;
        }
    }
    const QString taskId = QUuid::createUuid().toString(QUuid::Id128);
    m_remote = "/data/local/tmp/orange-openlist-" + taskId + '.' + extension;
    if (m_script) m_scriptSuccessMarker = "OL_SCRIPT_SUCCESS_" + taskId;
    command(Verify,m_adb,{"devices"},5000); return true;
}
bool OpenListInstaller::transfer(const QString &file,const QString &serial,const QString &relativePath) {
    return beginTransfer(file, serial, relativePath, false);
}
bool OpenListInstaller::transferDirectory(const QString &relativePath,const QString &serial) {
    return beginTransfer({}, serial, relativePath, true);
}
bool OpenListInstaller::beginTransfer(const QString &file,const QString &serial,const QString &relativePath,bool directory) {
    if (shuttingDown() || busy()) return false;
    if (serial.isEmpty() || serial.contains(QRegularExpression("\\s")) || !DeviceOperationLease::acquire(this)) {
        emit completed(false,QStringLiteral("目标设备无效或设备操作被占用，文件已保留：%1").arg(file)); return false;
    }
    m_transferOnly = true; m_script = false; m_scriptSuccessMarker.clear(); m_file = file; m_serial = serial;
    m_transferDirectory = directory; m_transferPath = relativePath;
    m_remoteTouched = false; m_canTransferFailure = false; m_fallbackRemote.clear(); m_result.clear();
    if ((directory || !relativePath.isEmpty()) && !OpenList::safeRelativePath(relativePath)) {
        finish(false,QStringLiteral("目标相对路径不安全，无法传输。")); return false;
    }
    const QFileInfo info(file);
    if (!directory && (!info.isFile() || info.isSymLink() || !OpenList::safeDirectory(info.absolutePath(),false))) {
        finish(false,QStringLiteral("文件不可用或路径不安全，无法传输。")); return false;
    }
    emit log(QStringLiteral("正在传输到手机内部存储：%1").arg(relativePath.isEmpty() ? info.fileName() : relativePath));
    command(TransferVerify,m_adb,{"devices"},5000); return true;
}
void OpenListInstaller::command(Stage stage,const QString &program,const QStringList &args,int timeout) {
    if (shuttingDown()) return;
    m_logPending.clear(); m_receivedOutput = false;
    m_stage = stage;
    DeviceOperationLease::whenReady(this, [this, stage, program, args, timeout](bool ready) {
        if (shuttingDown() || m_stage != stage) return;
        if (!ready) { finish(false, QStringLiteral("后台设备查询未能安全结束")); return; }
        m_runner->run(program, args, timeout);
    });
}
void OpenListInstaller::adb(Stage stage,const QStringList &args,int timeout) {
    command(stage,m_adb,QStringList{"-s",m_serial} + args,timeout);
}
void OpenListInstaller::onCompleted(int code,bool normal,const QString &out) {
    if (shuttingDown()) return;
    streamLog(m_receivedOutput ? QString() : out,true);
    if (m_stage == Idle || m_stage == RootChoice) return;
    if (m_stage == Discover) {
        const auto serials = authorizedDevices(out);
        m_stage = Idle; DeviceOperationLease::release(this);
        if (!normal || code != 0) emit completed(false,QStringLiteral("设备检测失败或超时。"));
        else if (serials.isEmpty()) emit completed(false,QStringLiteral("没有已授权的 ADB 设备，请检查连接和手机授权。"));
        else emit devicesReady(serials);
        return;
    }
    if (handleTransfer(code,normal,out) || handleScript(code,normal,out) || handleApkRoot(code,normal,out)) return;
    if (m_stage == RemoteCleanup) {
        if (!success(code,normal,out,false)) emit log(QStringLiteral("手机临时文件清理失败，请检查连接；不会改变已确认的安装结果。"));
        end(m_installSuccess,m_result); return;
    }
    if (!success(code,normal,out,m_stage == ApkInstall)) {
        QString reason;
        if (m_stage == RootAccess || m_stage == Managers) reason = QStringLiteral("Root 授权被拒绝或管理器检测失败。");
        else if (m_stage == ZipList || m_stage == ZipTest || m_stage == ZipProperties) reason = QStringLiteral("模块 ZIP 无效、损坏或无法检查。");
        else if (m_stage == Verify) reason = QStringLiteral("安装前设备重新检测失败。");
        else reason = QStringLiteral("安装器执行失败或结果无法确认。");
        if (m_remoteTouched) cleanRemote(false,reason); else end(false,reason);
        return;
    }
    if (m_stage == ModuleInstall && !out.split(QRegularExpression("[\\r\\n]+"),Qt::SkipEmptyParts).contains("OL_INSTALL_SUCCESS")) {
        cleanRemote(false,QStringLiteral("模块安装结果无法确认。")); return;
    }
    switch (m_stage) {
    case Verify:
        if (!authorizedDevices(out).contains(m_serial)) { end(false,QStringLiteral("原目标手机已断开或未授权，不会切换设备。")); break; }
        if (!m_module) probeApkRoot();
        else command(ZipList,m_sevenZip,{"l","-sccUTF-8","-slt","-ba","-pOrangeOpenListNoPassword","--",m_file},60000);
        break;
    case ZipList:
        if (!validModuleListing(out)) { end(false,QStringLiteral("不是有效 Root 模块：需要唯一的根目录 module.prop，且不能加密。")); break; }
        command(ZipTest,m_sevenZip,{"t","-sccUTF-8","-bd","-pOrangeOpenListNoPassword","--",m_file},60000); break;
    case ZipTest:
        command(ZipProperties,m_sevenZip,{"e","-sccUTF-8","-so","-pOrangeOpenListNoPassword","--",m_file,"module.prop"},60000); break;
    case ZipProperties:
        if (!validModuleProperties(out)) { end(false,QStringLiteral("模块描述缺少有效 id 或 name，拒绝安装。")); break; }
        m_canTransferFailure = true;
        adb(RootAccess,{"shell",ShellCommand::asRoot("id -u")},30000); break;
    case RootAccess:
        if (!out.split(QRegularExpression("[\\r\\n]+"),Qt::SkipEmptyParts).contains("0")) { end(false,QStringLiteral("未获得 Root 授权，禁止模块安装。")); break; }
        adb(Managers,{"shell",ShellCommand::asRoot(
            "m=$(command -v magisk 2>/dev/null); if [ -n \"$m\" ] && [ -x \"$m\" ]; then printf 'OL_MAGISK=%s\\n' \"$m\"; "
            "elif [ -x /data/adb/magisk/magisk ]; then echo OL_MAGISK=/data/adb/magisk/magisk; fi; "
            "[ ! -x /data/adb/ap/bin/apd ] || echo OL_APATCH=/data/adb/ap/bin/apd; "
            "[ ! -x /data/adb/ksu/bin/ksud ] || echo OL_KERNELSU=/data/adb/ksu/bin/ksud; true")},30000); break;
    case Managers: {
        const QRegularExpression re("^OL_(MAGISK|APATCH|KERNELSU)=(/[^\\r\\n]+)$");
        for (const auto &line : out.split('\n')) {
            const auto match = re.match(line.trimmed()); if (!match.hasMatch()) continue;
            const QString key = match.captured(1), path = match.captured(2);
            if (path.contains(QRegularExpression("[\\x00-\\x1f]"))) continue;
            const QString name = key == "MAGISK" ? "Magisk / Alpha" : key == "APATCH" ? "APatch" : "KernelSU";
            m_managers.insert(name,ShellCommand::quote(path) + (key == "MAGISK" ? " --install-module" : " module install"));
        }
        if (m_managers.isEmpty()) { end(false,QStringLiteral("未检测到可用的 Magisk、APatch 或 KernelSU 安装命令。")); break; }
        m_stage = RootChoice;
        if (m_managers.size() == 1) chooseRoot(m_managers.firstKey());
        else emit rootChoiceRequired(m_managers.keys());
        break;
    }
    case Push:
        emit log(QStringLiteral("正在安装模块，请留意手机 Root 授权。"));
        adb(ModuleInstall,{"shell",ShellCommand::asRoot(m_managers.value(m_selectedManager) + ' ' + ShellCommand::quote(m_remote) + QStringLiteral("; rc=$?; if [ \"$rc\" -eq 0 ]; then printf '\\nOL_INSTALL_SUCCESS\\n'; fi; exit \"$rc\""))}); break;
    case ModuleInstall: cleanRemote(true,QStringLiteral("模块安装成功。")); break;
    case ApkInstall: end(true,QStringLiteral("APK 安装成功。")); break;
    default: break;
    }
}
QString OpenListInstaller::apkRootCommand(const QString &command) const {
    if (m_apkRootMode == ShellRoot) return command;
    return ShellCommand::asRoot(command,m_apkRootMode == SuC ? "-c" : "-s");
}
void OpenListInstaller::probeApkRoot() {
    adb(ApkRootProbe,{"shell",apkRootCommand("id -u")},10000);
}
bool OpenListInstaller::handleApkRoot(int code,bool normal,const QString &out) {
    if (m_stage == ApkRootProbe) {
        if (success(code,normal,out,false) && out.split(QRegularExpression("[\\r\\n]+"),Qt::SkipEmptyParts).contains("0")) {
            m_canTransferFailure = !m_script;
            m_remoteTouched = true;
            adb(m_script ? ScriptPush : ApkRootPush,{"push",m_file,m_remote});
        } else if (m_apkRootMode != SuS) {
            m_apkRootMode = m_apkRootMode == ShellRoot ? SuC : SuS;
            probeApkRoot();
        } else if (m_script) {
            end(false,QStringLiteral("未获得 Root 授权，禁止执行 SH 脚本。"));
        } else {
            m_canTransferFailure = true;
            emit log(QStringLiteral("未获得 Shell Root 权限。"));
            adb(ApkInstall,{"install","-r",m_file});
        }
        return true;
    }
    if (m_stage == ApkRootPush) {
        if (!success(code,normal,out,false)) {
            cleanRemote(false,QStringLiteral("Root APK 安装前推送失败。"));
        } else {
            emit log(QStringLiteral("正在通过 Root 安装 APK，请留意手机授权。"));
            adb(ApkRootInstall,{"shell",apkRootCommand("pm install -r " + ShellCommand::quote(m_remote))});
        }
        return true;
    }
    if (m_stage == ApkRootInstall) {
        if (success(code,normal,out,true)) {
            cleanRemote(true,QStringLiteral("APK 安装成功（Root）。"));
        } else if (m_apkRootMode == SuC && normal &&
                   QRegularExpression("\\b(failure|failed|error|denied)\\b",QRegularExpression::CaseInsensitiveOption).match(out).hasMatch()) {
            // Match the local APK button's compatibility retry, but never retry an unknown result.
            m_apkRootMode = SuS;
            emit log(QStringLiteral("su -c 安装失败，尝试“APK安装”按钮的 su -s 兼容方式。"));
            adb(ApkRootInstall,{"shell",apkRootCommand("pm install -r " + ShellCommand::quote(m_remote))});
        } else {
            cleanRemote(false,QStringLiteral("Root APK 安装失败或结果无法确认。"));
        }
        return true;
    }
    return false;
}
bool OpenListInstaller::handleScript(int code,bool normal,const QString &out) {
    if (m_stage == ScriptPush) {
        if (!success(code,normal,out,false)) {
            cleanRemote(false,QStringLiteral("脚本上传失败，未执行。"));
        } else {
            emit log(QStringLiteral("正在以 Root 执行 SH 脚本。"));
            // Check authorization again inside the same root shell. Never retry script execution:
            // a failed/unknown result may already have changed the device.
            const QString script = "if [ \"$(id -u)\" != 0 ]; then echo 'ERROR: Root authorization lost'; exit 1; fi; "
                "/system/bin/sh " + ShellCommand::quote(m_remote) +
                "; rc=$?; if [ \"$rc\" -eq 0 ]; then printf '\\n" + m_scriptSuccessMarker +
                "\\n'; fi; exit \"$rc\"";
            adb(ScriptRun,{"shell",apkRootCommand(script)});
        }
        return true;
    }
    if (m_stage == ScriptRun) {
        const bool confirmed = success(code,normal,out,false) &&
            out.split(QRegularExpression("[\\r\\n]+"),Qt::SkipEmptyParts).contains(m_scriptSuccessMarker);
        cleanRemote(confirmed,confirmed ? QStringLiteral("SH 脚本执行完成。") :
            QStringLiteral("SH 脚本执行失败或结果无法确认；不会自动重试。"));
        return true;
    }
    return false;
}
bool OpenListInstaller::handleTransfer(int code,bool normal,const QString &out) {
    // A successful fallback transfer is not installation success; neither transfer mode retries itself.
    if (m_stage == TransferVerify) {
        if (!success(code,normal,out,false) || !authorizedDevices(out).contains(m_serial)) {
            finish(false,m_result + QStringLiteral(" 原目标手机已断开、未授权或检测失败，无法推送安装包；不会切换设备。"));
            return true;
        }
        const QFileInfo info(m_file);
        QString name = info.fileName();
        name.replace(QRegularExpression("[\\x00-\\x1f\\x7f]"),QStringLiteral("_"));
        // 传输使用下载后的原始文件名，不追加 UUID 或额外后缀。
        m_fallbackRemote = QStringLiteral("/sdcard/") + (m_transferPath.isEmpty() ? name : m_transferPath);
        if (m_transferDirectory || m_transferPath.contains('/')) {
            const QString directory = m_transferDirectory ? m_fallbackRemote : m_fallbackRemote.left(m_fallbackRemote.lastIndexOf('/'));
            adb(TransferMkdir,{"shell","mkdir -p " + ShellCommand::quote(directory)},10000);
        } else {
            adb(TransferPush,{"push",m_file,m_fallbackRemote});
        }
        return true;
    }
    if (m_stage == TransferMkdir) {
        if (!success(code,normal,out,false)) {
            finish(false,QStringLiteral("手机目标目录创建失败：%1").arg(m_fallbackRemote));
        } else if (m_transferDirectory) {
            finish(true,QStringLiteral("文件夹传输完成：%1").arg(m_fallbackRemote));
        } else {
            adb(TransferPush,{"push",m_file,m_fallbackRemote});
        }
        return true;
    }
    if (m_stage == TransferPush) {
        if (success(code,normal,out,false)) {
            finish(m_transferOnly,m_transferOnly ? QStringLiteral("传输完成：%1").arg(m_fallbackRemote) : m_result);
        } else {
            m_result += QStringLiteral(" 文件传输失败，请检查手机连接和存储空间。");
            adb(TransferCleanup,{"shell","rm -f " + ShellCommand::quote(m_fallbackRemote)});
        }
        return true;
    }
    if (m_stage == TransferCleanup) {
        if (!success(code,normal,out,false))
            m_result += QStringLiteral(" 手机端不完整文件清理失败：%1").arg(m_fallbackRemote);
        finish(false,m_result);
        return true;
    }
    return false;
}
void OpenListInstaller::chooseRoot(const QString &manager) {
    if (shuttingDown() || m_stage != RootChoice) return;
    if (!m_managers.contains(manager)) { end(false,QStringLiteral("未选择 Root 管理器，文件已保留。")); return; }
    m_selectedManager = manager; m_remoteTouched = true;
    adb(Push,{"push",m_file,m_remote});
}
void OpenListInstaller::cleanRemote(bool ok,const QString &message) {
    m_installSuccess = ok; m_result = message;
    const QString cleanup = "rm -f " + ShellCommand::quote(m_remote);
    adb(RemoteCleanup,{"shell",m_module ? ShellCommand::asRoot(cleanup) : apkRootCommand(cleanup)},10000);
}
void OpenListInstaller::end(bool ok,const QString &message) {
    if (!ok && m_canTransferFailure) {
        m_canTransferFailure = false;
        const QFileInfo info(m_file);
        if (!info.isFile() || info.isSymLink() || !OpenList::safeDirectory(info.absolutePath(),false)) {
            finish(false,message + QStringLiteral(" 安装包不可用或路径不安全，无法推送。"));
            return;
        }
        m_result = message;
        command(TransferVerify,m_adb,{"devices"},5000);
        return;
    }
    finish(ok,message);
}
void OpenListInstaller::finish(bool ok,const QString &message) {
    QString result = message;
    // 电脑端下载文件永不自动删除；明确提示保留位置，供下次直接复用。
    if (!m_file.isEmpty()) {
        if (ok) result += (m_transferOnly ? QStringLiteral(" 下载文件保留在：%1")
                                           : m_script ? QStringLiteral(" 脚本已保留：%1")
                                                      : QStringLiteral(" 安装包已保留：%1")).arg(m_file);
        else result += (m_transferOnly ? QStringLiteral(" 下载文件保留在：%1")
                                        : m_script ? QStringLiteral(" 脚本保留在：%1")
                                                   : QStringLiteral(" 安装包保留在：%1")).arg(m_file);
    }
    m_stage = Idle; DeviceOperationLease::release(this); m_file.clear(); m_remoteTouched = false; m_canTransferFailure = false; m_fallbackRemote.clear(); m_transferOnly = false; m_transferDirectory = false; m_transferPath.clear(); m_script = false; m_scriptSuccessMarker.clear();
    emit completed(ok,result);
}
