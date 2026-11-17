#ifndef MENU_WIDGETS_H
#define MENU_WIDGETS_H

#include "../uihelper.h"
#include "status-pill.h"
#include "../../app/apptheme.h"
#include "../../app/version.h"
#include <QApplication>
#include <QCache>
#include <QEnterEvent>
#include <QHideEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QMovie>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShowEvent>
#include <functional>

namespace MenuUi {
inline void setStyleSheetIfChanged(QWidget *widget, const QString &style)
{
    if (widget->styleSheet() != style) widget->setStyleSheet(style);
}

// 控制中心行按钮：图标与文字由兄弟 QLabel 渲染（投屏 spinner/状态需要独立刷新），
// 按钮本体只负责点击区域、底色与选中描边，因此不绘制 QIcon 内容。
class RowButton : public QPushButton
{
public:
    explicit RowButton(QWidget *parent = nullptr) : QPushButton(parent)
    {
        UIHelper::enableKeyboardFocusOutline(this);
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        if (property("castCard").toBool()) {
            paintCastCard();
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const bool keyboardFocus = hasFocus() && property("keyboardFocusVisible").toBool();
        const QColor accent = dark ? QColor(63, 140, 242) : AppTheme::Accent;
        QColor background = Qt::transparent;
        if (property("menuSelected").toBool() && isEnabled())
            background = dark ? QColor(63, 140, 242, 34) : AppTheme::withAlpha(AppTheme::Accent, 26);
        else if (isDown() && isEnabled()) background = dark ? QColor(66, 97, 110, 200) : QColor(206, 228, 238, 230);
        else if ((underMouse() || keyboardFocus) && isEnabled()) background = dark ? QColor(74, 98, 114, 128) : QColor(212, 230, 237, 128);
        if (background.alpha()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(background);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 14, 14);
        }
        if ((underMouse() || keyboardFocus || property("menuSelected").toBool()) && isEnabled()) {
            painter.setPen(QPen(keyboardFocus ? (dark ? QColor("#8fc0f5") : AppTheme::AccentStrong) : accent,
                                keyboardFocus ? 1.5 : 1.1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 14, 14);
        }
    }

private:
    void paintCastCard()
    {
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const QString tone = property("castTone").toString();
        QColor top;
        QColor bottom;
        QColor border;
        if (tone == QStringLiteral("pending")) {
            top = dark ? QColor("#33301f") : QColor("#FBF8F1");
            bottom = dark ? QColor("#26303a") : QColor("#F4F8FB");
            border = dark ? QColor(226, 154, 45, 64) : QColor(210, 139, 34, 61);
        } else if (tone == QStringLiteral("live")) {
            top = dark ? QColor("#1f332a") : QColor("#F3FAF7");
            bottom = dark ? QColor("#24333c") : QColor("#F1F8FB");
            border = dark ? QColor(69, 181, 126, 64) : QColor(28, 157, 91, 56);
        } else {
            top = dark ? QColor("#263543") : QColor("#F4F9FD");
            bottom = dark ? QColor("#212e39") : QColor("#F8FBFD");
            border = dark ? QColor(146, 166, 181, 46) : QColor(113, 149, 173, 36);
        }
        const QColor hoverBorder = dark ? QColor(63, 140, 242, 110) : QColor(47, 126, 235, 64);
        const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QLinearGradient gradient(card.topLeft(), card.bottomRight());
        gradient.setColorAt(0.0, top);
        gradient.setColorAt(0.56, dark ? bottom.lighter(104) : QColor("#EEF5FA"));
        gradient.setColorAt(1.0, bottom);
        painter.setPen(QPen(underMouse() && isEnabled() ? hoverBorder : border, 1.0));
        painter.setBrush(gradient);
        painter.drawRoundedRect(card, 14, 14);

        QPainterPath clip;
        clip.addRoundedRect(card, 14, 14);
        painter.save();
        painter.setClipPath(clip);
        painter.setPen(QPen(QColor(255, 255, 255, dark ? 26 : 235), 1.0));
        painter.drawLine(QPointF(card.left() + 12, card.top() + 1.2),
                         QPointF(card.right() - 12, card.top() + 1.2));
        if (isDown()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(AppTheme::withAlpha(AppTheme::Accent, dark ? 26 : 12));
            painter.drawRect(card);
        }
        painter.restore();
        if (hasFocus() && property("keyboardFocusVisible").toBool() && isEnabled()) {
            painter.setPen(QPen(dark ? QColor("#8fc0f5") : AppTheme::AccentStrong, 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(2, 2, -2, -2), 12, 12);
        }
    }
};

inline QPixmap rotatedChevron(const QColor &color, qreal ratio, int angle)
{
    const qreal dpr = qMax<qreal>(1.0, ratio);
    QPixmap pixmap(qRound(14 * dpr), qRound(14 * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(7, 7);
    painter.rotate(angle);
    painter.translate(-7, -7);
    UIHelper::menuIcon(QStringLiteral("chevron-right"), color, dpr)
        .paint(&painter, QRect(0, 0, 14, 14));
    painter.end();
    return pixmap;
}

// 功能 tile：把图标与文字合成为一张 DPI 感知位图，保持预览稿“图标在左、文字在右”的观感，
// 同时按钮仍保留 tooltip/accessibleName 与原 objectName。
inline QIcon tileIcon(const QString &iconName, const QString &label, qreal ratio)
{
    const qreal dpr = qMax<qreal>(1.0, ratio);
    const int width = 128, height = 68;
    QPixmap pixmap(qRound(width * dpr), qRound(height * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;

    const QRectF well(11, 19, 30, 30);
    QPainterPath wellPath;
    wellPath.addRoundedRect(well, 9, 9);
    QLinearGradient wellFill(well.topLeft(), well.bottomRight());
    wellFill.setColorAt(0, dark ? QColor("#2c3c49") : QColor("#FFFFFF"));
    wellFill.setColorAt(1, dark ? QColor("#263541") : QColor("#EEF5FA"));
    painter.fillPath(wellPath, wellFill);
    painter.setPen(QPen(dark ? QColor(146, 166, 181, 40) : QColor(110, 148, 173, 33), 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(wellPath);
    UIHelper::menuIcon(iconName, QColor(dark ? "#6fa6cc" : "#4B7E9E"), dpr)
        .paint(&painter, QRect(18, 26, 16, 16));

    painter.setPen(QColor(dark ? "#dbe6ee" : "#3C5568"));
    QFont font(QStringLiteral("Microsoft YaHei"));
    font.setPixelSize(12);
    font.setWeight(QFont::Medium);
    painter.setFont(font);
    painter.drawText(QRect(50, 0, width - 58, height), Qt::AlignLeft | Qt::AlignVCenter, label);
    painter.end();
    return QIcon(pixmap);
}

// 目标行尾部锁图标：投屏中替代 chevron，提示目标已被锁定。
inline QPixmap lockPixmap(const QColor &color, qreal ratio)
{
    const qreal dpr = qMax<qreal>(1.0, ratio);
    QPixmap pixmap(qRound(14 * dpr), qRound(14 * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    QPainterPath shackle;
    shackle.moveTo(4.5, 6.2);
    shackle.lineTo(4.5, 5.1);
    shackle.cubicTo(4.5, 2.7, 9.5, 2.7, 9.5, 5.1);
    shackle.lineTo(9.5, 6.2);
    painter.drawPath(shackle);
    painter.drawRoundedRect(QRectF(3.2, 6.1, 7.6, 5.4), 1.8, 1.8);
    painter.end();
    return pixmap;
}

inline QString castWellStyle(const QString &tone, bool dark)
{
    QColor top;
    QColor bottom;
    QColor border;
    if (tone == QStringLiteral("pending")) {
        top = dark ? QColor("#342f21") : QColor("#FFFFFF");
        bottom = dark ? QColor("#2b3027") : QColor("#FDF6E9");
        border = dark ? QColor(226, 154, 45, 48) : QColor(210, 139, 34, 46);
    } else if (tone == QStringLiteral("live")) {
        top = dark ? QColor("#24362e") : QColor("#FFFFFF");
        bottom = dark ? QColor("#22332f") : QColor("#EDF9F3");
        border = dark ? QColor(69, 181, 126, 48) : QColor(28, 157, 91, 36);
    } else {
        top = dark ? QColor("#2d3d4a") : QColor("#FFFFFF");
        bottom = dark ? QColor("#27343f") : QColor("#EEF6FC");
        border = dark ? QColor(146, 166, 181, 44) : QColor(108, 147, 173, 41);
    }
    return QStringLiteral(
        "background:qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 %1, stop:1 %2);"
        " border:1px solid %3; border-radius:9px;")
        .arg(top.name(), bottom.name(),
             QStringLiteral("rgba(%1,%2,%3,%4)").arg(border.red()).arg(border.green())
                 .arg(border.blue()).arg(border.alpha()));
}

// 控制中心各页的默认标签样式。原先挂在面板上，会连同子页一起改写颜色与字族，
// 使内嵌页 setPalette/setFont 设置的颜色层次失效；改为只挂到需要它的页面。
inline void applyPanelLabelStyle(QWidget *page, bool dark)
{
    if (!page) return;
    page->setStyleSheet(QStringLiteral(
        "QLabel {background:transparent; color:%1; font-family:'Segoe UI','Microsoft YaHei';}")
        .arg(dark ? QStringLiteral("#e9edf3") : AppTheme::Text.name()));
}

inline bool panelIsDark()
{
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

class FloatingBallFrameCache
{
public:
    void clear() { frames.clear(); }

    QPixmap frame(int frameNumber, bool hovered, const QPixmap &source,
                  const QSize &logicalSize, qreal ratio)
    {
        const QSize pixels(qRound(logicalSize.width() * ratio),
                           qRound(logicalSize.height() * ratio));
        if (pixels != pixelSize || !qFuzzyCompare(ratio, cachedRatio)) {
            frames.clear();
            pixelSize = pixels;
            cachedRatio = ratio;
            // At most 64 rendered frames, and at most 2 MiB at high DPI.
            const qint64 bytes = qint64(pixels.width()) * pixels.height() * 4;
            frames.setMaxCost(int(qMin<qint64>(2 * 1024 * 1024, bytes * 64)));
        }
        const QPair<int, bool> key(frameNumber, hovered);
        if (const auto cached = frames.object(key)) return *cached;
        QPixmap result(pixels);
        result.setDevicePixelRatio(ratio);
        result.fill(Qt::transparent);
        {
            QPainter painter(&result);
            painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            const qreal width = hovered ? 35.0 : 34.0;
            const qreal height = width * 87.0 / 92.0;
            const QRectF target((logicalSize.width() - width) / 2.0,
                                (logicalSize.height() - height) / 2.0, width, height);
            painter.drawPixmap(target, source, QRectF(source.rect()));
        }
        const qint64 bytes = qint64(pixels.width()) * pixels.height() * 4;
        if (bytes > 0 && bytes <= frames.maxCost())
            frames.insert(key, new QPixmap(result), int(bytes));
        return result;
    }

private:
    QCache<QPair<int, bool>, QPixmap> frames;
    QSize pixelSize;
    qreal cachedRatio = 0;
};

} // namespace MenuUi

// 主入口悬浮球：浅玻璃外壳内可见时播放 Gengar 动画；悬停加内圈蓝环，
// 投屏启动中压暗动画并叠加琥珀进度环，流式中显示绿色徽标。
// 点击由 MenuWidget 接管面板显隐。
// 定义在全局作用域，与 menuwidget.h 中的前置声明（成员 ball）保持同一类型。
class FloatingBall : public QWidget
{
public:
    enum CastState { Idle, Loading, Streaming };

    FloatingBall()
        : mascot(new QMovie(QStringLiteral(":/mascot/gengar.gif"), QByteArrayLiteral("gif"), this))
    {
        // Qt::Tool：悬浮球不占用任务栏图标，主菜单单独保留任务栏入口。
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                       Qt::Tool);
        setAttribute(Qt::WA_TranslucentBackground);
        // 应用存活锚点：面板不承担 QuitOnClose，由悬浮球保持事件循环。
        setAttribute(Qt::WA_QuitOnClose);
        setFixedSize(46, 46);
        setWindowTitle(APP_NAME);
        setCursor(Qt::PointingHandCursor);
        mascot->setCacheMode(QMovie::CacheAll);
        connect(mascot, &QMovie::frameChanged, this, [this] { update(); });
        // Decode the initial frame while hidden; playback begins on show.
        // Missing qgif support keeps the shell and command icon fallback.
        if (mascot->isValid()) mascot->jumpToFrame(0);
    }

    void setCastState(CastState value)
    {
        if (castState == value) return;
        castState = value;
        update();
    }

    int spinnerAngle = 0;
    std::function<void()> activated;

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updatePlayback();
    }
    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updatePlayback();
    }
    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::WindowStateChange) updatePlayback();
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
            shell = QPixmap();
            frameCache.clear();
            update();
        }
    }
    void enterEvent(QEnterEvent *) override
    {
        hovered = true;
        update();
    }
    void leaveEvent(QEvent *) override
    {
        hovered = false;
        update();
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        pressed = event->button() == Qt::LeftButton;
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (pressed && event->button() == Qt::LeftButton && rect().contains(event->pos()) && activated)
            activated();
        pressed = false;
        event->accept();
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
        const QColor accent = dark ? QColor("#3f8cf2") : AppTheme::Accent;
        const qreal ratio = painter.device()->devicePixelRatioF();
        const bool ringVisible = hovered && castState != Loading;
        if (shell.isNull() || shellDark != dark || shellRing != ringVisible
            || !qFuzzyCompare(shell.devicePixelRatioF(), ratio)
            || shell.size() != QSize(qRound(width() * ratio), qRound(height() * ratio))) {
            shell = QPixmap(qRound(width() * ratio), qRound(height() * ratio));
            shell.setDevicePixelRatio(ratio);
            shell.fill(Qt::transparent);
            shellDark = dark;
            shellRing = ringVisible;
            QPainter shellPainter(&shell);
            shellPainter.setRenderHint(QPainter::Antialiasing);
            shellPainter.setPen(QPen(dark ? QColor(255, 255, 255, 23) : QColor(255, 255, 255, 128), 1.0));
            shellPainter.setBrush(dark ? QColor(18, 27, 37, 153) : QColor(252, 253, 255, 168));
            shellPainter.drawEllipse(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));
            if (ringVisible) {
                shellPainter.setPen(QPen(QColor(accent.red(), accent.green(), accent.blue(),
                                               dark ? 140 : 120), 1.6));
                shellPainter.setBrush(Qt::NoBrush);
                shellPainter.drawEllipse(QRectF(rect()).adjusted(2.8, 2.8, -2.8, -2.8));
            }
        }
        painter.drawPixmap(QPointF(), shell);
        const QPixmap frame = mascot->currentPixmap();
        if (!frame.isNull()) {
            if (castState == Loading)
                painter.setOpacity(0.55);
            painter.drawPixmap(QPointF(), frameCache.frame(mascot->currentFrameNumber(), hovered,
                                                          frame, size(), ratio));
            painter.setOpacity(1.0);
        } else {
            const QRectF iconRect((width() - 22) / 2.0, (height() - 22) / 2.0, 22, 22);
            UIHelper::menuIcon(QStringLiteral("command"), accent, devicePixelRatioF())
                .paint(&painter, iconRect.toRect());
        }

        if (castState == Loading) {
            const QColor amber("#C58A2B");
            const QRectF ring = QRectF(rect()).adjusted(3.2, 3.2, -3.2, -3.2);
            painter.setPen(QPen(QColor(amber.red(), amber.green(), amber.blue(), 46), 2.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(ring);
            painter.setPen(QPen(amber, 2.0, Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(ring, spinnerAngle * 16, 260 * 16);
        }
        if (castState == Streaming) {
            const QRectF badge(width() - 16, 4, 12, 12);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#22c55e"));
            painter.drawEllipse(badge);
            painter.setPen(QPen(dark ? QColor(20, 30, 40) : QColor(255, 255, 255), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(badge);
        }
    }

private:
    void updatePlayback()
    {
        if (isVisible() && !isMinimized()) {
            if (mascot->state() == QMovie::NotRunning && mascot->isValid()) mascot->start();
            else if (mascot->state() == QMovie::Paused) mascot->setPaused(false);
        } else if (mascot->state() == QMovie::Running) {
            mascot->setPaused(true);
        }
    }

    MenuUi::FloatingBallFrameCache frameCache;
    QPixmap shell;
    bool shellDark = false;
    bool shellRing = false;
    CastState castState = Idle;
    bool pressed = false;
    bool hovered = false;
    QMovie *mascot = nullptr;
};

#endif // MENU_WIDGETS_H
