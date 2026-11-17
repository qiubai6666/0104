#include "uihelper.h"
#include "mainmenubutton.h"
#include "widgets/menu-widgets.h"
#include "widgets/device-check-widgets.h"
#include "widgets/wireless-cast-widgets.h"
#include <QEnterEvent>
#include <QFocusEvent>
#include <QtTest>
#include <QFile>
#include <QFontDatabase>
#include <QPainter>
#include <QScopeGuard>
#include <QSvgRenderer>
#include <QVBoxLayout>

namespace {
const QStringList names = {"monitor-smartphone", "wrench", "package-open", "file-down",
    "smartphone", "sliders-horizontal", "message-circle", "power", "panel-right-close",
    "command", "heart", "chevron-left", "chevron-right", "usb", "folder", "package",
    "blocks", "cpu", "zap", "cloud", "hard-drive", "shield", "external", "file", "git-compare"};
const QList<qreal> scales = {1.0, 1.25, 1.5, 1.5625, 1.75, 2.0, 2.5, 3.0};
QImage renderButton(QWidget &button, qreal ratio = 1.0)
{
    QImage image(QSize(qRound(button.width() * ratio), qRound(button.height() * ratio)),
                 QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    button.render(&painter, QPoint(), QRegion(), QWidget::DrawChildren);
    return image;
}
void enterButton(QWidget &button)
{
    QEnterEvent event(QPointF(19, 19), QPointF(19, 19), QPointF(19, 19));
    QCoreApplication::sendEvent(&button, &event);
}
void leaveButton(QWidget &button)
{
    QEvent event(QEvent::Leave);
    QCoreApplication::sendEvent(&button, &event);
}

void prepareButton(MainMenuButton &button, bool dark = false)
{
    QPalette palette = button.palette();
    palette.setColor(QPalette::Window, dark ? QColor(35, 42, 48) : QColor(240, 240, 240));
    button.setPalette(palette);
    button.setFixedSize(38, 38);
    button.setIcon(UIHelper::menuIcon("power", button.devicePixelRatioF()));
    button.setIconSize(QSize(24, 24));
    button.setAttribute(Qt::WA_DontShowOnScreen);
    button.show();
    leaveButton(button);
    auto *animation = button.findChild<QVariantAnimation *>();
    animation->setCurrentTime(animation->duration());
}
QColor strokeColor(const QImage &image)
{
    QColor result(Qt::transparent);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QColor color = image.pixelColor(x, y);
            if (color.alpha() > result.alpha()) result = color;
        }
    return result;
}
QImage alphaMask(const QImage &image)
{
    QImage result(image.size(), QImage::Format_ARGB32);
    result.setDevicePixelRatio(image.devicePixelRatio());
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            result.setPixel(x, y, qRgba(255, 255, 255, qAlpha(image.pixel(x, y))));
    return result;
}

QImage reference(const QString &name, qreal ratio)
{
    QFile file(":/menu-icons/" + name + ".svg");
    if (!file.open(QIODevice::ReadOnly)) return {};
    QByteArray svg = file.readAll();
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    svg.replace("currentColor", dark ? "#dce8ef" : "#385565");
    QSvgRenderer renderer(svg);
    if (!renderer.isValid()) return {};
    // Independent reference: paint at DPR=1, keeping the logical 24px bounds
    // even when the physical storage size must round a fractional pixel.
    const int pixels = qRound(24 * ratio);
    QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        renderer.render(&painter, QRectF(0, 0, 24 * ratio, 24 * ratio));
    }
    image.setDevicePixelRatio(ratio);
    return image;
}

QImage floatingBallReference(const QPixmap &frame, bool dark, bool hovered,
                             FloatingBall::CastState state, int angle, qreal ratio)
{
    QImage image(QSize(qRound(46 * ratio), qRound(46 * ratio)), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor accent = dark ? QColor("#3f8cf2") : AppTheme::Accent;
    painter.setPen(QPen(dark ? QColor(255, 255, 255, 23) : QColor(255, 255, 255, 128), 1));
    painter.setBrush(dark ? QColor(18, 27, 37, 153) : QColor(252, 253, 255, 168));
    painter.drawEllipse(QRectF(0.5, 0.5, 45, 45));
    if (hovered && state != FloatingBall::Loading) {
        painter.setPen(QPen(QColor(accent.red(), accent.green(), accent.blue(), dark ? 140 : 120), 1.6));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(2.8, 2.8, 40.4, 40.4));
    }
    const qreal artWidth = hovered ? 35.0 : 34.0;
    const qreal artHeight = artWidth * 87.0 / 92.0;
    if (state == FloatingBall::Loading) painter.setOpacity(0.55);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawPixmap(QRectF((46 - artWidth) / 2.0, (46 - artHeight) / 2.0, artWidth, artHeight),
                       frame, QRectF(frame.rect()));
    painter.setOpacity(1);
    if (state == FloatingBall::Loading) {
        const QColor amber("#C58A2B");
        painter.setPen(QPen(QColor(amber.red(), amber.green(), amber.blue(), 46), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(3.2, 3.2, 39.6, 39.6));
        painter.setPen(QPen(amber, 2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(QRectF(3.2, 3.2, 39.6, 39.6), angle * 16, 260 * 16);
    }
    if (state == FloatingBall::Streaming) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#22c55e"));
        painter.drawEllipse(QRectF(30, 4, 12, 12));
        painter.setPen(QPen(dark ? QColor(20, 30, 40) : QColor(255, 255, 255), 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(30, 4, 12, 12));
    }
    return image;
}
}
class MenuIconTests : public QObject
{
    Q_OBJECT
private slots:
    void floatingBallPlaybackFollowsVisibility()
    {
        FloatingBall ball;
        auto *movie = ball.findChild<QMovie *>();
        QVERIFY(movie);
        QVERIFY(movie->isValid());
        QVERIFY(!movie->currentPixmap().isNull());
        QCOMPARE(movie->state(), QMovie::NotRunning);
        ball.show();
        QTRY_COMPARE(movie->state(), QMovie::Running);
        QTRY_VERIFY(movie->currentFrameNumber() > 0);
        ball.hide();
        QCOMPARE(movie->state(), QMovie::Paused);
        const int hiddenFrame = movie->currentFrameNumber();
        QTest::qWait(150);
        QCOMPARE(movie->currentFrameNumber(), hiddenFrame);
        ball.show();
        QTRY_COMPARE(movie->state(), QMovie::Running);
        ball.showMinimized();
        QTRY_COMPARE(movie->state(), QMovie::Paused);
        const int minimizedFrame = movie->currentFrameNumber();
        QTest::qWait(150);
        QCOMPARE(movie->currentFrameNumber(), minimizedFrame);
        ball.showNormal();
        QTRY_COMPARE(movie->state(), QMovie::Running);
    }
    void floatingBallFrameCacheIsBoundedAndDpiAware()
    {
        MenuUi::FloatingBallFrameCache cache;
        QMovie movie(QStringLiteral(":/mascot/gengar.gif"));
        QVERIFY(movie.jumpToFrame(0));
        const QPixmap source = movie.currentPixmap();
        const QPixmap first = cache.frame(0, false, source, QSize(46, 46), 1);
        QCOMPARE(cache.frame(0, false, source, QSize(46, 46), 1).cacheKey(), first.cacheKey());
        const QPixmap hover = cache.frame(0, true, source, QSize(46, 46), 1);
        QVERIFY(hover.cacheKey() != first.cacheKey());
        QVERIFY(hover.toImage() != first.toImage());
        for (int frame = 1; frame <= 64; ++frame)
            cache.frame(frame, false, source, QSize(46, 46), 1);
        QVERIFY(cache.frame(0, false, source, QSize(46, 46), 1).cacheKey() != first.cacheKey());
        const QPixmap highDpi = cache.frame(0, false, source, QSize(46, 46), 3);
        QCOMPARE(highDpi.size(), QSize(138, 138));
        QCOMPARE(highDpi.devicePixelRatio(), 3.0);
        for (int frame = 1; frame <= 28; ++frame)
            cache.frame(frame, false, source, QSize(46, 46), 3);
        // Each 138x138 ARGB frame uses 76,176 bytes; 28 exceeds the 2 MiB budget.
        QVERIFY(cache.frame(0, false, source, QSize(46, 46), 3).cacheKey() != highDpi.cacheKey());
        const QPixmap lowDpi = cache.frame(0, false, source, QSize(46, 46), 1);
        QCOMPARE(lowDpi.size(), QSize(46, 46));
        QCOMPARE(lowDpi.toImage(), first.toImage());
        cache.clear();
        QVERIFY(cache.frame(0, false, source, QSize(46, 46), 1).cacheKey() != lowDpi.cacheKey());
    }
    void floatingBallAppearanceMatchesPreviousRendering()
    {
        const QPalette original = QApplication::palette();
        const auto restore = qScopeGuard([&] { QApplication::setPalette(original); });
        FloatingBall ball;
        ball.setAttribute(Qt::WA_DontShowOnScreen);
        ball.show();
        auto *movie = ball.findChild<QMovie *>();
        QVERIFY(movie);
        movie->setPaused(true);
        const qreal ratio = ball.devicePixelRatioF();
        QImage preview(QSize(qRound(46 * ratio) * 6, qRound(46 * ratio) * 2),
                       QImage::Format_ARGB32_Premultiplied);
        preview.fill(QColor("#edf4f7"));
        QPainter previewPainter(&preview);
        for (bool dark : {false, true}) {
            QPalette palette = original;
            palette.setColor(QPalette::Window, dark ? QColor(35, 42, 48) : QColor(240, 240, 240));
            QApplication::setPalette(palette);
            for (bool hovered : {false, true}) {
                if (hovered) enterButton(ball);
                else leaveButton(ball);
                for (auto state : {FloatingBall::Idle, FloatingBall::Loading, FloatingBall::Streaming}) {
                    ball.setCastState(state);
                    ball.spinnerAngle = 75;
                    for (int frame : {0, 5, 10}) {
                        QVERIFY(movie->jumpToFrame(frame));
                        const QImage actual = renderButton(ball, ratio);
                        const QImage expected = floatingBallReference(movie->currentPixmap(), dark, hovered,
                                                                     state, 75, ratio);
                        int maxDifference = 0;
                        for (int y = 0; y < actual.height(); ++y)
                            for (int x = 0; x < actual.width(); ++x) {
                                const QRgb a = actual.pixel(x, y), b = expected.pixel(x, y);
                                maxDifference = qMax(maxDifference, qMax(qAbs(qRed(a) - qRed(b)),
                                    qMax(qAbs(qGreen(a) - qGreen(b)), qMax(qAbs(qBlue(a) - qBlue(b)),
                                                                                       qAbs(qAlpha(a) - qAlpha(b))))));
                            }
                        if (maxDifference > 3 && !qEnvironmentVariable("FLOATING_BALL_PREVIEW").isEmpty()) {
                            actual.save(qEnvironmentVariable("FLOATING_BALL_PREVIEW") + "-actual.png");
                            expected.save(qEnvironmentVariable("FLOATING_BALL_PREVIEW") + "-expected.png");
                        }
                        QVERIFY2(maxDifference <= 3, qPrintable(QString("DPR %1 dark %2 hover %3 state %4 frame %5 max channel difference %6")
                            .arg(ratio).arg(dark).arg(hovered).arg(state).arg(frame).arg(maxDifference)));
                        if (frame == 0) {
                            const int column = int(hovered) * 3 + int(state);
                            previewPainter.drawImage(QPoint(column * actual.width(), int(dark) * actual.height()), actual);
                        }
                    }
                }
            }
        }
        previewPainter.end();
        const QString output = qEnvironmentVariable("FLOATING_BALL_PREVIEW");
        if (!output.isEmpty()) QVERIFY(preview.save(output));
    }
    void completeAtEveryDpi_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<qreal>("ratio");
        for (const auto &name : names)
            for (qreal ratio : scales)
                QTest::newRow(qPrintable(name + "@" + QString::number(ratio))) << name << ratio;
    }
    void completeAtEveryDpi()
    {
        QFETCH(QString, name);
        QFETCH(qreal, ratio);
        const QIcon icon = UIHelper::menuIcon(name, ratio);
        QVERIFY(!icon.isNull());
        const QImage actual = icon.pixmap(QSize(24, 24), ratio).toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QImage expected = reference(name, ratio);
        QVERIFY(!expected.isNull());
        QCOMPARE(actual.size(), expected.size());
        QCOMPARE(actual.devicePixelRatio(), ratio);
        // Compare coverage, including right/bottom strokes; permit raster rounding only.
        int mismatches = 0;
        for (int y = 0; y < actual.height(); ++y)
            for (int x = 0; x < actual.width(); ++x)
                if (qAbs(qAlpha(actual.pixel(x, y)) - qAlpha(expected.pixel(x, y))) > 3)
                    ++mismatches;
        QCOMPARE(mismatches, 0);
    }
    void existingIconRedrawsAfterDpiChange_data()
    {
        QTest::addColumn<QString>("name");
        for (const auto &name : names)
            QTest::newRow(qPrintable(name)) << name;
    }
    void existingIconRedrawsAfterDpiChange()
    {
        QFETCH(QString, name);
        const QIcon icon = UIHelper::menuIcon(name, 1.25);
        // One icon must remain sharp after 1080p -> 4K -> 1366x768 -> 1080p.
        for (qreal ratio : {1.25, 2.5, 768.0 / 864.0, 5.0 / 3.0, 1.25}) {
            const QImage actual = icon.pixmap(QSize(24, 24), ratio).toImage()
                .convertToFormat(QImage::Format_ARGB32_Premultiplied);
            const QImage expected = reference(name, ratio);
            QCOMPARE(actual.size(), expected.size());
            QCOMPARE(actual.devicePixelRatio(), ratio);
            int mismatches = 0;
            for (int y = 0; y < actual.height(); ++y)
                for (int x = 0; x < actual.width(); ++x)
                    if (qAbs(qAlpha(actual.pixel(x, y)) - qAlpha(expected.pixel(x, y))) > 3)
                        ++mismatches;
            QCOMPARE(mismatches, 0);
        }
    }
    void repeatedIconRequestsReuseVectorData()
    {
        const QColor color("#385565");
        const QIcon original = UIHelper::menuIcon("power", color, 1.0);
        QVERIFY(!original.isNull());
        QCOMPARE(UIHelper::menuIcon("power", color, 2.5).cacheKey(), original.cacheKey());
        QColor translucent = color;
        translucent.setAlpha(96);
        // SVG recoloring uses RGB; alpha does not create a different vector.
        QCOMPARE(UIHelper::menuIcon("power", translucent).cacheKey(), original.cacheKey());

        const QIcon recolored = UIHelper::menuIcon("power", QColor("#ff0000"));
        QVERIFY(recolored.cacheKey() != original.cacheKey());
        QCOMPARE(strokeColor(recolored.pixmap(24, 24).toImage()), QColor("#ff0000"));
        const QIcon other = UIHelper::menuIcon("smartphone", color);
        QVERIFY(other.cacheKey() != original.cacheKey());
        QVERIFY(other.pixmap(24, 24).toImage() != original.pixmap(24, 24).toImage());
    }
    void repeatedIconRequestsReusePixmap()
    {
        const QColor color("#385565");
        const QIcon icon = UIHelper::menuIcon("power", color, 1.25);
        const QPixmap first = icon.pixmap(QSize(24, 24), 2.5);
        QCOMPARE(first.size(), QSize(60, 60));
        QCOMPARE(first.cacheKey(), icon.pixmap(QSize(24, 24), 2.5).cacheKey());
        const QIcon duplicate = UIHelper::menuIcon("power", color, 1.0);
        QCOMPARE(first.cacheKey(), duplicate.pixmap(QSize(24, 24), 2.5).cacheKey());
        const QPixmap recolored = UIHelper::menuIcon("power", QColor("#ff0000"))
            .pixmap(QSize(24, 24), 2.5);
        QVERIFY(first.cacheKey() != recolored.cacheKey());
        QCOMPARE(strokeColor(recolored.toImage()), QColor("#ff0000"));
        QVERIFY(UIHelper::menuIcon("missing-icon").isNull());
    }
    void clonedIconRetainsVectorData()
    {
        const QIcon original = UIHelper::menuIcon("power", 1.25);
        QIcon detached = original;
        detached.setIsMask(true);
        QVERIFY(detached.isMask());
        QVERIFY(!original.isMask());
        const QIcon requestedAgain = UIHelper::menuIcon("power", 2.5);
        QVERIFY(!requestedAgain.isMask());
        QCOMPARE(requestedAgain.cacheKey(), original.cacheKey());
        QVERIFY(detached.cacheKey() != original.cacheKey());
        QCOMPARE(detached.pixmap(QSize(24, 24), 2.5).toImage(),
                 original.pixmap(QSize(24, 24), 2.5).toImage());
        QCOMPARE(detached.pixmap(QSize(24, 24), 2.5).size(), QSize(60, 60));
    }
    void paintUsesRequestedDpi()
    {
        const QIcon icon = UIHelper::menuIcon("power", 1.25);
        for (qreal ratio : {1.0, 1.5625, 2.5}) {
            const QSize pixels = QSize(40, 40) * ratio;
            QImage actual(pixels, QImage::Format_ARGB32_Premultiplied);
            actual.setDevicePixelRatio(ratio);
            actual.fill(Qt::transparent);
            {
                QPainter painter(&actual);
                icon.paint(&painter, QRect(8, 8, 24, 24));
            }
            QImage expected(pixels, QImage::Format_ARGB32_Premultiplied);
            expected.setDevicePixelRatio(ratio);
            expected.fill(Qt::transparent);
            {
                QPainter painter(&expected);
                painter.drawImage(QPointF(8, 8), reference("power", ratio));
            }
            QCOMPARE(actual, expected);
        }
    }
    void iconModesKeepNativeAppearance()
    {
        const QIcon icon = UIHelper::menuIcon("power", 1.25);
        for (qreal ratio : {1.25, 2.5}) {
            const QIcon raster(QPixmap::fromImage(reference("power", ratio)));
            for (QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled, QIcon::Active, QIcon::Selected})
                for (QIcon::State state : {QIcon::Off, QIcon::On})
                    QCOMPARE(icon.pixmap(QSize(24, 24), ratio, mode, state).toImage(),
                             raster.pixmap(QSize(24, 24), ratio, mode, state).toImage());
        }
    }
    void hoverTransitionsRetargetWithoutJumping()
    {
        MainMenuButton button;
        prepareButton(button);
        auto *animation = button.findChild<QVariantAnimation *>();
        QVERIFY(animation);
        const QImage resting = renderButton(button);
        QCOMPARE(strokeColor(resting), QColor("#68818e"));
        enterButton(button);
        QCOMPARE(renderButton(button), resting);
        animation->setCurrentTime(animation->duration() / 2);
        const auto midpoint = renderButton(button);
        const int lightness = strokeColor(midpoint).lightness();
        QVERIFY(lightness < QColor("#68818e").lightness());
        QVERIFY(lightness > QColor("#385565").lightness());
        QCOMPARE(alphaMask(midpoint), alphaMask(resting));
        leaveButton(button);
        QCOMPARE(renderButton(button), midpoint);
        animation->setCurrentTime(animation->duration() / 2);
        QVERIFY(strokeColor(renderButton(button)).lightness() > lightness);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(renderButton(button), resting);
        QCOMPARE(button.size(), QSize(38, 38));
    }
    void mouseFocusAndDeselectionLeaveNoOutline()
    {
        MainMenuButton button;
        prepareButton(button);
        auto *animation = button.findChild<QVariantAnimation *>();
        QVERIFY(animation);
        const QImage resting = renderButton(button);
        QFocusEvent mouseFocus(QEvent::FocusIn, Qt::MouseFocusReason);
        QCoreApplication::sendEvent(&button, &mouseFocus);
        QCOMPARE(renderButton(button), resting);
        button.setProperty("menuSelected", true);
        animation->setCurrentTime(animation->duration());
        QVERIFY(renderButton(button) != resting);
        QCOMPARE(alphaMask(renderButton(button)), alphaMask(resting));
        button.setProperty("menuSelected", false);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(renderButton(button), resting);
        QFocusEvent keyboardFocus(QEvent::FocusIn, Qt::TabFocusReason);
        QCoreApplication::sendEvent(&button, &keyboardFocus);
        QVERIFY(renderButton(button) != resting);
        QCoreApplication::sendEvent(&button, &mouseFocus);
        QCOMPARE(renderButton(button), resting);
    }
    void drawerOutlineOnlyFollowsKeyboardNavigation_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void drawerOutlineOnlyFollowsKeyboardNavigation()
    {
        QFETCH(bool, dark);
        const QPalette originalPalette = QApplication::palette();
        const auto restorePalette = qScopeGuard([&] { QApplication::setPalette(originalPalette); });
        QPalette palette = originalPalette;
        palette.setColor(QPalette::Window, dark ? QColor(35, 42, 48) : QColor(240, 240, 240));
        QApplication::setPalette(palette);

        // Helper buttons have no business connections, so clicks cannot run repairs.
        QWidget window;
        window.setAttribute(Qt::WA_DontShowOnScreen);
        auto *layout = new QVBoxLayout(&window);
        const auto buttons = UIHelper::createDrawerButtons(&window, layout, {}, {},
            {QStringLiteral("USB修复"), QStringLiteral("修复TMP")}, 2, QStringLiteral("维护"), {}, false);
        auto *first = buttons.at(0);
        auto *second = buttons.at(1);
        QWidget::setTabOrder(first, second);
        window.resize(296, 336);
        window.show();
        QApplication::setActiveWindow(&window);
        QCoreApplication::processEvents();
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(280, 320));
        first->setFocus(Qt::OtherFocusReason);
        QVERIFY(first->hasFocus());
        leaveButton(*first);
        const QImage firstResting = renderButton(*first);
        second->setFocus(Qt::OtherFocusReason);
        leaveButton(*second);
        const QImage secondResting = renderButton(*second);

        first->setFocus(Qt::MouseFocusReason);
        QCOMPARE(renderButton(*first), firstResting);
        QTest::keyClick(first, Qt::Key_Tab);
        QVERIFY(second->hasFocus());
        QVERIFY(renderButton(*second) != secondResting);
        QTest::keyClick(second, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(first->hasFocus());
        QVERIFY(renderButton(*first) != firstResting);

        // Clicking the already focused button must remove the retained outline.
        QTest::mouseClick(first, Qt::LeftButton);
        leaveButton(*first);
        QVERIFY(first->hasFocus());
        QCOMPARE(renderButton(*first), firstResting);
        QTest::keyClick(first, Qt::Key_Tab);
        QVERIFY(second->hasFocus());
        QVERIFY(renderButton(*second) != secondResting);

        first->setFocus(Qt::ShortcutFocusReason);
        QVERIFY(renderButton(*first) != firstResting);
        second->setFocus(Qt::OtherFocusReason);
        QCOMPARE(renderButton(*first), firstResting);
        first->setFocus(Qt::PopupFocusReason);
        QVERIFY(renderButton(*first) != firstResting);
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(280, 320));
        QCOMPARE(renderButton(*first), firstResting);
        second->setFocus(Qt::OtherFocusReason);
        // Hiding a focused page can synthesize TabFocusReason without a key.
        first->setFocus(Qt::TabFocusReason);
        QCOMPARE(renderButton(*first), firstResting);
        window.hide();
        window.show();
        QApplication::setActiveWindow(&window);
        leaveButton(*first);
        QCOMPARE(renderButton(*first), firstResting);
    }
    void sharedButtonOutlinesFollowActualInput_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<QString>("kind");
        for (bool dark : {false, true})
            for (const auto &kind : {"primary", "outline", "text", "close", "row", "cast", "info", "select", "option", "wireless-card", "wireless-help", "wireless-ghost"})
                QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(dark ? "dark" : "light", kind)))
                    << dark << QString::fromLatin1(kind);
    }
    void sharedButtonOutlinesFollowActualInput()
    {
        QFETCH(bool, dark);
        QFETCH(QString, kind);
        const QPalette originalPalette = QApplication::palette();
        const auto restorePalette = qScopeGuard([&] { QApplication::setPalette(originalPalette); });
        QPalette palette = originalPalette;
        palette.setColor(QPalette::Window, dark ? QColor(35, 42, 48) : QColor(240, 240, 240));
        QApplication::setPalette(palette);
        QWidget window;
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(240, 180);
        QPushButton *button = nullptr;
        if (kind == "row" || kind == "cast") {
            button = new MenuUi::RowButton(&window);
            button->setProperty("castCard", kind == "cast");
        } else if (kind == "info") {
            button = new DeviceCheckUi::InfoLinkButton(&window);
        } else if (kind == "select") {
            button = new DeviceCheckUi::SelectButton(UIHelper::menuIcon("power"), &window);
        } else if (kind == "option") {
            auto *option = new DeviceCheckUi::RebootOptionButton(QStringLiteral("重启到系统"),
                UIHelper::menuIcon("power"), UIHelper::menuIcon("check"), &window);
            option->setSelected(true);
            button = option;
        } else if (kind == "wireless-card" || kind == "wireless-help") {
            button = WirelessCastUi::makeCardButton(&window, QStringLiteral("wirelessCard"),
                QStringLiteral("help-circle"), QStringLiteral("操作"), QStringLiteral("说明"),
                kind == "wireless-help");
        } else if (kind == "wireless-ghost") {
            button = WirelessCastUi::makeGhostButton(&window, QStringLiteral("操作"), QStringLiteral("wirelessGhost"));
        } else {
            button = new QPushButton(QStringLiteral("操作"), &window);
            button->setStyleSheet(kind == "primary" ? AppTheme::primaryButtonStyle() :
                kind == "outline" ? AppTheme::outlineButtonStyle() :
                kind == "close" ? AppTheme::sheetCloseStyle() : AppTheme::textButtonStyle());
        }
        UIHelper::enableKeyboardFocusOutline(button);
        button->setGeometry(10, 10, 180, 44);
        QPushButton other(QStringLiteral("其他"), &window);
        other.setGeometry(10, 70, 180, 30);
        QWidget::setTabOrder(&other, button);
        window.show();
        QApplication::setActiveWindow(&window);
        QCoreApplication::processEvents();
        QTest::mouseClick(button, Qt::LeftButton);
        leaveButton(*button);
        const QImage resting = renderButton(*button);
        other.setFocus(Qt::OtherFocusReason);
        button->setFocus(Qt::TabFocusReason);
        QCOMPARE(renderButton(*button), resting);

        other.setFocus(Qt::OtherFocusReason);
        QTest::keyClick(&other, Qt::Key_Tab);
        QVERIFY(button->hasFocus());
        QVERIFY(renderButton(*button) != resting);
        QTest::mouseClick(button, Qt::LeftButton);
        leaveButton(*button);
        QCOMPARE(renderButton(*button), resting);

        QTest::keyClick(button, Qt::Key_Tab);
        QTest::keyClick(&other, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(button->hasFocus());
        QVERIFY(renderButton(*button) != resting);
        // Clicking blank space clears a ring even if the button keeps focus.
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(220, 160));
        leaveButton(*button);
        QCOMPARE(renderButton(*button), resting);
    }
    void selectionAndHoverRemainIndependent()
    {
        MainMenuButton button;
        prepareButton(button);
        auto *animation = button.findChild<QVariantAnimation *>();
        QVERIFY(animation);
        button.setProperty("menuSelected", true);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(strokeColor(renderButton(button)), QColor("#193f55"));
        enterButton(button);
        leaveButton(button);
        QCOMPARE(strokeColor(renderButton(button)), QColor("#193f55"));
        enterButton(button);
        button.setProperty("menuSelected", false);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(strokeColor(renderButton(button)), QColor("#385565"));
        button.hide();
        QCOMPARE(strokeColor(renderButton(button)), QColor("#68818e"));
    }
    void themedHoverClearsWhenDisabled_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void themedHoverClearsWhenDisabled()
    {
        QFETCH(bool, dark);
        MainMenuButton button;
        prepareButton(button, dark);
        auto *animation = button.findChild<QVariantAnimation *>();
        QVERIFY(animation);
        const QImage resting = renderButton(button);
        enterButton(button);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(strokeColor(renderButton(button)), QColor(dark ? "#cedde6" : "#385565"));
        button.setProperty("menuSelected", true);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(strokeColor(renderButton(button)), QColor(dark ? "#f4faff" : "#193f55"));
        button.setEnabled(false);
        QCOMPARE(strokeColor(renderButton(button)), QColor(dark ? "#556772" : "#9baab2"));
        QCOMPARE(alphaMask(renderButton(button)), alphaMask(resting));
        QCOMPARE(animation->state(), QAbstractAnimation::Stopped);
    }
    void pressAndDirectClickUseColorOnly()
    {
        MainMenuButton button;
        prepareButton(button);
        button.setProperty("menuDirectAction", true);
        auto *animation = button.findChild<QVariantAnimation *>();
        auto *feedback = button.findChild<QTimer *>();
        QVERIFY(animation);
        QVERIFY(feedback);
        const QImage resting = renderButton(button);
        QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, QPoint(19, 19));
        animation->setCurrentTime(animation->duration());
        QCOMPARE(strokeColor(renderButton(button)), QColor("#0d2939"));
        QCOMPARE(alphaMask(renderButton(button)), alphaMask(resting));
        QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier, QPoint(19, 19));
        QVERIFY(feedback->isActive());
        animation->setCurrentTime(animation->duration());
        QCOMPARE(strokeColor(renderButton(button)), QColor("#193f55"));
        QVERIFY(!button.property("menuSelected").toBool());
        // Simulate expiry deterministically, without depending on wall-clock timing.
        feedback->stop();
        QVERIFY(QMetaObject::invokeMethod(feedback, "timeout", Qt::DirectConnection));
        animation->setCurrentTime(animation->duration());
        leaveButton(button);
        animation->setCurrentTime(animation->duration());
        QCOMPARE(renderButton(button), resting);
        button.click();
        QVERIFY(feedback->isActive());
        button.hide();
        QVERIFY(!feedback->isActive());
        QCOMPARE(renderButton(button), resting);
    }
    void spinnerTintPreservesPartialAlpha()
    {
        MainMenuButton button;
        prepareButton(button);
        QPixmap source(24, 24);
        source.fill(Qt::transparent);
        {
            QPainter painter(&source);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(QColor(44, 62, 80, 45), 2.5));
            painter.drawEllipse(QRectF(3, 3, 18, 18));
            painter.setPen(QPen(QColor("#2c3e50"), 2.5));
            painter.drawArc(QRectF(3, 3, 18, 18), 0, 260 * 16);
        }
        button.setIcon(QIcon(source));
        const QImage resting = renderButton(button);
        button.setProperty("menuSelected", true);
        auto *animation = button.findChild<QVariantAnimation *>();
        animation->setCurrentTime(animation->duration());
        const QImage selected = renderButton(button);
        QCOMPARE(alphaMask(selected), alphaMask(resting));
        QCOMPARE(strokeColor(selected), QColor("#193f55"));
    }
    void buttonIconsCompleteAtCurrentDpi_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("state");
        for (const auto &name : names)
            for (const auto &state : {"resting", "hovered", "selected", "pressed", "disabled"})
                QTest::newRow(qPrintable(name + "-" + state)) << name << QString(state);
    }
    void buttonIconsCompleteAtCurrentDpi()
    {
        QFETCH(QString, name);
        QFETCH(QString, state);
        MainMenuButton button;
        prepareButton(button);
        const qreal ratio = button.devicePixelRatioF();
        button.setIcon(UIHelper::menuIcon(name, ratio));
        if (state == "hovered") enterButton(button);
        if (state == "selected") button.setProperty("menuSelected", true);
        if (state == "pressed") QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, QPoint(19, 19));
        if (state == "disabled") button.setEnabled(false);
        auto *animation = button.findChild<QVariantAnimation *>();
        animation->setCurrentTime(animation->duration());
        const QImage actual = renderButton(button, ratio);
        QImage expected(actual.size(), QImage::Format_ARGB32_Premultiplied);
        expected.setDevicePixelRatio(ratio);
        expected.fill(Qt::transparent);
        {
            QPainter painter(&expected);
            painter.drawImage(QPointF(7, 7), reference(name, ratio));
        }
        int mismatches = 0;
        for (int y = 0; y < actual.height(); ++y)
            for (int x = 0; x < actual.width(); ++x)
                if (qAbs(qAlpha(actual.pixel(x, y)) - qAlpha(expected.pixel(x, y))) > 3)
                    ++mismatches;
        QCOMPARE(mismatches, 0);
    }
    void floatingSurfaceOutline_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<bool>("capsule");
        QTest::addColumn<qreal>("ratio");
        for (bool dark : {false, true})
            for (bool capsule : {false, true})
                for (qreal ratio : scales)
                    QTest::newRow(qPrintable(QString("%1-%2@%3")
                        .arg(dark ? "dark" : "light", capsule ? "capsule" : "drawer")
                        .arg(ratio))) << dark << capsule << ratio;
    }
    void floatingSurfaceOutline()
    {
        QFETCH(bool, dark);
        QFETCH(bool, capsule);
        QFETCH(qreal, ratio);
        const QPalette originalPalette = QApplication::palette();
        QPalette palette = originalPalette;
        palette.setColor(QPalette::Window, dark ? QColor(35, 42, 48) : QColor(240, 240, 240));
        QApplication::setPalette(palette);
        QWidget window;
        window.setAttribute(Qt::WA_DontShowOnScreen);
        UIHelper::applyFloatingSurface(&window, capsule);
        if (capsule) window.setFixedSize(48, 372);
        const QSize pixelSize(qRound(window.width() * ratio), qRound(window.height() * ratio));
        QImage actual(pixelSize, QImage::Format_ARGB32_Premultiplied);
        actual.setDevicePixelRatio(ratio);
        actual.fill(Qt::transparent);
        {
            QPainter painter(&actual);
            window.render(&painter);
        }
        QApplication::setPalette(originalPalette);

        // Independent raster reference: the capsule keeps its original outline;
        // only the 28px drawers receive the clearer 1.5px blue-grey outline.
        QImage expected(pixelSize, QImage::Format_ARGB32_Premultiplied);
        expected.setDevicePixelRatio(ratio);
        expected.fill(Qt::transparent);
        QColor fill = capsule ? (dark ? QColor(39, 56, 64) : QColor(195, 219, 228))
                              : (dark ? QColor(35, 42, 48) : QColor(255, 255, 255));
        fill.setAlpha(capsule ? 102 : 184);
        const QColor border = capsule
            ? (dark ? QColor(255, 255, 255, 32) : QColor(255, 255, 255, 180))
            : (dark ? QColor(156, 193, 214, 160) : QColor(105, 142, 162, 180));
        const qreal inset = capsule ? .5 : .75;
        const qreal radius = capsule ? 24 : 28;
        {
            QPainter painter(&expected);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(fill);
            painter.setPen(QPen(border, capsule ? 1.0 : 1.5));
            painter.drawRoundedRect(QRectF(QPointF(), QSizeF(window.size()))
                .adjusted(inset, inset, -inset, -inset), radius, radius);
        }
        QCOMPARE(actual, expected);
        QCOMPARE(actual.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(actual.pixelColor(actual.width() / 2, actual.height() / 2).alpha(), fill.alpha());
        QCOMPARE(window.property("surfaceRadius").toInt(), capsule ? 24 : 28);
        QCOMPARE(window.property("surfaceOpacity").toDouble(), capsule ? .4 : .72);
        if (!capsule) QCOMPARE(window.size(), QSize(296, 336));
    }
    void cleanupTestCase()
    {
        const QString output = qEnvironmentVariable("MENU_ICON_PREVIEW");
        if (output.isEmpty()) return;
        QImage sheet(810, 70 + scales.size() * 112, QImage::Format_ARGB32_Premultiplied);
        sheet.fill(QColor("#edf4f7"));
        QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/segoeui.ttf"));
        QPainter painter(&sheet);
        painter.setFont(QFont(QStringLiteral("Segoe UI"), 11));
        painter.setPen(QColor("#385565"));
        painter.drawText(18, 24, "OrangeTools: actual menuIcon output / 24 icons / 8 DPI scales");
        for (int row = 0; row < scales.size(); ++row) {
            const qreal ratio = scales[row];
            painter.drawText(18, 60 + row * 112, QString::number(ratio * 100) + "%");
            for (int col = 0; col < names.size(); ++col) {
                QImage icon = UIHelper::menuIcon(names[col], ratio).pixmap(QSize(24, 24), ratio).toImage();
                // Enlarged to expose any missing strokes; source is the production helper.
                painter.drawImage(QRect(18 + col * 88, 70 + row * 112, 72, 72), icon);
            }
        }
        painter.end();
        QVERIFY(sheet.save(output));
    }
};
QTEST_MAIN(MenuIconTests)
#include "menuicontests.moc"

