#ifndef APPLICATION_SHUTDOWN_H
#define APPLICATION_SHUTDOWN_H

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <functional>

// Menu exit and application Quit share one drain/cleanup sequence while the
// event loop is alive. The application, rather than a window, owns its lifetime.
class ApplicationShutdown final : public QObject
{
    Q_OBJECT
public:
    struct CleanupResult {
        QStringList removed;
        QStringList failed;
        QStringList skipped;
    };
    static ApplicationShutdown *instance();
    void registerWindow(QObject *owner, std::function<bool()> blocks,
                        std::function<void()> prepare);
    bool requestExit();
    bool inProgress() const { return m_closing; }
    const CleanupResult &cleanupResult() const { return m_result; }

signals:
    void cleanupStarted();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    explicit ApplicationShutdown(QObject *parent);
    void cleanDirectories();
    struct Window {
        QPointer<QObject> owner;
        std::function<bool()> blocks;
        std::function<void()> prepare;
    };
    QVector<Window> m_windows;
    bool m_closing = false;
    bool m_ready = false;
    CleanupResult m_result;
};

#endif
