#include <QtTest>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QGraphicsProxyWidget>
#include <QLineEdit>
#include <QMimeData>
#include <QMenu>
#include <QPaintEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QVBoxLayout>
#include "scaled-window-content.h"

namespace {

void settle()
{
    QCoreApplication::processEvents();
    QTest::qWait(30);
}

QPoint inputPoint(ScaledWindowContent *view, QWidget *widget)
{
    return view->viewport()->mapFrom(view->window(),
        view->mapFromContent(widget, widget->rect().center()));
}

struct Form {
    QWidget host;
    ScaledWindowContent *view;
    QLineEdit *input;
    QPushButton *button;
    QCheckBox *check;
    QComboBox *combo;

    explicit Form(qreal scale) : view(new ScaledWindowContent(&host, scale))
    {
        host.setWindowFlags(Qt::FramelessWindowHint);
        host.setAttribute(Qt::WA_TranslucentBackground);
        QWidget *content = view->content();
        content->setFixedSize(400, 260);
        auto *layout = new QVBoxLayout(content);
        layout->setContentsMargins(24, 24, 24, 24);
        input = new QLineEdit(content);
        button = new QPushButton(QStringLiteral("Apply"), content);
        check = new QCheckBox(QStringLiteral("Preserve settings"), content);
        combo = new QComboBox(content);
        combo->addItems({QStringLiteral("First"), QStringLiteral("Second"), QStringLiteral("Third")});
        layout->addWidget(input);
        layout->addWidget(button);
        layout->addWidget(check);
        layout->addWidget(combo);
        view->resizeContent(content->size());
    }

    bool show()
    {
        host.show();
        if (!QTest::qWaitForWindowExposed(&host)) return false;
        settle();
        return true;
    }
};

class FileDropTarget final : public QWidget
{
public:
    explicit FileDropTarget(QWidget *parent) : QWidget(parent) { setAcceptDrops(true); }
    int enterCount = 0;
    int dropCount = 0;
    bool rejectMove = false;
    QPointF dropPosition;
    QList<QUrl> files;
protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        ++enterCount;
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
        else event->ignore();
    }
    void dropEvent(QDropEvent *event) override
    {
        ++dropCount;
        dropPosition = event->position();
        files = event->mimeData()->urls();
        event->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (rejectMove) event->ignore();
        else QWidget::dragMoveEvent(event);
    }
};

class PaintProbe final : public QWidget
{
public:
    explicit PaintProbe(QWidget *parent) : QWidget(parent) {}
    int paints = 0;
    QRegion paintedRegion;
    QColor color = Qt::blue;

    void reset()
    {
        paints = 0;
        paintedRegion = QRegion();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        ++paints;
        paintedRegion += event->region();
        QPainter painter(this);
        painter.fillRect(rect(), color);
    }
};

}

class ScaledWindowContentTests final : public QObject
{
    Q_OBJECT
private slots:
    void localUpdatesDoNotRepaintUnrelatedWidgets_data()
    {
        QTest::addColumn<qreal>("scale");
        QTest::newRow("tool-window") << qreal(0.90);
        QTest::newRow("menu") << qreal(0.95);
    }

    void localUpdatesDoNotRepaintUnrelatedWidgets()
    {
        QFETCH(qreal, scale);
        QWidget host;
        host.setWindowFlags(Qt::FramelessWindowHint);
        host.setAttribute(Qt::WA_TranslucentBackground);
        ScaledWindowContent view(&host, scale);
        view.content()->setFixedSize(400, 260);
        PaintProbe target(view.content());
        PaintProbe sibling(view.content());
        target.setGeometry(20, 20, 120, 80);
        sibling.setGeometry(240, 160, 120, 80);
        view.resizeContent(view.content()->size());
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        settle();
        // Warm the scene's first partial update separately from the measurement.
        target.update(QRect(20, 20, 20, 20));
        settle();
        target.update(QRect(20, 20, 20, 20));
        settle();
        target.reset();
        sibling.reset();

        const QRect dirty(20, 20, 20, 20);
        target.update(dirty);
        QTRY_VERIFY(target.paints > 0);
        settle();
        QCOMPARE(sibling.paints, 0);
        QVERIFY(target.paintedRegion.contains(dirty));
        // Fractional scaling expands the region slightly for antialiasing.
        QVERIFY(target.paintedRegion.boundingRect().width() < target.width() / 2);
        QVERIFY(target.paintedRegion.boundingRect().height() < target.height() / 2);
    }

    void pageSwitchRepaintsNewPageAfterLocalUpdate()
    {
        QWidget host;
        ScaledWindowContent view(&host, 0.90);
        view.content()->setFixedSize(400, 260);
        auto *layout = new QVBoxLayout(view.content());
        auto *pages = new QStackedWidget(view.content());
        layout->addWidget(pages);
        auto *first = new PaintProbe(pages);
        auto *second = new PaintProbe(pages);
        second->color = Qt::red;
        pages->addWidget(first);
        pages->addWidget(second);
        view.resizeContent(view.content()->size());
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        settle();
        first->update(QRect(20, 20, 20, 20));
        settle();

        for (int index : {1, 0, 1}) {
            auto *current = index == 0 ? first : second;
            auto *hidden = index == 0 ? second : first;
            first->reset();
            second->reset();
            pages->setCurrentIndex(index);
            QTRY_VERIFY(current->paints > 0);
            settle();
            QVERIFY(current->paintedRegion.contains(current->rect()));
            QCOMPARE(hidden->paints, 0);
        }
    }

    void inputKeepsOriginalCoordinates_data()
    {
        QTest::addColumn<qreal>("scale");
        QTest::newRow("tool-window-90-percent") << qreal(0.90);
        QTest::newRow("menu-95-percent") << qreal(0.95);
    }

    void inputKeepsOriginalCoordinates()
    {
        QFETCH(qreal, scale);
        Form form(scale);
        QVERIFY(form.show());
        QCOMPARE(form.view->content()->size(), QSize(400, 260));
        QCOMPARE(form.host.size(), QSize(400, 260) * scale);
        const QRect inputGeometry = form.input->geometry();
        const QFont inputFont = form.input->font();
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          inputPoint(form.view, form.input));
        QVERIFY(form.input->hasFocus());
        QTest::keyClicks(form.view, "rom-folder");
        QCOMPARE(form.input->text(), QStringLiteral("rom-folder"));
        QTest::keyClick(form.view, Qt::Key_Tab);
        QVERIFY(form.button->hasFocus());
        QSignalSpy clicked(form.button, &QPushButton::clicked);
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          inputPoint(form.view, form.button));
        QCOMPARE(clicked.size(), 1);
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          inputPoint(form.view, form.check));
        QVERIFY(form.check->isChecked());
        QCOMPARE(form.input->geometry(), inputGeometry);
        QCOMPARE(form.input->font(), inputFont);
        QVERIFY(!form.view->horizontalScrollBar()->isVisible());
        QVERIFY(!form.view->verticalScrollBar()->isVisible());
    }

    void comboPopupFollowsScaledContent()
    {
        Form form(0.90);
        QVERIFY(form.show());
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          inputPoint(form.view, form.combo));
        settle();
        auto *items = form.combo->view();
        QVERIFY(items->isVisible());
        // Qt suppresses early releases close to the opening click position.
        QTest::qWait(QApplication::doubleClickInterval() + 20);
        const QModelIndex second = form.combo->model()->index(1, 0);
        const QRect itemRect = items->visualRect(second);
        QVERIFY(!itemRect.isEmpty());
        auto *popup = items->window()->graphicsProxyWidget();
        QVERIFY(popup);
        const QPointF localPoint = popup->subWidgetRect(items->viewport()).topLeft()
            + itemRect.center();
        const QPoint clickPoint = form.view->mapFromScene(popup->mapToScene(localPoint));
        QVERIFY2(form.view->viewport()->rect().contains(clickPoint), qPrintable(
            QStringLiteral("Popup click %1,%2 outside %3x%4; combo %5,%6 %7x%8; popup scene %9,%10 %11x%12")
                .arg(clickPoint.x()).arg(clickPoint.y()).arg(form.view->viewport()->width())
                .arg(form.view->viewport()->height()).arg(form.combo->x()).arg(form.combo->y())
                .arg(form.combo->width()).arg(form.combo->height())
                .arg(popup->sceneBoundingRect().x()).arg(popup->sceneBoundingRect().y())
                .arg(popup->sceneBoundingRect().width()).arg(popup->sceneBoundingRect().height())));
        QTest::mouseMove(form.view->viewport(), clickPoint);
        settle();
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier, clickPoint);
        QTRY_COMPARE(form.combo->currentIndex(), 1);
        QVERIFY(form.host.isVisible());
    }

    void visibilityFollowsHost()
    {
        Form form(0.95);
        QVERIFY(form.show());
        QVERIFY(form.view->content()->isVisible());
        QVERIFY(form.input->isVisible());
        form.host.hide();
        settle();
        QVERIFY(!form.view->content()->isVisible());
        QVERIFY(!form.input->isVisible());
        form.host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&form.host));
        settle();
        QVERIFY(form.view->content()->isVisible());
        QVERIFY(form.input->isVisible());
        QCOMPARE(form.view->content()->size(), QSize(400, 260));
    }

    void longComboPopupKeepsEntriesReachable()
    {
        Form form(0.90);
        form.combo->clear();
        for (int index = 0; index < 30; ++index)
            form.combo->addItem(QStringLiteral("Partition %1").arg(index));
        QVERIFY(form.show());
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          inputPoint(form.view, form.combo));
        settle();
        auto *items = form.combo->view();
        QVERIFY(items->isVisible());
        auto *popup = items->window()->graphicsProxyWidget();
        QVERIFY(popup);
        const QRect popupRect = form.view->mapFromScene(popup->sceneBoundingRect()).boundingRect();
        QVERIFY(form.view->viewport()->rect().adjusted(-1, -1, 1, 1).contains(popupRect));
        const QModelIndex last = form.combo->model()->index(29, 0);
        items->scrollTo(last, QAbstractItemView::PositionAtBottom);
        settle();
        // QComboBox suppresses the opening release until this native interval.
        QTest::qWait(QApplication::doubleClickInterval() + 20);
        const QRect itemRect = items->visualRect(last);
        QVERIFY(items->viewport()->rect().contains(itemRect.center()));
        const QPointF localPoint = popup->subWidgetRect(items->viewport()).topLeft()
            + itemRect.center();
        const QPoint clickPoint = form.view->mapFromScene(popup->mapToScene(localPoint));
        QVERIFY(form.view->viewport()->rect().contains(clickPoint));
        QTest::mouseMove(form.view->viewport(), clickPoint);
        settle();
        QTest::mouseClick(form.view->viewport(), Qt::LeftButton, Qt::NoModifier, clickPoint);
        QTRY_COMPARE(form.combo->currentIndex(), 29);
    }

    void resizingDoesNotAccumulateRounding()
    {
        QWidget host;
        ScaledWindowContent view(&host, 0.90);
        view.content()->setMinimumSize(400, 260);
        view.content()->setMaximumSize(800, 600);
        view.resizeContent(QSize(400, 260));
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        settle();
        QCOMPARE(host.minimumSize(), QSize(360, 234));
        QCOMPARE(host.maximumSize(), QSize(720, 540));
        for (int round = 0; round < 4; ++round) {
            host.resize(630, 450);
            settle();
            QCOMPARE(view.content()->size(), QSize(700, 500));
            host.resize(360, 234);
            settle();
            QCOMPARE(view.content()->size(), QSize(400, 260));
        }
        host.resize(50, 50);
        settle();
        QCOMPARE(host.size(), QSize(360, 234));
        QCOMPARE(view.content()->size(), QSize(400, 260));
    }

    void popupTracksGeometryAcrossRepeatedOpenings()
    {
        Form form(0.90);
        QVERIFY(form.show());
        for (int opening = 0; opening < 3; ++opening) {
            form.combo->showPopup();
            settle();
            auto *popup = form.combo->view()->window()->graphicsProxyWidget();
            QVERIFY(popup);
            auto insideViewport = [&] {
                const QRect bounds = form.view->mapFromScene(popup->sceneBoundingRect()).boundingRect();
                return form.view->viewport()->rect().adjusted(-1, -1, 1, 1).contains(bounds);
            };
            QVERIFY(insideViewport());
            popup->setPos(QPointF(900, 700));
            QTRY_VERIFY(insideViewport());
            popup->resize(900, 700);
            QTRY_VERIFY(insideViewport());
            popup->setPos(QPointF(-300, -200));
            QTRY_VERIFY(insideViewport());
            form.combo->hidePopup();
            settle();
        }
    }

    void nestedMenuPopupsStayInsideScaledViewport()
    {
        Form form(0.95);
        QVERIFY(form.show());
        QMenu menu(form.button);
        QMenu *nested = menu.addMenu(QStringLiteral("More actions"));
        nested->addAction(QStringLiteral("Inspect selected partition"));
        menu.popup(form.button->mapToGlobal(form.button->rect().bottomRight()));
        settle();
        nested->popup(menu.mapToGlobal(menu.rect().bottomRight()));
        settle();
        for (QMenu *entry : {&menu, nested}) {
            auto *popup = entry->graphicsProxyWidget();
            QVERIFY(popup);
            QVERIFY(popup->isVisible());
            const QRect bounds = form.view->mapFromScene(popup->sceneBoundingRect()).boundingRect();
            QVERIFY(form.view->viewport()->rect().adjusted(-1, -1, 1, 1).contains(bounds));
        }
        nested->hide();
        menu.hide();
    }

    void deletingPopupBeforeDeferredTrackingIsSafe()
    {
        Form form(0.90);
        QVERIFY(form.show());
        auto *combo = new QComboBox(form.view->content());
        combo->addItems({QStringLiteral("First"), QStringLiteral("Second")});
        combo->setGeometry(20, 20, 100, 24);
        combo->show();
        combo->showPopup();
        delete combo;
        settle();
        QVERIFY(form.host.isVisible());
        form.combo->showPopup();
        settle();
        QVERIFY(form.combo->view()->isVisible());
    }

    void transparentCornersStayTransparent()
    {
        Form form(0.95);
        form.view->content()->setStyleSheet(QStringLiteral(
            "QWidget#scaledWindowContent { background:transparent; }"));
        QVERIFY(form.show());
        const QImage image = form.host.grab().toImage();
        QVERIFY(image.hasAlphaChannel());
        QCOMPARE(qAlpha(image.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(image.pixel(image.width() - 1, image.height() - 1)), 0);
    }

    void destroyingHostDestroysContent()
    {
        auto *host = new QWidget;
        auto *view = new ScaledWindowContent(host, 0.90);
        QPointer<QWidget> content(view->content());
        QPointer<QWidget> child(new QLineEdit(view->content()));
        view->resizeContent(QSize(400, 260));
        host->show();
        QVERIFY(QTest::qWaitForWindowExposed(host));
        delete host;
        QVERIFY(content.isNull());
        QVERIFY(child.isNull());
        settle();
    }

    void viewportFileDropReachesEmbeddedChild()
    {
        QWidget host;
        ScaledWindowContent view(&host, 0.90);
        view.content()->setFixedSize(400, 260);
        FileDropTarget target(view.content());
        target.setGeometry(40, 40, 300, 160);
        view.resizeContent(view.content()->size());
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        settle();
        const QPoint point = inputPoint(&view, &target);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(QStringLiteral("D:/rom.img"))});
        QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &enter);
        QVERIFY(enter.isAccepted());
        QDragMoveEvent move(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &move);
        QVERIFY(move.isAccepted());
        QDropEvent drop(QPointF(point), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(target.enterCount, 1);
        QCOMPARE(target.dropCount, 1);
        QCOMPARE(target.files, mime.urls());
        QVERIFY(QLineF(target.dropPosition, QPointF(target.rect().center())).length() <= 1.0);
        QMimeData unsupported;
        unsupported.setText(QStringLiteral("not a file"));
        QDragEnterEvent rejectedEnter(point, Qt::CopyAction, &unsupported, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &rejectedEnter);
        QDragMoveEvent rejectedMove(point, Qt::CopyAction, &unsupported, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &rejectedMove);
        QVERIFY(!rejectedMove.isAccepted());
        QDragLeaveEvent rejectedLeave;
        QApplication::sendEvent(view.viewport(), &rejectedLeave);
        QCOMPARE(target.dropCount, 1);
        target.rejectMove = true;
        QDragEnterEvent blockedEnter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &blockedEnter);
        QDragMoveEvent blockedMove(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &blockedMove);
        QVERIFY(!blockedMove.isAccepted());
        QDragLeaveEvent blockedLeave;
        QApplication::sendEvent(view.viewport(), &blockedLeave);
    }
};

QTEST_MAIN(ScaledWindowContentTests)
#include "scaled-window-content-tests.moc"
