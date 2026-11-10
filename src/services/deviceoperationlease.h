#ifndef DEVICEOPERATIONLEASE_H
#define DEVICEOPERATIONLEASE_H
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
// One application-wide command chain owns the device channel, including waits.
class DeviceOperationLease : public QObject {
  Q_OBJECT
public:
  enum class OperationKind { Generic, Fastboot };
  Q_ENUM(OperationKind)
  // Opt-in only for persistent submenus whose Close hides instead of deleting.
  // Flash windows and the main menu retain their close/exit protection.
  static constexpr const char *RetainedWindowProperty = "orangeRetainedSubmenu";
  // Operations owned by Openlist may be abandoned when the user exits the app.
  static constexpr const char *ApplicationExitExemptProperty = "orangeApplicationExitExempt";
  static DeviceOperationLease *instance();
  static bool acquire(QObject *owner, QString *error = nullptr,
                      OperationKind kind = OperationKind::Generic);
  static void release(QObject *owner);
  static bool busyFor(QObject *owner = nullptr);
  static QObject *owner();
  static OperationKind activeKind();
  static bool blocksApplicationExit();
  // One-way gate, entered only after protected operations have allowed exit.
  static void beginApplicationShutdown();
  static bool applicationShuttingDown();
  static void setIdleCheck(std::function<bool()> check);
  using ReadyCallback = std::function<void(bool)>;
  static void setReadyCheck(std::function<void(QObject *, ReadyCallback)> check);
  static void whenReady(QObject *context, ReadyCallback completed);
  // Check immediately before launch; external terminals can start between commands.
  static void setCommandCheck(std::function<QString(OperationKind)> check);
  static QString commandError(OperationKind kind = OperationKind::Fastboot);
signals:
  void changed(bool held);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QPointer<QObject> m_owner;
  OperationKind m_kind = OperationKind::Generic;
  QMetaObject::Connection m_ownerDestroyed;
  bool m_applicationShuttingDown = false;
  std::function<bool()> m_idle;
  std::function<void(QObject *, ReadyCallback)> m_ready;
  std::function<QString(OperationKind)> m_commandCheck;
};
#endif
