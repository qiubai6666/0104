#include "deviceoperationlease.h"
#include <QCoreApplication>
#include <QEvent>
#include <QVariant>
DeviceOperationLease *DeviceOperationLease::instance() {
  static auto *lease = new DeviceOperationLease;
  if (qApp)
    qApp->installEventFilter(lease);
  return lease;
}
bool DeviceOperationLease::acquire(QObject *owner, QString *error, OperationKind kind) {
  auto l = instance();
  if (!owner)
    return false;
  if (l->m_applicationShuttingDown) {
    if (error) *error = QStringLiteral("程序正在退出，未启动新的设备操作");
    return false;
  }
  if (l->m_owner == owner)
    return true;
  if (l->m_owner || (l->m_idle && !l->m_idle())) {
    if (error)
      *error = "其他设备操作/工具尚未结束，请先等待其完成";
    return false;
  }
  l->m_owner = owner;
  l->m_kind = kind;
  QObject::disconnect(l->m_ownerDestroyed);
  l->m_ownerDestroyed =
      QObject::connect(owner, &QObject::destroyed, l, [l, owner] {
        if (!l->m_owner || l->m_owner == owner) {
          l->m_owner = nullptr;
          l->m_kind = OperationKind::Generic;
          emit l->changed(false);
        }
      });
  emit l->changed(true);
  return true;
}
void DeviceOperationLease::release(QObject *owner) {
  auto l = instance();
  if (l->m_owner != owner)
    return;
  QObject::disconnect(l->m_ownerDestroyed);
  l->m_ownerDestroyed = {};
  l->m_owner = nullptr;
  l->m_kind = OperationKind::Generic;
  emit l->changed(false);
}
bool DeviceOperationLease::busyFor(QObject *owner) {
  auto p = instance()->m_owner;
  return p && p != owner;
}
QObject *DeviceOperationLease::owner() { return instance()->m_owner; }
DeviceOperationLease::OperationKind DeviceOperationLease::activeKind() {
  auto l = instance();
  return l->m_owner ? l->m_kind : OperationKind::Generic;
}
bool DeviceOperationLease::blocksApplicationExit() {
  auto p = owner();
  return p && !p->property(ApplicationExitExemptProperty).toBool();
}
void DeviceOperationLease::beginApplicationShutdown() {
  instance()->m_applicationShuttingDown = true;
}
bool DeviceOperationLease::applicationShuttingDown() {
  return instance()->m_applicationShuttingDown;
}
void DeviceOperationLease::setIdleCheck(std::function<bool()> check) {
  instance()->m_idle = std::move(check);
}
void DeviceOperationLease::setReadyCheck(std::function<void(QObject *, ReadyCallback)> check) {
  instance()->m_ready = std::move(check);
}
void DeviceOperationLease::whenReady(QObject *context, ReadyCallback completed) {
  const auto check = instance()->m_ready;
  if (check) check(context, std::move(completed));
  else completed(true);
}
void DeviceOperationLease::setCommandCheck(std::function<QString(OperationKind)> check) {
  instance()->m_commandCheck = std::move(check);
}
QString DeviceOperationLease::commandError(OperationKind kind) {
  const auto check = instance()->m_commandCheck;
  return check ? check(kind) : QString();
}
bool DeviceOperationLease::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Close && blocksApplicationExit() &&
      !watched->property(RetainedWindowProperty).toBool()) {
    for (QObject *p = m_owner; p; p = p->parent())
      if (p == watched) {
        event->ignore();
        return true;
      }
  }
  if (event->type() == QEvent::Quit && blocksApplicationExit()) {
    event->ignore();
    return true;
  }
  return false;
}
