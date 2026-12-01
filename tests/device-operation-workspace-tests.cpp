#include "device-operation-tests.h"
#include "widgets/menu-widgets.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::ougaSingleWindowAndLease()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OugaFlash]->click();
    auto first = repair.ougaWindow;
    QVERIFY(first);
    repair.buttons[RepairWindow::OugaFlash]->click();
    QCOMPARE(repair.ougaWindow, first);
    QVERIFY(repair.toolWorkspace);
    QVERIFY(first->parentWidget());
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    QVERIFY(!repair.toolWorkspace->parentWidget());
    int workspaceWindows = 0;
    for (QWidget *widget : QApplication::topLevelWidgets())
        if (qobject_cast<ToolWorkspaceWindow *>(widget)) ++workspaceWindows;
    QCOMPARE(workspaceWindows, 1);
    auto *contentView = static_cast<ScaledWindowContent *>(
        repair.toolWorkspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QVERIFY(QTest::qWaitForWindowExposed(repair.toolWorkspace));
    auto *afterSales = first->findChild<QCheckBox *>("AfterSalesPackageModeCheckBox");
    QVERIFY(afterSales);
    afterSales->setChecked(true);
    const QPoint dropPoint = contentView->viewport()->mapFrom(repair.toolWorkspace,
        contentView->mapFromContent(first, QPoint(2, 2)));
    QMimeData folder;
    folder.setUrls({QUrl::fromLocalFile(fixturePath)});
    QDragEnterEvent enter(dropPoint, Qt::CopyAction, &folder, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(contentView->viewport(), &enter);
    QVERIFY(enter.isAccepted());
    QDragMoveEvent move(dropPoint, Qt::CopyAction, &folder, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(contentView->viewport(), &move);
    QVERIFY(move.isAccepted());
    QDragLeaveEvent leave;
    QApplication::sendEvent(contentView->viewport(), &leave);
    QObject operation(first);
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(DeviceOperationLease::acquire(&operation));
    QVERIFY(repair.hasActiveOugaTask());
    repair.show();
    QVERIFY(repair.close());
    QVERIFY(!repair.isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &operation);
    QVERIFY(!repair.toolWorkspace->closeTool(first));
    repair.toolWorkspace->showMinimized();
    QVERIFY(DeviceOperationLease::busyFor(&repair));
    DeviceOperationLease::release(&operation);
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(repair.toolWorkspace->closeTool(first));
}

void DeviceOperationTests::toolWorkspaceTabsKeepToolState()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    RepairWindow repair;
    QVERIFY(!repair.toolWorkspace);
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    auto *workspace = repair.toolWorkspace;
    QVERIFY(workspace);
    auto *tabs = workspace->findChild<QTabBar *>("toolWorkspaceTabs");
    auto *pages = workspace->findChild<QStackedWidget *>("toolWorkspacePages");
    QVERIFY(tabs);
    QVERIFY(pages);
    QCOMPARE(tabs->count(), 1);
    QVERIFY(!repair.ougaWindow);
    QVERIFY(!repair.openListWindow);
    QVERIFY(!repair.visualWindow);
    auto *xiaomi = repair.xiaomiWindow;
    auto *path = xiaomi->findChild<QLineEdit *>("XiaomiFlashScriptPathTextBox");
    auto *keep = xiaomi->findChild<QRadioButton *>("KeepDataCheckBox");
    auto *log = xiaomi->findChild<QPlainTextEdit *>("XiaomiFlashLogTextBox");
    QVERIFY(path);
    QVERIFY(keep);
    QVERIFY(log);
    auto *contentView = static_cast<ScaledWindowContent *>(
        workspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QVERIFY(QTest::qWaitForWindowExposed(workspace));
    const auto clickContent = [contentView, workspace](QWidget *widget, const QPoint &point) {
        QTest::mouseClick(contentView->viewport(), Qt::LeftButton, Qt::NoModifier,
            contentView->viewport()->mapFrom(workspace, contentView->mapFromContent(widget, point)));
    };
    clickContent(path, path->rect().center());
    QVERIFY(path->hasFocus());
    QTest::keyClicks(contentView, "D:/roms/keep-this-selection");
    clickContent(keep, QPoint(10, keep->height() / 2));
    QVERIFY(keep->isChecked());
    log->appendPlainText("retained log entry");

    repair.buttons[RepairWindow::OugaFlash]->click();
    repair.buttons[RepairWindow::OpenList]->click();
    repair.buttons[RepairWindow::VisualFlash]->click();
    QCOMPARE(repair.toolWorkspace, workspace);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.visualWindow));
    QTRY_COMPARE_WITH_TIMEOUT(repair.visualWindow->m_model->rowCount(), 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!repair.visualWindow->isBusy(), 5000);
    for (QWidget *page : {static_cast<QWidget *>(xiaomi),
                          static_cast<QWidget *>(repair.ougaWindow),
                          static_cast<QWidget *>(repair.openListWindow),
                          static_cast<QWidget *>(repair.visualWindow)}) {
        QVERIFY(!page->isWindow());
        QCOMPARE(page->window()->parentWidget(), static_cast<QWidget *>(workspace));
        QVERIFY(repair.ownsToolWindow(page));
        clickContent(tabs, tabs->tabRect(workspace->indexOf(page)).center());
        QCoreApplication::processEvents();
        QCOMPARE(pages->currentWidget(), page);
        QVERIFY(page->isVisible());
        // Deferred legacy show handlers must not move an embedded page to screen coordinates.
        QCOMPARE(page->pos(), QPoint(0, 0));
        QCOMPARE(page->size(), pages->size());
    }
    QVERIFY(repair.ownsToolWindow(workspace));
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(xiaomi));
    QCOMPARE(path->text(), QString("D:/roms/keep-this-selection"));
    QVERIFY(keep->isChecked());
    QVERIFY(log->toPlainText().contains("retained log entry"));
    const QPointer<XiaomiFlashWindow> retained(xiaomi);
    QWidget *closeSlot = tabs->tabButton(workspace->indexOf(xiaomi), QTabBar::RightSide);
    QVERIFY(closeSlot);
    auto *closeButton = closeSlot->findChild<QToolButton *>();
    QVERIFY(closeButton);
    clickContent(closeButton, closeButton->rect().center());
    QCOMPARE(workspace->indexOf(xiaomi), -1);
    QCOMPARE(tabs->count(), 3);
    QVERIFY(retained);
    QVERIFY(!xiaomi->isVisible());
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(repair.xiaomiWindow, xiaomi);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(xiaomi));
    QCOMPARE(path->text(), QString("D:/roms/keep-this-selection"));
    QVERIFY(keep->isChecked());
    QVERIFY(log->toPlainText().contains("retained log entry"));
    QVERIFY(workspace->close());
    QVERIFY(!workspace->isVisible());
    repair.buttons[RepairWindow::OugaFlash]->click();
    QCOMPARE(repair.toolWorkspace, workspace);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.ougaWindow));
    QVERIFY(workspace->isVisible());
    if (QGuiApplication::platformName() == QStringLiteral("windows")) {
        QVERIFY(QTest::qWaitForWindowExposed(workspace, 5000));
        QTest::qWait(100);
        const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
        if (!snapshots.isEmpty()) {
            QVERIFY(QDir().mkpath(snapshots));
            QVERIFY(workspace->grab().save(snapshots + "/tool-workspace-four-tabs.png"));
        }
    }
}

void DeviceOperationTests::wholeUiScalingPreservesToolLayouts()
{
    QScreen *screen = QGuiApplication::primaryScreen();
    QVERIFY(screen);
    const qreal originalFactor = screen->devicePixelRatio();
    const auto restoreScale = qScopeGuard([screen, originalFactor] {
        ScreenScaling::applyFactor(screen, originalFactor);
    });
    ScreenScaling::applyFactor(screen, 1);
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));

    MenuWidget menu;
    menu.show();
    QVERIFY(QTest::qWaitForWindowExposed(&menu));
    QCOMPARE(menu.size(), QSize(281, 429));
    QCOMPARE(menu.contentView->content()->size(), QSize(296, 452));
    const auto clickMenu = [&menu](QWidget *widget) {
        QTest::mouseClick(menu.contentView->viewport(), Qt::LeftButton, Qt::NoModifier,
            menu.contentView->viewport()->mapFrom(&menu,
                menu.contentView->mapFromContent(widget, widget->rect().center())));
    };
    clickMenu(menu.buttons[MenuWidget::RepairTools]);
    auto *repair = menu.repairWindow;
    QVERIFY(repair);
    QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(repair));
    QTest::keyClick(menu.contentView, Qt::Key_Escape);
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QVERIFY(!menu.isVisible());
    menu.show();
    QVERIFY(QTest::qWaitForWindowExposed(&menu));
    clickMenu(menu.buttons[MenuWidget::RepairTools]);
    QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(repair));
    for (auto action : {RepairWindow::OugaFlash, RepairWindow::XiaomiFlash,
                        RepairWindow::OpenList, RepairWindow::VisualFlash})
        repair->buttons[action]->click();
    auto *workspace = repair->toolWorkspace;
    QVERIFY(workspace);
    auto *tabs = workspace->findChild<QTabBar *>("toolWorkspaceTabs");
    auto *pages = workspace->findChild<QStackedWidget *>("toolWorkspacePages");
    QVERIFY(tabs);
    QVERIFY(pages);
    QCOMPARE(tabs->count(), 4);
    QVERIFY(QTest::qWaitForWindowExposed(workspace));
    auto *contentView = static_cast<ScaledWindowContent *>(
        workspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QCOMPARE(workspace->size(), contentView->content()->size() * 0.90);
    QTRY_COMPARE_WITH_TIMEOUT(repair->visualWindow->m_model->rowCount(), 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!repair->visualWindow->isBusy(), 5000);
    auto *refresh = repair->openListWindow->findChild<QPushButton *>("openListRefresh");
    QVERIFY(refresh);
    // Capture stable content, after the offline listing request finishes.
    QTRY_VERIFY_WITH_TIMEOUT(refresh->isEnabled(), 5000);
    QTest::mouseMove(menu.contentView->viewport(), QPoint(0, 0));
    QTest::qWait(100);

    struct LayoutSnapshot {
        QWidget *root;
        QString name;
        QSize size;
        QHash<QWidget *, QRect> geometry;
        QHash<QWidget *, QFont> font;
        QHash<QWidget *, int> fontPixels;
        QHash<QPushButton *, QSize> icons;
    };
    QList<LayoutSnapshot> layouts;
    const QList<QWidget *> roots = {&menu, &menu, repair->ougaWindow, repair->xiaomiWindow,
                                    repair->openListWindow, repair->visualWindow};
    const QStringList names = {"menu-home", "menu-repair", "ouga", "xiaomi", "openlist", "visual-flash"};
    for (int i = 0; i < roots.size(); ++i) {
        QWidget *root = roots.at(i);
        if (root == &menu) {
            if (i == 0) menu.showHome();
            else menu.buttons[MenuWidget::RepairTools]->click();
        } else {
            QCOMPARE(root->minimumSize(), QSize(779, 656));
            tabs->setCurrentIndex(workspace->indexOf(root));
        }
        QCoreApplication::processEvents();
        QTest::qWait(30);
        LayoutSnapshot baseline;
        baseline.root = root;
        baseline.name = names.at(i);
        baseline.size = root->size();
        for (QWidget *child : root->findChildren<QWidget *>()) {
            if (!child->isVisibleTo(root)) continue;
            baseline.geometry.insert(child, child->geometry());
            baseline.font.insert(child, child->font());
            baseline.fontPixels.insert(child, QFontInfo(child->font()).pixelSize());
            if (auto *button = qobject_cast<QPushButton *>(child))
                baseline.icons.insert(button, button->iconSize());
        }
        layouts.append(baseline);
    }
    const QSize workspaceSize = workspace->size();
    const QRect tabsGeometry = tabs->geometry();
    const QRect pagesGeometry = pages->geometry();
    const auto closeGeometry = [](const QRect &actual, const QRect &expected) {
        return qAbs(actual.x() - expected.x()) <= 1 && qAbs(actual.y() - expected.y()) <= 1
            && qAbs(actual.width() - expected.width()) <= 1
            && qAbs(actual.height() - expected.height()) <= 1;
    };
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty()) QVERIFY(QDir().mkpath(snapshots));
    const QList<QSize> resolutions = {QSize(1366, 768), QSize(1920, 1080),
        QSize(2560, 1440), QSize(3840, 2160), QSize(1920, 1080), QSize(1536, 864)};
    int step = 0;
    for (const QSize &resolution : resolutions) {
        const qreal factor = ScreenScaling::factorForSize(resolution);
        ScreenScaling::applyFactor(screen, factor);
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QVERIFY(qAbs(menu.devicePixelRatioF() - factor) < 0.000001);
        QVERIFY(qAbs(workspace->devicePixelRatioF() - factor) < 0.000001);
        QVERIFY(closeGeometry(QRect(QPoint(), workspace->size()), QRect(QPoint(), workspaceSize)));
        QVERIFY(closeGeometry(tabs->geometry(), tabsGeometry));
        QVERIFY(closeGeometry(pages->geometry(), pagesGeometry));
        QCOMPARE(menu.minimumSize(), QSize(281, 429));
        QCOMPARE(menu.maximumSize(), QSize(281, 429));
#ifdef Q_OS_WIN
        // Check the actual native client, not just Qt's logical geometry.
        for (QWidget *window : {static_cast<QWidget *>(&menu), static_cast<QWidget *>(workspace)}) {
            RECT client;
            QVERIFY(GetClientRect(reinterpret_cast<HWND>(window->winId()), &client));
            QVERIFY(qAbs(int(client.right - client.left) - qRound(window->width() * factor)) <= 1);
            QVERIFY(qAbs(int(client.bottom - client.top) - qRound(window->height() * factor)) <= 1);
            const QSize designSize = window == &menu ? QSize(281, 429) : workspaceSize;
            // Preserve the original screen share at 1080p / 125%, including after
            // scaling back down. Allow fractional native rounding and 1366:768's
            // small departure from 16:9 without accepting a logical-size change.
            QVERIFY(qAbs(qreal(client.right - client.left) / resolution.width()
                - designSize.width() / 1536.0) <= 3.0 / resolution.width());
            QVERIFY(qAbs(qreal(client.bottom - client.top) / resolution.height()
                - designSize.height() / 864.0) <= 3.0 / resolution.height());
        }
#endif
        for (const auto &baseline : layouts) {
            QWidget *root = baseline.root;
            if (root == &menu) {
                if (baseline.name == "menu-home") menu.showHome();
                else menu.buttons[MenuWidget::RepairTools]->click();
                QCoreApplication::processEvents();
            } else {
                tabs->setCurrentIndex(workspace->indexOf(root));
                QCoreApplication::processEvents();
                QTest::qWait(20);
                QCOMPARE(pages->currentWidget(), root);
                QCOMPARE(root->parentWidget(), static_cast<QWidget *>(pages));
            }
            QVERIFY(closeGeometry(QRect(QPoint(), root->size()), QRect(QPoint(), baseline.size)));
            for (auto it = baseline.geometry.cbegin(); it != baseline.geometry.cend(); ++it) {
                QWidget *child = it.key();
                QVERIFY2(closeGeometry(child->geometry(), it.value()),
                         qPrintable(QString("%1/%2 (%3) geometry changed at scale %4: %5,%6 %7x%8, expected %9,%10 %11x%12")
                             .arg(baseline.name, child->objectName(), child->metaObject()->className()).arg(factor)
                             .arg(child->x()).arg(child->y()).arg(child->width()).arg(child->height())
                             .arg(it.value().x()).arg(it.value().y()).arg(it.value().width()).arg(it.value().height())));
                QCOMPARE(child->font(), baseline.font.value(child));
                QCOMPARE(QFontInfo(child->font()).pixelSize(), baseline.fontPixels.value(child));
            }
            for (auto it = baseline.icons.cbegin(); it != baseline.icons.cend(); ++it) {
                QPushButton *button = it.key();
                QCOMPARE(button->iconSize(), it.value());
                if (root == &menu) {
                    const QPoint topLeft = menu.contentView->mapFromContent(button, QPoint());
                    const QPoint bottomRight = menu.contentView->mapFromContent(button, button->rect().bottomRight());
                    QVERIFY2(menu.contentView->viewport()->rect().contains(QRect(topLeft, bottomRight)),
                             qPrintable(baseline.name + '/' + button->objectName()));
                } else {
                    const QRect bounds(button->mapTo(root, QPoint()), button->size());
                    QVERIFY2(root->rect().contains(bounds), qPrintable(baseline.name + '/' + button->objectName()));
                }
            }
            // Tables and logs retain their own scrolling; the page itself stays in the stack.
            for (QWidget *child : root->findChildren<QWidget *>()) {
                if (!qobject_cast<QTableView *>(child) && !qobject_cast<QPlainTextEdit *>(child)) continue;
                for (QWidget *ancestor = child->parentWidget(); ancestor && ancestor != root;
                     ancestor = ancestor->parentWidget())
                    QVERIFY(!qobject_cast<QScrollArea *>(ancestor));
            }
            const QPixmap snapshot = root->grab();
            QVERIFY(qAbs(snapshot.width() - qRound(root->width() * factor)) <= 1);
            QVERIFY(qAbs(snapshot.height() - qRound(root->height() * factor)) <= 1);
            QVERIFY(qAbs(snapshot.devicePixelRatioF() - factor) < 0.000001);
            if (!snapshots.isEmpty())
                QVERIFY(snapshot.save(QString("%1/%2-scale-%3-step-%4.png")
                    .arg(snapshots, baseline.name).arg(qRound(factor * 1000)).arg(step)));
        }
        ++step;
    }
}

void DeviceOperationTests::toolWorkspaceProtectsHiddenFlashTask()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OugaFlash]->click();
    repair.buttons[RepairWindow::OpenList]->click();
    auto *workspace = repair.toolWorkspace;
    auto *pages = workspace->findChild<QStackedWidget *>("toolWorkspacePages");
    QVERIFY(pages);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.openListWindow));
    QVERIFY(!repair.ougaWindow->isVisible());
    QObject operation(repair.ougaWindow);
    QVERIFY(DeviceOperationLease::acquire(&operation));
    const auto release = qScopeGuard([&operation] { DeviceOperationLease::release(&operation); });
    QVERIFY(repair.hasActiveOugaTask());
    QVERIFY(!workspace->closeTool(repair.ougaWindow));
    QVERIFY(!workspace->close());
    QVERIFY(workspace->isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &operation);
    QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(repair.openListWindow));
    DeviceOperationLease::release(&operation);
    QVERIFY(workspace->closeTool(repair.ougaWindow));
    QVERIFY(workspace->close());
}

void DeviceOperationTests::toolWorkspaceAllowsBackgroundOpenList()
{
    RepairWindow repair;
    repair.buttons[RepairWindow::OpenList]->click();
    auto *workspace = repair.toolWorkspace;
    auto *page = repair.openListWindow;
    QObject installer(page);
    installer.setProperty(DeviceOperationLease::ApplicationExitExemptProperty, true);
    QVERIFY(DeviceOperationLease::acquire(&installer));
    const auto release = qScopeGuard([&installer] { DeviceOperationLease::release(&installer); });
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(workspace->closeTool(page));
    QVERIFY(!workspace->isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &installer);
    repair.buttons[RepairWindow::OpenList]->click();
    QCOMPARE(repair.openListWindow, page);
    QVERIFY(workspace->close());
    QCOMPARE(DeviceOperationLease::owner(), &installer);
}

void DeviceOperationTests::toolWorkspaceProtectsRetainedPage()
{
    ToolWorkspaceWindow workspace(nullptr);
    auto *page = new QWidget;
    auto *other = new QWidget;
    bool busy = false;
    workspace.openTool(page, QString("retained"), QIcon(), [&busy] { return busy; });
    workspace.openTool(other, QString("visible"), QIcon());
    QVERIFY(workspace.closeTool(page));
    busy = true;
    QVERIFY(!workspace.close());
    QVERIFY(workspace.isVisible());
    busy = false;
    QVERIFY(workspace.close());
}

void DeviceOperationTests::repairToolsEmbeddedPage_data()
{
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

void DeviceOperationTests::repairToolsEmbeddedPage()
{
    QFETCH(bool, dark);
    const QPalette originalPalette = qApp->palette();
    const auto restorePalette = qScopeGuard([originalPalette] { qApp->setPalette(originalPalette); });
    QPalette theme = originalPalette;
    theme.setColor(QPalette::Window, dark ? QColor("#232a30") : QColor("#ffffff"));
    qApp->setPalette(theme);
    const auto visiblePages = [](QStackedWidget *stack) {
        QList<QWidget *> visible;
        for (int i = 0; i < stack->count(); ++i)
            if (stack->widget(i)->isVisible()) visible.append(stack->widget(i));
        return visible;
    };
    MenuWidget menu;
    menu.show();
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{menu.homePage});
    menu.buttons[MenuWidget::RepairTools]->click();
    auto *repair = menu.repairWindow;
    QVERIFY(repair);
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{repair});
    QCOMPARE(repair->buttons.size(), 8);
    QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(repair));
    QCOMPARE(menu.pageTitle->text(), QString("秋白工作室"));
    QCOMPARE(menu.size(), QSize(281, 429));
    QVERIFY(!repair->isWindow());
    QTest::qWait(100);
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshots));
        QVERIFY(menu.grab().save(snapshots + (dark ? "/repair-embedded-dark.png" : "/repair-embedded-light.png")));
    }
    menu.backButton->click();
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{menu.homePage});
    menu.buttons[MenuWidget::RepairTools]->click();
    QCOMPARE(menu.repairWindow, repair);
    QCoreApplication::processEvents();
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{repair});
    menu.backButton->click();
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QCOMPARE(visiblePages(menu.pages), QList<QWidget *>{menu.homePage});
}

void DeviceOperationTests::menuMouseNavigationLeavesNoFocusOutline_data()
{
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

void DeviceOperationTests::menuMouseNavigationLeavesNoFocusOutline()
{
    QFETCH(bool, dark);
    const QPalette originalPalette = qApp->palette();
    const auto restorePalette = qScopeGuard([originalPalette] { qApp->setPalette(originalPalette); });
    QPalette theme = originalPalette;
    theme.setColor(QPalette::Window, dark ? QColor("#232a30") : QColor("#ffffff"));
    qApp->setPalette(theme);

    MenuWidget menu;
    menu.showBall();
    menu.show();
    QVERIFY(QTest::qWaitForWindowExposed(&menu));
    const auto clickContent = [&menu](QWidget *widget, const QPoint &position) {
        QCoreApplication::processEvents();
        QTest::mouseClick(menu.contentView->viewport(), Qt::LeftButton, Qt::NoModifier,
            menu.contentView->viewport()->mapFrom(&menu,
                menu.contentView->mapFromContent(widget, position)));
        QCoreApplication::processEvents();
    };
    const auto outlineProblem = [&menu]() -> QString {
        QVector<QPushButton *> controls = menu.buttons;
        controls << menu.backButton << menu.wirelessCastEntry << menu.deviceRowButton;
        if (menu.repairWindow) controls += menu.repairWindow->buttons;
        for (auto *button : controls) {
            const QVariant outline = button->property("keyboardFocusVisible");
            if (!outline.isValid()) return button->objectName() + QStringLiteral(" has no focus tracking");
            if (outline.toBool()) return button->objectName() + QStringLiteral(" retained a mouse outline");
        }
        return {};
    };

    // Real viewport clicks exercise proxy focus and Qt's automatic focus move
    // when the mouse-focused back button's header is hidden on return home.
    for (int pass = 0; pass < 2; ++pass) {
        clickContent(menu.buttons[MenuWidget::RepairTools],
                     menu.buttons[MenuWidget::RepairTools]->rect().center());
        QVERIFY(menu.repairWindow);
        QCOMPARE(menu.pages->currentWidget(), static_cast<QWidget *>(menu.repairWindow));
        QVERIFY2(outlineProblem().isEmpty(), qPrintable(outlineProblem()));
        clickContent(menu.backButton, menu.backButton->rect().center());
        QCOMPARE(menu.pages->currentWidget(), menu.homePage);
        QVERIFY(!menu.header->isVisible());
        QVERIFY2(outlineProblem().isEmpty(), qPrintable(outlineProblem()));
    }

    clickContent(menu.buttons[MenuWidget::Minimize],
                 menu.buttons[MenuWidget::Minimize]->rect().center());
    QVERIFY(!menu.isVisible());
    QVERIFY2(outlineProblem().isEmpty(), qPrintable(outlineProblem()));
    QTest::mouseClick(menu.ball, Qt::LeftButton, Qt::NoModifier, menu.ball->rect().center());
    QVERIFY(menu.isVisible());
    QVERIFY(QTest::qWaitForWindowExposed(&menu));
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QVERIFY2(outlineProblem().isEmpty(), qPrintable(outlineProblem()));
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshots));
        QVERIFY(menu.grab().save(snapshots
            + (dark ? "/home-mouse-focus-dark.png" : "/home-mouse-focus-light.png")));
    }

    // Keyboard navigation still gets a visible focus cue inside the proxy.
    menu.buttons[MenuWidget::RepairTools]->setFocus(Qt::OtherFocusReason);
    QTest::keyClick(menu.contentView, Qt::Key_Tab);
    auto *keyboardButton = qobject_cast<QPushButton *>(menu.contentView->content()->focusWidget());
    QVERIFY(keyboardButton);
    QVERIFY(keyboardButton->hasFocus());
    QVERIFY(keyboardButton->property("keyboardFocusVisible").toBool());
    QTest::keyClick(menu.contentView, Qt::Key_Tab, Qt::ShiftModifier);
    keyboardButton = qobject_cast<QPushButton *>(menu.contentView->content()->focusWidget());
    QVERIFY(keyboardButton);
    QVERIFY(keyboardButton->property("keyboardFocusVisible").toBool());

    // A blank-area click must clear a retained keyboard cue even if no new
    // button receives focus. No repair or device action is invoked here.
    clickContent(menu.homePage, QPoint(2, 2));
    QCOMPARE(menu.pages->currentWidget(), menu.homePage);
    QVERIFY2(outlineProblem().isEmpty(), qPrintable(outlineProblem()));
}

void DeviceOperationTests::hiddenEmbeddedPageReturnsHome()
{
    MenuWidget menu;
    menu.show();
    menu.buttons[MenuWidget::RepairTools]->click();
    menu.repairWindow->hide();
    QTRY_COMPARE(menu.pages->currentWidget(), menu.homePage);
    QVERIFY(menu.homePage->isVisible());
    QVERIFY(!menu.header->isVisible());
}

void DeviceOperationTests::xiaomiMenuAndSingleWindow()
{
    RepairWindow repair;
    QCOMPARE(repair.buttons.size(), 8);
    QCOMPARE(repair.buttons[RepairWindow::OpenList]->text(), QString("Openlist"));
    QCOMPARE(int(RepairWindow::OpenList), int(RepairWindow::XiaomiFlash) + 1);
    QCOMPARE(repair.buttons[RepairWindow::OugaFlash]->text(), QString("欧加线刷"));
    QCOMPARE(repair.buttons[RepairWindow::XiaomiFlash]->text(), QString("小米线刷"));
    QCOMPARE(int(RepairWindow::XiaomiFlash), int(RepairWindow::OugaFlash) + 1);
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    auto first = repair.xiaomiWindow;
    QVERIFY(first);
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    QVERIFY(first->isVisible());
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(repair.xiaomiWindow, first);
    QObject operation(first);
    QVERIFY(DeviceOperationLease::acquire(&operation));
    QVERIFY(repair.hasActiveOugaTask());
    repair.show();
    QVERIFY(repair.close());
    QVERIFY(!repair.isVisible());
    QCOMPARE(DeviceOperationLease::owner(), &operation);
    QVERIFY(!repair.toolWorkspace->closeTool(first));
    DeviceOperationLease::release(&operation);
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(repair.toolWorkspace->closeTool(first));
    repair.buttons[RepairWindow::XiaomiFlash]->click();
    QCOMPARE(repair.xiaomiWindow, first);
    QVERIFY(first->isVisible());
}

void DeviceOperationTests::visualFlashMenuAndSingleWindow()
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "none"));
    RepairWindow repair;
    QCOMPARE(repair.buttons.size(), 8);
    QCOMPARE(repair.buttons[RepairWindow::VisualFlash]->text(), QString("可视刷写"));
    QCOMPARE(int(RepairWindow::VisualFlash), int(RepairWindow::OpenList) + 1);

    repair.buttons[RepairWindow::VisualFlash]->click();
    auto first = repair.visualWindow;
    QVERIFY(first);
    QCOMPARE(first->window()->parentWidget(), static_cast<QWidget *>(repair.toolWorkspace));
    QVERIFY(first->isVisible());
    QCOMPARE(first->windowTitle(), QString("秋白工作室 · 可视刷写"));

    repair.buttons[RepairWindow::VisualFlash]->click();
    QCOMPARE(repair.visualWindow, first);
    // 表头必须完整落在视口内：固定列 + 拉伸列不能把「本地镜像 / 状态」挤出可见区域。
    auto *table = first->findChild<QTableView *>(QStringLiteral("VisualFlashPartitionTable"));
    QVERIFY(table);
    QVERIFY2(table->horizontalHeader()->length() <= table->viewport()->width() + 1,
             qPrintable(QStringLiteral("表头宽度 %1 超出视口 %2")
                            .arg(table->horizontalHeader()->length())
                            .arg(table->viewport()->width())));

    auto *manager = DeviceManager::instance();
    QCOMPARE(manager->currentMode(), DeviceManager::None);
    QCOMPARE(table->model()->rowCount(), 0);
    QVERIFY(!first->findChild<QPushButton *>(QStringLiteral("VisualFlashReadTableButton")));
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 3, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!first->isBusy(), 5000);

    bool systemMounted = false;
    bool bootMounted = true;
    for (const auto &entry : first->m_model->entries()) {
        if (entry.name == QStringLiteral("system")) systemMounted = entry.mounted;
        if (entry.name == QStringLiteral("boot_a")) bootMounted = entry.mounted;
    }
    QVERIFY(systemMounted);
    QVERIFY(!bootMounted);

    // slot_metadata 与整盘节点 sda 在解析阶段被忽略，逻辑分区 system 保留。
    QVERIFY(!first->findChild<QCheckBox *>(QStringLiteral("VisualFlashPhysicalOnlyCheckBox")));

    auto *backupAll = first->findChild<QPushButton *>(
        QStringLiteral("VisualFlashBackupAllButton"));
    QVERIFY(backupAll);
    QVERIFY(backupAll->isEnabled());

    auto *workspace = repair.toolWorkspace;
    auto *contentView = static_cast<ScaledWindowContent *>(
        workspace->findChild<QGraphicsView *>("scaledWindowView"));
    QVERIFY(contentView);
    QVERIFY(QTest::qWaitForWindowExposed(workspace));
    const auto clickContent = [contentView, workspace](QWidget *widget, const QPoint &point) {
        QTest::mouseClick(contentView->viewport(), Qt::LeftButton, Qt::NoModifier,
            contentView->viewport()->mapFrom(workspace, contentView->mapFromContent(widget, point)));
    };
    auto *headerCheck = table->horizontalHeader()->findChild<QCheckBox *>(
        QStringLiteral("VisualFlashSelectVisibleHeader"));
    QVERIFY(headerCheck);
    QVERIFY(headerCheck->isVisible());
    QCOMPARE(headerCheck->checkState(), Qt::Unchecked);

    const int bootRow = first->m_model->rowOf(QStringLiteral("boot_a"));
    QVERIFY(bootRow >= 0);
    const auto proxyIndex = [first, bootRow](int column) {
        return first->m_proxy->mapFromSource(first->m_model->index(bootRow, column));
    };
    const QRect checkCell = table->visualRect(proxyIndex(PartitionTableModel::SelectColumn));
    const QRect nameCell = table->visualRect(proxyIndex(PartitionTableModel::NameColumn));
    QVERIFY(table->viewport()->rect().contains(checkCell));
    QVERIFY(table->viewport()->rect().contains(nameCell));

    // Exercise the whole click area through the same scaled view used by the tool workspace.
    clickContent(table->viewport(), QPoint(checkCell.left() + 3, checkCell.center().y()));
    QVERIFY(first->m_model->entryAt(bootRow).selected);
    QCOMPARE(headerCheck->checkState(), Qt::PartiallyChecked);
    clickContent(table->viewport(), QPoint(nameCell.right() - 3, nameCell.center().y()));
    QVERIFY(!first->m_model->entryAt(bootRow).selected);
    QTest::keyClick(contentView, Qt::Key_Space);
    QVERIFY(first->m_model->entryAt(bootRow).selected);
    QCOMPARE(headerCheck->checkState(), Qt::PartiallyChecked);

    auto *search = first->findChild<QLineEdit *>(QStringLiteral("VisualFlashSearchEdit"));
    auto *selectAll = first->findChild<QPushButton *>(QStringLiteral("VisualFlashSelectAllButton"));
    auto *clearSelection =
        first->findChild<QPushButton *>(QStringLiteral("VisualFlashClearSelectionButton"));
    QVERIFY(search);
    QVERIFY(selectAll);
    QVERIFY(clearSelection);
    search->setText(QStringLiteral("system"));
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(headerCheck->checkState(), Qt::Unchecked);
    const int systemRow = first->m_model->rowOf(QStringLiteral("system"));
    QVERIFY(systemRow >= 0);

    clickContent(headerCheck, QPoint(3, headerCheck->height() / 2));
    QVERIFY(first->m_model->entryAt(systemRow).selected);
    QVERIFY(first->m_model->entryAt(bootRow).selected);
    QCOMPARE(headerCheck->checkState(), Qt::Checked);
    clickContent(selectAll, selectAll->rect().center());
    QVERIFY(!first->m_model->entryAt(systemRow).selected);
    QVERIFY(first->m_model->entryAt(bootRow).selected);
    QCOMPARE(headerCheck->checkState(), Qt::Unchecked);

    clickContent(headerCheck, QPoint(3, headerCheck->height() / 2));
    QCOMPARE(first->m_model->selectedCount(), 2);
    clickContent(clearSelection, clearSelection->rect().center());
    QCOMPARE(first->m_model->selectedCount(), 0);
    QCOMPARE(headerCheck->checkState(), Qt::Unchecked);

    auto *logPanel = first->findChild<QWidget *>(QStringLiteral("VisualFlashLogPanel"));
    auto *log = first->findChild<QPlainTextEdit *>(QStringLiteral("VisualFlashLogTextBox"));
    auto *logToggle = first->findChild<QPushButton *>(QStringLiteral("VisualFlashLogToggleButton"));
    QVERIFY(logPanel);
    QVERIFY(log);
    QVERIFY(logToggle);
    QVERIFY(!first->findChild<QLabel *>(QStringLiteral("VisualFlashWarningLabel")));
    const QString readTableLog = log->toPlainText();
    QVERIFY(readTableLog.contains(QStringLiteral("提示：已忽略 2 个非分区条目：slot_metadata、sda")));
    QVERIFY(readTableLog.contains(
        QStringLiteral("提示：检测到 1 个分区正在挂载使用（ADB 模式下不可写入/擦除）：system")));
    QVERIFY(logToggle->isVisible());
    QVERIFY(log->isHidden());

    const QSize compactSize = contentView->content()->size();
    contentView->resizeContent(QSize(1180, compactSize.height()));
    QTRY_VERIFY(log->isVisible());
    QVERIFY(logToggle->isHidden());
    const auto pageRect = [first](QWidget *widget) {
        return QRect(widget->mapTo(first, QPoint(0, 0)), widget->size());
    };
    QTRY_VERIFY(pageRect(logPanel).left() > pageRect(table).right());
    const QString snapshots = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshots.isEmpty() && QGuiApplication::platformName() == QStringLiteral("windows")) {
        QVERIFY(QDir().mkpath(snapshots));
        QVERIFY(workspace->grab().save(snapshots + "/visual-flash-wide.png"));
    }

    contentView->resizeContent(compactSize);
    QTRY_VERIFY(logToggle->isVisible());
    QVERIFY(log->isHidden());
    QTRY_VERIFY(pageRect(logPanel).top() > pageRect(table).bottom());
    clickContent(logToggle, logToggle->rect().center());
    QVERIFY(log->isVisible());
    clickContent(logToggle, logToggle->rect().center());
    QVERIFY(log->isHidden());

    search->clear();
    QVERIFY(putFile(fixturePath + "/mode.txt", "none"));
    QTRY_COMPARE_WITH_TIMEOUT(manager->currentMode(), DeviceManager::None, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 0, 5000);
    QVERIFY(putFile(fixturePath + "/serial.txt", "replacement-device"));
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    QTRY_COMPARE_WITH_TIMEOUT(first->m_snapshot.serial, QStringLiteral("replacement-device"), 5000);
    QCOMPARE(table->model()->rowCount(), 3);
    QTRY_VERIFY_WITH_TIMEOUT(!first->isBusy(), 5000);

    QVERIFY(putFile(fixturePath + "/getvar-all-output.txt",
                    "(bootloader) product: mock\n"
                    "(bootloader) partition-size:vendor_a: 0x1000\n"
                    "Finished. Total time: 0.1s\n"));
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    QTRY_VERIFY_WITH_TIMEOUT(first->m_snapshot.mode.startsWith(QStringLiteral("Fastboot")), 10000);
    QCOMPARE(first->m_snapshot.serial, QStringLiteral("replacement-device"));
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(first->m_model->entryAt(0).name, QStringLiteral("vendor_a"));
    QTRY_VERIFY_WITH_TIMEOUT(!first->isBusy(), 5000);

    // operation 是 first 的子对象，必须在其作用域结束后再销毁窗口，
    // 否则 deleteChildren 会重复释放栈上的 QObject。
    {
        QObject operation(first);
        QVERIFY(DeviceOperationLease::acquire(&operation));
        QVERIFY(repair.hasActiveOugaTask());
        QVERIFY(!repair.toolWorkspace->closeTool(first));
        DeviceOperationLease::release(&operation);
    }
    QVERIFY(!repair.hasActiveOugaTask());
    QVERIFY(repair.toolWorkspace->closeTool(first));
    repair.visualWindow = nullptr;
    delete first;
}

void DeviceOperationTests::instanceLockExcludesOtherProcess()
{
    const QString lockPath = fixturePath + "/orange-tools.instance.lock";
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    QVERIFY(lock.tryLock(0));
    QProcess probe;
    probe.setWorkingDirectory(fixturePath);
    probe.start(ResourceExtractor::getAdbPath(), {"--instance-lock-probe", lockPath});
    QVERIFY(probe.waitForFinished(5000));
    QCOMPARE(probe.exitStatus(), QProcess::NormalExit);
    QCOMPARE(probe.exitCode(), 73);
    QVERIFY(QFile::exists(lockPath));
    lock.unlock();
    probe.start(ResourceExtractor::getAdbPath(), {"--instance-lock-probe", lockPath});
    QVERIFY(probe.waitForFinished(5000));
    QCOMPARE(probe.exitCode(), 0);
    QVERIFY(!QFile::exists(lockPath));
}
