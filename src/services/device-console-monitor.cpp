#include "device-console-monitor.h"
#include "devicemanager.h"
#include "device-probe.h"
#include <QtConcurrentRun>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif


namespace {
#ifdef Q_OS_WIN
// 只把“不是本应用直接启动”的 fastboot 视为外部命令：应用内刷写/目标复核进程
// 的父进程就是本进程；CMD 里的命令父进程是 cmd.exe，仍会被识别。
bool externalFastbootProcessRunning(qint64 excludeA, qint64 excludeB)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    const DWORD self = GetCurrentProcessId();
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            const DWORD pid = entry.th32ProcessID;
            if (pid == DWORD(excludeA) || pid == DWORD(excludeB)) continue;
            if (entry.th32ParentProcessID == self) continue;
            if (QString::fromWCharArray(entry.szExeFile).compare(
                    QStringLiteral("fastboot.exe"), Qt::CaseInsensitive) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}
#endif

}
DeviceConsoleMonitor::DeviceConsoleMonitor(DeviceManager *manager)
    : QObject(manager), manager(manager)
{
    watchTimer = new QTimer(this); watchTimer->setInterval(250);
    connect(watchTimer, &QTimer::timeout, this, &DeviceConsoleMonitor::onConsoleToolWatch);
}

DeviceConsoleMonitor::~DeviceConsoleMonitor()
{
    watchTimer->stop();
    QObject::disconnect(destroyedConnection);
}

void DeviceConsoleMonitor::setSession(bool active)
{
    state = active ? (externalPaused() ? State::SessionWithExternalCommand : State::Session)
                   : (externalPaused() ? State::ExternalCommand : State::Idle);
}

void DeviceConsoleMonitor::setExternal(bool active)
{
    state = active ? (sessionActive() ? State::SessionWithExternalCommand : State::ExternalCommand)
                   : (sessionActive() ? State::Session : State::Idle);
}

void DeviceConsoleMonitor::stopWatching()
{
    watchTimer->stop();
    setExternal(false);
}

bool DeviceConsoleMonitor::beginConsoleSession(QObject *owner)
{
    if (sessionActive()) return false;
    setSession(true);
    this->owner = owner;
    if (owner) {
        destroyedConnection = connect(owner, &QObject::destroyed, this, [this]() {
            endConsoleSession(nullptr);
        });
    }
    if (!watchTimer->isActive()) watchTimer->start();
    return true;
}

void DeviceConsoleMonitor::endConsoleSession(QObject *owner)
{
    if (!sessionActive()) return;
    if (owner && this->owner != owner) return;
    setSession(false);
    this->owner = nullptr;
    QObject::disconnect(destroyedConnection);
    destroyedConnection = QMetaObject::Connection();
    // 外部 fastboot 仍在运行时让 watcher 继续到命令结束，避免半途恢复轮询。
    if (!externalPaused()) watchTimer->stop();
}

void DeviceConsoleMonitor::onConsoleToolWatch()
{
    if (externalFastbootRunning()) {
        setExternal(true);
        if (!manager->paused()) manager->pauseMonitoring();
        return;
    }
    if (!externalPaused()) return;
    setExternal(false);
    manager->resumeMonitoring();
    if (!sessionActive()) watchTimer->stop();
}

bool DeviceConsoleMonitor::externalFastbootRunning() const
{
    const auto scan = makeExternalFastbootScan();
    return scan();
}

QFuture<bool> DeviceConsoleMonitor::scanExternalFastboot() const
{
    return QtConcurrent::run(makeExternalFastbootScan());
}

std::function<bool()> DeviceConsoleMonitor::makeExternalFastbootScan() const
{
#ifdef Q_OS_WIN
#ifdef ORANGE_DEVICE_POLL_MEASUREMENT
    ++processSnapshots;
#endif
    const auto *adb = manager->m_probe->adbProcess;
    const auto *fastboot = manager->m_probe->fastbootProcess;
    const qint64 adbPid = adb ? adb->processId() : 0;
    const qint64 fastbootPid = fastboot ? fastboot->processId() : 0;
    return [adbPid, fastbootPid] { return externalFastbootProcessRunning(adbPid, fastbootPid); };
#else
    return [] { return false; };
#endif
}
