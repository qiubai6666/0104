#include "app-logging.h"
#include "application-shutdown.h"
#include "config-io-service.h"
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "mtmanagerservice.h"
#include "openlistinstaller.h"
#include "openlistservice.h"
#include "processmanager.h"
#include "resourceextractor.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QThread>
#include <QWidget>
#include <algorithm>
#include <memory>

namespace {
bool ordinaryDirectory(const QString &path)
{
    const QFileInfo root(path);
    if (path.isEmpty() || !root.isAbsolute() || QDir(path).isRoot()) return false;
    QString current = QDir::cleanPath(path);
    for (;;) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction() || (info.exists() && !info.isDir())) return false;
        const QString parent = info.dir().absolutePath();
        if (parent == current) return true;
        current = parent;
    }
}

bool removeDirectory(const QString &path, ApplicationShutdown::CleanupResult &result)
{
    // Inspect each entry ourselves: directory junctions must never lead cleanup
    // into another tool's files. Keep links and report the incomplete cleanup.
    const QFileInfo info(path);
    if (info.isSymLink() || info.isJunction()) {
        result.skipped.append(path);
        return false;
    }
    if (!info.exists()) return true;
    if (!info.isDir()) {
        if (QFile::remove(path)) return true;
        result.failed.append(path);
        return false;
    }
    bool success = true;
    QDirIterator entries(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    while (entries.hasNext()) {
        if (!removeDirectory(entries.next(), result)) success = false;
    }
    if (!QDir().rmdir(path)) {
        result.failed.append(path);
        success = false;
    }
    return success;
}
}

ApplicationShutdown *ApplicationShutdown::instance()
{
    static QPointer<ApplicationShutdown> shutdown;
    if (!shutdown) shutdown = new ApplicationShutdown(qApp);
    return shutdown;
}

ApplicationShutdown::ApplicationShutdown(QObject *parent) : QObject(parent)
{
    qApp->installEventFilter(this);
}

void ApplicationShutdown::registerWindow(QObject *owner, std::function<bool()> blocks,
                                         std::function<void()> prepare)
{
    m_windows.erase(std::remove_if(m_windows.begin(), m_windows.end(),
        [](const Window &window) { return window.owner.isNull(); }), m_windows.end());
    m_windows.append({owner, std::move(blocks), std::move(prepare)});
}

bool ApplicationShutdown::requestExit()
{
    if (m_closing) return true;
    if (DeviceOperationLease::blocksApplicationExit()) return false;
    for (const auto &window : m_windows)
        if (window.owner && window.blocks && window.blocks()) return false;

    m_closing = true;
    DeviceOperationLease::beginApplicationShutdown();
    qApp->setQuitOnLastWindowClosed(false);
    for (QWidget *window : QApplication::topLevelWidgets()) window->setEnabled(false);
    // Releasing an exempt install lease must not resume device monitoring.
    auto *devices = DeviceManager::instance();
    devices->setManualPause(true);
    devices->stopMonitoring();
    OpenListInstaller::prepareForApplicationShutdown();
    for (const auto &window : m_windows)
        if (window.owner && window.prepare) window.prepare();

    QSet<MtManagerService *> downloads;
    for (QWidget *window : QApplication::topLevelWidgets())
        for (auto *service : window->findChildren<MtManagerService *>()) downloads.insert(service);
    for (auto *service : downloads) service->cancel();

    const auto pending = std::make_shared<int>(2);
    const auto drained = [this, pending] {
        if (--*pending != 0) return;
        ProcessManager::stopAllProcessesAsync(this, [this] {
            OpenListInstaller::finishApplicationShutdown();
            cleanDirectories();
        });
    };
    ConfigIoService::shutdown(this, drained);
    OpenListService::shutdown(this, drained);
    return true;
}

bool ApplicationShutdown::eventFilter(QObject *, QEvent *event)
{
    if (event->type() != QEvent::Quit || m_ready) return false;
    requestExit();
    event->ignore();
    return true;
}

void ApplicationShutdown::cleanDirectories()
{
    const QStringList paths{ResourceExtractor::getResourcePath(), OpenList::desktopTransferDirectory()};
    const auto result = std::make_shared<CleanupResult>();
    auto *worker = QThread::create([paths, result] {
        for (const QString &path : paths) {
            if (!ordinaryDirectory(path)) {
                result->skipped.append(path);
                continue;
            }
            if (removeDirectory(path, *result)) result->removed.append(path);
        }
    });
    worker->setParent(this);
    connect(worker, &QThread::finished, this, [this, worker, result] {
        worker->wait();
        worker->deleteLater();
        m_result = *result;
        for (const QString &path : m_result.failed)
            qCWarning(AppLogging::processes()) << "退出清理失败，文件已保留:" << path;
        for (const QString &path : m_result.skipped)
            qCWarning(AppLogging::processes()) << "退出清理跳过链接或非普通目录:" << path;
        m_ready = true;
        QCoreApplication::quit();
    });
    emit cleanupStarted();
    worker->start();
}
