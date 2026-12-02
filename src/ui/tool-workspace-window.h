#ifndef TOOL_WORKSPACE_WINDOW_H
#define TOOL_WORKSPACE_WINDOW_H

#include <QIcon>
#include <QPointer>
#include <QVector>
#include <QWidget>
#include <functional>

class QTabBar;
class QStackedWidget;
class ScaledWindowContent;

// Keeps the original tool pages alive while their tabs are switched or closed.
class ToolWorkspaceWindow : public QWidget
{
    Q_OBJECT
public:
    explicit ToolWorkspaceWindow(QWidget *launcher = nullptr);
    QWidget *pageContainer() const;
    void openTool(QWidget *page, const QString &title, const QIcon &icon,
                  std::function<bool()> closeBlocked = {});
    bool closeTool(QWidget *page);
    int indexOf(QWidget *page) const;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct ToolPage {
        QPointer<QWidget> widget;
        std::function<bool()> closeBlocked;
    };
    bool isCloseBlocked(const ToolPage &page) const;
    void selectTool(int index);
    void centerOnLauncher();

    QPointer<QWidget> m_launcher;
    ScaledWindowContent *m_contentView;
    QTabBar *m_tabs;
    QStackedWidget *m_pages;
    QVector<ToolPage> m_tools;
    QVector<QWidget *> m_openPages;
};

#endif // TOOL_WORKSPACE_WINDOW_H
