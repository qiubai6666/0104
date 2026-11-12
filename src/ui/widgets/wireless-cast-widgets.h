#ifndef WIRELESS_CAST_WIDGETS_H
#define WIRELESS_CAST_WIDGETS_H

#include "../uihelper.h"
#include "status-pill.h"
#include <QFrame>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>
#include <functional>

namespace WirelessCastUi {
inline const QColor kInk("#22364a");
inline const QColor kSub("#647585");
inline const QColor kFaint("#8b9ba8");
inline const QColor kAccent("#2f80ed");
inline const QColor kAccentStrong("#1f63c7");
inline const QColor kGreen("#1c9d5b");
inline const QColor kGreenInk("#127645");
inline const QColor kGreenBg("#eaf7f0");
inline const QColor kAmber("#d28b22");
inline const QColor kAmberInk("#8b5a0b");
inline const QColor kAmberBg("#fbf3e3");
inline const QColor kBlueBg("#eaf2fe");
inline const QColor kField("#f7fafd");
inline const QColor kFieldBorder("#d7e3ec");
inline const QColor kOutlineInk("#2c4356");
inline const char *kDefaultHelper = "IP 已自动带入；端口以手机「无线调试」主页为准";
inline const char *kErrorHelper = "确认无线调试仍开启，且手机与电脑在同一网络";

inline QColor withAlpha(const QColor &color, int alpha)
{
    QColor result(color);
    result.setAlpha(alpha);
    return result;
}

// 无线投屏页只允许这五档字号，避免再次出现 7/8/10 混排。
enum : int {
    kFontCaption = 9,     // 辅助说明、meta、角标、foot
    kFontBody = 11,       // 正文、字段标签、输入框
    kFontEmphasis = 12,   // 区块标题、卡片标题、按钮
    kFontTitle = 13,      // hero 标题、会话名
    kFontSheet = 14       // 弹层标题
};

inline void setTextColor(QWidget *widget, const QColor &color)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, color);
    palette.setColor(QPalette::Text, color);
    widget->setPalette(palette);
}

inline QIcon toneIcon(const QString &name, const QColor &color, QWidget *reference)
{
    return UIHelper::menuIcon(name, color, reference ? reference->devicePixelRatioF() : 1.0);
}

inline QString primaryButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; border-radius:10px; color:#ffffff;"
        " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #3b8bf2,stop:1 #2f80ed); }"
        "QPushButton:hover:enabled { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #2f80ed,stop:1 #2872d6); }"
        "QPushButton:pressed:enabled { background:#2465b8; }"
        "QPushButton:focus { border:2px solid #a8c8f5; }"
        "QPushButton:disabled { background:#dde8f4; color:#7e93a6; }");
}

inline QString outlineButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:1px solid #d7e3ec; border-radius:10px;"
        " background:rgba(255,255,255,148); color:#2c4356;"
        " padding:0 6px; }"
        "QPushButton:hover:enabled { background:rgba(47,128,237,26); border-color:rgba(47,128,237,97); color:#1f63c7; }"
        "QPushButton:pressed:enabled { background:rgba(47,128,237,44); }"
        "QPushButton:focus { border-color:rgba(47,128,237,133); }"
        "QPushButton:disabled { background:#f3f6f9; border-color:#e4ebf1; color:#8fa0ae; }");
}

inline QString ghostButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; background:transparent; color:#647585; }"
        "QPushButton:hover { color:#1f63c7; }"
        "QPushButton:disabled { color:#8fa0ae; }");
}

inline QString sheetCloseStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; border-radius:9px; background:rgba(146,166,181,36); color:#647585; padding:0; }"
        "QPushButton:hover { background:rgba(47,128,237,31); color:#1f63c7; }"
        "QPushButton:pressed { background:rgba(47,128,237,51); }"
        "QPushButton:focus { background:rgba(47,128,237,26); color:#1f63c7; }");
}

inline QString portEditStyle()
{
    return QStringLiteral(
        "QLineEdit { background:#f7fafd; border:1px solid #d7e3ec; border-radius:10px;"
        " padding:0 5px; color:#22364a; }"
        "QLineEdit:hover { background:#ffffff; border-color:rgba(47,128,237,71); }"
        "QLineEdit:focus { background:#ffffff; border-color:rgba(47,128,237,133); }"
        "QLineEdit[invalid=\"true\"] { border-color:rgba(210,139,34,153); background:rgba(251,243,227,97); }");
}

inline QLabel *makeLabel(QWidget *parent, const QString &text, int pixelSize,
                  QFont::Weight weight, const QColor &color,
                  const QString &objectName = QString())
{
    auto *label = new QLabel(text, parent);
    label->setFont(UIHelper::uiFont(pixelSize, weight));
    setTextColor(label, color);
    if (!objectName.isEmpty()) label->setObjectName(objectName);
    return label;
}

inline QLabel *makeIconLabel(QWidget *parent, const QString &iconName, const QColor &color,
                      int iconSize, int wellSize, const QString &background,
                      const QString &border)
{
    auto *label = new QLabel(parent);
    label->setFixedSize(wellSize, wellSize);
    label->setAlignment(Qt::AlignCenter);
    label->setPixmap(toneIcon(iconName, color, label).pixmap(iconSize, iconSize));
    if (!background.isEmpty()) {
        label->setAttribute(Qt::WA_StyledBackground, true);
        label->setStyleSheet(QStringLiteral(
            "QLabel { background:%1; border:1px solid %2; border-radius:%3px; }")
            .arg(background, border).arg(wellSize / 2 - 2));
    }
    return label;
}

inline QWidget *makeSectionHead(QWidget *parent, const QString &titleText, const QString &noteText)
{
    auto *head = new QWidget(parent);
    head->setFixedHeight(18);
    auto *layout = new QHBoxLayout(head);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    auto *title = makeLabel(head, titleText, kFontEmphasis, QFont::DemiBold, kInk);
    auto *note = makeLabel(head, noteText, kFontCaption, QFont::Normal, kFaint);
    layout->addWidget(title);
    layout->addStretch(1);
    layout->addWidget(note, 0, Qt::AlignRight | Qt::AlignVCenter);
    return head;
}

inline QPushButton *makePrimaryButton(QWidget *parent, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setFixedHeight(38);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    button->setStyleSheet(primaryButtonStyle());
    return button;
}

inline QPushButton *makeOutlineButton(QWidget *parent, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setFixedHeight(36);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    button->setStyleSheet(outlineButtonStyle());
    return button;
}

inline QPushButton *makeGhostButton(QWidget *parent, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setFixedHeight(22);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UIHelper::uiFont(kFontBody, QFont::DemiBold));
    button->setStyleSheet(ghostButtonStyle());
    return button;
}

inline void makeTransparent(QWidget *widget)
{
    widget->setAttribute(Qt::WA_TransparentForMouseEvents);
}

inline QPushButton *makeCardButton(QWidget *parent, const QString &objectName,
                            const QString &iconName, const QString &titleText,
                            const QString &subText, bool helpCard)
{
    auto *button = new QPushButton(parent);
    button->setObjectName(objectName);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(helpCard ? 50 : 48);
    button->setAccessibleName(titleText);
    button->setStyleSheet(helpCard
        ? QStringLiteral(
            "QPushButton { background:rgba(47,128,237,12); border:1px dashed rgba(47,128,237,71);"
            " border-radius:12px; text-align:left; }"
            "QPushButton:hover { background:rgba(47,128,237,26); border-color:rgba(47,128,237,117); }"
            "QPushButton:pressed { background:rgba(47,128,237,38); }"
            "QPushButton:focus { border-color:rgba(47,128,237,133); }")
        : QStringLiteral(
            "QPushButton { background:rgba(255,255,255,148); border:1px solid #d7e3ec;"
            " border-radius:12px; text-align:left; }"
            "QPushButton:hover { background:#ffffff; border-color:rgba(47,128,237,92); }"
            "QPushButton:pressed { background:rgba(47,128,237,26); }"
            "QPushButton:focus { border-color:rgba(47,128,237,133); }"));

    auto *layout = new QHBoxLayout(button);
    layout->setContentsMargins(9, 0, 9, 0);
    layout->setSpacing(9);
    auto *well = makeIconLabel(button, iconName,
                               helpCard ? kAccent : kSub,
                               13, 26,
                               helpCard ? QStringLiteral("rgba(255,255,255,214)")
                                        : QStringLiteral("rgba(146,166,181,31)"),
                               helpCard ? QStringLiteral("rgba(47,128,237,41)")
                                        : QStringLiteral("rgba(146,166,181,41)"));
    makeTransparent(well);
    layout->addWidget(well, 0, Qt::AlignVCenter);

    auto *copy = new QWidget(button);
    makeTransparent(copy);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    auto *title = makeLabel(copy, titleText, kFontEmphasis, QFont::DemiBold, kInk);
    auto *sub = makeLabel(copy, subText, kFontCaption, QFont::Normal, kSub);
    title->setFixedHeight(16);
    sub->setFixedHeight(13);
    makeTransparent(title);
    makeTransparent(sub);
    copyLayout->addWidget(title);
    copyLayout->addWidget(sub);
    layout->addWidget(copy, 1);

    auto *chevron = new QLabel(button);
    chevron->setFixedSize(11, 11);
    chevron->setPixmap(toneIcon(QStringLiteral("chevron-right"), kFaint, chevron).pixmap(11, 11));
    makeTransparent(chevron);
    layout->addWidget(chevron, 0, Qt::AlignVCenter);
    return button;
}


class Spinner final : public QWidget
{
public:
    explicit Spinner(QWidget *parent = nullptr) : QWidget(parent), m_timer(this)
    {
        setObjectName(QStringLiteral("wirelessConnectingSpinner"));
        setFixedSize(26, 26);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_timer.setObjectName(QStringLiteral("wirelessConnectingSpinnerTimer"));
        m_timer.setInterval(40);
        QObject::connect(&m_timer, &QTimer::timeout, this, [this] {
            m_angle = (m_angle + 18) % 360;
            update();
        });
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        if (!m_timer.isActive()) m_timer.start();
    }

    void hideEvent(QHideEvent *event) override
    {
        m_timer.stop();
        QWidget::hideEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF circle = QRectF(rect()).adjusted(2, 2, -2, -2);
        painter.setPen(QPen(withAlpha(kAccent, 38), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(circle);
        painter.setPen(QPen(kAccent, 2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(circle, (90 - m_angle) * 16, -100 * 16);
    }

private:
    QTimer m_timer;
    int m_angle = 0;
};

class FieldBox final : public QFrame
{
public:
    explicit FieldBox(QWidget *parent, const QString &iconName,
                      const QString &actionText = QString())
        : QFrame(parent)
    {
        setFixedHeight(36);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(10, 0, 4, 0);
        layout->setSpacing(7);

        if (!iconName.isEmpty()) {
            auto *icon = new QLabel(this);
            icon->setFixedSize(13, 13);
            icon->setPixmap(toneIcon(iconName, kFaint, icon).pixmap(13, 13));
            icon->setAttribute(Qt::WA_TransparentForMouseEvents);
            layout->addWidget(icon, 0, Qt::AlignVCenter);
        }

        m_edit = new QLineEdit(this);
        m_edit->setFrame(false);
        m_edit->setFont(UIHelper::uiFont(kFontBody));
        m_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
        QPalette palette = m_edit->palette();
        palette.setColor(QPalette::PlaceholderText, kFaint);
        m_edit->setPalette(palette);
        m_edit->setStyleSheet(QStringLiteral(
            "QLineEdit { background:transparent; border:0; padding:0; color:#22364a; }"
            "QLineEdit:focus { border:0; }"));
        m_edit->installEventFilter(this);
        layout->addWidget(m_edit, 1);

        if (!actionText.isEmpty()) {
            m_action = new QPushButton(actionText, this);
            m_action->setFixedSize(34, 24);
            m_action->setCursor(Qt::PointingHandCursor);
            m_action->setFont(UIHelper::uiFont(kFontBody, QFont::DemiBold));
            m_action->setStyleSheet(QStringLiteral(
                "QPushButton { border:0; border-radius:6px; background:transparent; color:#647585; }"
                "QPushButton:hover { background:rgba(47,128,237,26); color:#1f63c7; }"
                "QPushButton:pressed { background:rgba(47,128,237,44); }"));
            layout->addWidget(m_action, 0, Qt::AlignVCenter);
        }
        updateStyle();
    }

    QLineEdit *edit() const { return m_edit; }
    QPushButton *actionButton() const { return m_action; }

    void setInvalid(bool invalid)
    {
        if (m_invalid == invalid) return;
        m_invalid = invalid;
        updateStyle();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_edit &&
            (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
            updateStyle();
        }
        return QFrame::eventFilter(watched, event);
    }

private:
    void updateStyle()
    {
        QColor background = m_invalid ? QColor(251, 243, 227, 97) : kField;
        QColor border = m_invalid ? QColor(210, 139, 34, 153) : kFieldBorder;
        if (m_edit && m_edit->hasFocus() && !m_invalid) {
            background = Qt::white;
            border = QColor(47, 128, 237, 133);
        }
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(QStringLiteral(
            "QFrame { background:rgba(%1,%2,%3,%4); border:1px solid rgba(%5,%6,%7,%8);"
            " border-radius:10px; }")
            .arg(background.red()).arg(background.green()).arg(background.blue()).arg(background.alpha())
            .arg(border.red()).arg(border.green()).arg(border.blue()).arg(border.alpha()));
    }

    QLineEdit *m_edit = nullptr;
    QPushButton *m_action = nullptr;
    bool m_invalid = false;
};

inline FieldBox *fieldBoxFor(QLineEdit *edit)
{
    return edit ? static_cast<FieldBox *>(edit->parentWidget()) : nullptr;
}

// 面板 / 独立窗口的玻璃半径：嵌入控制中心为 24，独立窗口为 28。
inline qreal surfaceRadius(const QWidget *widget)
{
    for (const QWidget *w = widget; w; w = w->parentWidget()) {
        const QVariant value = w->property("surfaceRadius");
        if (value.isValid() && value.toReal() > 0) return value.toReal();
    }
    return 24.0;
}

// 遮罩顶边贴着 46px 页头下沿，只需跟着面板圆掉底部两角。
inline QPainterPath bottomRoundedPath(const QRectF &rect, qreal radius)
{
    QPainterPath path;
    path.moveTo(rect.left(), rect.top());
    path.lineTo(rect.right(), rect.top());
    path.lineTo(rect.right(), rect.bottom() - radius);
    path.arcTo(QRectF(rect.right() - radius * 2, rect.bottom() - radius * 2,
                      radius * 2, radius * 2), 0, -90);
    path.lineTo(rect.left() + radius, rect.bottom());
    path.arcTo(QRectF(rect.left(), rect.bottom() - radius * 2,
                      radius * 2, radius * 2), 270, -90);
    path.closeSubpath();
    return path;
}

class SheetOverlay final : public QWidget
{
public:
    explicit SheetOverlay(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_NoSystemBackground);
        m_layout = new QVBoxLayout(this);
        // 内缩 1px，弹层打开时面板 1.5px 玻璃描边与 24px 圆角仍然可见。
        m_layout->setContentsMargins(1, 0, 1, 1);
        m_layout->setSpacing(0);
        m_layout->addStretch(1);
        hide();
    }

    void setSheet(QWidget *sheet)
    {
        m_sheet = sheet;
        m_layout->addWidget(sheet);
    }

    std::function<void()> onDismiss;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        // 直角遮罩会涂到面板圆角之外，把窗口底部画成方的。
        const QRectF glass = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
        painter.fillPath(bottomRoundedPath(glass, surfaceRadius(this)), QColor(22, 38, 52, 77));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (m_sheet && !m_sheet->geometry().contains(event->pos()) && onDismiss)
            onDismiss();
        event->accept();
    }

private:
    QVBoxLayout *m_layout = nullptr;
    QWidget *m_sheet = nullptr;
};

} // namespace WirelessCastUi

#endif // WIRELESS_CAST_WIDGETS_H
