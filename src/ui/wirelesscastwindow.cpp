#include "wirelesscastwindow.h"
#include "screencastcontroller.h"
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "resourceextractor.h"
#include "wirelessdiscovery.h"
#include "uihelper.h"
#include "elidedlabel.h"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDir>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QEvent>
#include <QFocusEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <functional>

namespace {

const QColor kInk("#22364a");
const QColor kSub("#647585");
const QColor kFaint("#8b9ba8");
const QColor kAccent("#2f80ed");
const QColor kAccentStrong("#1f63c7");
const QColor kGreen("#1c9d5b");
const QColor kGreenInk("#127645");
const QColor kGreenBg("#eaf7f0");
const QColor kAmber("#d28b22");
const QColor kAmberInk("#8b5a0b");
const QColor kAmberBg("#fbf3e3");
const QColor kBlueBg("#eaf2fe");
const QColor kField("#f7fafd");
const QColor kFieldBorder("#d7e3ec");
const QColor kOutlineInk("#2c4356");
const char *kDefaultHelper = "IP 已自动带入；端口以手机「无线调试」主页为准";
const char *kErrorHelper = "确认无线调试仍开启，且手机与电脑在同一网络";

QColor withAlpha(const QColor &color, int alpha)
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

void setTextColor(QWidget *widget, const QColor &color)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, color);
    palette.setColor(QPalette::Text, color);
    widget->setPalette(palette);
}

QIcon toneIcon(const QString &name, const QColor &color, QWidget *reference)
{
    return UIHelper::menuIcon(name, color, reference ? reference->devicePixelRatioF() : 1.0);
}

QString primaryButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; border-radius:10px; color:#ffffff;"
        " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #3b8bf2,stop:1 #2f80ed); }"
        "QPushButton:hover:enabled { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #2f80ed,stop:1 #2872d6); }"
        "QPushButton:pressed:enabled { background:#2465b8; }"
        "QPushButton:focus { border:2px solid #a8c8f5; }"
        "QPushButton:disabled { background:#dde8f4; color:#7e93a6; }");
}

QString outlineButtonStyle()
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

QString ghostButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; background:transparent; color:#647585; }"
        "QPushButton:hover { color:#1f63c7; }"
        "QPushButton:disabled { color:#8fa0ae; }");
}

QString sheetCloseStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; border-radius:9px; background:rgba(146,166,181,36); color:#647585; padding:0; }"
        "QPushButton:hover { background:rgba(47,128,237,31); color:#1f63c7; }"
        "QPushButton:pressed { background:rgba(47,128,237,51); }"
        "QPushButton:focus { background:rgba(47,128,237,26); color:#1f63c7; }");
}

QString portEditStyle()
{
    return QStringLiteral(
        "QLineEdit { background:#f7fafd; border:1px solid #d7e3ec; border-radius:10px;"
        " padding:0 5px; color:#22364a; }"
        "QLineEdit:hover { background:#ffffff; border-color:rgba(47,128,237,71); }"
        "QLineEdit:focus { background:#ffffff; border-color:rgba(47,128,237,133); }"
        "QLineEdit[invalid=\"true\"] { border-color:rgba(210,139,34,153); background:rgba(251,243,227,97); }");
}

QLabel *makeLabel(QWidget *parent, const QString &text, int pixelSize,
                  QFont::Weight weight, const QColor &color,
                  const QString &objectName = QString())
{
    auto *label = new QLabel(text, parent);
    label->setFont(UIHelper::uiFont(pixelSize, weight));
    setTextColor(label, color);
    if (!objectName.isEmpty()) label->setObjectName(objectName);
    return label;
}

QLabel *makeIconLabel(QWidget *parent, const QString &iconName, const QColor &color,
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

QWidget *makeSectionHead(QWidget *parent, const QString &titleText, const QString &noteText)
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

QPushButton *makePrimaryButton(QWidget *parent, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setFixedHeight(38);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    button->setStyleSheet(primaryButtonStyle());
    return button;
}

QPushButton *makeOutlineButton(QWidget *parent, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setFixedHeight(36);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    button->setStyleSheet(outlineButtonStyle());
    return button;
}

QPushButton *makeGhostButton(QWidget *parent, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setFixedHeight(22);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UIHelper::uiFont(kFontBody, QFont::DemiBold));
    button->setStyleSheet(ghostButtonStyle());
    return button;
}

void makeTransparent(QWidget *widget)
{
    widget->setAttribute(Qt::WA_TransparentForMouseEvents);
}

QPushButton *makeCardButton(QWidget *parent, const QString &objectName,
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

class StatusPill final : public QWidget
{
public:
    explicit StatusPill(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFont(UIHelper::uiFont(kFontCaption, QFont::DemiBold));
        setFixedHeight(20);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setState(QStringLiteral("info"), QStringLiteral("待连接"));
    }

    void setState(const QString &state, const QString &text)
    {
        m_text = text;
        if (state == QStringLiteral("ok")) {
            m_textColor = kGreenInk;
            m_dotColor = kGreen;
            m_fill = kGreenBg;
            m_border = withAlpha(kGreen, 36);
        } else if (state == QStringLiteral("warn")) {
            m_textColor = kAmberInk;
            m_dotColor = kAmber;
            m_fill = kAmberBg;
            m_border = withAlpha(kAmber, 46);
        } else {
            m_textColor = kAccentStrong;
            m_dotColor = kAccent;
            m_fill = kBlueBg;
            m_border = withAlpha(kAccent, 36);
        }
        updateGeometry();
        update();
    }

    QSize sizeHint() const override
    {
        return QSize(QFontMetrics(font()).horizontalAdvance(m_text) + 25, 20);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(m_border, 1));
        painter.setBrush(m_fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_dotColor);
        painter.drawEllipse(QRectF(7.5, 7.5, 5, 5));
        painter.setPen(m_textColor);
        painter.setFont(font());
        painter.drawText(QRectF(17, 0, width() - 21, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, m_text);
    }

private:
    QString m_text;
    QColor m_textColor = kAccentStrong;
    QColor m_dotColor = kAccent;
    QColor m_fill = kBlueBg;
    QColor m_border = withAlpha(kAccent, 36);
};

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

FieldBox *fieldBoxFor(QLineEdit *edit)
{
    return edit ? static_cast<FieldBox *>(edit->parentWidget()) : nullptr;
}

// 面板 / 独立窗口的玻璃半径：嵌入控制中心为 24，独立窗口为 28。
qreal surfaceRadius(const QWidget *widget)
{
    for (const QWidget *w = widget; w; w = w->parentWidget()) {
        const QVariant value = w->property("surfaceRadius");
        if (value.isValid() && value.toReal() > 0) return value.toReal();
    }
    return 24.0;
}

// 遮罩顶边贴着 46px 页头下沿，只需跟着面板圆掉底部两角。
QPainterPath bottomRoundedPath(const QRectF &rect, qreal radius)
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

} // namespace

WirelessCastWindow::WirelessCastWindow(QWidget *parent, ScreenCastController *castController)
    : QWidget(parent)
    , m_castController(castController)
{
    if (!parentWidget()) {
        UIHelper::applyFloatingSurface(this);
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground);
        setWindowTitle(QStringLiteral("无线投屏"));
    }
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFixedSize(UIHelper::DrawerWidth, 406);
    m_discovery = new WirelessDiscovery(this);
    connect(m_discovery, &WirelessDiscovery::finished, this, [this](const QString &services) {
        if (isVisible() && m_view == View::Direct && !m_adbBusy
            && (!m_castController || m_castController->state() == ScreenCastController::Idle))
            handleDiscoveryOutput(services);
    });
    setupUI();
}

WirelessCastWindow::~WirelessCastWindow()
{
    m_discovery->stop();
    m_reconnectTimer.stop();
    m_adbTimeout.stop();
    m_toastTimer.stop();
    if (m_adbProcess) {
        disconnect(m_adbProcess, nullptr, this, nullptr);
        if (m_adbProcess->state() != QProcess::NotRunning) {
            AsyncProcess::dispose(m_adbProcess);
        }
        else m_adbProcess->deleteLater();
    }
}

void WirelessCastWindow::setupUI()
{
    setFont(UIHelper::uiFont(kFontEmphasis));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 7, 14, 10);
    root->setSpacing(0);

    root->addWidget(buildHero());
    root->addSpacing(8);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("wirelessStack"));
    m_stack->addWidget(buildDirectView());
    m_stack->addWidget(buildConnectingView());
    m_stack->addWidget(buildStreamingView());
    m_stack->addWidget(buildErrorView());
    root->addWidget(m_stack, 1);
    root->addSpacing(7);
    root->addWidget(buildFoot());

    buildPairSheet();
    buildHelpSheet();

    m_toast = new QLabel(this);
    m_toast->setObjectName(QStringLiteral("wirelessToast"));
    m_toast->setAlignment(Qt::AlignCenter);
    m_toast->setFont(UIHelper::uiFont(kFontBody, QFont::DemiBold));
    m_toast->setStyleSheet(QStringLiteral(
        "QLabel#wirelessToast { background:rgba(28,48,64,242); color:#ffffff;"
        " border-radius:10px; padding:0 12px; }"));
    m_toast->setFixedHeight(30);
    m_toast->hide();

    m_toastTimer.setSingleShot(true);
    m_toastTimer.setInterval(2200);
    connect(&m_toastTimer, &QTimer::timeout, this, [this] { m_toast->hide(); });

    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(1500);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &WirelessCastWindow::beginReconnect);

    m_adbTimeout.setSingleShot(true);
    connect(&m_adbTimeout, &QTimer::timeout, this, [this] {
        const AdbAction action = m_adbAction;
        cancelAdb();
        if (action == AdbAction::Pair) {
            setPairBusy(false);
            setPairError(QStringLiteral("配对超时，请确认手机上的配对页面仍打开"));
        } else if (action == AdbAction::Connect) {
            m_reconnecting = false;
            m_awaitingStream = false;
            m_wantsSession = false;
            setErrorState(QStringLiteral("连接超时"),
                          QStringLiteral("未能连接到该地址，请确认无线调试仍开启"),
                          m_sessionSerial);
        }
    });

    if (m_castController) {
        connect(m_castController, &ScreenCastController::stateChanged,
                this, &WirelessCastWindow::handleCastStateChanged);
        connect(m_castController, &ScreenCastController::wirelessStartFailed,
                this, &WirelessCastWindow::handleCastStartFailed);
    }
    connect(DeviceManager::instance(), &DeviceManager::deviceListChanged,
            this, &WirelessCastWindow::updateSessionFromManager);

    // Discovery runs only when the page becomes visible and the field is untouched.
    loadSavedAddress();
    setView(View::Direct);
    setDirectHelper(QString::fromUtf8(kDefaultHelper));
    updateSessionFromManager();
}

QWidget *WirelessCastWindow::buildHero()
{
    auto *hero = new QFrame(this);
    hero->setObjectName(QStringLiteral("wirelessHero"));
    hero->setAttribute(Qt::WA_StyledBackground, true);
    hero->setFixedHeight(64);
    auto *layout = new QHBoxLayout(hero);
    layout->setContentsMargins(10, 0, 10, 0);
    layout->setSpacing(10);

    m_heroIcon = new QLabel(hero);
    m_heroIcon->setFixedSize(34, 34);
    m_heroIcon->setAlignment(Qt::AlignCenter);
    m_heroIcon->setAttribute(Qt::WA_StyledBackground, true);
    layout->addWidget(m_heroIcon, 0, Qt::AlignVCenter);

    auto *copy = new QWidget(hero);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    m_heroTitle = makeLabel(copy, QString(), kFontTitle, QFont::DemiBold, kInk,
                            QStringLiteral("wirelessHeroTitle"));
    m_heroTitle->setFixedHeight(19);
    m_heroSub = new ElidedLabel(copy);
    m_heroSub->setObjectName(QStringLiteral("wirelessHeroSub"));
    m_heroSub->setFont(UIHelper::uiFont(kFontBody));
    setTextColor(m_heroSub, kSub);
    m_heroSub->setFixedHeight(15);
    copyLayout->addWidget(m_heroTitle);
    copyLayout->addWidget(m_heroSub);
    layout->addWidget(copy, 1);

    auto *pill = new StatusPill(hero);
    pill->setObjectName(QStringLiteral("wirelessStatusPill"));
    m_heroPill = pill;
    layout->addWidget(pill, 0, Qt::AlignVCenter);

    m_hero = hero;
    updateHeroTone(QStringLiteral("blue"), QStringLiteral("wifi"), kAccent,
                   QStringLiteral("无线调试投屏"),
                   QStringLiteral("IP 已带入 · 确认端口"),
                   QStringLiteral("待连接"), QStringLiteral("info"));
    return hero;
}

QWidget *WirelessCastWindow::buildAddressEditor(QLineEdit **ipEdit, QLineEdit **portEdit,
                                                QLabel **helperLabel, const QString &objectPrefix)
{
    auto *wrapper = new QWidget;
    auto *layout = new QVBoxLayout(wrapper);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(3);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(0, 1);
    grid->setColumnMinimumWidth(1, 8);
    grid->setColumnMinimumWidth(2, 74);

    auto *ipLabels = new QWidget(wrapper);
    ipLabels->setFixedHeight(17);
    auto *labelLayout = new QHBoxLayout(ipLabels);
    labelLayout->setContentsMargins(0, 0, 0, 0);
    labelLayout->setSpacing(4);
    auto *ipLabel = makeLabel(ipLabels, QStringLiteral("手机 IP"), kFontBody, QFont::DemiBold, kSub);
    auto *autoTag = new QLabel(QStringLiteral("自动"), ipLabels);
    autoTag->setObjectName(objectPrefix + QStringLiteral("AutoTag"));
    autoTag->setFont(UIHelper::uiFont(kFontCaption, QFont::DemiBold));
    autoTag->setFixedHeight(15);
    autoTag->setStyleSheet(QStringLiteral(
        "QLabel { background:rgba(47,128,237,26); color:#1f63c7; border-radius:5px; padding:0 5px; }"));
    autoTag->setToolTip(QStringLiteral("自动使用无线调试发现或上次连接的地址"));
    labelLayout->addWidget(ipLabel);
    labelLayout->addWidget(autoTag);
    labelLayout->addStretch(1);
    grid->addWidget(ipLabels, 0, 0);
    auto *portLabel = makeLabel(wrapper, QStringLiteral("端口"), kFontBody, QFont::DemiBold, kSub);
    portLabel->setFixedHeight(17);
    grid->addWidget(portLabel, 0, 2, Qt::AlignLeft | Qt::AlignVCenter);

    auto *ipField = new FieldBox(wrapper, QStringLiteral("wifi"));
    ipField->edit()->setObjectName(objectPrefix + QStringLiteral("Ip"));
    ipField->edit()->setAccessibleName(QStringLiteral("手机 IP"));
    ipField->edit()->setPlaceholderText(QStringLiteral("192.168.x.x"));
    grid->addWidget(ipField, 1, 0);

    auto *colon = new QLabel(QStringLiteral(":"), wrapper);
    colon->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    setTextColor(colon, kFaint);
    colon->setAlignment(Qt::AlignCenter);
    grid->addWidget(colon, 1, 1);

    auto *port = new QLineEdit(wrapper);
    port->setObjectName(objectPrefix + QStringLiteral("Port"));
    port->setAccessibleName(QStringLiteral("端口"));
    port->setPlaceholderText(QStringLiteral("端口"));
    port->setFixedHeight(36);
    port->setAlignment(Qt::AlignCenter);
    port->setFont(UIHelper::uiFont(kFontEmphasis));
    port->setMaxLength(5);
    port->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("\\d{0,5}")), port));
    port->setStyleSheet(portEditStyle());
    QPalette palette = port->palette();
    palette.setColor(QPalette::PlaceholderText, kFaint);
    port->setPalette(palette);
    grid->addWidget(port, 1, 2);

    layout->addLayout(grid);
    const QString defaultHelper = objectPrefix == QStringLiteral("wireless")
        ? QString::fromUtf8(kDefaultHelper) : QString::fromUtf8(kErrorHelper);
    auto *helper = makeLabel(wrapper, defaultHelper, kFontCaption, QFont::Normal, kFaint);
    helper->setObjectName(objectPrefix + QStringLiteral("Helper"));
    helper->setFixedHeight(14);
    helper->setWordWrap(false);
    layout->addSpacing(4);
    layout->addWidget(helper);

    if (ipEdit) *ipEdit = ipField->edit();
    if (portEdit) *portEdit = port;
    if (helperLabel) *helperLabel = helper;

    QObject::connect(ipField->edit(), &QLineEdit::textEdited, this,
                     [this, helper, port, ipField, defaultHelper] {
        m_userEditedAddress = true;
        m_discovery->stop();
        ipField->setInvalid(false);
        if (port->property("invalid").toBool()) {
            port->setProperty("invalid", false);
            port->style()->unpolish(port);
            port->style()->polish(port);
        }
        helper->setText(defaultHelper);
        helper->setStyleSheet(QString());
        helper->setFont(UIHelper::uiFont(kFontCaption));
        setTextColor(helper, kFaint);
    });
    QObject::connect(port, &QLineEdit::textEdited, this,
                     [this, helper, ipField, port, defaultHelper] {
        m_userEditedAddress = true;
        m_discovery->stop();
        ipField->setInvalid(false);
        if (port->property("invalid").toBool()) {
            port->setProperty("invalid", false);
            port->style()->unpolish(port);
            port->style()->polish(port);
        }
        helper->setText(defaultHelper);
        helper->setStyleSheet(QString());
        helper->setFont(UIHelper::uiFont(kFontCaption));
        setTextColor(helper, kFaint);
    });
    return wrapper;
}

QWidget *WirelessCastWindow::buildDirectView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(makeSectionHead(page, QStringLiteral("连接设备"),
                                      QStringLiteral("已授权设备无需再次配对")));
    layout->addSpacing(5);
    layout->addWidget(buildAddressEditor(&m_ipEdit, &m_portEdit, &m_directHelper,
                                         QStringLiteral("wireless")));
    layout->addSpacing(6);

    m_connectButton = makePrimaryButton(page, QStringLiteral("连接并投屏"),
                                        QStringLiteral("wirelessConnectButton"));
    m_connectButton->setAccessibleName(QStringLiteral("连接并投屏"));
    connect(m_connectButton, &QPushButton::clicked, this, &WirelessCastWindow::startConnect);
    connect(m_ipEdit, &QLineEdit::returnPressed, this, &WirelessCastWindow::startConnect);
    connect(m_portEdit, &QLineEdit::returnPressed, this, &WirelessCastWindow::startConnect);
    layout->addWidget(m_connectButton);
    layout->addSpacing(9);

    m_pairEntryButton = makeCardButton(page, QStringLiteral("wirelessPairEntry"),
        QStringLiteral("key"), QStringLiteral("设备未授权或第一次连接？"),
        QStringLiteral("配对一次，授权后只需地址和端口"), false);
    connect(m_pairEntryButton, &QPushButton::clicked, this, &WirelessCastWindow::openPairSheet);
    layout->addWidget(m_pairEntryButton);

    layout->addStretch(1);
    m_helpEntryButton = makeCardButton(page, QStringLiteral("wirelessHelpEntry"),
        QStringLiteral("book-open"), QStringLiteral("连接不上？查看手机端步骤"),
        QStringLiteral("同一 Wi-Fi · 无线调试 · 配对说明"), true);
    connect(m_helpEntryButton, &QPushButton::clicked, this, &WirelessCastWindow::openHelpSheet);
    layout->addWidget(m_helpEntryButton);
    return page;
}

QWidget *WirelessCastWindow::buildConnectingView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *card = new QFrame(page);
    card->setObjectName(QStringLiteral("wirelessConnectingCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setFixedHeight(150);
    card->setStyleSheet(QStringLiteral(
        "QFrame#wirelessConnectingCard { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 rgba(255,255,255,247), stop:1 rgba(244,249,253,247));"
        " border:1px solid rgba(108,147,173,56); border-radius:14px; }"));
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(12, 14, 12, 12);
    cardLayout->setSpacing(0);
    auto *spinner = new Spinner(card);
    cardLayout->addWidget(spinner, 0, Qt::AlignHCenter);
    cardLayout->addSpacing(9);
    m_connectingTitle = makeLabel(card, QStringLiteral("正在连接手机"), kFontEmphasis,
                                  QFont::DemiBold, kInk);
    m_connectingTitle->setAlignment(Qt::AlignCenter);
    cardLayout->addWidget(m_connectingTitle);
    m_connectingSub = makeLabel(card, QString(), kFontBody, QFont::Normal, kSub);
    m_connectingSub->setAlignment(Qt::AlignCenter);
    m_connectingSub->setWordWrap(true);
    cardLayout->addSpacing(3);
    cardLayout->addWidget(m_connectingSub);
    auto *progress = new QProgressBar(card);
    progress->setRange(0, 0);
    progress->setTextVisible(false);
    progress->setFixedHeight(3);
    progress->setStyleSheet(QStringLiteral(
        "QProgressBar { background:rgba(47,128,237,31); border:0; border-radius:1px; }"
        "QProgressBar::chunk { background:#2f80ed; border-radius:1px; }"));
    cardLayout->addSpacing(11);
    cardLayout->addWidget(progress);
    layout->addWidget(card);
    layout->addSpacing(12);

    auto addStep = [page, layout](int number, const QString &text, const QString &meta,
                                  bool active) {
        auto *row = new QWidget(page);
        row->setFixedHeight(28);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(1, 0, 1, 0);
        rowLayout->setSpacing(8);
        auto *node = makeLabel(row, QString::number(number), kFontCaption, QFont::DemiBold,
                               active ? kAccentStrong : kFaint);
        node->setFixedSize(17, 17);
        node->setAlignment(Qt::AlignCenter);
        node->setStyleSheet(active
            ? QStringLiteral("QLabel { background:rgba(47,128,237,26); border:1px solid rgba(47,128,237,56);"
                             " border-radius:8px; color:#1f63c7; }")
            : QStringLiteral("QLabel { background:rgba(255,255,255,184); border:1px solid rgba(120,150,170,66);"
                             " border-radius:8px; color:#8b9ba8; }"));
        auto *label = makeLabel(row, text, kFontBody, active ? QFont::DemiBold : QFont::Normal,
                                active ? kInk : kSub);
        auto *metaLabel = makeLabel(row, meta, kFontCaption, QFont::Normal, kFaint);
        rowLayout->addWidget(node);
        rowLayout->addWidget(label);
        rowLayout->addStretch(1);
        rowLayout->addWidget(metaLabel);
        layout->addWidget(row);
        layout->addSpacing(9);
    };
    addStep(1, QStringLiteral("连接无线调试"), QStringLiteral("无线"), true);
    addStep(2, QStringLiteral("启动投屏窗口"), QStringLiteral("等待中"), false);

    layout->addStretch(1);
    m_cancelButton = makeGhostButton(page, QStringLiteral("取消连接"),
                                     QStringLiteral("wirelessCancelButton"));
    m_cancelButton->setAccessibleName(QStringLiteral("取消连接"));
    connect(m_cancelButton, &QPushButton::clicked, this, &WirelessCastWindow::cancelConnection);
    layout->addWidget(m_cancelButton, 0, Qt::AlignHCenter);
    return page;
}

QWidget *WirelessCastWindow::buildStreamingView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(makeSectionHead(page, QStringLiteral("当前会话"),
                                      QStringLiteral("无线调试")));

    auto *card = new QFrame(page);
    card->setObjectName(QStringLiteral("wirelessSessionCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setFixedHeight(100);
    card->setStyleSheet(QStringLiteral(
        "QFrame#wirelessSessionCard { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,"
        " stop:0 rgba(255,255,255,252), stop:1 rgba(246,251,254,242));"
        " border:1px solid rgba(108,147,173,56); border-radius:14px; }"));
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(11, 10, 11, 8);
    cardLayout->setSpacing(0);

    auto *top = new QWidget(card);
    top->setFixedHeight(32);
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(9);
    auto *avatar = makeIconLabel(top, QStringLiteral("smartphone"), kAccent, 15, 32,
                                 QStringLiteral("rgba(47,128,237,26)"),
                                 QStringLiteral("rgba(47,128,237,36)"));
    avatar->setObjectName(QStringLiteral("wirelessSessionAvatar"));
    topLayout->addWidget(avatar);
    auto *copy = new QWidget(top);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    m_sessionName = new ElidedLabel(copy);
    m_sessionName->setObjectName(QStringLiteral("wirelessSessionName"));
    m_sessionName->setFont(UIHelper::uiFont(kFontTitle, QFont::DemiBold));
    setTextColor(m_sessionName, kInk);
    m_sessionName->setFixedHeight(18);
    m_sessionAddress = new ElidedLabel(copy);
    m_sessionAddress->setObjectName(QStringLiteral("wirelessSessionAddress"));
    m_sessionAddress->setFont(UIHelper::uiFont(kFontCaption));
    setTextColor(m_sessionAddress, kFaint);
    m_sessionAddress->setFixedHeight(12);
    copyLayout->addWidget(m_sessionName);
    copyLayout->addWidget(m_sessionAddress);
    topLayout->addWidget(copy, 1);
    auto *tag = new QLabel(QStringLiteral("无线"), top);
    tag->setObjectName(QStringLiteral("wirelessSessionTag"));
    tag->setFont(UIHelper::uiFont(kFontCaption, QFont::DemiBold));
    tag->setFixedHeight(20);
    tag->setStyleSheet(QStringLiteral(
        "QLabel { background:#eaf7f0; color:#127645; border:1px solid rgba(28,157,91,36);"
        " border-radius:9px; padding:0 7px; }"));
    topLayout->addWidget(tag, 0, Qt::AlignVCenter);
    cardLayout->addWidget(top);

    cardLayout->addSpacing(9);
    auto *separator = new QFrame(card);
    separator->setFixedHeight(1);
    separator->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
    cardLayout->addWidget(separator);
    cardLayout->addSpacing(8);

    auto *stats = new QWidget(card);
    stats->setFixedHeight(32);
    auto *statsLayout = new QHBoxLayout(stats);
    statsLayout->setContentsMargins(0, 0, 0, 0);
    statsLayout->setSpacing(0);
    auto addStat = [stats, statsLayout](const QString &labelText, const QString &valueText) {
        auto *cell = new QWidget(stats);
        auto *cellLayout = new QVBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(2);
        auto *label = makeLabel(cell, labelText, kFontCaption, QFont::DemiBold, kFaint);
        auto *value = makeLabel(cell, valueText, kFontBody, QFont::DemiBold, kInk);
        label->setFixedHeight(12);
        value->setFixedHeight(16);
        cellLayout->addWidget(label);
        cellLayout->addWidget(value);
        statsLayout->addWidget(cell, 1);
    };
    addStat(QStringLiteral("画面"), QStringLiteral("1024p"));
    auto *line1 = new QFrame(stats);
    line1->setFixedSize(1, 23);
    line1->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
    statsLayout->addWidget(line1);
    addStat(QStringLiteral("码率"), QStringLiteral("4 Mbps"));
    auto *line2 = new QFrame(stats);
    line2->setFixedSize(1, 23);
    line2->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
    statsLayout->addWidget(line2);
    addStat(QStringLiteral("方式"), QStringLiteral("无线"));
    cardLayout->addWidget(stats);
    layout->addWidget(card);
    layout->addSpacing(9);

    m_stopButton = makePrimaryButton(page, QStringLiteral("停止投屏"),
                                     QStringLiteral("wirelessStopButton"));
    m_stopButton->setAccessibleName(QStringLiteral("停止投屏"));
    m_stopButton->setIcon(toneIcon(QStringLiteral("square"), QColor(Qt::white), m_stopButton));
    m_stopButton->setIconSize(QSize(11, 11));
    connect(m_stopButton, &QPushButton::clicked, this,
            [this] { stopWirelessSession(false); });
    layout->addWidget(m_stopButton);
    layout->addSpacing(7);

    m_disconnectButton = makeOutlineButton(page, QStringLiteral("断开无线连接"),
                                           QStringLiteral("wirelessDisconnectButton"));
    m_disconnectButton->setAccessibleName(QStringLiteral("断开无线连接"));
    m_disconnectButton->setIcon(toneIcon(QStringLiteral("unplug"), kSub, m_disconnectButton));
    m_disconnectButton->setIconSize(QSize(12, 12));
    connect(m_disconnectButton, &QPushButton::clicked, this,
            [this] { stopWirelessSession(true); });
    layout->addWidget(m_disconnectButton);
    layout->addStretch(1);

    auto *tip = new QFrame(page);
    tip->setFixedHeight(44);
    tip->setStyleSheet(QStringLiteral(
        "QFrame { background:rgba(255,255,255,143); border:1px solid rgba(120,150,170,41);"
        " border-radius:11px; }"));
    auto *tipLayout = new QHBoxLayout(tip);
    tipLayout->setContentsMargins(9, 0, 9, 0);
    tipLayout->setSpacing(6);
    auto *tipIcon = new QLabel(tip);
    tipIcon->setFixedSize(10, 10);
    tipIcon->setPixmap(toneIcon(QStringLiteral("info"), kFaint, tipIcon).pixmap(10, 10));
    tipLayout->addWidget(tipIcon, 0, Qt::AlignVCenter);
    auto *tipText = makeLabel(tip,
        QStringLiteral("关闭画面窗口后会尝试恢复；停止投屏不会断开无线调试连接。"),
        kFontCaption, QFont::Normal, kSub);
    tipText->setWordWrap(true);
    tipLayout->addWidget(tipText, 1);
    layout->addWidget(tip);
    return page;
}

QWidget *WirelessCastWindow::buildErrorView()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *banner = new QFrame(page);
    banner->setObjectName(QStringLiteral("wirelessErrorBanner"));
    banner->setAttribute(Qt::WA_StyledBackground, true);
    banner->setFixedHeight(60);
    banner->setStyleSheet(QStringLiteral(
        "QFrame#wirelessErrorBanner { background:#fbf3e3; border:1px solid rgba(210,139,34,51);"
        " border-radius:11px; }"));
    auto *bannerLayout = new QHBoxLayout(banner);
    bannerLayout->setContentsMargins(9, 8, 9, 8);
    bannerLayout->setSpacing(8);
    auto *icon = makeIconLabel(banner, QStringLiteral("alert-triangle"), kAmber, 11, 20,
                               QStringLiteral("rgba(255,255,255,153)"),
                               QStringLiteral("rgba(210,139,34,46)"));
    bannerLayout->addWidget(icon, 0, Qt::AlignTop);
    auto *copy = new QWidget(banner);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    m_errorTitle = makeLabel(copy, QStringLiteral("连接失败：地址或端口不可达"),
                             kFontBody, QFont::DemiBold, kAmberInk);
    m_errorTitle->setFixedHeight(16);
    m_errorDesc = makeLabel(copy, QStringLiteral("请以手机当前显示为准，端口可能会变化"),
                            kFontCaption, QFont::Normal, kSub);
    m_errorDesc->setWordWrap(true);
    copyLayout->addWidget(m_errorTitle);
    copyLayout->addWidget(m_errorDesc);
    bannerLayout->addWidget(copy, 1);
    layout->addWidget(banner);
    layout->addSpacing(8);

    layout->addWidget(buildAddressEditor(&m_errorIpEdit, &m_errorPortEdit, &m_errorHelper,
                                         QStringLiteral("wirelessError")));
    layout->addSpacing(8);

    m_retryButton = makePrimaryButton(page, QStringLiteral("重试连接"),
                                      QStringLiteral("wirelessRetryButton"));
    m_retryButton->setAccessibleName(QStringLiteral("重试连接"));
    connect(m_retryButton, &QPushButton::clicked, this, [this] {
        const QString ip = m_errorIpEdit->text().trimmed();
        const QString port = m_errorPortEdit->text().trimmed();
        QString error;
        if (!validateIpPort(ip, port, &error)) {
            auto *box = fieldBoxFor(m_errorIpEdit);
            if (box) box->setInvalid(!validIp(ip));
            const bool portOk = validPort(port);
            if (m_errorPortEdit->property("invalid").toBool() != !portOk) {
                m_errorPortEdit->setProperty("invalid", !portOk);
                m_errorPortEdit->style()->unpolish(m_errorPortEdit);
                m_errorPortEdit->style()->polish(m_errorPortEdit);
            }
            setErrorHelper(error, QStringLiteral("is-error"));
            (validIp(ip) ? m_errorPortEdit : m_errorIpEdit)->setFocus();
            return;
        }
        auto *box = fieldBoxFor(m_errorIpEdit);
        if (box) box->setInvalid(false);
        if (m_errorPortEdit->property("invalid").toBool()) {
            m_errorPortEdit->setProperty("invalid", false);
            m_errorPortEdit->style()->unpolish(m_errorPortEdit);
            m_errorPortEdit->style()->polish(m_errorPortEdit);
        }
        setErrorHelper(QString::fromUtf8(kErrorHelper));
        m_ipEdit->setText(ip);
        m_portEdit->setText(port);
        startConnectTo(ip, port);
    });
    layout->addWidget(m_retryButton);
    layout->addSpacing(2);

    m_errorPairButton = makeGhostButton(page, QStringLiteral("首次连接？配对新设备"),
                                        QStringLiteral("wirelessErrorPairButton"));
    m_errorPairButton->setAccessibleName(QStringLiteral("配对新设备"));
    connect(m_errorPairButton, &QPushButton::clicked, this, &WirelessCastWindow::openPairSheet);
    layout->addWidget(m_errorPairButton, 0, Qt::AlignHCenter);
    layout->addStretch(1);

    m_errorHelpButton = makeCardButton(page, QStringLiteral("wirelessErrorHelpEntry"),
        QStringLiteral("book-open"), QStringLiteral("仍然连不上？查看完整步骤"),
        QStringLiteral("首次配对与调试地址的获取方法"), true);
    connect(m_errorHelpButton, &QPushButton::clicked, this, &WirelessCastWindow::openHelpSheet);
    layout->addWidget(m_errorHelpButton);
    return page;
}

QWidget *WirelessCastWindow::buildFoot()
{
    auto *foot = new QWidget(this);
    foot->setFixedHeight(14);
    auto *layout = new QHBoxLayout(foot);
    layout->setContentsMargins(2, 0, 0, 0);
    layout->setSpacing(5);
    auto *dot = new QLabel(foot);
    dot->setFixedSize(4, 4);
    dot->setStyleSheet(QStringLiteral("background:#2f80ed; border-radius:2px;"));
    m_footDot = dot;
    layout->addWidget(dot, 0, Qt::AlignVCenter);
    auto *text = new ElidedLabel(foot);
    text->setObjectName(QStringLiteral("wirelessFootText"));
    text->setFont(UIHelper::uiFont(kFontCaption));
    setTextColor(text, kFaint);
    text->setFixedHeight(13);
    m_footText = text;
    layout->addWidget(text, 1);
    m_foot = foot;
    return foot;
}

void WirelessCastWindow::buildPairSheet()
{
    auto *overlay = new SheetOverlay(this);
    overlay->setObjectName(QStringLiteral("wirelessPairOverlay"));
    overlay->onDismiss = [this] { closePairSheet(); };
    m_pairOverlay = overlay;

    auto *sheet = new QFrame(overlay);
    sheet->setObjectName(QStringLiteral("wirelessPairSheet"));
    sheet->setAttribute(Qt::WA_StyledBackground, true);
    // 底部半径跟着面板玻璃走（内缩 1px 后取 -1），圆角才不会在窗口边缘溢出。
    const int sheetBottomRadius = qRound(surfaceRadius(this)) - 1;
    sheet->setStyleSheet(QStringLiteral(
        "QFrame#wirelessPairSheet { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 #fdfeff, stop:1 #f7fbfd); border-top:1px solid rgba(255,255,255,217);"
        " border-top-left-radius:20px; border-top-right-radius:20px;"
        " border-bottom-left-radius:%1px; border-bottom-right-radius:%1px; }")
        .arg(sheetBottomRadius));
    sheet->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_pairSheet = sheet;
    auto *layout = new QVBoxLayout(sheet);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *gripRow = new QWidget(sheet);
    gripRow->setFixedHeight(13);
    auto *gripLayout = new QHBoxLayout(gripRow);
    gripLayout->setContentsMargins(0, 7, 0, 2);
    gripLayout->setSpacing(0);
    gripLayout->addStretch(1);
    auto *grip = new QWidget(gripRow);
    grip->setFixedSize(34, 4);
    grip->setAttribute(Qt::WA_StyledBackground, true);
    grip->setStyleSheet(QStringLiteral("background:rgba(120,150,170,71); border-radius:2px;"));
    gripLayout->addWidget(grip);
    gripLayout->addStretch(1);
    layout->addWidget(gripRow);

    auto *head = new QWidget(sheet);
    head->setFixedHeight(48);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(16, 4, 12, 8);
    headLayout->setSpacing(10);
    auto *titleCopy = new QWidget(head);
    auto *titleLayout = new QVBoxLayout(titleCopy);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(1);
    auto *title = makeLabel(titleCopy, QStringLiteral("配对新设备"), kFontSheet, QFont::DemiBold, kInk);
    title->setFixedHeight(20);
    auto *sub = makeLabel(titleCopy, QStringLiteral("设备未授权或重新授权时使用，只需一次"),
                          kFontCaption, QFont::Normal, kFaint);
    sub->setFixedHeight(13);
    titleLayout->addWidget(title);
    titleLayout->addWidget(sub);
    headLayout->addWidget(titleCopy, 1);
    auto *close = new QPushButton(head);
    close->setObjectName(QStringLiteral("wirelessPairClose"));
    close->setAccessibleName(QStringLiteral("关闭配对"));
    close->setFixedSize(28, 28);
    close->setCursor(Qt::PointingHandCursor);
    close->setStyleSheet(sheetCloseStyle());
    close->setIcon(toneIcon(QStringLiteral("x"), kSub, close));
    close->setIconSize(QSize(12, 12));
    connect(close, &QPushButton::clicked, this, &WirelessCastWindow::closePairSheet);
    m_pairCloseButton = close;
    headLayout->addWidget(close, 0, Qt::AlignTop);
    layout->addWidget(head);

    auto *body = new QWidget(sheet);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(16, 2, 16, 14);
    bodyLayout->setSpacing(0);
    auto *lede = makeLabel(body,
        QStringLiteral("已经授权过这台电脑？不需要配对码，关闭本页直接输入无线调试地址即可。"),
        kFontBody, QFont::Normal, kSub);
    lede->setWordWrap(true);
    lede->setAttribute(Qt::WA_TransparentForMouseEvents);
    bodyLayout->addWidget(lede);
    bodyLayout->addSpacing(10);

    auto addLabelRow = [body, bodyLayout](const QString &labelText, const QString &hintText) {
        auto *row = new QWidget(body);
        row->setFixedHeight(18);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        auto *label = makeLabel(row, labelText, kFontBody, QFont::DemiBold, kSub);
        auto *hint = makeLabel(row, hintText, kFontCaption, QFont::Normal, kFaint);
        rowLayout->addWidget(label);
        rowLayout->addStretch(1);
        rowLayout->addWidget(hint);
        bodyLayout->addWidget(row);
        return row;
    };

    addLabelRow(QStringLiteral("配对地址"), QStringLiteral("IP:配对端口"));
    auto *addrField = new FieldBox(body, QStringLiteral("wifi"), QStringLiteral("粘贴"));
    addrField->edit()->setObjectName(QStringLiteral("wirelessPairAddress"));
    addrField->edit()->setAccessibleName(QStringLiteral("配对地址"));
    addrField->edit()->setPlaceholderText(QStringLiteral("IP:配对端口"));
    m_pairAddressEdit = addrField->edit();
    bodyLayout->addWidget(addrField);
    bodyLayout->addSpacing(7);

    addLabelRow(QStringLiteral("配对码"), QStringLiteral("6 位数字"));
    auto *codeField = new FieldBox(body, QStringLiteral("key"), QStringLiteral("粘贴"));
    codeField->edit()->setObjectName(QStringLiteral("wirelessPairCode"));
    codeField->edit()->setAccessibleName(QStringLiteral("6 位配对码"));
    codeField->edit()->setPlaceholderText(QStringLiteral("6 位数字"));
    codeField->edit()->setMaxLength(6);
    codeField->edit()->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("\\d{0,6}")), codeField->edit()));
    codeField->edit()->setFont(UIHelper::uiFont(kFontEmphasis, QFont::DemiBold));
    m_pairCodeEdit = codeField->edit();
    bodyLayout->addWidget(codeField);
    bodyLayout->addSpacing(3);

    m_pairError = makeLabel(body, QString(), kFontCaption, QFont::Normal, kAmberInk);
    m_pairError->setObjectName(QStringLiteral("wirelessPairError"));
    m_pairError->setWordWrap(true);
    m_pairError->hide();
    bodyLayout->addWidget(m_pairError);
    bodyLayout->addSpacing(4);

    m_pairButton = makePrimaryButton(body, QStringLiteral("配对设备"),
                                     QStringLiteral("wirelessPairButton"));
    m_pairButton->setAccessibleName(QStringLiteral("配对设备"));
    connect(m_pairButton, &QPushButton::clicked, this, &WirelessCastWindow::startPair);
    connect(addrField->actionButton(), &QPushButton::clicked, this, [this] {
        const QString text = QApplication::clipboard()->text().trimmed();
        const QRegularExpressionMatch match = QRegularExpression(
            QStringLiteral("(\\d{1,3}(?:\\.\\d{1,3}){3}:\\d{1,5})")).match(text);
        if (match.hasMatch()) {
            m_pairAddressEdit->setText(match.captured(1));
            m_pairAddressEdit->setFocus();
        } else {
            showToast(QStringLiteral("剪贴板中没有有效的配对地址"));
        }
    });
    connect(codeField->actionButton(), &QPushButton::clicked, this, [this] {
        const QString digits = QApplication::clipboard()->text().remove(QRegularExpression(
            QStringLiteral("\\D"))).left(6);
        if (digits.isEmpty()) {
            showToast(QStringLiteral("剪贴板中没有 6 位配对码"));
            return;
        }
        m_pairCodeEdit->setText(digits);
        m_pairCodeEdit->setFocus();
    });
    bodyLayout->addWidget(m_pairButton);
    bodyLayout->addSpacing(10);

    auto *note = new QFrame(body);
    note->setObjectName(QStringLiteral("wirelessPairNote"));
    note->setAttribute(Qt::WA_StyledBackground, true);
    note->setStyleSheet(QStringLiteral(
        "QFrame#wirelessPairNote { background:#fbf3e3; border:1px solid rgba(210,139,34,51);"
        " border-radius:11px; }"));
    auto *noteLayout = new QHBoxLayout(note);
    noteLayout->setContentsMargins(9, 8, 9, 8);
    noteLayout->setSpacing(8);
    auto *noteIcon = makeIconLabel(note, QStringLiteral("info"), kAmber, 10, 18,
        QStringLiteral("rgba(255,255,255,153)"), QStringLiteral("rgba(210,139,34,46)"));
    noteLayout->addWidget(noteIcon, 0, Qt::AlignTop);
    auto *noteCopy = new QWidget(note);
    auto *noteCopyLayout = new QVBoxLayout(noteCopy);
    noteCopyLayout->setContentsMargins(0, 0, 0, 0);
    noteCopyLayout->setSpacing(1);
    auto *noteTitle = makeLabel(noteCopy, QStringLiteral("配对后返回连接页"),
                                kFontBody, QFont::DemiBold, kAmberInk);
    auto *noteDesc = makeLabel(noteCopy,
        QStringLiteral("配对端口和调试端口不同；请在无线调试主页查看新的 IP:端口。"),
        kFontCaption, QFont::Normal, kSub);
    noteDesc->setWordWrap(true);
    noteCopyLayout->addWidget(noteTitle);
    noteCopyLayout->addWidget(noteDesc);
    noteLayout->addWidget(noteCopy, 1);
    bodyLayout->addWidget(note);
    layout->addWidget(body);

    auto *shadow = new QGraphicsDropShadowEffect(sheet);
    shadow->setBlurRadius(30);
    shadow->setOffset(0, -6);
    shadow->setColor(QColor(25, 55, 75, 64));
    sheet->setGraphicsEffect(shadow);

    overlay->setSheet(sheet);
}

void WirelessCastWindow::buildHelpSheet()
{
    auto *overlay = new SheetOverlay(this);
    overlay->setObjectName(QStringLiteral("wirelessHelpOverlay"));
    overlay->onDismiss = [this] { closeHelpSheet(); };
    m_helpOverlay = overlay;

    auto *sheet = new QFrame(overlay);
    sheet->setObjectName(QStringLiteral("wirelessHelpSheet"));
    sheet->setAttribute(Qt::WA_StyledBackground, true);
    const int sheetBottomRadius = qRound(surfaceRadius(this)) - 1;
    sheet->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpSheet { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 #fdfeff, stop:1 #f7fbfd); border-top:1px solid rgba(255,255,255,217);"
        " border-top-left-radius:20px; border-top-right-radius:20px;"
        " border-bottom-left-radius:%1px; border-bottom-right-radius:%1px; }")
        .arg(sheetBottomRadius));
    sheet->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_helpSheet = sheet;
    auto *layout = new QVBoxLayout(sheet);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *gripRow = new QWidget(sheet);
    gripRow->setFixedHeight(13);
    auto *gripLayout = new QHBoxLayout(gripRow);
    gripLayout->setContentsMargins(0, 7, 0, 2);
    gripLayout->setSpacing(0);
    gripLayout->addStretch(1);
    auto *grip = new QWidget(gripRow);
    grip->setFixedSize(34, 4);
    grip->setAttribute(Qt::WA_StyledBackground, true);
    grip->setStyleSheet(QStringLiteral("background:rgba(120,150,170,71); border-radius:2px;"));
    gripLayout->addWidget(grip);
    gripLayout->addStretch(1);
    layout->addWidget(gripRow);

    auto *head = new QWidget(sheet);
    head->setFixedHeight(48);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(16, 4, 12, 8);
    headLayout->setSpacing(10);
    auto *titleCopy = new QWidget(head);
    auto *titleLayout = new QVBoxLayout(titleCopy);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(1);
    auto *title = makeLabel(titleCopy, QStringLiteral("连接无线调试"), kFontSheet, QFont::DemiBold, kInk);
    title->setFixedHeight(20);
    auto *sub = makeLabel(titleCopy, QStringLiteral("已授权直接连接 · 未授权先配对"),
                          kFontCaption, QFont::Normal, kFaint);
    titleLayout->addWidget(title);
    titleLayout->addWidget(sub);
    headLayout->addWidget(titleCopy, 1);
    auto *close = new QPushButton(head);
    close->setObjectName(QStringLiteral("wirelessHelpClose"));
    close->setAccessibleName(QStringLiteral("关闭帮助"));
    close->setFixedSize(28, 28);
    close->setCursor(Qt::PointingHandCursor);
    close->setStyleSheet(sheetCloseStyle());
    close->setIcon(toneIcon(QStringLiteral("x"), kSub, close));
    close->setIconSize(QSize(12, 12));
    connect(close, &QPushButton::clicked, this, &WirelessCastWindow::closeHelpSheet);
    m_helpCloseButton = close;
    headLayout->addWidget(close, 0, Qt::AlignTop);
    layout->addWidget(head);

    auto *scroll = new QScrollArea(sheet);
    scroll->setObjectName(QStringLiteral("wirelessHelpScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background:transparent; border:none; }"
        "QScrollArea > QWidget > QWidget { background:transparent; }"
        "QScrollBar:vertical { background:transparent; width:4px; margin:0; }"
        "QScrollBar::handle:vertical { background:rgba(105,142,162,71); border-radius:2px; min-height:24px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }"));
    auto *content = new QWidget;
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(16, 4, 16, 10);
    contentLayout->setSpacing(0);

    auto *ready = new QFrame(content);
    ready->setObjectName(QStringLiteral("wirelessHelpReady"));
    ready->setAttribute(Qt::WA_StyledBackground, true);
    ready->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpReady { background:#eaf7f0; border:1px solid rgba(28,157,91,41);"
        " border-radius:10px; }"));
    auto *readyLayout = new QHBoxLayout(ready);
    readyLayout->setContentsMargins(9, 7, 9, 7);
    readyLayout->setSpacing(7);
    auto *check = new QLabel(ready);
    check->setFixedSize(10, 10);
    check->setPixmap(toneIcon(QStringLiteral("check"), kGreen, check).pixmap(10, 10));
    readyLayout->addWidget(check, 0, Qt::AlignTop);
    auto *readyText = makeLabel(ready,
        QStringLiteral("已配对过？直接输入无线调试主页的 IP:端口，无需重复配对。"),
        kFontBody, QFont::Normal, kGreenInk);
    readyText->setWordWrap(true);
    readyLayout->addWidget(readyText, 1);
    contentLayout->addWidget(ready);
    contentLayout->addSpacing(6);

    auto addStep = [content, contentLayout](int number, const QString &stepTitle,
                                            const QString &stepDesc) {
        auto *row = new QWidget(content);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 8, 0, 8);
        rowLayout->setSpacing(9);
        auto *badge = makeLabel(row, QString::number(number), kFontCaption, QFont::DemiBold, kAccentStrong);
        badge->setFixedSize(18, 18);
        badge->setAlignment(Qt::AlignCenter);
        badge->setStyleSheet(QStringLiteral(
            "QLabel { background:rgba(47,128,237,26); border-radius:6px; color:#1f63c7; }"));
        rowLayout->addWidget(badge, 0, Qt::AlignTop);
        auto *copy = new QWidget(row);
        auto *copyLayout = new QVBoxLayout(copy);
        copyLayout->setContentsMargins(0, 0, 0, 0);
        copyLayout->setSpacing(2);
        auto *title = makeLabel(copy, stepTitle, kFontEmphasis, QFont::DemiBold, kInk);
        auto *desc = makeLabel(copy, stepDesc, kFontBody, QFont::Normal, kSub);
        desc->setWordWrap(true);
        copyLayout->addWidget(title);
        copyLayout->addWidget(desc);
        rowLayout->addWidget(copy, 1);
        contentLayout->addWidget(row);
        auto *line = new QFrame(content);
        line->setFixedHeight(1);
        line->setStyleSheet(QStringLiteral("background:rgba(120,150,170,41);"));
        contentLayout->addWidget(line);
    };
    addStep(1, QStringLiteral("连接同一个网络"), QStringLiteral("手机和电脑连接同一个 Wi-Fi。"));
    addStep(2, QStringLiteral("开启无线调试"), QStringLiteral("设置 → 开发者选项 → 无线调试。"));
    addStep(3, QStringLiteral("未授权设备先配对"), QStringLiteral("使用配对码配对设备；已授权可跳过。"));
    addStep(4, QStringLiteral("输入地址并连接"), QStringLiteral("回到无线调试主页，查看 IP:端口并输入。"));

    auto *note = new QFrame(content);
    note->setObjectName(QStringLiteral("wirelessHelpPortNote"));
    note->setAttribute(Qt::WA_StyledBackground, true);
    note->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpPortNote { background:#fbf3e3; border:1px solid rgba(210,139,34,51);"
        " border-radius:10px; }"));
    auto *noteLayout = new QHBoxLayout(note);
    noteLayout->setContentsMargins(9, 8, 9, 8);
    noteLayout->setSpacing(8);
    auto *noteIcon = makeIconLabel(note, QStringLiteral("info"), kAmber, 10, 18,
        QStringLiteral("rgba(255,255,255,153)"), QStringLiteral("rgba(210,139,34,46)"));
    noteLayout->addWidget(noteIcon, 0, Qt::AlignTop);
    auto *noteCopy = new QWidget(note);
    auto *noteCopyLayout = new QVBoxLayout(noteCopy);
    noteCopyLayout->setContentsMargins(0, 0, 0, 0);
    noteCopyLayout->setSpacing(1);
    auto *noteTitle = makeLabel(noteCopy, QStringLiteral("配对端口 ≠ 调试端口"),
                                kFontBody, QFont::DemiBold, kAmberInk);
    auto *noteDesc = makeLabel(noteCopy,
        QStringLiteral("配对完成后，以无线调试主页顶部的 IP:端口 为准。"),
        kFontCaption, QFont::Normal, kSub);
    noteDesc->setWordWrap(true);
    noteCopyLayout->addWidget(noteTitle);
    noteCopyLayout->addWidget(noteDesc);
    noteLayout->addWidget(noteCopy, 1);
    contentLayout->addSpacing(8);
    contentLayout->addWidget(note);
    contentLayout->addStretch(1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);

    auto *footer = new QFrame(sheet);
    footer->setObjectName(QStringLiteral("wirelessHelpFooter"));
    footer->setAttribute(Qt::WA_StyledBackground, true);
    footer->setFixedHeight(58);
    footer->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHelpFooter { background:rgba(255,255,255,168);"
        " border-top:1px solid rgba(120,150,170,41);"
        " border-bottom-left-radius:%1px; border-bottom-right-radius:%1px; }")
        .arg(sheetBottomRadius));
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(16, 10, 16, 12);
    m_helpDoneButton = makePrimaryButton(footer, QStringLiteral("知道了"),
                                         QStringLiteral("wirelessHelpDone"));
    m_helpDoneButton->setAccessibleName(QStringLiteral("知道了"));
    m_helpDoneButton->setFixedHeight(36);
    connect(m_helpDoneButton, &QPushButton::clicked, this, &WirelessCastWindow::closeHelpSheet);
    footerLayout->addWidget(m_helpDoneButton);
    layout->addWidget(footer);

    auto *shadow = new QGraphicsDropShadowEffect(sheet);
    shadow->setBlurRadius(30);
    shadow->setOffset(0, -6);
    shadow->setColor(QColor(25, 55, 75, 64));
    sheet->setGraphicsEffect(shadow);

    overlay->setSheet(sheet);
}

void WirelessCastWindow::setView(View view)
{
    m_view = view;
    if (m_stack) m_stack->setCurrentIndex(static_cast<int>(view));

    if (view == View::Connecting) {
        const bool restoring = m_reconnecting;
        const QString sub = restoring ? QStringLiteral("正在恢复投屏，请稍候") :
            (m_sessionSerial.isEmpty() ? QStringLiteral("正在建立无线调试连接") : m_sessionSerial);
        updateHeroTone(QStringLiteral("blue"), QStringLiteral("wifi"), kAccent,
                       restoring ? QStringLiteral("正在恢复投屏") : QStringLiteral("正在连接手机"),
                       sub, QStringLiteral("连接中"), QStringLiteral("info"));
        if (m_connectingTitle)
            m_connectingTitle->setText(restoring ? QStringLiteral("正在恢复投屏")
                                                 : QStringLiteral("正在连接手机"));
        if (m_connectingSub)
            m_connectingSub->setText(restoring
                ? QStringLiteral("投屏已断开，正在重新连接…\n请保持手机屏幕亮起")
                : QStringLiteral("连接成功后会自动启动投屏\n请保持手机屏幕亮起"));
        setFootText(restoring ? QStringLiteral("正在恢复投屏，请保持手机亮屏")
                              : QStringLiteral("通常需要 3–10 秒，请保持手机亮屏"),
                    QStringLiteral("blue"));
    } else if (view == View::Streaming) {
        updateHeroTone(QStringLiteral("green"), QStringLiteral("monitor-smartphone"), kGreenInk,
                       QStringLiteral("无线投屏中"), m_sessionSerial,
                       QStringLiteral("投屏中"), QStringLiteral("ok"));
        updateStreamAddress();
        setFootText(QStringLiteral("关闭画面窗口后会尝试恢复投屏"), QStringLiteral("green"));
    } else if (view == View::Error) {
        updateHeroTone(QStringLiteral("amber"), QStringLiteral("alert-triangle"), kAmber,
                       QStringLiteral("连接没有完成"), QStringLiteral("请检查 IP 和端口"),
                       QStringLiteral("连接失败"), QStringLiteral("warn"));
        setFootText(QStringLiteral("无线调试关闭或重启后会分配新端口"), QStringLiteral("amber"));
    } else {
        const bool hasAddress = validIp(m_ipEdit ? m_ipEdit->text().trimmed() : QString());
        updateHeroTone(QStringLiteral("blue"), QStringLiteral("wifi"), kAccent,
                       QStringLiteral("无线调试投屏"),
                       hasAddress ? QStringLiteral("IP 已带入 · 确认端口")
                                  : QStringLiteral("填写手机无线调试地址"),
                       QStringLiteral("待连接"), QStringLiteral("info"));
        setFootText(QStringLiteral("无线调试关闭或重启后，端口会变化"), QStringLiteral("blue"));
    }
}

void WirelessCastWindow::updateHeroTone(const QString &tone, const QString &iconName,
                                        const QColor &iconColor, const QString &title,
                                        const QString &subtitle, const QString &pill,
                                        const QString &pillTone)
{
    if (!m_hero) return;
    QString top = QStringLiteral("#FEFFFF");
    QString bottom = QStringLiteral("#F6FBFE");
    QString border = QStringLiteral("rgba(108,147,173,56)");
    QString wellBg = QStringLiteral("rgba(47,128,237,26)");
    QString wellBorder = QStringLiteral("rgba(47,128,237,46)");
    if (tone == QStringLiteral("green")) {
        bottom = QStringLiteral("#F4FAF7");
        border = QStringLiteral("rgba(28,157,91,51)");
        wellBg = QStringLiteral("rgba(234,247,240,199)");
        wellBorder = QStringLiteral("rgba(28,157,91,46)");
    } else if (tone == QStringLiteral("amber")) {
        bottom = QStringLiteral("#FDFAF4");
        border = QStringLiteral("rgba(210,139,34,56)");
        wellBg = QStringLiteral("rgba(251,243,227,209)");
        wellBorder = QStringLiteral("rgba(210,139,34,51)");
    }
    m_hero->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHero { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 %1, stop:1 %2); border:1px solid %3; border-radius:14px; }")
        .arg(top, bottom, border));
    if (m_heroIcon) {
        m_heroIcon->setStyleSheet(QStringLiteral(
            "QLabel { background:%1; border:1px solid %2; border-radius:11px; }")
            .arg(wellBg, wellBorder));
        m_heroIcon->setPixmap(toneIcon(iconName, iconColor, m_heroIcon).pixmap(17, 17));
    }
    m_heroTitle->setText(title);
    m_heroSub->setText(subtitle);
    m_heroSub->setFont(UIHelper::uiFont(kFontBody));
    setTextColor(m_heroSub, kSub);
    auto *statusPill = static_cast<StatusPill *>(m_heroPill);
    if (statusPill) statusPill->setState(pillTone, pill);
}

void WirelessCastWindow::setFootText(const QString &text, const QString &tone)
{
    if (m_footText) m_footText->setText(text);
    if (!m_footDot) return;
    QColor color = kAccent;
    if (tone == QStringLiteral("green")) color = kGreen;
    else if (tone == QStringLiteral("amber")) color = kAmber;
    m_footDot->setStyleSheet(QStringLiteral(
        "background:rgb(%1,%2,%3); border-radius:2px;")
        .arg(color.red()).arg(color.green()).arg(color.blue()));
}

void WirelessCastWindow::setFieldsEnabled(bool enabled)
{
    if (m_ipEdit) m_ipEdit->setEnabled(enabled);
    if (m_portEdit) m_portEdit->setEnabled(enabled);
    if (m_connectButton) m_connectButton->setEnabled(enabled);
    if (m_errorIpEdit) m_errorIpEdit->setEnabled(enabled);
    if (m_errorPortEdit) m_errorPortEdit->setEnabled(enabled);
    if (m_retryButton) m_retryButton->setEnabled(enabled);
}

void WirelessCastWindow::setDirectHelper(const QString &text, const QString &tone)
{
    if (!m_directHelper) return;
    m_directHelper->setText(text);
    m_directHelper->setFont(UIHelper::uiFont(kFontCaption));
    m_directHelper->setStyleSheet(QString());
    setTextColor(m_directHelper, tone == QStringLiteral("is-error") ? kAmberInk :
                                 tone == QStringLiteral("ok") ? kGreenInk : kFaint);
}

void WirelessCastWindow::setErrorHelper(const QString &text, const QString &tone)
{
    if (!m_errorHelper) return;
    m_errorHelper->setText(text);
    m_errorHelper->setFont(UIHelper::uiFont(kFontCaption));
    m_errorHelper->setStyleSheet(QString());
    setTextColor(m_errorHelper, tone == QStringLiteral("is-error") ? kAmberInk :
                                 tone == QStringLiteral("ok") ? kGreenInk : kFaint);
}

void WirelessCastWindow::setPairError(const QString &text)
{
    if (!m_pairError) return;
    m_pairError->setText(text);
    m_pairError->setVisible(!text.isEmpty());
}

void WirelessCastWindow::setPairBusy(bool busy)
{
    if (!m_pairButton) return;
    m_pairButton->setText(busy ? QStringLiteral("配对中…") : QStringLiteral("配对设备"));
    m_pairButton->setEnabled(!busy);
    if (m_pairAddressEdit) m_pairAddressEdit->setReadOnly(busy);
    if (m_pairCodeEdit) m_pairCodeEdit->setReadOnly(busy);
    if (busy) setPairError(QString());
}

void WirelessCastWindow::updateSessionFromManager()
{
    if (m_sessionSerial.isEmpty()) return;
    const auto entries = DeviceManager::instance()->deviceEntries();
    for (const auto &entry : entries) {
        if (entry.serial == m_sessionSerial && !entry.model.trimmed().isEmpty()) {
            m_sessionNameText = entry.model.trimmed();
            break;
        }
    }
    updateStreamAddress();
}

void WirelessCastWindow::updateStreamAddress()
{
    if (m_sessionAddress) m_sessionAddress->setText(m_sessionSerial);
    if (m_sessionName)
        m_sessionName->setText(m_sessionNameText.isEmpty() ? QStringLiteral("无线设备")
                                                           : m_sessionNameText);
}

void WirelessCastWindow::showToast(const QString &text)
{
    if (!m_toast) return;
    m_toast->setText(text);
    m_toast->adjustSize();
    if (m_toast->width() > 262) m_toast->setFixedWidth(262);
    const int x = (width() - m_toast->width()) / 2;
    const int y = height() - m_toast->height() - 28;
    m_toast->move(qMax(8, x), qMax(8, y));
    m_toast->show();
    m_toast->raise();
    m_toastTimer.start();
}

bool WirelessCastWindow::validIp(const QString &ip)
{
    const QStringList parts = ip.trimmed().split(QLatin1Char('.'));
    if (parts.size() != 4) return false;
    for (const QString &part : parts) {
        if (part.isEmpty() || part.size() > 3) return false;
        for (const QChar ch : part) if (!ch.isDigit()) return false;
        const int value = part.toInt();
        if (value < 0 || value > 255) return false;
    }
    return true;
}

bool WirelessCastWindow::validPort(const QString &port)
{
    const QString value = port.trimmed();
    if (value.isEmpty() || value.size() > 5) return false;
    for (const QChar ch : value) if (!ch.isDigit()) return false;
    const int number = value.toInt();
    return number > 0 && number <= 65535;
}

bool WirelessCastWindow::validAddress(const QString &address)
{
    const int separator = address.lastIndexOf(QLatin1Char(':'));
    if (separator <= 0) return false;
    return validIp(address.left(separator)) && validPort(address.mid(separator + 1));
}

bool WirelessCastWindow::validateIpPort(const QString &ip, const QString &port, QString *error) const
{
    if (!validIp(ip)) {
        if (error) *error = QStringLiteral("IP 格式应为 192.168.x.x");
        return false;
    }
    if (!validPort(port)) {
        if (error) *error = QStringLiteral("端口应为 1–65535");
        return false;
    }
    return true;
}

bool WirelessCastWindow::validatePairInput(QString *error) const
{
    if (!m_pairAddressEdit || !m_pairCodeEdit) return false;
    const QString address = m_pairAddressEdit->text().trimmed();
    const QString code = m_pairCodeEdit->text().trimmed();
    if (!validAddress(address)) {
        if (error) *error = QStringLiteral("配对地址格式应为 IP:端口");
        return false;
    }
    if (!QRegularExpression(QStringLiteral("\\d{6}")).match(code).hasMatch()) {
        if (error) *error = QStringLiteral("配对码应为 6 位数字");
        return false;
    }
    return true;
}

void WirelessCastWindow::startConnect()
{
    if (!m_ipEdit || !m_portEdit) return;
    if (m_adbBusy) {
        showToast(QStringLiteral("ADB 正在处理上一个操作，请稍候"));
        return;
    }
    m_discovery->stop();
    if (m_castController && m_castController->state() != ScreenCastController::Idle) {
        setErrorState(QStringLiteral("当前已有投屏会话"),
                      QStringLiteral("请先停止当前投屏，再连接无线设备"),
                      m_castController->currentSerial());
        m_wantsSession = false;
        return;
    }
    const QString ip = m_ipEdit->text().trimmed();
    const QString port = m_portEdit->text().trimmed();
    QString error;
    const bool ok = validateIpPort(ip, port, &error);
    auto *ipBox = fieldBoxFor(m_ipEdit);
    if (ipBox) ipBox->setInvalid(!validIp(ip));
    const bool portOk = validPort(port);
    if (m_portEdit->property("invalid").toBool() != !portOk) {
        m_portEdit->setProperty("invalid", !portOk);
        m_portEdit->style()->unpolish(m_portEdit);
        m_portEdit->style()->polish(m_portEdit);
    }
    if (!ok) {
        setDirectHelper(error, QStringLiteral("is-error"));
        (validIp(ip) ? m_portEdit : m_ipEdit)->setFocus();
        return;
    }
    m_userEditedAddress = true;
    setDirectHelper(QString::fromUtf8(kDefaultHelper));
    startConnectTo(ip, port);
}

void WirelessCastWindow::startConnectTo(const QString &ip, const QString &port)
{
    m_discovery->stop();
    if (m_adbProcess || m_adbBusy) {
        showToast(QStringLiteral("ADB 正在处理上一个操作，请稍候"));
        return;
    }
    if (m_castController && m_castController->state() != ScreenCastController::Idle) {
        setErrorState(QStringLiteral("当前已有投屏会话"),
                      QStringLiteral("请先停止当前投屏，再连接无线设备"),
                      m_castController->currentSerial());
        m_wantsSession = false;
        return;
    }
    m_sessionSerial = ip + QLatin1Char(':') + port;
    m_sessionNameText.clear();
    m_sessionNameText = QStringLiteral("无线设备");
    m_wantsSession = true;
    m_userStopping = false;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_lastCastError.clear();
    m_reconnectTimer.stop();
    setView(View::Connecting);
    startAdb(AdbAction::Connect, {QStringLiteral("connect"), m_sessionSerial}, 12000);
}

void WirelessCastWindow::cancelConnection()
{
    m_userStopping = true;
    m_wantsSession = false;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    cancelPendingConnect();
    if (m_castController &&
        (m_castController->state() == ScreenCastController::Starting ||
         m_castController->state() == ScreenCastController::Streaming)) {
        m_castController->stop();
    }
    resetToDirect();
    showToast(QStringLiteral("已取消连接"));
}

void WirelessCastWindow::startPair()
{
    if (!m_pairAddressEdit || !m_pairCodeEdit) return;
    QString error;
    const bool ok = validatePairInput(&error);
    const QString address = m_pairAddressEdit->text().trimmed();
    const QString code = m_pairCodeEdit->text().trimmed();
    auto *addressBox = fieldBoxFor(m_pairAddressEdit);
    auto *codeBox = fieldBoxFor(m_pairCodeEdit);
    if (addressBox) addressBox->setInvalid(!validAddress(address));
    if (codeBox) codeBox->setInvalid(!QRegularExpression(QStringLiteral("\\d{6}")).match(code).hasMatch());
    if (!ok) {
        setPairError(error);
        (validAddress(address) ? m_pairCodeEdit : m_pairAddressEdit)->setFocus();
        return;
    }
    if (m_castController && m_castController->state() != ScreenCastController::Idle) {
        setPairError(QStringLiteral("请先停止当前投屏"));
        return;
    }
    m_discovery->stop();
    if (m_adbProcess || m_adbBusy) {
        setPairError(QStringLiteral("ADB 正在处理上一个操作，请稍候"));
        return;
    }
    setPairError();
    setPairBusy(true);
    startAdb(AdbAction::Pair, {QStringLiteral("pair"), address, code}, 25000);
}

void WirelessCastWindow::completePairing(const QString &pairAddress)
{
    const int separator = pairAddress.lastIndexOf(QLatin1Char(':'));
    const QString ip = separator > 0 ? pairAddress.left(separator) : QString();
    if (!validIp(ip)) {
        setPairBusy(false);
        setPairError(QStringLiteral("配对返回的 IP 无效，请重新配对"));
        return;
    }
    setPairBusy(false);
    if (m_pairCodeEdit) m_pairCodeEdit->clear();
    m_ipEdit->setText(ip);
    m_userEditedAddress = false;
    m_sessionNameText.clear();
    saveAddress();
    closePairSheet();
    setView(View::Direct);
    setDirectHelper(QStringLiteral("配对成功，请填写手机显示的端口"), QStringLiteral("ok"));
    m_portEdit->setFocus();
    m_portEdit->selectAll();
    startDiscovery();
    showToast(QStringLiteral("配对成功"));
}

void WirelessCastWindow::startDiscovery()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (!isVisible() || m_discovery->isActive()) return;
    if (m_adbProcess || m_adbBusy || m_userEditedAddress) return;
    if (m_castController && m_castController->state() != ScreenCastController::Idle) return;
    if (m_view != View::Direct) return;
    setDirectHelper(QStringLiteral("正在自动查找无线调试设备…"));
    m_discovery->start();
}

void WirelessCastWindow::startDisconnect()
{
    if (m_sessionSerial.isEmpty() || m_adbProcess || m_adbBusy) return;
    startAdb(AdbAction::Disconnect,
             {QStringLiteral("disconnect"), m_sessionSerial}, 5000);
}

void WirelessCastWindow::startAdb(AdbAction action, const QStringList &arguments, int timeoutMs)
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (m_adbProcess) return;
    m_adbAction = action;
    m_adbOutput.clear();
    m_adbBusy = true;
    auto *process = ProcessManager::createProcess(this);
    m_adbProcess = process;
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process == m_adbProcess) m_adbOutput += process->readAllStandardOutput();
    });
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process == m_adbProcess) m_adbOutput += process->readAllStandardError();
    });
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process, action](int exitCode, QProcess::ExitStatus exitStatus) {
        if (process != m_adbProcess) return;
        m_adbOutput += process->readAllStandardOutput();
        m_adbOutput += process->readAllStandardError();
        m_adbTimeout.stop();
        m_adbProcess = nullptr;
        m_adbAction = AdbAction::None;
        m_adbBusy = false;
        ProcessManager::disconnectBusiness(process);
        process->deleteLater();
        handleAdbFinished(action, exitCode, exitStatus, m_adbOutput);
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process, action](QProcess::ProcessError error) {
        if (process != m_adbProcess || error != QProcess::FailedToStart) return;
        m_adbTimeout.stop();
        m_adbProcess = nullptr;
        m_adbAction = AdbAction::None;
        m_adbBusy = false;
        ProcessManager::disconnectBusiness(process);
        process->deleteLater();
        handleAdbFailure(action, QStringLiteral("无法启动 ADB，请检查工具文件"));
    });
    m_adbTimeout.start(timeoutMs);
    process->start(ResourceExtractor::getAdbPath(), arguments);
}

void WirelessCastWindow::cancelAdb()
{
    m_adbTimeout.stop();
    QProcess *process = m_adbProcess;
    m_adbProcess = nullptr;
    m_adbAction = AdbAction::None;
    m_adbBusy = false;
    if (!process) return;
    ProcessManager::disconnectBusiness(process);
    if (process->state() != QProcess::NotRunning) {
        AsyncProcess::dispose(process);
        return;
    }
    process->deleteLater();
}

void WirelessCastWindow::handleAdbFinished(AdbAction action, int exitCode,
                                           QProcess::ExitStatus exitStatus, const QString &output)
{
    const bool ok = exitStatus == QProcess::NormalExit && exitCode == 0;
    if (action == AdbAction::Pair) {
        if (ok && output.contains(QStringLiteral("successfully paired"), Qt::CaseInsensitive))
            handlePairSuccess(m_pairAddressEdit ? m_pairAddressEdit->text().trimmed() : QString());
        else
            handlePairFailure(output);
        return;
    }
    if (action == AdbAction::Connect) {
        const QString lower = output.toLower();
        const bool connected = ok && (lower.contains(QStringLiteral("connected to")) ||
            lower.contains(QStringLiteral("already connected to"))) &&
            !lower.contains(QStringLiteral("failed")) && !lower.contains(QStringLiteral("cannot"));
        if (connected) handleConnectSuccess();
        else handleConnectFailure(output);
        return;
    }
    if (action == AdbAction::Disconnect) {
        if (!ok) showToast(QStringLiteral("无线连接已在本地停止"));
    }
}

void WirelessCastWindow::handleAdbFailure(AdbAction action, const QString &message)
{
    if (action == AdbAction::Pair) {
        setPairBusy(false);
        setPairError(message);
    } else if (action == AdbAction::Connect) {
        m_awaitingStream = false;
        m_reconnecting = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("连接失败"), message, m_sessionSerial);
    }
}

void WirelessCastWindow::handleConnectSuccess()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    m_awaitingStream = true;
    m_lastCastError.clear();
    m_userEditedAddress = false;
    saveAddress();
    updateStreamAddress();
    if (!m_castController) {
        m_awaitingStream = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("投屏启动失败"),
                      QStringLiteral("投屏控制器不可用"), m_sessionSerial);
        return;
    }
    QString error;
    if (!m_castController->startWireless(m_sessionSerial, &error)) {
        m_awaitingStream = false;
        m_reconnecting = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("投屏启动失败"), error, m_sessionSerial);
        return;
    }
}

void WirelessCastWindow::handleConnectFailure(const QString &output)
{
    m_reconnecting = false;
    m_awaitingStream = false;
    m_wantsSession = false;
    m_sessionStarted = false;
    const QString lower = output.toLower();
    QString title = QStringLiteral("连接失败");
    QString message = QStringLiteral("请确认无线调试仍开启，并检查 IP 和端口");
    QString helper = QString::fromUtf8(kErrorHelper);
    if (lower.contains(QStringLiteral("authenticate")) ||
        lower.contains(QStringLiteral("unauthorized")) ||
        lower.contains(QStringLiteral("failed to authenticate"))) {
        title = QStringLiteral("设备尚未授权");
        message = QStringLiteral("请先在手机上通过配对码完成一次配对");
        helper = QStringLiteral("配对后再回到本页重试连接");
    } else if (lower.contains(QStringLiteral("cannot")) ||
               lower.contains(QStringLiteral("failed to connect")) ||
               lower.contains(QStringLiteral("refused")) ||
               lower.contains(QStringLiteral("timed out"))) {
        title = QStringLiteral("连接失败：地址或端口不可达");
        message = QStringLiteral("请以手机当前显示为准，端口可能会变化");
    }
    setErrorState(title, message, m_sessionSerial);
    setErrorHelper(helper);
    if (m_errorPairButton) m_errorPairButton->setVisible(true);
}

void WirelessCastWindow::handlePairSuccess(const QString &pairAddress)
{
    setPairBusy(false);
    completePairing(pairAddress);
}

void WirelessCastWindow::handlePairFailure(const QString &output)
{
    setPairBusy(false);
    const QString lower = output.toLower();
    if (lower.contains(QStringLiteral("wrong")) ||
        lower.contains(QStringLiteral("incorrect")) ||
        lower.contains(QStringLiteral("password")) ||
        lower.contains(QStringLiteral("auth"))) {
        setPairError(QStringLiteral("配对码不正确，请以手机当前显示为准"));
    } else if (lower.contains(QStringLiteral("cannot")) ||
               lower.contains(QStringLiteral("failed to connect")) ||
               lower.contains(QStringLiteral("refused")) ||
               lower.contains(QStringLiteral("timed out"))) {
        setPairError(QStringLiteral("无法连接配对端口，请确认手机配对页面仍打开"));
    } else {
        setPairError(QStringLiteral("配对失败，请检查配对地址和配对码"));
    }
}

void WirelessCastWindow::handleDiscoveryOutput(const QString &output)
{
    if (m_userEditedAddress) return;
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QRegularExpression endpoint(QStringLiteral("(\\d{1,3}(?:\\.\\d{1,3}){3}):(\\d{1,5})"));
    QString firstIp;
    QString firstPort;
    QString matchingIp;
    QString matchingPort;
    const QString currentIp = m_ipEdit ? m_ipEdit->text().trimmed() : QString();
    for (const QString &line : lines) {
        if (!line.contains(QStringLiteral("_adb-tls-connect._tcp."))) continue;
        const QRegularExpressionMatch match = endpoint.match(line);
        if (!match.hasMatch()) continue;
        const QString ip = match.captured(1);
        const QString port = match.captured(2);
        if (!validIp(ip) || !validPort(port)) continue;
        if (firstIp.isEmpty()) {
            firstIp = ip;
            firstPort = port;
        }
        if (!currentIp.isEmpty() && ip == currentIp) {
            matchingIp = ip;
            matchingPort = port;
            break;
        }
    }
    const QString ip = matchingIp.isEmpty() ? firstIp : matchingIp;
    const QString port = matchingIp.isEmpty() ? firstPort : matchingPort;
    if (ip.isEmpty()) {
        if (m_ipEdit && m_ipEdit->text().trimmed().isEmpty())
            setDirectHelper(QStringLiteral("未自动发现设备；请填写手机无线调试主页地址"));
        else
            setDirectHelper(QString::fromUtf8(kDefaultHelper));
        return;
    }
    applyDiscoveredAddress(ip, port);
}

void WirelessCastWindow::applyDiscoveredAddress(const QString &ip, const QString &port)
{
    if (m_userEditedAddress) return;
    if (!validIp(ip) || !validPort(port)) return;
    m_ipEdit->setText(ip);
    m_portEdit->setText(port);
    auto *ipBox = fieldBoxFor(m_ipEdit);
    if (ipBox) ipBox->setInvalid(false);
    if (m_portEdit->property("invalid").toBool()) {
        m_portEdit->setProperty("invalid", false);
        m_portEdit->style()->unpolish(m_portEdit);
        m_portEdit->style()->polish(m_portEdit);
    }
    setDirectHelper(QStringLiteral("已自动发现 %1:%2").arg(ip, port));
    setView(View::Direct);
}

void WirelessCastWindow::handleCastStateChanged()
{
    if (!m_castController) return;
    const ScreenCastController::State state = m_castController->state();
    if (state == ScreenCastController::Starting) {
        if (m_wantsSession && !m_userStopping) setView(View::Connecting);
        return;
    }
    if (state == ScreenCastController::Streaming) {
        if (!m_wantsSession || m_userStopping || !m_castController->isWireless()) return;
        m_sessionSerial = m_castController->currentSerial();
        m_sessionStarted = true;
        m_awaitingStream = false;
        m_reconnecting = false;
        m_lastCastError.clear();
        updateSessionFromManager();
        setView(View::Streaming);
        return;
    }
    if (state == ScreenCastController::Stopping) return;
    if (state != ScreenCastController::Idle) return;

    if (!m_wantsSession || m_userStopping) {
        if (m_view == View::Connecting || m_view == View::Streaming) resetToDirect();
        return;
    }
    if (m_sessionStarted) {
        m_sessionStarted = false;
        if (!m_lastCastError.isEmpty()) {
            const QString message = m_lastCastError;
            m_lastCastError.clear();
            m_wantsSession = false;
            setErrorState(QStringLiteral("投屏已结束"), message, m_sessionSerial);
        } else {
            scheduleReconnect();
        }
    } else if (m_awaitingStream) {
        m_awaitingStream = false;
        m_wantsSession = false;
        const QString message = m_lastCastError.isEmpty()
            ? QStringLiteral("无法启动投屏，请重试") : m_lastCastError;
        m_lastCastError.clear();
        setErrorState(QStringLiteral("投屏启动失败"), message, m_sessionSerial);
    }
}

void WirelessCastWindow::handleCastStartFailed(const QString &message)
{
    m_lastCastError = message;
}

void WirelessCastWindow::scheduleReconnect()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (!m_wantsSession || m_userStopping || m_reconnecting) return;
    m_reconnecting = true;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_lastCastError.clear();
    setView(View::Connecting);
    m_reconnectTimer.start();
}

void WirelessCastWindow::beginReconnect()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (!m_wantsSession || m_userStopping) {
        m_reconnecting = false;
        return;
    }
    if (m_adbProcess || m_adbBusy) {
        m_reconnectTimer.start(600);
        return;
    }
    if (!validAddress(m_sessionSerial)) {
        m_reconnecting = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("投屏已断开"),
                      QStringLiteral("无线调试地址无效，请重新连接"), m_sessionSerial);
        return;
    }
    m_lastCastError.clear();
    setView(View::Connecting);
    startAdb(AdbAction::Connect,
             {QStringLiteral("connect"), m_sessionSerial}, 12000);
}

void WirelessCastWindow::stopWirelessSession(bool disconnect)
{
    const QString serial = m_sessionSerial;
    m_userStopping = true;
    m_wantsSession = false;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    cancelPendingConnect();
    if (m_castController && m_castController->state() != ScreenCastController::Idle)
        m_castController->stop();
    resetToDirect();
    if (disconnect && !serial.isEmpty()) {
        startDisconnect();
        showToast(QStringLiteral("已断开无线连接"));
    } else {
        showToast(QStringLiteral("已停止投屏"));
    }
}

void WirelessCastWindow::resetToDirect()
{
    m_reconnectTimer.stop();
    m_reconnecting = false;
    m_awaitingStream = false;
    m_sessionStarted = false;
    setView(View::Direct);
    setDirectHelper(QString::fromUtf8(kDefaultHelper));
    auto *ipBox = m_ipEdit ? fieldBoxFor(m_ipEdit) : nullptr;
    if (ipBox) ipBox->setInvalid(false);
    if (m_portEdit && m_portEdit->property("invalid").toBool()) {
        m_portEdit->setProperty("invalid", false);
        m_portEdit->style()->unpolish(m_portEdit);
        m_portEdit->style()->polish(m_portEdit);
    }
}

void WirelessCastWindow::setErrorState(const QString &title, const QString &message,
                                       const QString &address)
{
    m_awaitingStream = false;
    m_reconnecting = false;
    if (m_errorTitle) m_errorTitle->setText(title);
    if (m_errorDesc) m_errorDesc->setText(message);
    QString ip;
    QString port;
    if (!address.isEmpty()) {
        const int separator = address.lastIndexOf(QLatin1Char(':'));
        if (separator > 0) {
            ip = address.left(separator);
            port = address.mid(separator + 1);
        } else if (validIp(address)) {
            ip = address;
        }
    }
    if (ip.isEmpty() && m_ipEdit) ip = m_ipEdit->text().trimmed();
    if (port.isEmpty() && m_portEdit) port = m_portEdit->text().trimmed();
    if (m_errorIpEdit && validIp(ip)) m_errorIpEdit->setText(ip);
    if (m_errorPortEdit && validPort(port)) m_errorPortEdit->setText(port);
    auto *errorBox = m_errorIpEdit
        ? fieldBoxFor(m_errorIpEdit) : nullptr;
    if (errorBox) errorBox->setInvalid(false);
    if (m_errorPortEdit && m_errorPortEdit->property("invalid").toBool()) {
        m_errorPortEdit->setProperty("invalid", false);
        m_errorPortEdit->style()->unpolish(m_errorPortEdit);
        m_errorPortEdit->style()->polish(m_errorPortEdit);
    }
    setErrorHelper(QString::fromUtf8(kErrorHelper));
    setView(View::Error);
}

void WirelessCastWindow::cancelPendingConnect()
{
    m_discovery->stop();
    if (m_adbAction == AdbAction::Connect || m_adbAction == AdbAction::Pair) {
        cancelAdb();
    }
}

void WirelessCastWindow::openPairSheet()
{
    if (!m_pairOverlay || !m_pairSheet) return;
    m_discovery->stop();
    closeHelpSheet();
    const QString ip = m_ipEdit ? m_ipEdit->text().trimmed() : QString();
    if (validIp(ip) && m_pairAddressEdit) {
        const QString current = m_pairAddressEdit->text().trimmed();
        const QString currentIp = current.section(QLatin1Char(':'), 0, 0);
        if (current.isEmpty() || currentIp != ip)
            m_pairAddressEdit->setText(ip + QLatin1Char(':'));
    }
    setPairError();
    positionOverlays();
    m_pairOverlay->show();
    m_pairOverlay->raise();
    if (m_pairAddressEdit) {
        m_pairAddressEdit->setFocus();
        m_pairAddressEdit->setCursorPosition(m_pairAddressEdit->text().size());
    }
}

void WirelessCastWindow::closePairSheet()
{
    if (m_adbAction == AdbAction::Pair) cancelAdb();
    setPairBusy(false);
    if (m_pairOverlay) m_pairOverlay->hide();
    if (m_view == View::Error) {
        if (m_errorPairButton) m_errorPairButton->setFocus();
    } else if (m_pairEntryButton) {
        m_pairEntryButton->setFocus();
    }
}

void WirelessCastWindow::openHelpSheet()
{
    if (!m_helpOverlay || !m_helpSheet) return;
    closePairSheet();
    positionOverlays();
    m_helpOverlay->show();
    m_helpOverlay->raise();
    if (m_helpCloseButton) m_helpCloseButton->setFocus();
}

void WirelessCastWindow::closeHelpSheet()
{
    if (m_helpOverlay) m_helpOverlay->hide();
    if (m_view == View::Error) {
        if (m_errorHelpButton) m_errorHelpButton->setFocus();
    } else if (m_helpEntryButton) {
        m_helpEntryButton->setFocus();
    }
}

bool WirelessCastWindow::dismissOverlay()
{
    if (m_helpOverlay && m_helpOverlay->isVisible()) {
        closeHelpSheet();
        return true;
    }
    if (m_pairOverlay && m_pairOverlay->isVisible()) {
        closePairSheet();
        return true;
    }
    return false;
}

bool WirelessCastWindow::hasOpenOverlay() const
{
    return (m_pairOverlay && m_pairOverlay->isVisible()) ||
           (m_helpOverlay && m_helpOverlay->isVisible());
}

void WirelessCastWindow::positionOverlays()
{
    const QRect area = rect();
    if (m_pairOverlay) m_pairOverlay->setGeometry(area);
    if (m_helpOverlay) m_helpOverlay->setGeometry(area);
    if (m_pairSheet) m_pairSheet->setMaximumHeight(qMax(240, height() - 20));
    if (m_helpSheet) m_helpSheet->setFixedHeight(qMax(240, height() - 20));
}

void WirelessCastWindow::loadSavedAddress()
{
    QSettings settings;
    QString ip = settings.value(QStringLiteral("WirelessCast/LastIp")).toString().trimmed();
    QString port = settings.value(QStringLiteral("WirelessCast/LastPort")).toString().trimmed();
    if (!validIp(ip)) ip.clear();
    if (!validPort(port)) port.clear();
    if (ip.isEmpty()) {
        const auto entries = DeviceManager::instance()->deviceEntries();
        for (const auto &entry : entries) {
            const int separator = entry.serial.lastIndexOf(QLatin1Char(':'));
            if (separator <= 0) continue;
            const QString candidateIp = entry.serial.left(separator);
            const QString candidatePort = entry.serial.mid(separator + 1);
            if (validIp(candidateIp) && validPort(candidatePort)) {
                ip = candidateIp;
                port = candidatePort;
                break;
            }
        }
    }
    m_userEditedAddress = false;
    if (m_ipEdit) m_ipEdit->setText(ip);
    if (m_portEdit) m_portEdit->setText(port);
}

void WirelessCastWindow::saveAddress()
{
    if (!m_ipEdit || !m_portEdit) return;
    const QString ip = m_ipEdit->text().trimmed();
    const QString port = m_portEdit->text().trimmed();
    if (!validIp(ip)) return;
    QSettings settings;
    settings.setValue(QStringLiteral("WirelessCast/LastIp"), ip);
    if (validPort(port))
        settings.setValue(QStringLiteral("WirelessCast/LastPort"), port);
}

void WirelessCastWindow::prepareForShow()
{
    if (!m_castController) {
        if (m_view != View::Error) setView(View::Direct);
        return;
    }
    const ScreenCastController::State state = m_castController->state();
    if (state != ScreenCastController::Idle && m_castController->isWireless()) {
        m_sessionSerial = m_castController->currentSerial();
        m_wantsSession = true;
        m_userStopping = false;
        if (state == ScreenCastController::Streaming) {
            m_sessionStarted = true;
            m_awaitingStream = false;
            m_reconnecting = false;
            updateSessionFromManager();
            setView(View::Streaming);
        } else if (state == ScreenCastController::Starting) {
            m_awaitingStream = true;
            setView(View::Connecting);
        } else {
            m_wantsSession = false;
            m_userStopping = true;
            resetToDirect();
        }
        return;
    }
    if (state != ScreenCastController::Idle) {
        if (m_view != View::Error) {
            m_wantsSession = false;
            m_userStopping = true;
            setErrorState(QStringLiteral("当前已有投屏会话"),
                          QStringLiteral("请先在主菜单停止当前投屏"), QString());
        }
        return;
    }
    if (m_adbProcess || m_adbBusy) return;
    if (m_wantsSession) return;
    if (m_view == View::Error) return;
    setView(View::Direct);
}

void WirelessCastWindow::notifyExternalCastStop()
{
    m_wantsSession = false;
    m_userStopping = true;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    if (m_view == View::Connecting || m_view == View::Streaming) resetToDirect();
}

void WirelessCastWindow::prepareForApplicationShutdown()
{
    m_applicationShuttingDown = true;
    m_wantsSession = false;
    m_userStopping = true;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    m_discovery->stop();
    m_toastTimer.stop();
    // Retain a running QProcess for ProcessManager's subsequent drain. Do not
    // issue adb disconnect or start another command while exiting.
    cancelAdb();
}

void WirelessCastWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    positionOverlays();
    prepareForShow();
    if (m_view == View::Direct && !m_userEditedAddress && !m_adbBusy &&
        (!m_castController || m_castController->state() == ScreenCastController::Idle)) {
        startDiscovery();
    }
}

void WirelessCastWindow::hideEvent(QHideEvent *event)
{
    m_discovery->stop();
    closePairSheet();
    closeHelpSheet();
    QWidget::hideEvent(event);
}

void WirelessCastWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionOverlays();
}
