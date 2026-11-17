#include "uihelper.h"
#include "../app/apptheme.h"
#include <QAbstractButton>
#include <QPushButton>
#include <QVBoxLayout>
#include <QScreen>
#include <QGuiApplication>
#include <QApplication>
#include <QPainter>
#include <QEvent>
#include <QFocusEvent>
#include <QPointer>
#include <QFile>
#include <QLabel>
#include <QGridLayout>
#include <QCryptographicHash>
#include <QCache>
#include <QIconEngine>
#include <QPixmapCache>
#include <QStyle>
#include <QStyleOption>
#include <QSvgRenderer>
#include <algorithm>
#include <utility>

namespace {
class MenuSvgIconEngine final : public QIconEngine
{
public:
    explicit MenuSvgIconEngine(const QByteArray &svg)
        : m_svg(svg), m_cacheId(QString::fromLatin1(
              QCryptographicHash::hash(svg, QCryptographicHash::Sha256).toHex())) {}

    QIconEngine *clone() const override { return new MenuSvgIconEngine(*this); }
    QString key() const override { return QStringLiteral("OrangeToolsMenuSvg"); }
    bool isNull() override { return m_svg.isEmpty(); }

    QSize actualSize(const QSize &size, QIcon::Mode, QIcon::State) override
    {
        return QSize(24, 24).scaled(size, Qt::KeepAspectRatio);
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        if (size.isEmpty()) return {};
        if (!qIsFinite(scale) || scale <= 0) scale = 1.0;
        const QSize logicalSize = actualSize(size, mode, state);
        const QString cacheKey = QStringLiteral("orangetools-menu-svg:%1:%2x%3:%4:%5:%6:%7:%8")
            .arg(m_cacheId).arg(logicalSize.width()).arg(logicalSize.height())
            .arg(QString::number(scale, 'g', 17)).arg(int(mode)).arg(int(state))
            .arg(QApplication::palette().cacheKey())
            .arg(quintptr(QApplication::style()), 0, 16);
        QPixmap result;
        if (QPixmapCache::find(cacheKey, &result)) return result;
        result = QPixmap(logicalSize * scale);
        result.setDevicePixelRatio(scale);
        result.fill(Qt::transparent);
        {
            QSvgRenderer renderer(m_svg);
            QPainter painter(&result);
            painter.setRenderHint(QPainter::Antialiasing);
            // Keep exact logical bounds when fractional DPR rounds storage pixels.
            renderer.render(&painter, QRectF(QPointF(), QSizeF(logicalSize)));
        }
        if (mode != QIcon::Normal) {
            QStyleOption option;
            option.palette = QApplication::palette();
            result = QApplication::style()->generatedIconPixmap(mode, result, &option);
            result.setDevicePixelRatio(scale);
        }
        // Qt's global pixmap cache is bounded and evicts old sizes and DPI variants.
        QPixmapCache::insert(cacheKey, result);
        return result;
    }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode,
               QIcon::State state) override
    {
        const qreal scale = painter->device()->devicePixelRatioF();
        painter->drawPixmap(rect.topLeft(), scaledPixmap(rect.size(), mode, state, scale));
    }

private:
    QByteArray m_svg;
    QString m_cacheId;
};

class KeyboardFocusOutline final : public QObject
{
public:
    KeyboardFocusOutline() : QObject(qApp)
    {
        qApp->installEventFilter(this);
    }

    void addButton(QPushButton *button)
    {
        if (button->property("keyboardFocusVisible").isValid()) return;
        button->setProperty("keyboardFocusVisible", false);
        buttons.append(button);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        bool visible = false;
        switch (event->type()) {
        case QEvent::KeyPress:
        case QEvent::Shortcut:
            keyboardInput = true;
            return false;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::TouchBegin:
            keyboardInput = false;
            buttons.removeIf([](const auto &button) { return button.isNull(); });
            for (const auto &button : std::as_const(buttons))
                setVisible(button, false);
            return false;
        case QEvent::FocusIn: {
            const auto reason = static_cast<QFocusEvent *>(event)->reason();
            visible = keyboardInput && reason != Qt::MouseFocusReason;
            break;
        }
        case QEvent::FocusOut:
        case QEvent::Hide:
            break;
        default:
            return false;
        }
        auto *button = qobject_cast<QPushButton *>(object);
        if (button && button->property("keyboardFocusVisible").isValid())
            setVisible(button, visible);
        return false;
    }

private:
    static void setVisible(QPushButton *button, bool visible)
    {
        if (button->property("keyboardFocusVisible").toBool() != visible) {
            button->setProperty("keyboardFocusVisible", visible);
            button->style()->unpolish(button);
            button->style()->polish(button);
            button->update();
        }
    }

    QList<QPointer<QPushButton>> buttons;
    bool keyboardInput = false;
};

class FloatingSurfacePainter : public QObject
{
public:
    explicit FloatingSurfacePainter(QWidget *window) : QObject(window) {}
protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::Paint) return false;
        auto *window = qobject_cast<QWidget *>(object);
        if (!window) return false;
        const bool capsule = window->property("floatingCapsule").toBool();
        const bool controlCenter = window->property("controlCenterSurface").toBool();
        const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
        QColor fill = controlCenter ? (dark ? QColor(35, 42, 48) : QColor(255, 255, 255))
                                  : capsule ? (dark ? QColor(39, 56, 64) : QColor(195, 219, 228))
                                  : (dark ? QColor(35, 42, 48) : QColor(255, 255, 255));
        fill.setAlpha(controlCenter ? 216 : capsule ? 102 : 184);
        QPainter painter(window);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(fill);
        const qreal borderWidth = controlCenter || !capsule ? 1.5 : 1.0;
        const QColor border = controlCenter
            ? (dark ? QColor(156, 193, 214, 160) : QColor(105, 142, 162, 180))
            : capsule
            ? (dark ? QColor(255, 255, 255, 32) : QColor(255, 255, 255, 180))
            : (dark ? QColor(156, 193, 214, 160) : QColor(105, 142, 162, 180));
        painter.setPen(QPen(border, borderWidth));
        const qreal radius = controlCenter ? 24 : capsule ? window->width() / 2.0 : 28;
        // Keep the full antialiased outline inside the translucent window.
        const qreal inset = borderWidth / 2.0;
        painter.drawRoundedRect(QRectF(window->rect()).adjusted(inset, inset, -inset, -inset), radius, radius);
        return true;
    }
};

// 两种消息框采用相同的显示顺序，先显示再按实际大小居中。
void centerMessageBox(QMessageBox &messageBox)
{
    messageBox.show();
    const QRect screenGeometry = QGuiApplication::primaryScreen()->geometry();
    const int x = (screenGeometry.width() - messageBox.width()) / 2;
    const int y = (screenGeometry.height() - messageBox.height()) / 2;
    messageBox.move(x, y);
}

} // namespace

void UIHelper::applyFloatingSurface(QWidget *window, bool capsule)
{
    window->setAttribute(Qt::WA_TranslucentBackground);
    window->setAttribute(Qt::WA_QuitOnClose, capsule);
    window->setProperty("floatingCapsule", capsule);
    window->setProperty("surfaceOpacity", capsule ? .4 : .72);
    window->setProperty("surfaceRadius", capsule ? MainMenuWidth / 2 : 28);
    if (!capsule) window->setFixedSize(DrawerWidth, DrawerHeight);
    window->installEventFilter(new FloatingSurfacePainter(window));
}

void UIHelper::applyControlCenterSurface(QWidget *panel)
{
    panel->setAttribute(Qt::WA_TranslucentBackground);
    panel->setAttribute(Qt::WA_QuitOnClose, false);
    panel->setProperty("floatingCapsule", false);
    panel->setProperty("controlCenterSurface", true);
    panel->setProperty("surfaceOpacity", .85);
    panel->setProperty("surfaceRadius", 24);
    panel->installEventFilter(new FloatingSurfacePainter(panel));
}

QIcon UIHelper::menuIcon(const QString &name, qreal ratio)
{
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    return menuIcon(name, QColor(dark ? "#dce8ef" : "#385565"), ratio);
}

QIcon UIHelper::menuIcon(const QString &name, const QColor &color, qreal ratio)
{
    Q_UNUSED(ratio);
    // Share the immutable vector engine across hover updates and page creation.
    // DPR, palette and style remain part of the rendered pixmap cache above.
    static QCache<QString, QIcon> icons(256);
    const QString rgb = color.name(QColor::HexRgb);
    const QString key = name + QLatin1Char(':') + rgb;
    if (const QIcon *cached = icons.object(key)) return *cached;

    QFile file(":/menu-icons/" + name + ".svg");
    if (!file.open(QIODevice::ReadOnly)) return {};
    QByteArray svg = file.readAll();
    if (svg.isEmpty()) return {};
    svg.replace("currentColor", rgb.toLatin1());

    // Retain vector data across screen changes; render through QtSvg directly
    // so the deployed application does not require the SVG icon plugin.
    const QIcon icon(new MenuSvgIconEngine(svg));
    icons.insert(key, new QIcon(icon));
    return icon;
}

QFont UIHelper::uiFont(int pixelSize, QFont::Weight weight)
{
    QFont font;
    font.setFamilies(QStringList() << QStringLiteral("Microsoft YaHei UI")
                                   << QStringLiteral("Microsoft YaHei")
                                   << QStringLiteral("Segoe UI"));
    font.setStyleHint(QFont::SansSerif);
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    return font;
}

void UIHelper::enableKeyboardFocusOutline(QPushButton *button)
{
    if (!button) return;
    static QPointer<KeyboardFocusOutline> outlines;
    if (!outlines) outlines = new KeyboardFocusOutline;
    outlines->addButton(button);
}

QString UIHelper::textButtonStyle()
{
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    return QStringLiteral(
        "QPushButton { background:transparent; color:%1; border:1px solid transparent;"
        " border-radius:11px; padding:6px 8px; font-family:'Segoe UI','Microsoft YaHei';"
        " font-size:13px; font-weight:normal; text-align:left; }"
        "QPushButton:hover { background:%2; }"
        "QPushButton:pressed { background:%3; }"
        "QPushButton:focus { border:1px solid #83AECA; }"
        "QPushButton:disabled { color:%4; }").arg(
        dark ? QStringLiteral("#e9edf3") : AppTheme::Text.name(), dark ? "#344950" : "rgba(212,230,237,150)",
        dark ? "#42616e" : "#d4e6ed", dark ? "#71808d" : "#98a5ad");
}

QVector<QPushButton *> UIHelper::createDrawerButtons(QWidget *parent, QVBoxLayout *layout,
    const QString &title, const QString &subtitle, const QStringList &texts,
    int splitIndex, const QString &firstGroup, const QString &secondGroup,
    bool floating, const QStringList &icons, int spanIndex)
{
    // 嵌入控制中心时按预览稿子页渲染：标题由面板头部承担，页内仅保留
    // 分组标签与带图标的行按钮；独立抽屉（回归测试替身）维持原样。
    const bool embedded = !floating;
    if (floating) applyFloatingSurface(parent);
    layout->setContentsMargins(embedded ? 12 : DrawerHorizontalMargin,
                              embedded ? 2 : DrawerVerticalMargin,
                              embedded ? 14 : DrawerHorizontalMargin,
                              embedded ? 10 : DrawerVerticalMargin);
    layout->setSpacing(embedded ? 0 : 4);
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    const QColor inkDim = dark ? QColor("#93a7b6") : AppTheme::Subtle;
    parent->setStyleSheet(QString("QLabel {background:transparent; color:%1; font-family:'Segoe UI','Microsoft YaHei';}")
                         .arg(dark ? QStringLiteral("#e9edf3") : AppTheme::Text.name()));
    if (!subtitle.isEmpty() && !embedded) {
        auto *label = new QLabel(subtitle, parent);
        label->setStyleSheet("font-size:11px; color:#71808d;");
        layout->addWidget(label);
    }
    if (!embedded) {
        auto *heading = new QLabel(title, parent);
        heading->setStyleSheet("font-size:17px; font-weight:normal;");
        layout->addWidget(heading);
    }
    // 预览稿 .rb：透明底、13px 墨色文字、悬停 accent 淡底。
    const QString rowStyle = AppTheme::style(QStringLiteral(
        "QPushButton { background:transparent; border:1px solid transparent; border-radius:10px; outline:none;"
        " color:%1; font-size:13px; padding:0 9px; text-align:left; }"
        "QPushButton:hover:enabled { background:${accent:26}; color:%2; }"
        "QPushButton:pressed:enabled { background:${accent:44}; }"
        "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:%2; }"
        "QPushButton:disabled { color:#8fa0ae; }")
        .arg(dark ? QStringLiteral("#e9edf3") : AppTheme::Ink.name(), dark ? QStringLiteral("#3f8cf2") : AppTheme::Accent.name()));
    QVector<QPushButton *> result;
    for (int group = 0; group < 2; ++group) {
        const int begin = group == 0 ? 0 : splitIndex;
        const int end = group == 0 ? splitIndex : texts.size();
        if (begin == end) continue;
        layout->addSpacing(embedded ? 6 : 8);
        if (group == 1) {
            auto *line = new QWidget(parent);
            line->setFixedHeight(1);
            line->setStyleSheet("background:rgba(146,166,181,42);");
            layout->addWidget(line);
            layout->addSpacing(embedded ? 4 : 6);
        }
        auto *label = new QLabel(group == 0 ? firstGroup : secondGroup, parent);
        label->setStyleSheet(QString("font-size:11px; color:%1; padding:0 2px;").arg(inkDim.name()));
        layout->addWidget(label);
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(embedded ? 2 : 3);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        for (int index = begin; index < end; ++index) {
            auto *button = new QPushButton(texts[index], parent);
            button->setObjectName(QString("drawerAction%1").arg(index));
            button->setCursor(Qt::PointingHandCursor);
            button->setFixedHeight(embedded ? 37 : DrawerButtonHeight);
            button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            button->setToolTip(texts[index]);
            if (embedded) {
                enableKeyboardFocusOutline(button);
                button->setStyleSheet(rowStyle);
                if (index < icons.size() && !icons[index].isEmpty()) {
                    button->setIcon(menuIcon(icons[index], inkDim, parent->devicePixelRatioF()));
                    button->setIconSize(QSize(16, 16));
                }
            } else {
                button->setStyleSheet(textButtonStyle());
            }
            // spanIndex：占满整行（跨两列）的按钮，如配置页的「打开配置目录」。
            const int offset = index - begin;
            if (index == spanIndex)
                grid->addWidget(button, offset / 2 + (offset % 2), 0, 1, 2);
            else
                grid->addWidget(button, offset / 2, offset % 2);
            result.append(button);
        }
        layout->addLayout(grid);
    }
    layout->addStretch(1);
    if (floating) parent->adjustSize();
    return result;
}

void UIHelper::positionDrawer(QWidget *window, const QRect &menuGeometry)
{
    window->adjustSize();
    QScreen *screen = QGuiApplication::screenAt(menuGeometry.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect area = screen->availableGeometry();
    int x = menuGeometry.left() - window->width() - 12;
    if (x < area.left()) x = menuGeometry.right() + 13;
    x = std::max(area.left(), std::min(x, area.right() - window->width() + 1));
    const int y = std::max(area.top(), std::min(menuGeometry.center().y() - window->height() / 2,
                                               area.bottom() - window->height() + 1));
    window->move(x, y);
}

QVector<QPushButton *> UIHelper::createMenuButtons(QWidget *parent,
                                                 QVBoxLayout *layout,
                                                 const QStringList &texts)
{
    QVector<QPushButton *> buttons;
    for (int index = 0; index < texts.size(); ++index) {
        QPushButton *button = new QPushButton(texts[index], parent);
        button->setFixedHeight(MenuButtonHeight);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumWidth(120);
        button->setStyleSheet(getButtonStyle(index, texts.size()));
        layout->addWidget(button);
        buttons.append(button);
    }
    return buttons;
}

QString UIHelper::getButtonStyle(int index, int total)
{
    bool isFirst = (index == 0);
    bool isLast = (index == total - 1);

    QString bgColor = isLast ? "rgba(176, 205, 216, 245)" : "rgba(195, 219, 228, 245)";
    QString hoverColor = isLast ? "rgba(162, 195, 207, 250)" : "rgba(180, 210, 221, 250)";
    QString pressColor = isLast ? "rgba(146, 183, 197, 255)" : "rgba(162, 197, 211, 255)";

    QString border;
    if (isFirst) {
        border = "border-top-left-radius: 10px; border-top-right-radius: 10px;";
    } else if (isLast) {
        border = "border-top: 1px solid rgba(255, 255, 255, 130); "
                 "border-bottom-left-radius: 10px; border-bottom-right-radius: 10px;";
    } else {
        border = "border-top: 1px solid rgba(255, 255, 255, 130);";
    }

    return AppTheme::style(QString(
        "QPushButton {"
        "   background-color: %1;"
        "   color: ${text};"
        "   border: none;"
        "   %2"
        "   font-size: 13px;"
        "   font-weight: bold;"
        "   padding: 6px 8px;"
        "}"
        "QPushButton:hover {"
        "   background-color: %3;"
        "}"
        "QPushButton:pressed {"
        "   background-color: %4;"
        "}"
    )).arg(bgColor, border, hoverColor, pressColor);
}

QString UIHelper::getStandardButtonStyle()
{
    return QString(
        "QPushButton {"
        "   background-color: rgba(100, 160, 180, 230);"
        "   color: white;"
        "   border: none;"
        "   border-radius: 8px;"
        "   font-size: 13px;"
        "   font-weight: bold;"
        "   padding: 6px 10px;"
        "}"
        "QPushButton:hover {"
        "   background-color: rgba(80, 140, 160, 220);"
        "}"
        "QPushButton:pressed {"
        "   background-color: rgba(60, 120, 140, 240);"
        "}"
        "QPushButton:disabled {"
        "   background-color: rgba(150, 150, 150, 120);"
        "   color: rgba(255, 255, 255, 150);"
        "}"
    );
}

void UIHelper::showCenteredMessageBox(QMessageBox::Icon icon,
                                     const QString &title,
                                     const QString &text,
                                     QWidget *parent)
{
    QMessageBox msgBox(icon, title, text, QMessageBox::Ok, parent);
    msgBox.setWindowFlags(Qt::Dialog | Qt::WindowStaysOnTopHint);

    centerMessageBox(msgBox);

    msgBox.exec();
}

QMessageBox::StandardButton UIHelper::showCenteredQuestion(const QString &title,
                                                          const QString &text,
                                                          QWidget *parent)
{
    QMessageBox msgBox(QMessageBox::Question, title, text,
                      QMessageBox::Yes | QMessageBox::No, parent);
    msgBox.setWindowFlags(Qt::Dialog | Qt::WindowStaysOnTopHint);

    centerMessageBox(msgBox);

    return static_cast<QMessageBox::StandardButton>(msgBox.exec());
}

bool UIHelper::showCenteredChoice(const QString &title, const QString &text,
                                  const QString &acceptText, const QString &rejectText,
                                  QWidget *parent)
{
    QMessageBox msgBox(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    msgBox.setWindowFlags(Qt::Dialog | Qt::WindowStaysOnTopHint);
    QAbstractButton *acceptButton = msgBox.addButton(acceptText, QMessageBox::AcceptRole);
    msgBox.addButton(rejectText, QMessageBox::RejectRole);
    if (auto *button = qobject_cast<QPushButton *>(acceptButton)) {
        msgBox.setDefaultButton(button);
    }

    centerMessageBox(msgBox);

    msgBox.exec();
    return msgBox.clickedButton() == acceptButton;
}
