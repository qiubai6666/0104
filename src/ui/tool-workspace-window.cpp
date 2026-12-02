#include "tool-workspace-window.h"
#include "deviceoperationlease.h"
#include "uihelper.h"
#include "scaled-window-content.h"
#include <QCloseEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QScreen>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

ToolWorkspaceWindow::ToolWorkspaceWindow(QWidget *launcher)
    : QWidget(nullptr), m_launcher(launcher), m_contentView(new ScaledWindowContent(this, 0.90)),
      m_tabs(new QTabBar(this)),
      m_pages(new QStackedWidget(this))
{
    // A single taskbar window, independent of the always-on-top launcher.
    setWindowFlags(Qt::Window);
    setObjectName(QStringLiteral("toolWorkspaceWindow"));
    setWindowTitle(QStringLiteral("秋白工作室"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_QuitOnClose, false);
    if (launcher) connect(launcher, &QObject::destroyed, this, &QObject::deleteLater);

    QWidget *content = m_contentView->content();
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *strip = new QWidget(content);
    strip->setObjectName(QStringLiteral("toolWorkspaceStrip"));
    strip->setAttribute(Qt::WA_StyledBackground);
    strip->setStyleSheet(QStringLiteral(
        "QWidget#toolWorkspaceStrip { background:#f7f9fc; border-bottom:1px solid #dfe7f1; }"));
    auto *stripLayout = new QVBoxLayout(strip);
    stripLayout->setContentsMargins(12, 9, 12, 0);
    m_tabs->setObjectName(QStringLiteral("toolWorkspaceTabs"));
    m_tabs->setFont(UIHelper::uiFont(12));
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->setElideMode(Qt::ElideRight);
    m_tabs->setIconSize(QSize(16, 16));
    m_tabs->setSelectionBehaviorOnRemove(QTabBar::SelectPreviousTab);
    m_tabs->setStyleSheet(QStringLiteral(R"(
        QTabBar::tab { background:#f0f6ff; color:#5c6d83; border:1px solid #dfe7f1;
            border-bottom:0; border-top-left-radius:8px; border-top-right-radius:8px;
            padding:8px 12px; margin-right:6px; min-width:100px; }
        QTabBar::tab:selected { background:#dcecff; color:#2863b1; border-color:#b9d4f5; }
        QTabBar::tab:hover:!selected { background:#e7f1ff; }
    )"));
    stripLayout->addWidget(m_tabs);
    layout->addWidget(strip);
    m_pages->setObjectName(QStringLiteral("toolWorkspacePages"));
    layout->addWidget(m_pages, 1);
    connect(m_tabs, &QTabBar::currentChanged, this, &ToolWorkspaceWindow::selectTool);
}

QWidget *ToolWorkspaceWindow::pageContainer() const
{
    return m_pages;
}

int ToolWorkspaceWindow::indexOf(QWidget *page) const
{
    return m_openPages.indexOf(page);
}

void ToolWorkspaceWindow::openTool(QWidget *page, const QString &title, const QIcon &icon,
                                   std::function<bool()> closeBlocked)
{
    if (!page) return;
    if (m_pages->indexOf(page) < 0) {
        const QSize contentSize = page->size().expandedTo(page->minimumSize());
        if (page->parentWidget() != m_pages || page->isWindow())
            page->setParent(m_pages, Qt::Widget);
        page->setAttribute(Qt::WA_DeleteOnClose, false);
        page->setAttribute(Qt::WA_StyledBackground);
        m_pages->addWidget(page);
        m_tools.append({page, std::move(closeBlocked)});
        m_contentView->updateConstraints();
        m_contentView->resizeContent(m_contentView->content()->size().expandedTo(
            contentSize + QSize(0, m_tabs->sizeHint().height() + 10)));
    }
    int index = indexOf(page);
    if (index < 0) {
        m_openPages.append(page);
        index = m_tabs->addTab(icon, title);
        auto *closeSlot = new QWidget(m_tabs);
        closeSlot->setFixedSize(32, 20);
        auto *closeLayout = new QHBoxLayout(closeSlot);
        closeLayout->setContentsMargins(0, 0, 12, 0);
        closeLayout->setSpacing(0);
        auto *close = new QToolButton(closeSlot);
        close->setIcon(UIHelper::menuIcon(QStringLiteral("x"), QColor(QStringLiteral("#7890ad")),
                                        devicePixelRatioF()));
        close->setIconSize(QSize(16, 16));
        close->setFixedSize(20, 20);
        close->setToolTip(QStringLiteral("关闭 %1").arg(title));
        close->setAccessibleName(close->toolTip());
        close->setStyleSheet(QStringLiteral(
            "QToolButton { border:0; border-radius:4px; color:#7890ad; background:transparent; }"
            "QToolButton:hover { color:#2863b1; background:#c9dff8; }"));
        connect(close, &QToolButton::clicked, this, [this, page] { closeTool(page); });
        closeLayout->addWidget(close, 0, Qt::AlignVCenter);
        m_tabs->setTabButton(index, QTabBar::RightSide, closeSlot);
    }
    m_tabs->setCurrentIndex(index);
    selectTool(index);
    const bool wasHidden = !isVisible();
    if (isMinimized()) showNormal();
    else show();
    if (wasHidden) centerOnLauncher();
    raise();
    activateWindow();
}

void ToolWorkspaceWindow::selectTool(int index)
{
    if (index < 0 || index >= m_openPages.size()) return;
    QWidget *page = m_openPages.at(index);
    m_pages->setCurrentWidget(page);
    page->show();
    setWindowTitle(page->windowTitle());
}

bool ToolWorkspaceWindow::isCloseBlocked(const ToolPage &page) const
{
    if (!page.widget) return false;
    if (page.closeBlocked && page.closeBlocked()) return true;
    if (DeviceOperationLease::blocksApplicationExit()) {
        for (QObject *owner = DeviceOperationLease::owner(); owner; owner = owner->parent())
            if (owner == page.widget) return true;
    }
    return false;
}

bool ToolWorkspaceWindow::closeTool(QWidget *page)
{
    const int index = indexOf(page);
    if (index < 0) return false;
    for (const ToolPage &tool : m_tools)
        if (tool.widget == page && isCloseBlocked(tool)) return false;
    // Respect each original page's close handling; never delete its state or services.
    if (!page->close()) return false;
    m_openPages.removeAt(index);
    m_tabs->removeTab(index);
    if (m_openPages.isEmpty()) hide();
    else selectTool(m_tabs->currentIndex());
    return true;
}

void ToolWorkspaceWindow::closeEvent(QCloseEvent *event)
{
    for (const ToolPage &page : m_tools) {
        if (isCloseBlocked(page)) {
            event->ignore();
            return;
        }
    }
    QWidget::closeEvent(event);
}

void ToolWorkspaceWindow::centerOnLauncher()
{
    QScreen *target = m_launcher ? m_launcher->screen() : QGuiApplication::primaryScreen();
    if (!target) return;
    QRect frame = frameGeometry();
    frame.moveCenter(target->availableGeometry().center());
    move(frame.topLeft());
}
