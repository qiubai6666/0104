#include "deviceoperationlease.h"
#include "devicecheckwindow.h"
#include "elidedlabel.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "resourceextractor.h"
#include "uihelper.h"
#include "devicemanager.h"
#include "fastbootdiagnostics.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMimeData>
#include <QMoveEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcessEnvironment>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QWindow>
#include <QtMath>
#include <cmath>
#include <functional>
#include <memory>

namespace {

constexpr qreal kTwoPi = 6.28318530717958647692;
const QColor kInk("#22364a");
const QColor kSub("#647585");
const QColor kFaint("#8b9ba8");
const QColor kAccent("#2f80ed");
const QColor kAccentStrong("#1f63c7");
const QColor kGreen("#1c9d5b");
const QColor kGreenInk("#127645");
const QColor kAmber("#d28b22");
const QColor kAmberInk("#8b5a0b");
const QColor kGreenBg("#eaf7f0");
const QColor kAmberBg("#fbf3e3");
const QColor kBlueBg("#eaf2fe");
const QColor kField("#f7fafd");
const QColor kFieldBorder("#d7e3ec");
const QColor kDisabledField("#f3f6f9");
const QColor kDisabledBorder("#e4ebf1");
const QColor kDisabledText("#8fa0ae");
const QColor kOutlineInk("#2c4356");

QColor withAlpha(const QColor &color, int alpha)
{
    QColor result(color);
    result.setAlpha(alpha);
    return result;
}

QFont uiFont(int pixelSize, QFont::Weight weight = QFont::Normal)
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

QFont monoFont(int pixelSize, QFont::Weight weight = QFont::Normal)
{
    QFont font;
    font.setFamilies(QStringList() << QStringLiteral("Consolas")
                                   << QStringLiteral("Cascadia Mono")
                                   << QStringLiteral("Courier New"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    return font;
}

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
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px; font-weight:600;"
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
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px; font-weight:600;"
        " padding:0 6px; }"
        "QPushButton:hover:enabled { background:rgba(47,128,237,26); border-color:rgba(47,128,237,97); color:#1f63c7; }"
        "QPushButton:pressed:enabled { background:rgba(47,128,237,44); }"
        "QPushButton:focus { border-color:rgba(47,128,237,133); }"
        "QPushButton:disabled { background:#f3f6f9; border-color:#e4ebf1; color:#8fa0ae; }");
}

QString ghostButtonStyle()
{
    return QStringLiteral(
        "QPushButton { border:0; background:transparent; padding:0; color:#647585;"
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:11px; font-weight:600;"
        " text-align:left; }"
        "QPushButton:hover:enabled { color:#1f63c7; }"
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

void addTextRow(QHash<QString, QString> *target, const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) continue;
        int separator = line.indexOf(QChar(0xff1a));
        if (separator < 0) separator = line.indexOf(QLatin1Char(':'));
        if (separator <= 0) continue;
        QString key = line.left(separator).trimmed();
        const QString value = line.mid(separator + 1).trimmed();
        if (value.isEmpty()) continue;
        if (key == QStringLiteral("代号") || key == QStringLiteral("设备代号"))
            key = QStringLiteral("设备代号");
        else if (key == QStringLiteral("分区") || key == QStringLiteral("活动分区")
                 || key == QStringLiteral("A/B 分区"))
            key = QStringLiteral("A/B 分区");
        else if (key == QStringLiteral("解锁") || key == QStringLiteral("解锁状态"))
            key = QStringLiteral("解锁状态");
        target->insert(key, value);
    }
}

QHash<QString, QString> parsedDetails(const QString &text)
{
    QHash<QString, QString> result;
    addTextRow(&result, text);
    return result;
}

QHash<QString, QString> detailFields(const QString &snapshot)
{
    QHash<QString, QString> fields = parsedDetails(snapshot);
    auto *manager = DeviceManager::instance();
    const QHash<QString, QString> basic = parsedDetails(manager->getDeviceDetails());
    for (auto it = basic.constBegin(); it != basic.constEnd(); ++it) fields.insert(it.key(), it.value());
    const QHash<QString, QString> extended = parsedDetails(manager->getExtendedDeviceDetails());
    if (!extended.isEmpty()) {
        const QString extendedSerial = extended.value(QStringLiteral("设备序列号"));
        const QString serial = manager->deviceSerial();
        if (extendedSerial.isEmpty() || extendedSerial == QStringLiteral("未知")
            || serial.isEmpty() || extendedSerial == serial) {
            for (auto it = extended.constBegin(); it != extended.constEnd(); ++it)
                fields.insert(it.key(), it.value());
        }
    }
    return fields;
}

bool isKnown(const QString &value)
{
    return !value.isEmpty() && value != QStringLiteral("未知")
           && value != QStringLiteral("获取中…") && value != QStringLiteral("—");
}

enum UiState {
    StateDisconnected,
    StateAdb,
    StateFastboot,
    StateTransfer,
    StateOperation
};

class ModePill final : public QLabel
{
public:
    explicit ModePill(QWidget *parent = nullptr) : QLabel(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFont(uiFont(10, QFont::DemiBold));
        setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    }

    void setTone(const QColor &textColor, const QColor &dotColor,
                 const QColor &fillColor, const QColor &borderColor)
    {
        m_textColor = textColor;
        m_dotColor = dotColor;
        m_fillColor = fillColor;
        m_borderColor = borderColor;
        update();
    }

    QSize sizeHint() const override
    {
        return QSize(QFontMetrics(font()).horizontalAdvance(text()) + 25, 20);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(m_borderColor, 1));
        painter.setBrush(m_fillColor);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_dotColor);
        painter.drawEllipse(QRectF(7.5, 7.5, 5, 5));
        painter.setPen(m_textColor);
        painter.setFont(font());
        painter.drawText(QRectF(17, 0, width() - 21, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text());
    }

private:
    QColor m_textColor = kGreenInk;
    QColor m_dotColor = kGreen;
    QColor m_fillColor = kGreenBg;
    QColor m_borderColor = withAlpha(kGreen, 36);
};

class DeviceCard final : public QWidget
{
public:
    explicit DeviceCard(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_Hover, true);
    }

    void setInteractive(bool interactive)
    {
        if (m_interactive == interactive) return;
        m_interactive = interactive;
        setCursor(interactive ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

    std::function<void()> onDoubleClick;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        path.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
        painter.setClipPath(path);

        QLinearGradient base(0, 0, width(), height());
        base.setColorAt(0, QColor(255, 255, 255, 252));
        base.setColorAt(1, QColor(246, 251, 254, 242));
        painter.fillPath(path, base);

        QRadialGradient glow(QPointF(width() - 4, 0), width() * 0.58);
        glow.setColorAt(0, withAlpha(kAccent, m_hover ? 36 : 26));
        glow.setColorAt(1, withAlpha(kAccent, 0));
        painter.fillPath(path, glow);

        painter.setClipping(false);
        painter.setPen(QPen(m_hover && m_interactive ? withAlpha(kAccent, 77) : withAlpha(QColor(108, 147, 173), 56),
                            1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QWidget::enterEvent(event);
        if (!m_interactive) return;
        m_hover = true;
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        m_hover = false;
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (m_interactive && event->button() == Qt::LeftButton && onDoubleClick) {
            onDoubleClick();
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

private:
    bool m_interactive = false;
    bool m_hover = false;
};

class InfoLinkButton final : public QPushButton
{
public:
    explicit InfoLinkButton(QWidget *parent = nullptr) : QPushButton(QStringLiteral("全部信息"), parent)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFont(uiFont(11, QFont::DemiBold));
        setAttribute(Qt::WA_Hover, true);
    }

    QSize sizeHint() const override
    {
        return QSize(QFontMetrics(font()).horizontalAdvance(text()) + 22, 20);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool active = underMouse() || hasFocus();
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(withAlpha(kAccent, isDown() ? 36 : 26));
            painter.drawRoundedRect(QRectF(rect()), 6, 6);
        }
        painter.setPen(active ? kAccentStrong : kSub);
        painter.setFont(font());
        painter.drawText(QRectF(4, 0, width() - 18, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, text());
        const qreal x = width() - 12;
        const qreal y = height() / 2.0;
        painter.setPen(QPen(active ? kAccentStrong : kSub, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF chevron[] = {QPointF(x - 2.5, y - 4.5), QPointF(x + 2.5, y), QPointF(x - 2.5, y + 4.5)};
        painter.drawPolyline(chevron, 3);
        if (hasFocus()) {
            painter.setPen(QPen(withAlpha(kAccent, 56), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

    void changeEvent(QEvent *event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::EnabledChange) update();
    }
};

class SelectButton final : public QPushButton
{
public:
    explicit SelectButton(const QIcon &powerIcon, QWidget *parent = nullptr)
        : QPushButton(QStringLiteral("重启到系统"), parent)
        , m_powerIcon(powerIcon)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFont(uiFont(12, QFont::DemiBold));
        setAttribute(Qt::WA_Hover, true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setExpanded(bool expanded)
    {
        if (m_expanded == expanded) return;
        m_expanded = expanded;
        update();
    }

    bool isExpanded() const { return m_expanded; }

    QSize sizeHint() const override { return QSize(178, 40); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor fill = kField;
        QColor border = kFieldBorder;
        if (!isEnabled()) {
            fill = kDisabledField;
            border = kDisabledBorder;
        } else if (m_expanded) {
            fill = Qt::white;
            border = withAlpha(kAccent, 115);
        } else if (underMouse()) {
            fill = Qt::white;
            border = withAlpha(kAccent, 102);
        }
        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        if (hasFocus()) {
            painter.setPen(QPen(withAlpha(kAccent, 133), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 9, 9);
        }

        const QColor content = isEnabled() ? kSub : kDisabledText;
        if (!m_powerIcon.isNull()) {
            m_powerIcon.paint(&painter, QRect(10, (height() - 13) / 2, 13, 13),
                              Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
        const int textLeft = 30;
        const int textRight = width() - 26;
        painter.setPen(isEnabled() ? kInk : kDisabledText);
        painter.setFont(font());
        const QString shown = QFontMetrics(font()).elidedText(text(), Qt::ElideRight,
                                                              qMax(0, textRight - textLeft));
        painter.drawText(QRect(textLeft, 0, qMax(0, textRight - textLeft), height()),
                         Qt::AlignLeft | Qt::AlignVCenter, shown);

        const qreal x = width() - 16;
        const qreal y = height() / 2.0;
        painter.setPen(QPen(content, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF chevron[] = {
            QPointF(x - 4, y + (m_expanded ? 2 : -2)),
            QPointF(x, y + (m_expanded ? -2 : 2)),
            QPointF(x + 4, y + (m_expanded ? 2 : -2))};
        painter.drawPolyline(chevron, 3);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

    void changeEvent(QEvent *event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::EnabledChange) update();
    }

private:
    QIcon m_powerIcon;
    bool m_expanded = false;
};

class RebootOptionButton final : public QPushButton
{
public:
    RebootOptionButton(const QString &text, const QIcon &icon, const QIcon &checkIcon,
                       QWidget *parent = nullptr)
        : QPushButton(text, parent)
        , m_icon(icon)
        , m_checkIcon(checkIcon)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setFont(uiFont(12));
        setFixedHeight(31);
        setAttribute(Qt::WA_Hover, true);
        setFocusPolicy(Qt::NoFocus);
    }

    void setSelected(bool selected)
    {
        if (m_selected == selected) return;
        m_selected = selected;
        setFont(uiFont(12, selected ? QFont::DemiBold : QFont::Normal));
        setFocusPolicy(selected ? Qt::StrongFocus : Qt::NoFocus);
        update();
    }

    bool isSelected() const { return m_selected; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (m_selected || underMouse()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(withAlpha(kAccent, m_selected ? 14 : 26));
            painter.drawRoundedRect(QRectF(rect()), 7, 7);
        }
        if (hasFocus()) {
            painter.setPen(QPen(withAlpha(kAccent, 102), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
        }
        if (!m_icon.isNull()) {
            m_icon.paint(&painter, QRect(9, (height() - 13) / 2, 13, 13),
                         Qt::AlignCenter, QIcon::Normal);
        }
        painter.setPen(m_selected ? kAccentStrong : kInk);
        painter.setFont(font());
        const QString shown = QFontMetrics(font()).elidedText(text(), Qt::ElideRight, qMax(0, width() - 53));
        painter.drawText(QRect(30, 0, qMax(0, width() - 53), height()),
                         Qt::AlignLeft | Qt::AlignVCenter, shown);
        if (m_selected && !m_checkIcon.isNull()) {
            m_checkIcon.paint(&painter, QRect(width() - 21, (height() - 12) / 2, 12, 12),
                              Qt::AlignCenter, QIcon::Normal);
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

private:
    QIcon m_icon;
    QIcon m_checkIcon;
    bool m_selected = false;
};

class PopupSurface final : public QWidget
{
public:
    explicit PopupSurface(QWidget *parent = nullptr) : QWidget(parent) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(withAlpha(QColor(111, 144, 166), 77), 1));
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }
};

class ProgressTrack final : public QWidget
{
public:
    explicit ProgressTrack(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_timer = new QTimer(this);
        m_timer->setInterval(16);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_phase = (m_phase + 16) % 1250;
            update();
        });
    }

    void setTone(const QColor &tone)
    {
        m_tone = tone;
        update();
    }

    void setValue(qreal value)
    {
        m_value = qBound<qreal>(0, value, 1);
        update();
    }

    void setIndeterminate(bool indeterminate)
    {
        if (m_indeterminate == indeterminate) return;
        m_indeterminate = indeterminate;
        updateTimer();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF rect(0, 0, width(), height());
        painter.setPen(Qt::NoPen);
        painter.setBrush(withAlpha(m_tone, 38));
        painter.drawRoundedRect(rect, height() / 2.0, height() / 2.0);
        painter.setBrush(m_tone);
        if (m_indeterminate) {
            const qreal fillWidth = width() * 0.34;
            const qreal progress = m_phase / 1250.0;
            const qreal x = -fillWidth * 1.1 + progress * fillWidth * 4.3;
            painter.drawRoundedRect(QRectF(x, 0, fillWidth, height()), height() / 2.0, height() / 2.0);
        } else if (m_value > 0) {
            painter.drawRoundedRect(QRectF(0, 0, qMax<qreal>(height(), width() * m_value), height()),
                                    height() / 2.0, height() / 2.0);
        }
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updateTimer();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updateTimer();
    }

private:
    void updateTimer()
    {
        if (m_indeterminate && isVisible()) m_timer->start();
        else m_timer->stop();
    }

    QTimer *m_timer = nullptr;
    QColor m_tone = kAccent;
    qreal m_value = 0;
    int m_phase = 0;
    bool m_indeterminate = false;
};

class WellWidget final : public QWidget
{
public:
    explicit WellWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFixedSize(30, 30);
        m_timer = new QTimer(this);
        m_timer->setInterval(16);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_angle = (m_angle + 18) % 360;
            update();
        });
    }

    void setIcon(const QIcon &icon)
    {
        m_icon = icon;
        m_spinner = false;
        updateTimer();
        update();
    }

    void setTone(const QColor &tone)
    {
        m_tone = tone;
        update();
    }

    void setMuted(bool muted)
    {
        m_muted = muted;
        update();
    }

    void setSpinner(bool spinner)
    {
        m_spinner = spinner;
        updateTimer();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QColor fill = withAlpha(Qt::white, m_tone == kAmber ? 170 : 210);
        QColor border = withAlpha(m_tone, 51);
        if (m_muted) {
            fill = Qt::transparent;
            border = withAlpha(QColor(120, 150, 170), 41);
        }
        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(rect, 9, 9);

        if (m_spinner) {
            painter.save();
            painter.translate(width() / 2.0, height() / 2.0);
            painter.rotate(m_angle);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(withAlpha(m_tone, 56), 2, Qt::SolidLine, Qt::RoundCap));
            painter.drawEllipse(QRectF(-7, -7, 14, 14));
            painter.setPen(QPen(m_tone, 2, Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(QRectF(-7, -7, 14, 14), 60 * 16, 250 * 16);
            painter.restore();
        } else if (!m_icon.isNull()) {
            m_icon.paint(&painter, QRect((width() - 14) / 2, (height() - 14) / 2, 14, 14),
                         Qt::AlignCenter, QIcon::Normal);
        }
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updateTimer();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updateTimer();
    }

private:
    void updateTimer()
    {
        if (m_spinner && isVisible()) m_timer->start();
        else m_timer->stop();
    }

    QTimer *m_timer = nullptr;
    QIcon m_icon;
    QColor m_tone = kAccent;
    int m_angle = 0;
    bool m_spinner = false;
    bool m_muted = false;
};

class StatusDot final : public QWidget
{
public:
    explicit StatusDot(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_timer = new QTimer(this);
        m_timer->setInterval(50);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_phase = (m_phase + 50) % 2200;
            update();
        });
    }

    void setColor(const QColor &color)
    {
        m_color = color;
        update();
    }

    void setPulse(bool pulse)
    {
        m_pulse = pulse;
        updateTimer();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor color = m_color;
        if (m_pulse && width() > 2) {
            const qreal wave = 0.5 + 0.5 * std::cos(kTwoPi * m_phase / 2200.0);
            color.setAlphaF(0.35 + 0.65 * wave);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QRectF(rect()));
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        updateTimer();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        updateTimer();
    }

private:
    void updateTimer()
    {
        if (m_pulse && isVisible()) m_timer->start();
        else m_timer->stop();
    }

    QTimer *m_timer = nullptr;
    QColor m_color = kGreen;
    int m_phase = 0;
    bool m_pulse = false;
};

class RadarWidget final : public QWidget
{
public:
    explicit RadarWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFixedSize(48, 48);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        m_icon = toneIcon(QStringLiteral("smartphone"), kAccent, this);
        m_timer = new QTimer(this);
        m_timer->setInterval(33);
        connect(m_timer, &QTimer::timeout, this, [this]() {
            m_phase = (m_phase + 33) % 2600;
            update();
        });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal progress = (m_phase % 2600) / 2600.0;
        const qreal pulse = qMin<qreal>(1.0, progress / 0.7);
        if (pulse < 1.0) {
            const qreal radius = 19 + 5 * pulse;
            painter.setPen(QPen(withAlpha(kAccent, int(41 * (1.0 - pulse))), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(QPointF(24, 24), radius, radius);
        }
        painter.setPen(QPen(withAlpha(kAccent, 71), 1, Qt::DashLine, Qt::RoundCap));
        painter.setBrush(withAlpha(kAccent, 26));
        painter.drawEllipse(QRectF(5, 5, 38, 38));
        if (!m_icon.isNull())
            m_icon.paint(&painter, QRect(16, 16, 16, 16), Qt::AlignCenter, QIcon::Normal);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        m_timer->start();
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        m_timer->stop();
    }

private:
    QTimer *m_timer = nullptr;
    QIcon m_icon;
    int m_phase = 0;
};

class Hairline final : public QWidget
{
public:
    explicit Hairline(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), withAlpha(QColor(120, 150, 170), 41));
    }

};

class GradientOverlay final : public QWidget
{
public:
    explicit GradientOverlay(bool top, QWidget *parent = nullptr)
        : QWidget(parent), m_top(top)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        QLinearGradient gradient(0, 0, 0, height());
        const QColor base(253, 254, 255, 255);
        gradient.setColorAt(m_top ? 0.0 : 1.0, base);
        gradient.setColorAt(m_top ? 1.0 : 0.0, withAlpha(base, 0));
        painter.fillRect(rect(), gradient);
    }

private:
    bool m_top = true;
};

class FadeScrollArea final : public QScrollArea
{
public:
    explicit FadeScrollArea(QWidget *parent = nullptr) : QScrollArea(parent)
    {
        setFrameShape(QFrame::NoFrame);
        viewport()->setAutoFillBackground(false);
        setAttribute(Qt::WA_TranslucentBackground);
        setStyleSheet(QStringLiteral(
            "QScrollArea { background:transparent; border:none; }"
            "QScrollArea > QWidget > QWidget { background:transparent; }"
            "QScrollBar:vertical { background:transparent; width:4px; margin:0; }"
            "QScrollBar::handle:vertical { background:rgba(105,142,162,71); border-radius:2px; min-height:24px; }"
            "QScrollBar::handle:vertical:hover { background:rgba(105,142,162,120); }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }"));
        m_topFade = new GradientOverlay(true, this);
        m_bottomFade = new GradientOverlay(false, this);
        m_topFade->hide();
        m_bottomFade->hide();
    }

    void setEdgeFades(bool top, bool bottom)
    {
        m_topFade->setVisible(top);
        m_bottomFade->setVisible(bottom);
        if (top) m_topFade->raise();
        if (bottom) m_bottomFade->raise();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QScrollArea::resizeEvent(event);
        const QRect viewportRect = viewport()->geometry();
        m_topFade->setGeometry(viewportRect.x(), viewportRect.y(), viewportRect.width(), 12);
        m_bottomFade->setGeometry(viewportRect.x(), viewportRect.bottom() - 15,
                                  viewportRect.width(), 16);
    }

private:
    GradientOverlay *m_topFade = nullptr;
    GradientOverlay *m_bottomFade = nullptr;
};

class DropSurface final : public QWidget
{
public:
    explicit DropSurface(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::ArrowCursor);
    }

    void setActive(bool active)
    {
        m_active = active;
        setCursor(active ? Qt::DragCopyCursor : Qt::ArrowCursor);
        update();
    }

    void setHighlighted(bool highlighted)
    {
        if (m_highlighted == highlighted) return;
        m_highlighted = highlighted;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool lit = m_active && (m_highlighted || m_hover);
        const QColor border = m_active ? withAlpha(kAccent, lit ? 148 : 77)
                                       : withAlpha(QColor(120, 150, 170), 41);
        const QColor fill = m_active ? withAlpha(kAccent, lit ? 26 : 11)
                                     : withAlpha(QColor(120, 150, 170), 11);
        painter.setPen(QPen(border, 1, lit ? Qt::SolidLine : Qt::DashLine));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }

    void enterEvent(QEnterEvent *event) override
    {
        QWidget::enterEvent(event);
        if (!m_active) return;
        m_hover = true;
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        m_hover = false;
        update();
    }

private:
    bool m_active = false;
    bool m_highlighted = false;
    bool m_hover = false;
};

class NoticePanel final : public QWidget
{
public:
    explicit NoticePanel(const QColor &tone, QWidget *parent = nullptr)
        : QWidget(parent), m_tone(tone) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool amber = m_tone == kAmber;
        painter.setPen(QPen(withAlpha(m_tone, amber ? 56 : 46), 1));
        painter.setBrush(amber ? kAmberBg : withAlpha(kAccent, 26));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }

private:
    QColor m_tone;
};

class DetailsOverlay final : public QWidget
{
public:
    explicit DetailsOverlay(QWidget *parent = nullptr) : QWidget(parent) {}

    void setPanel(QWidget *panel) { m_panel = panel; }

    void setRoundedTop(bool rounded)
    {
        m_roundedTop = rounded;
        update();
    }

    std::function<void()> outsideClick;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        const QRectF area(rect());
        if (m_roundedTop) {
            path.addRoundedRect(area, 24, 24);
        } else {
            path.moveTo(area.left(), area.top());
            path.lineTo(area.right(), area.top());
            path.lineTo(area.right(), area.bottom() - 24);
            path.quadTo(area.right(), area.bottom(), area.right() - 24, area.bottom());
            path.lineTo(area.left() + 24, area.bottom());
            path.quadTo(area.left(), area.bottom(), area.left(), area.bottom() - 24);
            path.closeSubpath();
        }
        painter.fillPath(path, QColor(22, 38, 52, 77));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_panel
            && !m_panel->geometry().contains(event->position().toPoint())) {
            if (outsideClick) outsideClick();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

private:
    QWidget *m_panel = nullptr;
    bool m_roundedTop = false;
};

QString decodeToolBytes(const QByteArray &bytes)
{
    // fastboot 自身输出多为 ASCII/UTF-8；Windows 本地化错误是 ANSI/GBK。
    // 先按 UTF-8 解，出现替换字符再回退本地编码，两种来源都不乱码。
    const QString utf8 = QString::fromUtf8(bytes);
    if (!utf8.contains(QChar::ReplacementCharacter)) return utf8;
    return QString::fromLocal8Bit(bytes);
}

QString decodeProcessOutput(QProcess *process)
{
    const QString out = decodeToolBytes(process->readAllStandardOutput());
    const QString err = decodeToolBytes(process->readAllStandardError());
    QString text = out;
    if (!err.isEmpty())
        text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + err;
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text.trimmed();
}

bool isUsbWriteTimeout(const QString &output)
{
    return FastbootDiagnostics::classify(output) == FastbootDiagnostics::FailureKind::UsbTimeout121;
}

bool isUsbTransportFailure(const QString &output)
{
    return FastbootDiagnostics::isTransportFailure(output);
}

int flashTimeoutMs(const char *name, int fallback)
{
    bool ok = false;
    const int value = qEnvironmentVariableIntValue(name, &ok);
    return ok && value > 0 ? value : fallback;
}

constexpr int kDefaultFastbootSettleMs = 1500;

QString decodeCommandOutput(const QByteArray &standardOutput, const QByteArray &standardError)
{
    QString text = decodeToolBytes(standardOutput);
    const QString error = decodeToolBytes(standardError);
    if (!error.isEmpty()) {
        text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + error;
    }
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text.trimmed();
}

bool containsFastbootProduct(const QString &output)
{
    static const QRegularExpression pattern(
        QStringLiteral("(^|\\n)\\s*(?:\\(bootloader\\)\\s*)?product:\\s*\\S+"));
    return pattern.match(output).hasMatch();
}

QString partitionDisplayName(const QString &partition)
{
    return partition == QStringLiteral("init_boot") ? QStringLiteral("Init_Boot")
                                                    : QStringLiteral("Boot");
}

QString outputTail(const QString &output)
{
    return output.size() > 600 ? QStringLiteral("…") + output.right(600) : output;
}

} // namespace

DeviceCheckWindow::DeviceCheckWindow(QWidget *parent)
    : QWidget(parent)
    , currentProcess(nullptr)
    , waitTimer(nullptr)
    , waitCounter(0)
    , isDragging(false)
    , opacityTimer(nullptr)
{
    setAcceptDrops(true);

    if (!parentWidget()) {
        // 独立窗口：无边框、置顶；嵌入控制中心面板时保持普通子控件。
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground);
    }
    // The main menu owns this persistent submenu. Closing only hides it;
    // never destroy child QProcesses or trigger application exit here.
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_QuitOnClose, false);
    setProperty(DeviceOperationLease::RetainedWindowProperty, true);

    setWindowTitle("设备检测");

    opacityTimer = new QTimer(this);
    opacityTimer->setSingleShot(true);
    connect(opacityTimer, &QTimer::timeout, this, &DeviceCheckWindow::restoreOpacity);

    commandIdleTimer = new QTimer(this);
    commandIdleTimer->setSingleShot(true);
    commandTotalTimer = new QTimer(this);
    commandTotalTimer->setSingleShot(true);

    setupUI();

    auto *manager = DeviceManager::instance();
    connect(manager, &DeviceManager::deviceModeChanged,
            this, &DeviceCheckWindow::onDeviceModeChanged);
    connect(manager, &DeviceManager::deviceDetailsUpdated,
            this, &DeviceCheckWindow::onDeviceInfoUpdated);
    connect(manager, &DeviceManager::extendedDeviceDetailsUpdated,
            this, [this](const QString &) {
        updateDeviceCard();
        if (detailsSheet && detailsSheet->isVisible()) updateDetailsContent();
    });
    connect(manager, &DeviceManager::deviceSelectionChanged,
            this, [this](const QString &) {
        lastInfoSnapshot.clear();
        updateDeviceCard();
        if (detailsSheet && detailsSheet->isVisible()) updateDetailsContent();
    });
    connect(manager, &DeviceManager::manualPauseChanged,
            this, [this](bool) {
        updateUIForMode(DeviceManager::instance()->currentMode());
    });
    connect(manager, &DeviceManager::detectionWarningChanged,
            this, [this](const QString &) { updateFooter(); });

    updateUIForMode(manager->currentMode());

    const QString deviceInfo = manager->getDeviceDetails();
    if (!deviceInfo.isEmpty()) onDeviceInfoUpdated(deviceInfo);
}

DeviceCheckWindow::~DeviceCheckWindow()
{
    if (clickAwayFilterInstalled) {
        qApp->removeEventFilter(this);
        clickAwayFilterInstalled = false;
    }
    // 真正销毁时先断开业务回调，避免终止进程触发下一步操作。
    if (currentProcess) {
        disconnect(currentProcess, nullptr, this, nullptr);
        AsyncProcess::dispose(currentProcess);
        currentProcess = nullptr;
    }
    if (cmdProcess) {
        disconnect(cmdProcess, nullptr, this, nullptr);
        AsyncProcess::dispose(cmdProcess);
        cmdProcess = nullptr;
    }
    DeviceManager::instance()->endConsoleSession(this);
    finishOperation();
    if (monitoringReferenceHeld) {
        monitoringReferenceHeld = false;
        DeviceManager::instance()->releaseFullModeMonitoring();
    }
}

void DeviceCheckWindow::updateMonitoringReference()
{
    const bool needed = isVisible() || operationInProgress;
    if (needed == monitoringReferenceHeld) return;
    monitoringReferenceHeld = needed;
    if (needed) DeviceManager::instance()->ensureMonitoring();
    else DeviceManager::instance()->releaseFullModeMonitoring();
}

void DeviceCheckWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateMonitoringReference();
}

void DeviceCheckWindow::closeEvent(QCloseEvent *event)
{
    closeRebootPopup(false);
    closeDeviceDetails(false);
    // Active reboot/flash/transfer operations continue in the retained window.
    QWidget::closeEvent(event);
}

void DeviceCheckWindow::hideEvent(QHideEvent *event)
{
    closeRebootPopup(false);
    closeDeviceDetails(false);
    setDropHighlight(false);
    QWidget::hideEvent(event);
    updateMonitoringReference();
}

void DeviceCheckWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (detailsSheet) {
        detailsSheet->setGeometry(rect());
        static_cast<DetailsOverlay *>(detailsSheet)->setRoundedTop(isWindow());
        if (detailsSheet->isVisible() && detailsPanel) {
            detailsPanel->setFixedHeight(qMax(160, qMin(402, height() - 28)));
        }
    }
    if (rebootPopup && rebootPopup->isVisible()) positionRebootPopup();
}

bool DeviceCheckWindow::beginOperation(DeviceOperationLease::OperationKind kind)
{
    if (operationInProgress) {
        return false;
    }
    QString error;
    const QString serial = DeviceManager::instance()->operableDeviceSerial(&error);
    if (serial.isEmpty()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "无法操作设备", error, this);
        return false;
    }
    QString leaseError;
    if (!DeviceOperationLease::acquire(this, &leaseError, kind)) {
        // 设备通道被占用时明确提示，避免点击后无任何反馈。
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用", leaseError, this);
        return false;
    }
    closeRebootPopup(false);
    operationSerial = serial;
    operationInProgress = true;
    updateMonitoringReference();
    ++operationGeneration;
    flashStep = FlashStep::Idle;
    autoRecoveryUsed = false;
    systemRecoveryUsed = false;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    commandDone = nullptr;
    operationLabelText = QStringLiteral("正在准备设备操作…");
    firstCommandFailure.clear();
    lastCommandReport.clear();
    updateUIForMode(DeviceManager::instance()->currentMode());
    return true;
}

void DeviceCheckWindow::finishOperation()
{
    if (currentProcess && currentProcess->state() != QProcess::NotRunning) {
        const QPointer<QProcess> process(currentProcess);
        disconnect(process, nullptr, this, nullptr);
        if (commandIdleTimer) commandIdleTimer->stop();
        if (commandTotalTimer) commandTotalTimer->stop();
        ++commandGeneration;
        commandDone = nullptr;
        process->kill();
        AsyncProcess::waitForStopped({process}, this, -1, [this, process](bool) {
            if (process && currentProcess == process) finishOperation();
        });
        return;
    }
    if (currentProcess) {
        releaseOperationProcess(currentProcess);
    }
    if (commandIdleTimer) commandIdleTimer->stop();
    if (commandTotalTimer) commandTotalTimer->stop();
    ++commandGeneration;
    commandDone = nullptr;
    commandStdout.clear();
    commandStderr.clear();
    commandExitCode = -1;
    commandNormalExit = false;
    commandStartFailed = false;
    if (waitTimer) {
        waitTimer->stop();
        waitTimer->deleteLater();
        waitTimer = nullptr;
    }
    fileTransfer = FileTransfer();
    fileTransferSource.clear();
    pendingFlashPartition.clear();
    pendingFlashImage.clear();
    operationSerial.clear();
    ++operationGeneration;
    flashStep = FlashStep::Idle;
    autoRecoveryUsed = false;
    systemRecoveryUsed = false;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    operationInProgress = false;
    updateMonitoringReference();
    DeviceOperationLease::release(this);
    if (monitoringPausedByOperation) {
        monitoringPausedByOperation = false;
        DeviceManager::instance()->resumeMonitoring();
    }
    operationLabelText.clear();
    closeRebootPopup(false);
    updateUIForMode(DeviceManager::instance()->currentMode());
}

bool DeviceCheckWindow::validateOperation(DeviceManager::DeviceMode expectedMode, QString *error) const
{
    const auto *manager = DeviceManager::instance();
    const QString serial = manager->operableDeviceSerial(error);
    if (serial.isEmpty() || manager->currentMode() != expectedMode || serial != operationSerial) {
        if (error && error->isEmpty()) {
            *error = QStringLiteral("设备已断开、切换模式或目标序列号发生变化。");
        }
        return false;
    }
    return true;
}

QStringList DeviceCheckWindow::deviceArguments(const QStringList &arguments) const
{
    QStringList result{QStringLiteral("-s"), operationSerial};
    result += arguments;
    return result;
}

void DeviceCheckWindow::startDeviceCommand(QProcess *process, DeviceManager::DeviceMode mode,
                                           const QStringList &arguments)
{
    const QPointer<QProcess> target(process);
    const QString serial = operationSerial;
    DeviceManager::instance()->verifyOperationTarget(mode, serial, this,
        [this, target, serial, mode, arguments](const QString &verificationError) {
        if (!target || target != currentProcess || !operationInProgress || operationSerial != serial) return;
        QString error = verificationError;
        if (error.isEmpty()) validateOperation(mode, &error);
        if (error.isEmpty() && mode == DeviceManager::Fastboot
            && DeviceManager::instance()->externalFastbootRunning()) {
            error = QStringLiteral("其他终端或工具正在运行 Fastboot，本条命令未执行。");
        }
        if (!error.isEmpty()) {
            releaseOperationProcess(target);
            if (!fileTransfer.files.isEmpty()) {
                finishFileTransfer(error);
            } else {
                finishOperation();
                UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备已变化", error, this);
            }
            return;
        }
        if (mode == DeviceManager::Fastboot) {
            auto trace = std::make_shared<FastbootDiagnostics::CommandTrace>();
            auto clock = std::make_shared<QElapsedTimer>();
            trace->source = QStringLiteral("device-check-reboot");
            trace->serial = serial;
            trace->arguments = deviceArguments(arguments);
            connect(target, &QProcess::started, target, [target, trace, clock] {
                clock->start();
                trace->pid = target->processId();
                trace->reason = QStringLiteral("command-start");
                FastbootDiagnostics::record(*trace);
            });
            connect(target, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    target, [target, trace, clock](int code, QProcess::ExitStatus status) {
                trace->elapsedMs = clock->isValid() ? clock->elapsed() : 0;
                trace->exitCode = code;
                trace->output = target->property("orangeFastbootTraceOutput").toString();
                trace->reason = FastbootDiagnostics::failureName(
                    FastbootDiagnostics::classify(trace->output, false, false, code,
                                                 status == QProcess::NormalExit));
                FastbootDiagnostics::record(*trace);
            });
            connect(target, &QProcess::errorOccurred, target,
                    [target, trace](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart) return;
                trace->reason = QStringLiteral("start-failure");
                trace->output = target->errorString();
                FastbootDiagnostics::record(*trace);
            });
        }
        target->start(mode == DeviceManager::ADB ? ResourceExtractor::getAdbPath()
                                                 : ResourceExtractor::getFastbootPath(),
                      deviceArguments(arguments));
    });
}

QProcess *DeviceCheckWindow::createOperationProcess(bool handleStartFailure)
{
    Q_ASSERT(!currentProcess);
    QProcess *process = ProcessManager::createProcess(this);
    currentProcess = process;
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    if (handleStartFailure) {
        connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
            // Crashed 随后还会触发 finished；只在启动失败时单独收尾。
            if (error != QProcess::FailedToStart || currentProcess != process) {
                return;
            }
            if (!fileTransfer.files.isEmpty()) {
                finishFileTransferProcess(process, false, true);
                return;
            }
            const QString message = process->errorString();
            releaseOperationProcess(process);
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Critical, "启动失败", message, this);
        });
    }
    return process;
}

bool DeviceCheckWindow::releaseOperationProcess(QProcess *process)
{
    if (!process) return true;
    disconnect(process, nullptr, this, nullptr);
    if (currentProcess == process) {
        currentProcess = nullptr;
    }
    if (process->state() != QProcess::NotRunning) {
        AsyncProcess::dispose(process);
        return false;
    }
    process->deleteLater();
    return true;
}

bool DeviceCheckWindow::canAcceptFileTransfer() const
{
    const auto *manager = DeviceManager::instance();
    const QObject *owner = DeviceOperationLease::owner();
    return manager->currentMode() == DeviceManager::ADB
           && !manager->operableDeviceSerial().isEmpty()
           && !operationInProgress
           && (!owner || owner == this);
}

QStringList DeviceCheckWindow::droppedFiles(const QMimeData *mime)
{
    QStringList files;
    if (!mime || !mime->hasUrls()) return files;
    for (const QUrl &url : mime->urls()) {
        const QFileInfo file(url.toLocalFile());
        // Reject the whole drop rather than silently skipping directories or remote URLs.
        if (!url.isLocalFile() || !file.isFile() || !file.isReadable()) return {};
        const QString path = file.absoluteFilePath();
        if (!files.contains(path)) files.append(path);
    }
    return files;
}

void DeviceCheckWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->possibleActions().testFlag(Qt::CopyAction) && canAcceptFileTransfer()
        && !droppedFiles(event->mimeData()).isEmpty()) {
        // ADB push copies files; never tell Explorer to remove the local originals.
        setDropHighlight(true);
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void DeviceCheckWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->possibleActions().testFlag(Qt::CopyAction) && canAcceptFileTransfer()
        && !droppedFiles(event->mimeData()).isEmpty()) {
        setDropHighlight(true);
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void DeviceCheckWindow::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDropHighlight(false);
    QWidget::dragLeaveEvent(event);
}

void DeviceCheckWindow::dropEvent(QDropEvent *event)
{
    setDropHighlight(false);
    const QStringList files = droppedFiles(event->mimeData());
    if (!event->possibleActions().testFlag(Qt::CopyAction) || !canAcceptFileTransfer()
        || files.isEmpty()) {
        event->ignore();
        return;
    }
    if (transferFiles(files)) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

bool DeviceCheckWindow::transferFiles(const QStringList &files, QWidget *source)
{
    if (files.isEmpty() || !canAcceptFileTransfer() || !beginOperation()) return false;
    fileTransferSource = source ? source : this;
    fileTransfer.files = files;
    fileTransfer.serial = operationSerial;
    transferNextFile();
    return true;
}

void DeviceCheckWindow::transferNextFile()
{
    if (fileTransfer.next >= fileTransfer.files.size()) {
        finishFileTransfer();
        return;
    }
    const auto *manager = DeviceManager::instance();
    if (manager->currentMode() != DeviceManager::ADB
        || !manager->deviceSerials().contains(fileTransfer.serial)
        || manager->deviceSerial() != fileTransfer.serial
        || operationSerial != fileTransfer.serial) {
        finishFileTransfer(QStringLiteral("原设备已断开或改变，未继续传输剩余文件。"));
        return;
    }
    updateUIForMode(manager->currentMode());
    const QString path = fileTransfer.files.at(fileTransfer.next);
    QProcess *process = createOperationProcess();
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process](int exitCode, QProcess::ExitStatus status) {
        if (currentProcess != process) return;
        finishFileTransferProcess(process, exitCode == 0 && status == QProcess::NormalExit);
    });
    // Keep Unicode paths intact and pin every push to the device selected for this batch.
    startDeviceCommand(process, DeviceManager::ADB,
                       {"push", path, "/sdcard/" + QFileInfo(path).fileName()});
}

void DeviceCheckWindow::finishFileTransferProcess(QProcess *process, bool success, bool failedToStart)
{
    if (currentProcess != process || fileTransfer.files.isEmpty()) return;
    if (success) {
        ++fileTransfer.succeeded;
    } else {
        QString error = QString::fromUtf8(process->readAllStandardError()).trimmed();
        if (error.isEmpty()) error = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
        if (error.isEmpty()) error = process->errorString();
        fileTransfer.failures.append(QFileInfo(fileTransfer.files.at(fileTransfer.next)).fileName()
                                     + ": " + error.right(512));
    }
    ++fileTransfer.next;
    releaseOperationProcess(process);
    if (failedToStart) {
        finishFileTransfer(QStringLiteral("ADB 启动失败，未继续传输剩余文件。"));
    } else {
        transferNextFile();
    }
}

void DeviceCheckWindow::finishFileTransfer(const QString &interruption)
{
    if (fileTransfer.failures.isEmpty() && interruption.isEmpty()) {
        finishOperation();
        return;
    }
    const int skipped = fileTransfer.files.size() - fileTransfer.next;
    QString message = QStringLiteral("目标：手机共享存储根目录 /sdcard/\n成功：%1，失败：%2，未传输：%3")
                       .arg(fileTransfer.succeeded).arg(fileTransfer.failures.size()).arg(skipped);
    if (!interruption.isEmpty()) message += "\n" + interruption;
    // Bound the dialog size even when a large batch fails.
    for (const QString &error : fileTransfer.failures.mid(0, 5)) message += "\n" + error;
    if (fileTransfer.failures.size() > 5) message += QStringLiteral("\n其余失败文件未展开。");
    // A hidden device page cannot interrupt an active transfer.
    const QPointer<QWidget> source = fileTransferSource;
    finishOperation();
    UIHelper::showCenteredMessageBox(QMessageBox::Warning,
                                    "文件传输未全部完成", message, source.data());
}

void DeviceCheckWindow::setupUI()
{
    if (isWindow()) {
        UIHelper::applyFloatingSurface(this);
        setFixedSize(UIHelper::DrawerWidth, 406);
    }
    setFont(uiFont(12));
    mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(14, 7, 14, 10);

    buildDeviceCard(this);
    mainLayout->addWidget(deviceCard);
    mainLayout->addSpacing(10);
    buildRebootSection(this);
    mainLayout->addSpacing(10);
    buildFlashSection(this);
    mainLayout->addStretch(1);
    buildBottomSlot(this);

    buildRebootPopup();
    buildDetailsSheet();
}

void DeviceCheckWindow::buildDeviceCard(QWidget *parent)
{
    auto *card = new DeviceCard(parent);
    card->setObjectName(QStringLiteral("deviceCard"));
    card->setFixedHeight(138);
    card->setAccessibleName(QStringLiteral("设备信息，双击查看详情"));
    card->onDoubleClick = [this]() { showDeviceDetails(); };
    deviceCard = card;

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(12, 10, 12, 10);
    cardLayout->setSpacing(0);

    auto *topRow = new QWidget(card);
    auto *topLayout = new QHBoxLayout(topRow);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(10);
    auto *pill = new ModePill(topRow);
    pill->setObjectName(QStringLiteral("deviceModePill"));
    modePillLabel = pill;
    topLayout->addWidget(pill, 0, Qt::AlignVCenter);
    topLayout->addStretch(1);
    detectionPauseButton = new QPushButton(topRow);
    detectionPauseButton->setObjectName(QStringLiteral("deviceDetectionPauseButton"));
    detectionPauseButton->setFlat(true);
    detectionPauseButton->setCursor(Qt::PointingHandCursor);
    detectionPauseButton->setFocusPolicy(Qt::StrongFocus);
    detectionPauseButton->setFont(uiFont(11, QFont::DemiBold));
    detectionPauseButton->setFixedHeight(20);
    detectionPauseButton->setStyleSheet(QStringLiteral(
        "QPushButton { color: #647585; background: transparent; border: none; padding: 0 4px; }"
        "QPushButton:hover { color: #1f63c7; }"
        "QPushButton:disabled { color: #b0bcc7; }"));
    detectionPauseButton->setText(QStringLiteral("暂停检测"));
    detectionPauseButton->setAccessibleName(QStringLiteral("暂停设备检测"));
    detectionPauseButton->setToolTip(QStringLiteral("暂停后台设备检测，保留最后已知信息"));
    connect(detectionPauseButton, &QPushButton::clicked,
            this, &DeviceCheckWindow::onToggleDetectionPauseClicked);
    topLayout->addWidget(detectionPauseButton, 0, Qt::AlignVCenter);
    detailsButton = new InfoLinkButton(topRow);
    detailsButton->setObjectName(QStringLiteral("deviceDetailsButton"));
    detailsButton->setAccessibleName(QStringLiteral("查看全部设备信息"));
    detailsButton->setToolTip(QStringLiteral("查看完整设备信息"));
    connect(detailsButton, &QPushButton::clicked, this, &DeviceCheckWindow::showDeviceDetails);
    topLayout->addWidget(detailsButton, 0, Qt::AlignVCenter);
    cardLayout->addWidget(topRow);

    connectedState = new QWidget(card);
    auto *connectedLayout = new QVBoxLayout(connectedState);
    connectedLayout->setContentsMargins(0, 0, 0, 0);
    connectedLayout->setSpacing(0);
    connectedLayout->addSpacing(8);

    deviceNameLabel = new ElidedLabel(connectedState);
    deviceNameLabel->setObjectName(QStringLiteral("deviceName"));
    deviceNameLabel->setFont(uiFont(14, QFont::DemiBold));
    deviceNameLabel->setFixedHeight(19);
    setTextColor(deviceNameLabel, kInk);
    connectedLayout->addWidget(deviceNameLabel);
    connectedLayout->addSpacing(2);

    auto *serialRow = new QWidget(connectedState);
    serialRow->setFixedHeight(12);
    auto *serialLayout = new QHBoxLayout(serialRow);
    serialLayout->setContentsMargins(0, 0, 0, 0);
    serialLayout->setSpacing(5);
    auto *serial = new ElidedLabel(serialRow);
    serial->setObjectName(QStringLiteral("deviceSerial"));
    serial->setFont(monoFont(9));
    serial->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    serial->setMaximumWidth(150);
    setTextColor(serial, kFaint);
    deviceSerialLabel = serial;
    serialLayout->addWidget(serial, 0, Qt::AlignVCenter);
    auto *separator = new StatusDot(serialRow);
    separator->setFixedSize(2, 2);
    separator->setColor(withAlpha(kFaint, 210));
    serialLayout->addWidget(separator, 0, Qt::AlignVCenter);
    auto *link = new ElidedLabel(serialRow);
    link->setObjectName(QStringLiteral("deviceLink"));
    link->setFont(uiFont(9));
    setTextColor(link, kFaint);
    deviceLinkLabel = link;
    serialLayout->addWidget(link, 1, Qt::AlignVCenter);
    connectedLayout->addWidget(serialRow);
    connectedLayout->addSpacing(9);

    auto *stats = new QWidget(connectedState);
    stats->setFixedHeight(40);
    auto *statsLayout = new QHBoxLayout(stats);
    statsLayout->setContentsMargins(0, 0, 0, 0);
    statsLayout->setSpacing(0);

    auto makeStat = [stats](const QString &title, bool mono, int leftPadding,
                            QLabel **valueOut, const QString &objectName) {
        auto *block = new QWidget(stats);
        auto *layout = new QVBoxLayout(block);
        layout->setContentsMargins(leftPadding, 0, 0, 0);
        layout->setSpacing(2);
        auto *label = new QLabel(title, block);
        label->setFont(uiFont(9, QFont::DemiBold));
        label->setFixedHeight(10);
        setTextColor(label, kFaint);
        layout->addWidget(label);
        auto *value = new ElidedLabel(block);
        value->setObjectName(objectName);
        value->setFont(mono ? monoFont(11, QFont::DemiBold) : uiFont(12, QFont::DemiBold));
        value->setFixedHeight(16);
        setTextColor(value, kInk);
        layout->addWidget(value);
        layout->addStretch(1);
        *valueOut = value;
        return block;
    };

    statsLayout->addWidget(makeStat(QStringLiteral("代号"), true, 0,
                                    &codenameValueLabel, QStringLiteral("deviceCodenameValue")), 1);
    auto *line1 = new Hairline(stats);
    line1->setFixedSize(1, 24);
    statsLayout->addWidget(line1, 0, Qt::AlignVCenter);
    statsLayout->addWidget(makeStat(QStringLiteral("活动分区"), false, 11,
                                    &slotValueLabel, QStringLiteral("deviceSlotValue")), 1);
    auto *line2 = new Hairline(stats);
    line2->setFixedSize(1, 24);
    statsLayout->addWidget(line2, 0, Qt::AlignVCenter);
    statsLayout->addWidget(makeStat(QStringLiteral("解锁状态"), false, 11,
                                    &unlockValueLabel, QStringLiteral("deviceUnlockValue")), 1);
    connectedLayout->addWidget(stats);
    cardLayout->addWidget(connectedState);

    emptyState = new QWidget(card);
    emptyState->setObjectName(QStringLiteral("deviceEmptyState"));
    auto *emptyLayout = new QHBoxLayout(emptyState);
    emptyLayout->setContentsMargins(0, 0, 0, 0);
    emptyLayout->setSpacing(12);
    emptyLayout->addWidget(new RadarWidget(emptyState), 0, Qt::AlignVCenter);
    auto *emptyCopy = new QWidget(emptyState);
    auto *copyLayout = new QVBoxLayout(emptyCopy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(3);
    auto *emptyTitle = new QLabel(QStringLiteral("未检测到设备"), emptyCopy);
    emptyTitle->setFont(uiFont(13, QFont::DemiBold));
    setTextColor(emptyTitle, kInk);
    auto *emptyDescription = new QLabel(
        QStringLiteral("连接手机并开启 USB 调试<br>接入后自动识别 ADB / Fastboot"), emptyCopy);
    emptyDescription->setTextFormat(Qt::RichText);
    emptyDescription->setFont(uiFont(10));
    setTextColor(emptyDescription, kSub);
    copyLayout->addWidget(emptyTitle);
    copyLayout->addWidget(emptyDescription);
    emptyLayout->addWidget(emptyCopy, 1, Qt::AlignVCenter);
    emptyState->hide();
    cardLayout->addWidget(emptyState);
    cardLayout->addStretch(1);
}

void DeviceCheckWindow::buildRebootSection(QWidget *parent)
{
    auto *section = new QWidget(parent);
    section->setObjectName(QStringLiteral("deviceRebootSection"));
    section->setFixedHeight(62);
    auto *layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *head = new QWidget(section);
    head->setFixedHeight(16);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("重启"), head);
    title->setFont(uiFont(12, QFont::DemiBold));
    setTextColor(title, kInk);
    headLayout->addWidget(title);
    headLayout->addStretch(1);
    cmdButton = new QPushButton(QStringLiteral("打开 CMD"), head);
    cmdButton->setObjectName(QStringLiteral("deviceCmdButton"));
    cmdButton->setFont(uiFont(11, QFont::DemiBold));
    cmdButton->setIcon(toneIcon(QStringLiteral("terminal"), kSub, cmdButton));
    cmdButton->setIconSize(QSize(11, 11));
    cmdButton->setFixedHeight(16);
    cmdButton->setCursor(Qt::PointingHandCursor);
    cmdButton->setStyleSheet(ghostButtonStyle());
    cmdButton->setToolTip(QStringLiteral("无设备时也可打开，手动执行 adb devices 检测。"));
    connect(cmdButton, &QPushButton::clicked, this, &DeviceCheckWindow::onOpenCmdClicked);
    headLayout->addWidget(cmdButton, 0, Qt::AlignVCenter);
    layout->addWidget(head);
    layout->addSpacing(6);

    auto *row = new QWidget(section);
    row->setFixedHeight(40);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto *select = new SelectButton(toneIcon(QStringLiteral("power"), kSub, row), row);
    select->setObjectName(QStringLiteral("deviceRebootSelect"));
    select->setAccessibleName(QStringLiteral("重启目标：重启到系统"));
    rebootSelectButton = select;
    connect(select, &QPushButton::clicked, this, &DeviceCheckWindow::toggleRebootPopup);
    select->installEventFilter(this);
    rowLayout->addWidget(select, 1);

    executeButton = new QPushButton(QStringLiteral("执行重启"), row);
    executeButton->setObjectName(QStringLiteral("deviceRebootButton"));
    executeButton->setFixedSize(82, 40);
    executeButton->setCursor(Qt::PointingHandCursor);
    executeButton->setStyleSheet(primaryButtonStyle());
    executeButton->setFont(uiFont(12, QFont::DemiBold));
    connect(executeButton, &QPushButton::clicked, this, &DeviceCheckWindow::onRebootButtonClicked);
    rowLayout->addWidget(executeButton, 0);
    layout->addWidget(row);
    mainLayout->addWidget(section);
}

void DeviceCheckWindow::buildFlashSection(QWidget *parent)
{
    auto *section = new QWidget(parent);
    section->setObjectName(QStringLiteral("deviceFlashSection"));
    section->setFixedHeight(62);
    auto *layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *head = new QWidget(section);
    head->setFixedHeight(16);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("刷写分区"), head);
    title->setFont(uiFont(12, QFont::DemiBold));
    setTextColor(title, kInk);
    headLayout->addWidget(title);
    headLayout->addStretch(1);
    flashNoteLabel = new QLabel(QStringLiteral("选择镜像后刷入"), head);
    flashNoteLabel->setObjectName(QStringLiteral("deviceFlashNote"));
    flashNoteLabel->setFont(uiFont(9));
    setTextColor(flashNoteLabel, kFaint);
    headLayout->addWidget(flashNoteLabel, 0, Qt::AlignVCenter);
    layout->addWidget(head);
    layout->addSpacing(6);

    auto *row = new QWidget(section);
    row->setFixedHeight(40);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    bootButton = new QPushButton(QStringLiteral("刷入 Boot"), row);
    bootButton->setObjectName(QStringLiteral("deviceBootButton"));
    bootButton->setFixedHeight(40);
    bootButton->setCursor(Qt::PointingHandCursor);
    bootButton->setStyleSheet(outlineButtonStyle());
    bootButton->setFont(uiFont(12, QFont::DemiBold));
    bootButton->setIcon(toneIcon(QStringLiteral("file-down"), kSub, bootButton));
    bootButton->setIconSize(QSize(13, 13));
    connect(bootButton, &QPushButton::clicked, this, &DeviceCheckWindow::onFlashBootClicked);
    rowLayout->addWidget(bootButton, 1);

    initBootButton = new QPushButton(QStringLiteral("刷入 Init_Boot"), row);
    initBootButton->setObjectName(QStringLiteral("deviceInitBootButton"));
    initBootButton->setFixedHeight(40);
    initBootButton->setCursor(Qt::PointingHandCursor);
    initBootButton->setStyleSheet(outlineButtonStyle());
    initBootButton->setFont(uiFont(12, QFont::DemiBold));
    initBootButton->setIcon(toneIcon(QStringLiteral("file-down"), kSub, initBootButton));
    initBootButton->setIconSize(QSize(13, 13));
    connect(initBootButton, &QPushButton::clicked, this, &DeviceCheckWindow::onFlashInitBootClicked);
    rowLayout->addWidget(initBootButton, 1);
    layout->addWidget(row);
    mainLayout->addWidget(section);
}

void DeviceCheckWindow::buildBottomSlot(QWidget *parent)
{
    slotStack = new QStackedWidget(parent);
    slotStack->setObjectName(QStringLiteral("deviceSlotStack"));
    slotStack->setFixedHeight(56);
    slotStack->setFrameShape(QFrame::NoFrame);

    auto *dropPage = new DropSurface(slotStack);
    dropPage->setObjectName(QStringLiteral("deviceDropZone"));
    auto *dropLayout = new QHBoxLayout(dropPage);
    dropLayout->setContentsMargins(11, 0, 11, 0);
    dropLayout->setSpacing(10);
    auto *well = new WellWidget(dropPage);
    well->setIcon(toneIcon(QStringLiteral("file-down"), kAccent, well));
    well->setTone(kAccent);
    dropWell = well;
    dropLayout->addWidget(well, 0, Qt::AlignVCenter);
    auto *dropCopy = new QWidget(dropPage);
    auto *dropCopyLayout = new QVBoxLayout(dropCopy);
    dropCopyLayout->setContentsMargins(0, 0, 0, 0);
    dropCopyLayout->setSpacing(1);
    auto *dropTitle = new QLabel(dropCopy);
    dropTitle->setObjectName(QStringLiteral("deviceDropTitle"));
    dropTitle->setFont(uiFont(11, QFont::DemiBold));
    dropTitle->setTextFormat(Qt::RichText);
    setTextColor(dropTitle, kInk);
    dropTitleLabel = dropTitle;
    auto *dropSub = new QLabel(dropCopy);
    dropSub->setObjectName(QStringLiteral("deviceDropSub"));
    dropSub->setFont(uiFont(9));
    setTextColor(dropSub, kFaint);
    dropSubLabel = dropSub;
    dropCopyLayout->addWidget(dropTitle);
    dropCopyLayout->addWidget(dropSub);
    dropLayout->addWidget(dropCopy, 1, Qt::AlignVCenter);
    dropZonePage = dropPage;
    slotStack->addWidget(dropPage);

    auto *safety = new NoticePanel(kAmber, slotStack);
    safety->setObjectName(QStringLiteral("deviceSafetyNote"));
    auto *safetyLayout = new QHBoxLayout(safety);
    safetyLayout->setContentsMargins(11, 0, 11, 0);
    safetyLayout->setSpacing(10);
    auto *safetyWell = new WellWidget(safety);
    safetyWell->setIcon(toneIcon(QStringLiteral("shield"), kAmber, safetyWell));
    safetyWell->setTone(kAmber);
    safetyLayout->addWidget(safetyWell, 0, Qt::AlignVCenter);
    auto *safetyCopy = new QWidget(safety);
    auto *safetyCopyLayout = new QVBoxLayout(safetyCopy);
    safetyCopyLayout->setContentsMargins(0, 0, 0, 0);
    safetyCopyLayout->setSpacing(1);
    auto *safetyTitle = new QLabel(QStringLiteral("刷写前请确认镜像与机型匹配"), safetyCopy);
    safetyTitle->setFont(uiFont(11, QFont::DemiBold));
    setTextColor(safetyTitle, kAmberInk);
    auto *safetySub = new QLabel(QStringLiteral("Boot / Init_Boot 镜像错误可能导致无法开机"), safetyCopy);
    safetySub->setFont(uiFont(9));
    setTextColor(safetySub, kSub);
    safetyCopyLayout->addWidget(safetyTitle);
    safetyCopyLayout->addWidget(safetySub);
    safetyLayout->addWidget(safetyCopy, 1, Qt::AlignVCenter);
    safetyPage = safety;
    slotStack->addWidget(safety);

    auto *transfer = new NoticePanel(kAccent, slotStack);
    transfer->setObjectName(QStringLiteral("deviceTransferProgress"));
    auto *transferLayout = new QHBoxLayout(transfer);
    transferLayout->setContentsMargins(11, 0, 11, 0);
    transferLayout->setSpacing(10);
    auto *transferWell = new WellWidget(transfer);
    transferWell->setIcon(toneIcon(QStringLiteral("file-down"), kAccent, transferWell));
    transferWell->setTone(kAccent);
    transferLayout->addWidget(transferWell, 0, Qt::AlignVCenter);
    auto *transferCopy = new QWidget(transfer);
    auto *transferCopyLayout = new QVBoxLayout(transferCopy);
    transferCopyLayout->setContentsMargins(0, 0, 0, 0);
    transferCopyLayout->setSpacing(1);
    auto *transferTop = new QWidget(transferCopy);
    auto *transferTopLayout = new QHBoxLayout(transferTop);
    transferTopLayout->setContentsMargins(0, 0, 0, 0);
    transferTopLayout->setSpacing(10);
    transferCountLabel = new QLabel(transferTop);
    transferCountLabel->setObjectName(QStringLiteral("deviceTransferCount"));
    transferCountLabel->setFont(uiFont(9, QFont::DemiBold));
    setTextColor(transferCountLabel, kSub);
    transferPercentLabel = new QLabel(transferTop);
    transferPercentLabel->setObjectName(QStringLiteral("deviceTransferPercent"));
    transferPercentLabel->setFont(monoFont(9));
    transferPercentLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    setTextColor(transferPercentLabel, kAccentStrong);
    transferTopLayout->addWidget(transferCountLabel, 1);
    transferTopLayout->addWidget(transferPercentLabel, 0);
    transferCopyLayout->addWidget(transferTop);

    auto *transferName = new ElidedLabel(transferCopy);
    transferName->setObjectName(QStringLiteral("deviceTransferName"));
    transferName->setFont(uiFont(11, QFont::DemiBold));
    transferName->setFixedHeight(13);
    setTextColor(transferName, kInk);
    transferNameLabel = transferName;
    transferCopyLayout->addWidget(transferName);

    auto *transferTrack = new ProgressTrack(transferCopy);
    transferTrack->setObjectName(QStringLiteral("deviceTransferProgressTrack"));
    transferTrack->setFixedHeight(3);
    transferTrack->setTone(kAccent);
    transferProgressTrack = transferTrack;
    transferCopyLayout->addWidget(transferTrack);
    transferLayout->addWidget(transferCopy, 1, Qt::AlignVCenter);
    transferPage = transfer;
    slotStack->addWidget(transfer);

    auto *operation = new NoticePanel(kAmber, slotStack);
    operation->setObjectName(QStringLiteral("deviceOperationProgress"));
    auto *operationLayout = new QHBoxLayout(operation);
    operationLayout->setContentsMargins(11, 0, 11, 0);
    operationLayout->setSpacing(10);
    auto *operationWell = new WellWidget(operation);
    operationWell->setTone(kAmber);
    operationWell->setSpinner(true);
    operationLayout->addWidget(operationWell, 0, Qt::AlignVCenter);
    auto *operationCopy = new QWidget(operation);
    auto *operationCopyLayout = new QVBoxLayout(operationCopy);
    operationCopyLayout->setContentsMargins(0, 0, 0, 0);
    operationCopyLayout->setSpacing(1);
    auto *operationTop = new QLabel(QStringLiteral("正在执行 · 请勿断开设备"), operationCopy);
    operationTop->setFont(uiFont(9, QFont::DemiBold));
    setTextColor(operationTop, kAmberInk);
    operationCopyLayout->addWidget(operationTop);
    auto *operationName = new ElidedLabel(operationCopy);
    operationName->setObjectName(QStringLiteral("deviceOperationLabel"));
    operationName->setFont(uiFont(11, QFont::DemiBold));
    operationName->setFixedHeight(13);
    setTextColor(operationName, kInk);
    operationLabel = operationName;
    operationCopyLayout->addWidget(operationName);
    auto *operationTrack = new ProgressTrack(operationCopy);
    operationTrack->setObjectName(QStringLiteral("deviceOperationProgressTrack"));
    operationTrack->setFixedHeight(3);
    operationTrack->setTone(kAmber);
    operationTrack->setIndeterminate(true);
    operationProgressTrack = operationTrack;
    operationCopyLayout->addWidget(operationTrack);
    operationLayout->addWidget(operationCopy, 1, Qt::AlignVCenter);
    operationPage = operation;
    slotStack->addWidget(operation);

    slotStack->setCurrentWidget(dropPage);
    mainLayout->addWidget(slotStack);
    mainLayout->addSpacing(7);

    auto *foot = new QWidget(parent);
    foot->setObjectName(QStringLiteral("deviceFoot"));
    foot->setFixedHeight(12);
    auto *footLayout = new QHBoxLayout(foot);
    footLayout->setContentsMargins(0, 0, 0, 0);
    footLayout->setSpacing(5);
    auto *dot = new StatusDot(foot);
    dot->setObjectName(QStringLiteral("deviceFootDot"));
    dot->setFixedSize(4, 4);
    dot->setColor(kGreen);
    footDot = dot;
    footLayout->addWidget(dot, 0, Qt::AlignVCenter);
    auto *text = new ElidedLabel(foot);
    text->setObjectName(QStringLiteral("deviceFootStatus"));
    text->setFont(uiFont(9));
    text->setFixedHeight(12);
    setTextColor(text, kFaint);
    footLabel = text;
    footLayout->addWidget(text, 1, Qt::AlignVCenter);
    mainLayout->addWidget(foot);
}

void DeviceCheckWindow::buildRebootPopup()
{
    rebootTargets << QStringLiteral("重启到系统")
                  << QStringLiteral("重启到 Fastboot")
                  << QStringLiteral("重启到 Fastbootd")
                  << QStringLiteral("重启到 EDL");
    const QStringList icons{QStringLiteral("home"), QStringLiteral("zap"),
                            QStringLiteral("blocks"), QStringLiteral("hard-drive")};
    auto *popup = new PopupSurface(this);
    popup->setObjectName(QStringLiteral("deviceRebootMenu"));
    popup->hide();
    auto *layout = new QVBoxLayout(popup);
    layout->setContentsMargins(5, 5, 5, 5);
    layout->setSpacing(0);
    const QIcon check = toneIcon(QStringLiteral("check"), kAccent, popup);
    for (int index = 0; index < rebootTargets.size(); ++index) {
        auto *option = new RebootOptionButton(rebootTargets.at(index),
            toneIcon(icons.at(index), kSub, popup), check, popup);
        option->setObjectName(QStringLiteral("deviceRebootOption%1").arg(index));
        option->setAccessibleName(rebootTargets.at(index));
        connect(option, &QPushButton::clicked, this, [this, index]() {
            setRebootTarget(index);
            closeRebootPopup(true);
        });
        layout->addWidget(option);
        rebootOptionButtons.append(option);
    }
    popup->setFixedHeight(5 * 2 + 31 * rebootTargets.size());
    auto *shadow = new QGraphicsDropShadowEffect(popup);
    shadow->setBlurRadius(28);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(31, 58, 84, 51));
    popup->setGraphicsEffect(shadow);
    rebootPopup = popup;
    setRebootTarget(0, false);
}

void DeviceCheckWindow::buildDetailsSheet()
{
    auto *overlay = new DetailsOverlay(this);
    overlay->setObjectName(QStringLiteral("deviceDetailsSheet"));
    overlay->hide();
    detailsSheet = overlay;

    auto *panel = new QWidget(overlay);
    panel->setObjectName(QStringLiteral("deviceDetailsPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setStyleSheet(QStringLiteral(
        "QWidget#deviceDetailsPanel {"
        " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #fdfeff,stop:1 #f7fbfd);"
        " border-top:1px solid rgba(255,255,255,217);"
        " border-top-left-radius:20px; border-top-right-radius:20px;"
        " border-bottom-left-radius:24px; border-bottom-right-radius:24px; }"));
    detailsPanel = panel;

    auto *overlayLayout = new QVBoxLayout(overlay);
    overlayLayout->setContentsMargins(0, 0, 0, 0);
    overlayLayout->setSpacing(0);
    overlayLayout->addWidget(panel, 0, Qt::AlignBottom);

    auto *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(0);

    auto *gripRow = new QWidget(panel);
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
    panelLayout->addWidget(gripRow);

    auto *head = new QWidget(panel);
    head->setFixedHeight(46);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(16, 6, 12, 9);
    headLayout->setSpacing(12);
    auto *titleCopy = new QWidget(head);
    auto *titleLayout = new QVBoxLayout(titleCopy);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(2);
    auto *title = new QLabel(QStringLiteral("设备详情"), titleCopy);
    title->setFont(uiFont(14, QFont::DemiBold));
    title->setFixedHeight(18);
    setTextColor(title, kInk);
    detailsSubLabel = new ElidedLabel(titleCopy);
    detailsSubLabel->setObjectName(QStringLiteral("deviceDetailsSubtitle"));
    detailsSubLabel->setFont(monoFont(9));
    detailsSubLabel->setFixedHeight(11);
    setTextColor(detailsSubLabel, kFaint);
    titleLayout->addWidget(title);
    titleLayout->addWidget(detailsSubLabel);
    headLayout->addWidget(titleCopy, 1);

    detailsCloseButton = new QPushButton(head);
    detailsCloseButton->setObjectName(QStringLiteral("deviceDetailsClose"));
    detailsCloseButton->setAccessibleName(QStringLiteral("关闭设备详情"));
    detailsCloseButton->setFixedSize(28, 28);
    detailsCloseButton->setCursor(Qt::PointingHandCursor);
    detailsCloseButton->setStyleSheet(sheetCloseStyle());
    detailsCloseButton->setIcon(toneIcon(QStringLiteral("x"), kSub, detailsCloseButton));
    detailsCloseButton->setIconSize(QSize(12, 12));
    connect(detailsCloseButton, &QPushButton::clicked, this, [this]() { closeDeviceDetails(); });
    headLayout->addWidget(detailsCloseButton, 0, Qt::AlignTop);
    panelLayout->addWidget(head);

    auto *body = new FadeScrollArea(panel);
    body->setObjectName(QStringLiteral("deviceDetailsBody"));
    body->setWidgetResizable(true);
    body->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    body->setFocusPolicy(Qt::StrongFocus);
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("deviceDetailsContent"));
    content->setAttribute(Qt::WA_TranslucentBackground);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(16, 2, 16, 18);
    contentLayout->setSpacing(0);

    auto addGroupHeader = [content, contentLayout](const QString &text, bool first) {
        contentLayout->addSpacing(first ? 7 : 12);
        auto *row = new QWidget(content);
        row->setFixedHeight(12);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        auto *dot = new QLabel(row);
        dot->setFixedSize(3, 3);
        dot->setAttribute(Qt::WA_StyledBackground, true);
        dot->setStyleSheet(QStringLiteral("background:rgba(47,128,237,140); border-radius:1px;"));
        layout->addWidget(dot, 0, Qt::AlignVCenter);
        auto *label = new QLabel(text, row);
        QFont font = uiFont(9, QFont::DemiBold);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.85);
        label->setFont(font);
        setTextColor(label, kFaint);
        layout->addWidget(label, 0, Qt::AlignVCenter);
        layout->addStretch(1);
        contentLayout->addWidget(row);
        contentLayout->addSpacing(4);
    };

    auto addDetailRow = [this, content, contentLayout](const QString &field, bool mono) {
        auto *row = new QWidget(content);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 4, 0, 4);
        layout->setSpacing(10);
        auto *label = new QLabel(field, row);
        label->setFont(uiFont(10));
        label->setFixedWidth(78);
        label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        setTextColor(label, kSub);
        layout->addWidget(label, 0, Qt::AlignTop);
        auto *value = new QLabel(QStringLiteral("未知"), row);
        value->setProperty("field", field);
        value->setFont(mono ? monoFont(10) : uiFont(11));
        value->setWordWrap(true);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        value->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        value->setMinimumHeight(15);
        QPalette palette = value->palette();
        palette.setColor(QPalette::WindowText, kInk);
        palette.setColor(QPalette::Text, kInk);
        palette.setColor(QPalette::Highlight, QColor("#b8d8e5"));
        palette.setColor(QPalette::HighlightedText, kInk);
        value->setPalette(palette);
        value->setCursor(Qt::IBeamCursor);
        layout->addWidget(value, 1, Qt::AlignTop);
        contentLayout->addWidget(row);
        detailsValueLabels.insert(field, value);
    };

    addGroupHeader(QStringLiteral("基本信息"), true);
    addDetailRow(QStringLiteral("设备序列号"), true);
    addDetailRow(QStringLiteral("设备名称"), false);
    addDetailRow(QStringLiteral("设备代号"), true);
    addDetailRow(QStringLiteral("安卓版本"), false);
    addGroupHeader(QStringLiteral("系统"), false);
    addDetailRow(QStringLiteral("版本信息"), true);
    addDetailRow(QStringLiteral("构建日期"), true);
    addDetailRow(QStringLiteral("内核版本"), true);
    addDetailRow(QStringLiteral("SELinux"), false);
    addGroupHeader(QStringLiteral("启动与硬件"), false);
    addDetailRow(QStringLiteral("解锁状态"), false);
    addDetailRow(QStringLiteral("A/B 分区"), false);
    addDetailRow(QStringLiteral("CPU 代号"), true);
    addDetailRow(QStringLiteral("操作系统"), false);
    contentLayout->addStretch(1);

    body->setWidget(content);
    body->viewport()->setAutoFillBackground(false);
    detailsScrollArea = body;
    panelLayout->addWidget(body, 1);
    connect(body->verticalScrollBar(), &QScrollBar::valueChanged,
            this, [this](int) { updateDetailsScrollHint(); });
    connect(body->verticalScrollBar(), &QScrollBar::rangeChanged,
            this, [this](int, int) { updateDetailsScrollHint(); });

    auto *foot = new QWidget(panel);
    foot->setFixedHeight(30);
    auto *footLayout = new QHBoxLayout(foot);
    footLayout->setContentsMargins(16, 0, 16, 0);
    footLayout->setSpacing(10);
    auto *live = new StatusDot(foot);
    live->setFixedSize(4, 4);
    live->setColor(kGreen);
    footLayout->addWidget(live, 0, Qt::AlignVCenter);
    auto *liveText = new QLabel(QStringLiteral("随设备状态自动刷新"), foot);
    liveText->setFont(uiFont(9));
    setTextColor(liveText, kFaint);
    footLayout->addWidget(liveText, 0, Qt::AlignVCenter);
    footLayout->addStretch(1);
    auto *hint = new QLabel(QStringLiteral("全部信息可见 · 可选中复制"), foot);
    hint->setObjectName(QStringLiteral("deviceDetailsScrollHint"));
    hint->setFont(uiFont(9));
    setTextColor(hint, kFaint);
    hint->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    detailsScrollHint = hint;
    footLayout->addWidget(hint, 0, Qt::AlignVCenter);
    panelLayout->addWidget(foot);

    overlay->setPanel(panel);
    static_cast<DetailsOverlay *>(overlay)->outsideClick = [this]() { closeDeviceDetails(); };
    detailsPanel->setFixedHeight(378);
    overlay->setGeometry(rect());
    static_cast<DetailsOverlay *>(overlay)->setRoundedTop(isWindow());
}

void DeviceCheckWindow::setPosition(int mainMenuX, int mainMenuY, int mainMenuHeight)
{
    UIHelper::positionDrawer(this, QRect(mainMenuX, mainMenuY, UIHelper::MainMenuWidth, mainMenuHeight));
}

bool DeviceCheckWindow::dismissOverlay()
{
    bool handled = false;
    if (detailsSheet && detailsSheet->isVisible()) {
        closeDeviceDetails();
        handled = true;
    }
    if (rebootPopup && rebootPopup->isVisible()) {
        closeRebootPopup(true);
        handled = true;
    }
    return handled;
}

bool DeviceCheckWindow::isDetailsOpen() const
{
    return detailsSheet && detailsSheet->isVisible();
}

void DeviceCheckWindow::mountClickAwayFilter(bool enabled)
{
    if (enabled == clickAwayFilterInstalled) return;
    clickAwayFilterInstalled = enabled;
    if (enabled) qApp->installEventFilter(this);
    else qApp->removeEventFilter(this);
}

bool DeviceCheckWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == rebootSelectButton && event->type() == QEvent::KeyPress
        && rebootPopup && !rebootPopup->isVisible()) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
            if (rebootSelectButton->isEnabled()) {
                openRebootPopup(true);
                return true;
            }
        }
    }

    const bool detailsOpen = detailsSheet && detailsSheet->isVisible();
    const bool popupOpen = rebootPopup && rebootPopup->isVisible();
    if (!detailsOpen && !popupOpen) return QWidget::eventFilter(watched, event);

    auto *widget = qobject_cast<QWidget *>(watched);
    if (!widget || widget->window() != window()) return QWidget::eventFilter(watched, event);

    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            dismissOverlay();
            return true;
        }
        if (detailsOpen) {
            if (key->key() == Qt::Key_Tab) {
                QWidget *focus = QApplication::focusWidget();
                const bool onClose = focus == detailsCloseButton;
                const bool onBody = focus && (focus == detailsScrollArea
                                              || detailsScrollArea->isAncestorOf(focus));
                if (key->modifiers() & Qt::ShiftModifier) {
                    if (onClose || !onBody) detailsScrollArea->setFocus(Qt::BacktabFocusReason);
                    else detailsCloseButton->setFocus(Qt::BacktabFocusReason);
                } else {
                    if (onBody || !onClose) detailsCloseButton->setFocus(Qt::TabFocusReason);
                    else detailsScrollArea->setFocus(Qt::TabFocusReason);
                }
                return true;
            }
            return QWidget::eventFilter(watched, event);
        }
        if (key->key() == Qt::Key_Tab) {
            closeRebootPopup(false);
            if (key->modifiers() & Qt::ShiftModifier) rebootSelectButton->setFocus(Qt::BacktabFocusReason);
            else executeButton->setFocus(Qt::TabFocusReason);
            return true;
        }
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up
            || key->key() == Qt::Key_Home || key->key() == Qt::Key_End) {
            QWidget *focus = QApplication::focusWidget();
            int index = rebootTargetIndex;
            bool onOption = false;
            for (int i = 0; i < rebootOptionButtons.size(); ++i) {
                if (rebootOptionButtons.at(i) == focus) {
                    index = i;
                    onOption = true;
                    break;
                }
            }
            if (!onOption) {
                rebootOptionButtons.at(rebootTargetIndex)->setFocus(Qt::OtherFocusReason);
                return true;
            }
            if (key->key() == Qt::Key_Down) index = (index + 1) % rebootOptionButtons.size();
            else if (key->key() == Qt::Key_Up) index = (index - 1 + rebootOptionButtons.size())
                                                       % rebootOptionButtons.size();
            else if (key->key() == Qt::Key_Home) index = 0;
            else index = rebootOptionButtons.size() - 1;
            rebootOptionButtons.at(index)->setFocus(Qt::OtherFocusReason);
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton) return QWidget::eventFilter(watched, event);
        if (detailsOpen) {
            if (widget != detailsPanel && !detailsPanel->isAncestorOf(widget)) closeDeviceDetails();
        } else if (popupOpen) {
            const bool insidePopup = widget == rebootPopup || rebootPopup->isAncestorOf(widget);
            const bool insideSelect = widget == rebootSelectButton
                                      || rebootSelectButton->isAncestorOf(widget);
            if (!insidePopup && !insideSelect) closeRebootPopup(false);
        }
        return QWidget::eventFilter(watched, event);
    }
    return QWidget::eventFilter(watched, event);
}

void DeviceCheckWindow::updateDeviceCard()
{
    auto *manager = DeviceManager::instance();
    const auto mode = manager->currentMode();
    const bool connected = mode != DeviceManager::None;
    const bool manualPaused = manager->manuallyPaused();
    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    const bool operating = operationInProgress && fileTransfer.files.isEmpty();

    connectedState->setVisible(connected);
    emptyState->setVisible(!connected);
    detailsButton->setVisible(connected);
    detectionPauseButton->setVisible(connected || manualPaused);
    detectionPauseButton->setEnabled(!operationInProgress);
    detectionPauseButton->setText(manualPaused ? QStringLiteral("恢复检测")
                                               : QStringLiteral("暂停检测"));
    detectionPauseButton->setAccessibleName(manualPaused ? QStringLiteral("恢复设备检测")
                                                        : QStringLiteral("暂停设备检测"));
    detectionPauseButton->setToolTip(manualPaused
        ? QStringLiteral("恢复后台设备检测")
        : QStringLiteral("暂停后台设备检测，保留最后已知信息"));
    static_cast<DeviceCard *>(deviceCard)->setInteractive(connected);

    QString stateText;
    QColor pillText;
    QColor pillDot;
    QColor pillFill;
    QColor pillBorder;
    if (!connected) {
        stateText = QStringLiteral("未连接");
        pillText = kSub;
        pillDot = kFaint;
        pillFill = withAlpha(QColor(120, 150, 170), 26);
        pillBorder = withAlpha(QColor(120, 150, 170), 31);
    } else if (transferring) {
        stateText = QStringLiteral("传输中");
        pillText = kAccentStrong;
        pillDot = kAccent;
        pillFill = kBlueBg;
        pillBorder = withAlpha(kAccent, 41);
    } else if (operating) {
        stateText = QStringLiteral("执行中");
        pillText = kAmberInk;
        pillDot = kAmber;
        pillFill = kAmberBg;
        pillBorder = withAlpha(kAmber, 46);
    } else if (manualPaused) {
        stateText = QStringLiteral("检测已暂停");
        pillText = kSub;
        pillDot = kFaint;
        pillFill = withAlpha(QColor(120, 150, 170), 26);
        pillBorder = withAlpha(QColor(120, 150, 170), 31);
    } else if (mode == DeviceManager::Fastboot) {
        stateText = QStringLiteral("Fastboot 模式");
        pillText = kAmberInk;
        pillDot = kAmber;
        pillFill = kAmberBg;
        pillBorder = withAlpha(kAmber, 46);
    } else {
        stateText = QStringLiteral("ADB 模式");
        pillText = kGreenInk;
        pillDot = kGreen;
        pillFill = kGreenBg;
        pillBorder = withAlpha(kGreen, 36);
    }
    auto *pill = static_cast<ModePill *>(modePillLabel);
    pill->setText(stateText);
    pill->setTone(pillText, pillDot, pillFill, pillBorder);
    pill->setFixedSize(pill->sizeHint());

    if (!connected) {
        deviceNameLabel->setText(QStringLiteral("未检测到设备"));
        deviceSerialLabel->setText(QStringLiteral("—"));
        deviceLinkLabel->setText(QStringLiteral("等待接入"));
        codenameValueLabel->setText(QStringLiteral("—"));
        slotValueLabel->setText(QStringLiteral("—"));
        unlockValueLabel->setText(QStringLiteral("—"));
        deviceCard->setToolTip(QString());
        return;
    }

    const QHash<QString, QString> fields = detailFields(lastInfoSnapshot);
    const bool hasFields = !fields.isEmpty();
    const QString serial = manager->deviceSerial();
    QString name = fields.value(QStringLiteral("设备名称"));
    if (!isKnown(name)) name = manager->deviceDisplayName();
    if (!isKnown(name)) name = fields.value(QStringLiteral("设备代号"));
    if (!isKnown(name)) {
        name = (hasFields || manualPaused) ? QStringLiteral("Android 设备")
                                           : QStringLiteral("获取中…");
    }
    const QString missing = (hasFields || manualPaused)
        ? QStringLiteral("未知") : QStringLiteral("获取中…");
    const QString codename = fields.value(QStringLiteral("设备代号"), missing);
    const QString slot = fields.value(QStringLiteral("A/B 分区"), missing);
    const QString unlock = fields.value(QStringLiteral("解锁状态"), missing);

    deviceNameLabel->setText(name);
    deviceNameLabel->setToolTip(name);
    deviceSerialLabel->setText(serial.isEmpty() ? QStringLiteral("—") : serial);
    deviceSerialLabel->setToolTip(serial);
    QString link;
    if (transferring) link = QStringLiteral("USB · 正在传输");
    else if (operating) link = QStringLiteral("USB · 执行中");
    else if (manualPaused) link = QStringLiteral("USB · 检测已暂停");
    else if (mode == DeviceManager::Fastboot) link = QStringLiteral("Fastboot · USB");
    else link = QStringLiteral("USB · 在线");
    deviceLinkLabel->setText(link);
    codenameValueLabel->setText(codename);
    codenameValueLabel->setToolTip(codename);
    slotValueLabel->setText(slot);
    slotValueLabel->setToolTip(slot);
    unlockValueLabel->setText(unlock);
    unlockValueLabel->setToolTip(unlock);
    setTextColor(unlockValueLabel, unlock == QStringLiteral("已解锁") ? kGreenInk
                               : unlock == QStringLiteral("未解锁") ? kAmberInk : kInk);

    deviceCard->setToolTip(QStringLiteral("双击查看完整设备信息"));
    deviceCard->setAccessibleName(QStringLiteral("设备信息，双击查看详情"));
}

void DeviceCheckWindow::updateActionSection()
{
    auto *manager = DeviceManager::instance();
    const auto mode = manager->currentMode();
    const bool connected = mode != DeviceManager::None;
    const bool consoleActive = manager->consoleSessionActive();
    const bool manualPaused = manager->manuallyPaused();
    const bool available = connected && !operationInProgress;
    rebootSelectButton->setEnabled(available);
    executeButton->setEnabled(available);
    bootButton->setEnabled(available);
    initBootButton->setEnabled(available);
    cmdButton->setEnabled(!operationInProgress && !consoleActive);
    detailsButton->setEnabled(connected);
    detailsButton->setVisible(connected);
    cmdButton->setToolTip(consoleActive
        ? QStringLiteral("CMD 使用中，请先关闭当前控制台")
        : QString());

    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    if (transferring) flashNoteLabel->setText(QStringLiteral("传输期间已锁定"));
    else if (operationInProgress) flashNoteLabel->setText(QStringLiteral("操作进行中"));
    else if (consoleActive) flashNoteLabel->setText(
        QStringLiteral("CMD 已打开 · 刷写时勿在终端执行命令"));
    else if (manualPaused) flashNoteLabel->setText(QStringLiteral("检测已暂停，仍可执行设备操作"));
    else if (!connected) flashNoteLabel->setText(QStringLiteral("等待设备接入"));
    else if (mode == DeviceManager::Fastboot) flashNoteLabel->setText(QStringLiteral("刷写后自动重启"));
    else flashNoteLabel->setText(QStringLiteral("选择镜像后刷入"));

    const QString transferHint = QStringLiteral("拖入文件传到手机共享存储根目录 /sdcard/（同名文件会覆盖）");
    setToolTip(mode == DeviceManager::ADB && !operationInProgress
        ? transferHint : QString());
}

void DeviceCheckWindow::updateBottomSlot()
{
    const auto mode = DeviceManager::instance()->currentMode();
    const bool connected = mode != DeviceManager::None;
    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    const bool operating = operationInProgress && fileTransfer.files.isEmpty();

    if (transferring) {
        const int total = fileTransfer.files.size();
        const int current = qMin(fileTransfer.next + 1, total);
        transferCountLabel->setText(QStringLiteral("正在传输 %1 / %2").arg(current).arg(total));
        const int percent = total > 0 ? qRound(current * 100.0 / total) : 0;
        transferPercentLabel->setText(QStringLiteral("%1%").arg(percent));
        const QString path = fileTransfer.next < total ? fileTransfer.files.at(fileTransfer.next) : QString();
        const QString name = path.isEmpty() ? QString() : QFileInfo(path).fileName();
        transferNameLabel->setText(name);
        transferNameLabel->setToolTip(name);
        static_cast<ProgressTrack *>(transferProgressTrack)->setValue(total > 0
            ? qreal(current) / total : 0);
        slotStack->setCurrentWidget(transferPage);
    } else if (operating) {
        const QString label = operationLabelText.isEmpty()
            ? QStringLiteral("正在执行设备操作…") : operationLabelText;
        operationLabel->setText(label);
        operationLabel->setToolTip(label);
        slotStack->setCurrentWidget(operationPage);
    } else if (connected && mode == DeviceManager::Fastboot) {
        slotStack->setCurrentWidget(safetyPage);
    } else {
        slotStack->setCurrentWidget(dropZonePage);
    }
    updateDropZoneStyle();
}

void DeviceCheckWindow::updateFooter()
{
    const QString warning = DeviceManager::instance()->detectionWarning();
    footLabel->setToolTip(warning);
    const auto mode = DeviceManager::instance()->currentMode();
    const bool connected = mode != DeviceManager::None;
    const bool consoleActive = DeviceManager::instance()->consoleSessionActive();
    const bool manualPaused = DeviceManager::instance()->manuallyPaused();
    const bool transferring = operationInProgress && !fileTransfer.files.isEmpty();
    const bool operating = operationInProgress && fileTransfer.files.isEmpty();

    auto *dot = static_cast<StatusDot *>(footDot);
    if (transferring) {
        footLabel->setText(QStringLiteral("传输期间请保持设备连接"));
        dot->setColor(kAccent);
        dot->setPulse(false);
    } else if (operating) {
        footLabel->setText(QStringLiteral("完成后将自动恢复设备检测"));
        dot->setColor(kAmber);
        dot->setPulse(true);
    } else if (manualPaused) {
        footLabel->setText(QStringLiteral("检测已暂停 · 点“恢复检测”继续刷新"));
        dot->setColor(kAmber);
        dot->setPulse(false);
    } else if (!warning.isEmpty()) {
        footLabel->setText(warning);
        dot->setColor(kAmber);
        dot->setPulse(false);
    } else if (consoleActive) {
        footLabel->setText(QStringLiteral("CMD 已打开 · 检测继续运行"));
        dot->setColor(kAmber);
        dot->setPulse(false);
    } else if (!connected) {
        footLabel->setText(QStringLiteral("持续检测中 · 设备接入后自动刷新"));
        dot->setColor(kFaint);
        dot->setPulse(true);
    } else if (mode == DeviceManager::Fastboot) {
        footLabel->setText(QStringLiteral("可刷写 Boot / Init_Boot，或重启到系统"));
        dot->setColor(kAmber);
        dot->setPulse(false);
    } else {
        footLabel->setText(QStringLiteral("双击设备卡片可查看完整设备信息"));
        dot->setColor(kGreen);
        dot->setPulse(false);
    }
}

void DeviceCheckWindow::updateDropZoneStyle()
{
    const auto mode = DeviceManager::instance()->currentMode();
    const bool connected = mode != DeviceManager::None;
    const bool active = connected && mode == DeviceManager::ADB
                        && !operationInProgress;
    auto *surface = static_cast<DropSurface *>(dropZonePage);
    surface->setActive(active);
    if (!active) surface->setHighlighted(false);

    if (connected) {
        dropTitleLabel->setTextFormat(Qt::RichText);
        dropTitleLabel->setText(QStringLiteral(
            "<span style=\"color:#22364a;\">拖入文件传到 "
            "<span style=\"font-family:Consolas;color:#1f63c7;font-size:10px;\">/sdcard/</span></span>"));
        dropSubLabel->setText(QStringLiteral("同名文件会覆盖 · 仅 ADB 模式"));
    } else {
        dropTitleLabel->setTextFormat(Qt::PlainText);
        dropTitleLabel->setText(QStringLiteral("等待设备接入"));
        dropSubLabel->setText(QStringLiteral("接入后可拖入文件传到 /sdcard/"));
    }
    dropTitleLabel->setToolTip(QStringLiteral("拖入文件传到手机共享存储根目录 /sdcard/"));
    auto *well = static_cast<WellWidget *>(dropWell);
    well->setMuted(!active);
    well->setIcon(toneIcon(QStringLiteral("file-down"), active ? kAccent : kFaint, well));
    dropZonePage->setAccessibleName(connected ? QStringLiteral("ADB 文件传输投放区")
                                              : QStringLiteral("文件传输投放区，等待设备接入"));
}

void DeviceCheckWindow::setDropHighlight(bool highlighted)
{
    if (!dropZonePage) return;
    static_cast<DropSurface *>(dropZonePage)->setHighlighted(highlighted && canAcceptFileTransfer());
}

void DeviceCheckWindow::updateUIForMode(DeviceManager::DeviceMode mode)
{
    if (mode == DeviceManager::None) {
        lastInfoSnapshot.clear();
        closeRebootPopup(false);
        closeDeviceDetails(false);
    } else if (operationInProgress) {
        closeRebootPopup(false);
    }
    updateDeviceCard();
    updateActionSection();
    updateBottomSlot();
    updateFooter();
    if (detailsSheet && detailsSheet->isVisible()) updateDetailsContent();
}

void DeviceCheckWindow::updateDetailsContent()
{
    if (detailsValueLabels.isEmpty()) return;
    auto *manager = DeviceManager::instance();
    const QHash<QString, QString> fields = detailFields(lastInfoSnapshot);
    QString serial = manager->deviceSerial();
    if (serial.isEmpty()) serial = fields.value(QStringLiteral("设备序列号"));
    if (serial.isEmpty()) serial = QStringLiteral("未知");

    QString name = fields.value(QStringLiteral("设备名称"));
    if (!isKnown(name)) name = manager->deviceDisplayName();
    if (!isKnown(name)) name = fields.value(QStringLiteral("设备代号"));
    if (!isKnown(name)) name = QStringLiteral("未知");

    const auto valueFor = [&fields](const QString &key) {
        const QString value = fields.value(key).trimmed();
        return value.isEmpty() ? QStringLiteral("未知") : value;
    };

    detailsValueLabels.value(QStringLiteral("设备序列号"))->setText(serial);
    detailsValueLabels.value(QStringLiteral("设备名称"))->setText(name);
    detailsValueLabels.value(QStringLiteral("设备代号"))->setText(
        valueFor(QStringLiteral("设备代号")));
    detailsValueLabels.value(QStringLiteral("安卓版本"))->setText(
        valueFor(QStringLiteral("安卓版本")));
    detailsValueLabels.value(QStringLiteral("版本信息"))->setText(
        valueFor(QStringLiteral("版本信息")));
    detailsValueLabels.value(QStringLiteral("构建日期"))->setText(
        valueFor(QStringLiteral("构建日期")));
    detailsValueLabels.value(QStringLiteral("内核版本"))->setText(
        valueFor(QStringLiteral("内核版本")));
    detailsValueLabels.value(QStringLiteral("SELinux"))->setText(
        valueFor(QStringLiteral("SELinux")));
    const QString unlock = valueFor(QStringLiteral("解锁状态"));
    detailsValueLabels.value(QStringLiteral("解锁状态"))->setText(unlock);
    setTextColor(detailsValueLabels.value(QStringLiteral("解锁状态")),
                 unlock == QStringLiteral("已解锁") ? kGreenInk
                 : unlock == QStringLiteral("未解锁") ? kAmberInk : kInk);
    detailsValueLabels.value(QStringLiteral("A/B 分区"))->setText(
        valueFor(QStringLiteral("A/B 分区")));
    detailsValueLabels.value(QStringLiteral("CPU 代号"))->setText(
        valueFor(QStringLiteral("CPU 代号")));
    detailsValueLabels.value(QStringLiteral("操作系统"))->setText(
        valueFor(QStringLiteral("操作系统")));

    for (auto it = detailsValueLabels.constBegin(); it != detailsValueLabels.constEnd(); ++it)
        it.value()->setToolTip(it.value()->text());

    QString modeText;
    if (manager->currentMode() == DeviceManager::None) modeText = QStringLiteral("未连接");
    else if (operationInProgress && !fileTransfer.files.isEmpty()) modeText = QStringLiteral("传输中");
    else if (operationInProgress) modeText = QStringLiteral("执行中");
    else if (manager->currentMode() == DeviceManager::Fastboot) modeText = QStringLiteral("Fastboot 模式");
    else modeText = QStringLiteral("ADB 模式");
    detailsSubLabel->setText(serial + QStringLiteral(" · ") + modeText);
    detailsSubLabel->setToolTip(detailsSubLabel->text());
    updateDetailsScrollHint();
}

void DeviceCheckWindow::updateDetailsScrollHint()
{
    if (!detailsScrollArea || !detailsScrollHint) return;
    QScrollBar *bar = detailsScrollArea->verticalScrollBar();
    const bool scrollable = bar->maximum() > 0;
    const bool atTop = bar->value() <= 0;
    const bool atBottom = bar->value() >= bar->maximum();
    QString text;
    if (!scrollable) text = QStringLiteral("全部信息可见 · 可选中复制");
    else if (atBottom) text = QStringLiteral("已到底部 · 可选中复制");
    else if (atTop) text = QStringLiteral("向下滚动 · 可选中复制");
    else text = QStringLiteral("继续滚动 · 可选中复制");
    detailsScrollHint->setText(text);
    static_cast<FadeScrollArea *>(detailsScrollArea)->setEdgeFades(scrollable && !atTop,
                                                                    scrollable && !atBottom);
}

void DeviceCheckWindow::showDeviceDetails()
{
    if (!detailsSheet || DeviceManager::instance()->currentMode() == DeviceManager::None) return;
    if (detailsSheet->isVisible()) return;
    closeRebootPopup(false);
    updateDetailsContent();
    detailsSheet->setGeometry(rect());
    static_cast<DetailsOverlay *>(detailsSheet)->setRoundedTop(isWindow());
    detailsPanel->setFixedHeight(qMax(160, qMin(402, height() - 28)));
    detailsSheet->show();
    detailsSheet->raise();
    detailsScrollArea->verticalScrollBar()->setValue(0);
    detailsCloseButton->setFocus(Qt::PopupFocusReason);
    mountClickAwayFilter(true);
    QTimer::singleShot(0, this, [this]() {
        if (!detailsSheet || !detailsSheet->isVisible()) return;
        updateDetailsScrollHint();
    });
}

void DeviceCheckWindow::closeDeviceDetails(bool restoreFocus)
{
    if (!detailsSheet || !detailsSheet->isVisible()) return;
    detailsSheet->hide();
    if (restoreFocus && DeviceManager::instance()->currentMode() != DeviceManager::None) {
        detailsButton->setFocus(Qt::OtherFocusReason);
    }
    mountClickAwayFilter(rebootPopup && rebootPopup->isVisible());
}

void DeviceCheckWindow::toggleRebootPopup()
{
    if (rebootPopup && rebootPopup->isVisible()) closeRebootPopup(true);
    else openRebootPopup(false);
}

void DeviceCheckWindow::openRebootPopup(bool focusSelected)
{
    if (!rebootPopup || !rebootSelectButton->isEnabled()) return;
    closeDeviceDetails(false);
    positionRebootPopup();
    rebootPopup->show();
    rebootPopup->raise();
    static_cast<SelectButton *>(rebootSelectButton)->setExpanded(true);
    if (focusSelected) {
        rebootOptionButtons.at(rebootTargetIndex)->setFocus(Qt::PopupFocusReason);
    }
    mountClickAwayFilter(true);
}

void DeviceCheckWindow::closeRebootPopup(bool restoreFocus)
{
    if (!rebootPopup) return;
    const bool wasOpen = rebootPopup->isVisible();
    rebootPopup->hide();
    if (rebootSelectButton)
        static_cast<SelectButton *>(rebootSelectButton)->setExpanded(false);
    if (wasOpen && restoreFocus && rebootSelectButton && rebootSelectButton->isEnabled()) {
        rebootSelectButton->setFocus(Qt::PopupFocusReason);
    }
    mountClickAwayFilter(detailsSheet && detailsSheet->isVisible());
}

void DeviceCheckWindow::positionRebootPopup()
{
    if (!rebootPopup || !rebootSelectButton) return;
    const QPoint topLeft = rebootSelectButton->mapTo(this, QPoint(0, 0));
    const int width = this->width() - mainLayout->contentsMargins().left()
                      - mainLayout->contentsMargins().right();
    rebootPopup->setFixedSize(width, rebootPopup->height());
    rebootPopup->move(topLeft.x(), topLeft.y() + rebootSelectButton->height() + 6);
}

void DeviceCheckWindow::setRebootTarget(int index, bool notifySelection)
{
    Q_UNUSED(notifySelection);
    if (rebootTargets.isEmpty()) return;
    rebootTargetIndex = qBound(0, index, rebootTargets.size() - 1);
    rebootSelectButton->setText(rebootTargets.at(rebootTargetIndex));
    rebootSelectButton->setAccessibleName(QStringLiteral("重启目标：")
                                          + rebootTargets.at(rebootTargetIndex));
    rebuildRebootOptions();
}

void DeviceCheckWindow::rebuildRebootOptions()
{
    for (int index = 0; index < rebootOptionButtons.size(); ++index) {
        static_cast<RebootOptionButton *>(rebootOptionButtons.at(index))
            ->setSelected(index == rebootTargetIndex);
    }
}

void DeviceCheckWindow::onDeviceModeChanged(DeviceManager::DeviceMode mode)
{
    updateUIForMode(mode);
}

void DeviceCheckWindow::onDeviceInfoUpdated(const QString &info)
{
    if (DeviceManager::instance()->currentMode() == DeviceManager::None) {
        lastInfoSnapshot.clear();
        updateDeviceCard();
        return;
    }
    lastInfoSnapshot = info;
    updateDeviceCard();
    if (detailsSheet && detailsSheet->isVisible()) updateDetailsContent();
}

void DeviceCheckWindow::onRebootButtonClicked()
{
    const auto mode = DeviceManager::instance()->currentMode();
    const bool fastbootChannel = rebootTargetIndex >= 1 || mode == DeviceManager::Fastboot;
    if (mode == DeviceManager::None
        || !beginOperation(fastbootChannel
                           ? DeviceOperationLease::OperationKind::Fastboot
                           : DeviceOperationLease::OperationKind::Generic)) {
        return;
    }
    closeRebootPopup(false);
    const QString target = rebootTargets.value(rebootTargetIndex);
    const QString shortTarget = target.mid(QStringLiteral("重启到").size()).trimmed();
    operationLabelText = (shortTarget.isEmpty() || shortTarget == QStringLiteral("系统"))
        ? QStringLiteral("正在重启…")
        : QStringLiteral("正在重启到 %1…").arg(shortTarget);
    updateUIForMode(mode);

    QStringList arguments;
    if (mode == DeviceManager::ADB) {
        arguments << "reboot";
        if (rebootTargetIndex == 1) arguments << "bootloader";
        else if (rebootTargetIndex == 2) arguments << "fastboot";
        else if (rebootTargetIndex == 3) arguments << "edl";
    } else {
        if (rebootTargetIndex == 1) arguments << "reboot-bootloader";
        else if (rebootTargetIndex == 2) arguments << "reboot-fastboot";
        else if (rebootTargetIndex == 3) arguments << "oem" << "edl";
        else arguments << "reboot";
        DeviceManager::instance()->pauseMonitoring();
        monitoringPausedByOperation = true;
    }
    QProcess *process = createOperationProcess();
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process, mode](int exitCode, QProcess::ExitStatus status) {
        const QString error = decodeProcessOutput(process);
        if (mode == DeviceManager::Fastboot)
            process->setProperty("orangeFastbootTraceOutput", error);
        releaseOperationProcess(process);
        if (exitCode == 0 && status == QProcess::NormalExit) {
            finishOperation();
            return;
        }
        // 传输报错不代表命令一定没生效：保持操作锁，先复核设备是否已离开原模式。
        if (mode == DeviceManager::ADB) {
            DeviceManager::instance()->pauseMonitoring();
            monitoringPausedByOperation = true;
        }
        operationLabelText = QStringLiteral("正在确认设备状态…");
        updateUIForMode(mode);
        const QString serial = operationSerial;
        confirmReboot(mode, serial, [this, mode, error](RebootOutcome outcome) {
            finishOperation();
            if (outcome == RebootOutcome::LeftMode) return;
            showRebootFailureDialog(QStringLiteral("重启失败"), QString(), mode, error,
                                    outcome == RebootOutcome::Unknown);
        });
    });
    startDeviceCommand(process, mode, arguments);
}

void DeviceCheckWindow::onOpenCmdClicked()
{
    if (operationInProgress) return;
    auto *manager = DeviceManager::instance();
    if (cmdProcess) {
        UIHelper::showCenteredMessageBox(QMessageBox::Information, "CMD 使用中",
            QStringLiteral("CMD 窗口已打开，请先关闭当前控制台后再打开新的窗口。"), this);
        return;
    }
    if (manager->consoleSessionActive()) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用",
            QStringLiteral("已有 CMD 窗口正在使用设备通道，请先关闭后再打开。"), this);
        return;
    }
    // 设备列表还没加载出来时也允许打开 CMD，供用户手动执行 adb devices；
    // 有目标设备就注入 ANDROID_SERIAL，确保命令与面板所选设备一致。
    const QString serial = manager->operableDeviceSerial();
    const QString qiubaiPath = ResourceExtractor::getResourcePath();
    const QString cmdBatPath = qiubaiPath + "/CMD.bat";

    // 缺少 CMD.bat 仍是唯一阻止原因；不能因为持有 lease 而提前拒绝。
    if (!QFile::exists(cmdBatPath)) {
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            "找不到 CMD.bat 文件！\n路径: " + cmdBatPath, this);
        return;
    }

    // 打开 CMD 只登记窗口占用，不暂停检测；终端真正执行 fastboot 时才让路。
    if (!manager->beginConsoleSession(this)) {
        updateUIForMode(manager->currentMode());
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "设备通道占用",
            QStringLiteral("已有 CMD 窗口正在使用设备通道，请先关闭后再打开。"), this);
        return;
    }

    // 直接持有运行批处理的 CMD，不使用 start 创建无法持有的中间进程。
    bool newConsole = true;
#ifdef ORANGE_DEVICE_OPERATION_TEST_HOOKS
    newConsole = cmdUseNewConsoleForTest;
#endif
    // CMD 是用户交互终端，不计入设备通道占用；检测与刷写操作可同时进行。
    QProcess *process = ProcessManager::createProcess(this, newConsole, true);
    process->setWorkingDirectory(qiubaiPath);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    if (!serial.isEmpty()) environment.insert(QStringLiteral("ANDROID_SERIAL"), serial);
    else environment.remove(QStringLiteral("ANDROID_SERIAL"));
    process->setProcessEnvironment(environment);
    cmdProcess = process;
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process](int, QProcess::ExitStatus) { finishCmdSession(process); });
    connect(process, &QProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
        if (error == QProcess::Crashed || error == QProcess::FailedToStart) {
            const QString message = process->errorString();
            finishCmdSession(process);
            if (error == QProcess::FailedToStart)
                UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误", "无法打开 CMD：" + message, this);
        }
    });
    connect(process, &QObject::destroyed, this, [this, process]() {
        if (cmdProcess == process) {
            cmdProcess = nullptr;
            DeviceManager::instance()->endConsoleSession(this);
            updateUIForMode(DeviceManager::instance()->currentMode());
        }
    });
    updateUIForMode(manager->currentMode());
    connect(process, &QProcess::started, this, [process, serial] {
        qDebug() << "CMD已启动，PID:" << process->processId() << "ANDROID_SERIAL:" << serial;
    });
    process->start("cmd.exe", QStringList() << "/d" << "/c" << "CMD.bat");
}

void DeviceCheckWindow::finishCmdSession(QProcess *process)
{
    if (!process || cmdProcess != process) return;
    disconnect(process, nullptr, this, nullptr);
    cmdProcess = nullptr;
    if (process->state() != QProcess::NotRunning) {
        process->kill();
    }
    DeviceManager::instance()->endConsoleSession(this);
    process->deleteLater();
    updateUIForMode(DeviceManager::instance()->currentMode());
}

void DeviceCheckWindow::onFlashBootClicked()
{
    flashPartition("boot");
}

void DeviceCheckWindow::onFlashInitBootClicked()
{
    flashPartition("init_boot");
}

void DeviceCheckWindow::onToggleDetectionPauseClicked()
{
    auto *manager = DeviceManager::instance();
    if (operationInProgress) return;
    manager->setManualPause(!manager->manuallyPaused());
}

void DeviceCheckWindow::flashPartition(const QString &partition)
{
    // 选择镜像、等待 Fastboot、刷写及后续重启均属于同一次互斥操作。
    if (!beginOperation(DeviceOperationLease::OperationKind::Fastboot)) return;
    operationLabelText = QStringLiteral("正在选择镜像…");
    updateUIForMode(DeviceManager::instance()->currentMode());
    const QString desktopPath = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    const QString imgPath = desktopPath + "/IMG";
    const QString imagePath = QFileDialog::getOpenFileName(this,
        QString("选择%1镜像文件").arg(partition), QDir(imgPath).exists() ? imgPath : desktopPath,
        "镜像文件 (*.img);;所有文件 (*.*)");
    if (imagePath.isEmpty()) {
        finishOperation();
        return;
    }
    if (UIHelper::showCenteredQuestion("确认刷入",
            QString("确定要刷入以下镜像到%1分区吗？\n\n%2")
                .arg(partition, QFileInfo(imagePath).fileName()), this) != QMessageBox::Yes) {
        finishOperation();
        return;
    }
    const auto mode = DeviceManager::instance()->currentMode();
    if (mode == DeviceManager::ADB) {
        pendingFlashPartition = partition;
        pendingFlashImage = imagePath;
        operationLabelText = QStringLiteral("正在重启到 Fastboot…");
        updateUIForMode(mode);
        QProcess *process = createOperationProcess();
        connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, process](int exitCode, QProcess::ExitStatus status) {
            const QString error = decodeProcessOutput(process);
            releaseOperationProcess(process);
            if (exitCode == 0 && status == QProcess::NormalExit) {
                waitForFastbootMode();
                return;
            }
            // 设备可能已经重启但 adb 报传输错误：复核后再决定继续等待还是中止。
            DeviceManager::instance()->pauseMonitoring();
            monitoringPausedByOperation = true;
            operationLabelText = QStringLiteral("正在确认设备状态…");
            updateUIForMode(DeviceManager::ADB);
            const QString serial = operationSerial;
            confirmReboot(DeviceManager::ADB, serial, [this, error](RebootOutcome outcome) {
                if (outcome == RebootOutcome::LeftMode) {
                    waitForFastbootMode();
                    return;
                }
                finishOperation();
                showRebootFailureDialog(QStringLiteral("重启失败"), QString(),
                                        DeviceManager::ADB, error,
                                        outcome == RebootOutcome::Unknown);
            });
        });
        if (!validateOperation(DeviceManager::ADB)) {
            releaseOperationProcess(process);
            finishOperation();
            return;
        }
        startDeviceCommand(process, DeviceManager::ADB, {"reboot", "bootloader"});
    } else if (mode == DeviceManager::Fastboot) {
        performFlash(partition, imagePath);
    } else {
        finishOperation();
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            "请先连接设备并进入Fastboot模式", this);
    }
}

void DeviceCheckWindow::waitForFastbootMode()
{
    Q_ASSERT(!waitTimer);
    // No write is running here. The lease owner explicitly permits read-only
    // mode detection, then suspends it again before the flash delay.
    monitoringPausedByOperation = true;
    DeviceManager::instance()->resumeMonitoring(this);
    operationLabelText = QStringLiteral("等待设备进入 Fastboot…");
    updateUIForMode(DeviceManager::instance()->currentMode());
    waitCounter = 0;
    waitTimer = new QTimer(this);
    connect(waitTimer, &QTimer::timeout, this, [this]() {
        ++waitCounter;
        if (DeviceManager::instance()->currentMode() == DeviceManager::Fastboot
            && DeviceManager::instance()->deviceSerials().contains(operationSerial)
            && DeviceManager::instance()->deviceSerial() == operationSerial) {
            DeviceManager::instance()->pauseMonitoring();
            waitTimer->stop();
            waitTimer->deleteLater();
            waitTimer = nullptr;
            const QString partition = pendingFlashPartition;
            const QString image = pendingFlashImage;
            // 延迟期间仍保持互斥，参数属于当前任务，不读取可变的共享字段。
            QTimer::singleShot(2000, this, [this, partition, image]() {
                if (operationInProgress) performFlash(partition, image);
            });
        } else if (waitCounter >= 40) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "超时",
                "设备未能进入Fastboot模式，请手动重试", this);
        }
    });
    waitTimer->start(500);
}

void DeviceCheckWindow::confirmReboot(DeviceManager::DeviceMode mode, const QString &serial,
                                      std::function<void(RebootOutcome)> done)
{
    // 命令报错不代表一定没生效：给 USB 断开/重新枚举留出时间，再做两次探测，
    // 以最后一次确定结果为准；单轮 fastboot devices 偶发为空，不能凭一次判定。
    auto *manager = DeviceManager::instance();
    auto stillCurrent = [this, serial]() {
        return operationInProgress && operationSerial == serial;
    };
    QTimer::singleShot(1500, this, [this, manager, mode, serial, done, stillCurrent]() {
        if (!stillCurrent()) return;
        manager->probeTargetPresence(mode, serial, this,
            [this, manager, mode, serial, done, stillCurrent](
                DeviceManager::TargetPresence first, const QString &) {
            if (!stillCurrent()) return;
            if (first == DeviceManager::TargetPresence::Unknown) {
                done(RebootOutcome::Unknown);
                return;
            }
            QTimer::singleShot(2000, this,
                               [this, manager, mode, serial, done, stillCurrent, first]() {
                if (!stillCurrent()) return;
                manager->probeTargetPresence(mode, serial, this,
                    [this, done, stillCurrent, first](DeviceManager::TargetPresence second,
                                                      const QString &) {
                    if (!stillCurrent()) return;
                    const auto last = second == DeviceManager::TargetPresence::Unknown
                        ? first : second;
                    done(last == DeviceManager::TargetPresence::Present
                             ? RebootOutcome::StillInMode : RebootOutcome::LeftMode);
                });
            });
        });
    });
}

void DeviceCheckWindow::showRebootFailureDialog(const QString &title, const QString &lead,
                                                DeviceManager::DeviceMode mode,
                                                const QString &rawOutput, bool unverified)
{
    const QString modeName = mode == DeviceManager::ADB
        ? QStringLiteral("ADB 模式") : QStringLiteral("Fastboot");
    QString summary = unverified
        ? QStringLiteral("重启命令执行失败，且未能确认设备状态")
        : QStringLiteral("重启命令未送达设备");
    if (isUsbWriteTimeout(rawOutput))
        summary += QStringLiteral("（USB 写入超时，Windows 错误 121）");
    if (!unverified)
        summary += QStringLiteral("，设备仍停留在 %1").arg(modeName);
    summary += QStringLiteral("。");
    if (unverified) {
        summary += QStringLiteral("如果手机已开始重启，可忽略此提示；若仍停留在 %1，请重新插拔数据线后重试。")
                       .arg(modeName);
    }
    QString message = lead + summary;
    message += QStringLiteral("\n\n请重新插拔数据线，直插主机后置 USB 口（避免 Hub、前置口和转接头）后重试；"
                              "仍失败可更换数据线、长按电源键强制重启，或换一台电脑测试。");
    if (!rawOutput.isEmpty()) {
        const QString tail = rawOutput.size() > 600
            ? QStringLiteral("…") + rawOutput.right(600) : rawOutput;
        message += QStringLiteral("\n\n原始输出：\n") + tail;
    }
    UIHelper::showCenteredMessageBox(QMessageBox::Warning, title, message, this);
}

void DeviceCheckWindow::performFlash(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess || flashStep != FlashStep::Idle) return;
    QString error;
    if (!validateOperation(DeviceManager::Fastboot, &error)) {
        finishOperation();
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "错误",
            error.isEmpty() ? "设备已离开Fastboot模式" : error, this);
        return;
    }
    pendingFlashPartition = partition;
    pendingFlashImage = imagePath;
    // 先占住流水线状态，覆盖 quiesce/settle 期间的空档，避免重复进入。
    flashStep = FlashStep::ProductProbe;
    autoRecoveryUsed = false;
    systemRecoveryUsed = false;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = false;
    DeviceManager::instance()->pauseMonitoring();
    monitoringPausedByOperation = true;
    updateUIForMode(DeviceManager::Fastboot);
    setOperationLabel(QStringLiteral("正在检查 Fastboot 通道…"));
    const quint64 generation = operationGeneration;
    // 必须等旧的 getvar/探测进程真正退出后再发 8MB 写入，否则接口可能仍被占用。
    DeviceManager::instance()->quiesceDeviceChannels(this,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Critical, "Fastboot 通道尚未就绪",
                QStringLiteral("后台 Fastboot 查询未能自然完成，或进程尚未退出。本次未发送刷写命令。\n\n"
                               "请重新插拔数据线，或长按电源键约 10 秒后重新进入 Fastboot，再试一次。"),
                this);
            return;
        }
        // 应用内 CMD 与其他工具可能正在执行 fastboot；等它们结束后再占用 USB 通道。
        if (DeviceManager::instance()->externalFastbootRunning()) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, "Fastboot 通道被占用",
                QStringLiteral("检测到其他终端或工具正在运行 fastboot。\n\n"
                               "请先结束该命令，再重新点击刷入。"), this);
            return;
        }
        QTimer::singleShot(flashTimeoutMs("ORANGE_FASTBOOT_SETTLE_MS", kDefaultFastbootSettleMs), this,
                           [this, generation, partition, imagePath]() {
            if (!operationInProgress || generation != operationGeneration) return;
            runFlashProductProbe(partition, imagePath, false);
        });
    });
}

void DeviceCheckWindow::runFastbootCommand(
    const QStringList &arguments, int idleMs, int totalMs, const QString &label,
    std::function<void(const FastbootCommandResult &)> done, bool useAdb)
{
    if (!operationInProgress || currentProcess || operationSerial.isEmpty()) {
        FastbootCommandResult result;
        result.startFailed = true;
        result.output = QStringLiteral("无法启动 fastboot：设备操作已结束或 USB 通道被占用");
        if (done) done(result);
        return;
    }
    // 覆盖预检、重启和恢复命令，不能只在 flash 前检查一次。
    if (!useAdb && DeviceManager::instance()->externalFastbootRunning()) {
        if (flashStep == FlashStep::PostReboot) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Warning, QStringLiteral("刷写后未重启"),
                QStringLiteral("镜像已写入，但其他终端正在运行 Fastboot，未发送重启命令。请等待该命令结束后手动重启。"), this);
            return;
        }
        handleFlashFailure(FlashFailure::Busy,
            QStringLiteral("其他终端或工具正在运行 Fastboot，本条命令未执行。"), false,
            pendingFlashPartition, pendingFlashImage);
        return;
    }
    ++commandGeneration;
    const quint64 generation = commandGeneration;
    commandStdout.clear();
    commandStderr.clear();
    commandExitCode = -1;
    commandNormalExit = false;
    commandStartFailed = false;
    commandDone = done;
    commandClock.start();
    commandDescription = (useAdb ? QStringLiteral("adb ") : QStringLiteral("fastboot "))
        + arguments.mid(0, arguments.value(0) == QStringLiteral("flash") ? 2 : arguments.size()).join(' ');
    commandTimeoutReason.clear();
    commandArguments = deviceArguments(arguments);
    commandProcessId = 0;
    commandUsesAdb = useAdb;
    if (!label.isEmpty()) setOperationLabel(label);

    QProcess *process = createOperationProcess(false);
    connect(process, &QProcess::started, this, [this, process, generation] {
        if (generation != commandGeneration || process != currentProcess) return;
        commandProcessId = process->processId();
        if (commandUsesAdb) return;
        FastbootDiagnostics::CommandTrace trace;
        trace.source = QStringLiteral("device-check-flash/") + flashStageText();
        trace.serial = operationSerial;
        trace.arguments = commandArguments;
        trace.pid = commandProcessId;
        trace.reason = QStringLiteral("command-start");
        FastbootDiagnostics::record(trace);
    });
    auto consume = [this, process, generation](bool standardChannel) {
        if (generation != commandGeneration || process != currentProcess) return;
        const QByteArray chunk = standardChannel ? process->readAllStandardOutput()
                                                 : process->readAllStandardError();
        if (standardChannel) commandStdout += chunk;
        else commandStderr += chunk;
        if (commandIdleTimer) commandIdleTimer->start();
        updateFlashProgressLabel(chunk);
    };
    connect(process, &QProcess::readyReadStandardOutput, this, [consume]() { consume(true); });
    connect(process, &QProcess::readyReadStandardError, this, [consume]() { consume(false); });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus status) {
        if (generation != commandGeneration || process != currentProcess) return;
        commandExitCode = exitCode;
        commandNormalExit = status == QProcess::NormalExit;
        completeFastbootCommand(generation, false);
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, generation](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || generation != commandGeneration
            || process != currentProcess) return;
        commandStartFailed = true;
        completeFastbootCommand(generation, false);
    });

    // 每次命令重新绑定定时器，避免上一条命令的到期事件误杀新的进程。
    disconnect(commandIdleTimer, nullptr, this, nullptr);
    disconnect(commandTotalTimer, nullptr, this, nullptr);
    connect(commandIdleTimer, &QTimer::timeout, this,
            [this, generation]() {
                if (generation != commandGeneration) return;
                commandTimeoutReason = QStringLiteral("应用静默超时");
                completeFastbootCommand(generation, true);
            });
    connect(commandTotalTimer, &QTimer::timeout, this,
            [this, generation]() {
                if (generation != commandGeneration) return;
                commandTimeoutReason = QStringLiteral("应用总时长超时");
                completeFastbootCommand(generation, true);
            });
    commandIdleTimer->start(idleMs);
    commandTotalTimer->start(totalMs);
    process->start(useAdb ? ResourceExtractor::getAdbPath()
                          : ResourceExtractor::getFastbootPath(),
                   deviceArguments(arguments));
}

void DeviceCheckWindow::completeFastbootCommand(quint64 generation, bool timedOut)
{
    if (generation != commandGeneration || !currentProcess) return;
    QProcess *process = currentProcess;
    ++commandGeneration;
    if (commandIdleTimer) commandIdleTimer->stop();
    if (commandTotalTimer) commandTotalTimer->stop();
    disconnect(process, nullptr, this, nullptr);
    if (process->state() != QProcess::NotRunning) {
        const quint64 completing = commandGeneration;
        process->kill();
        AsyncProcess::waitForStopped({process}, this, -1,
            [this, process, completing, timedOut](bool) {
                if (completing != commandGeneration || currentProcess != process) return;
                completeFastbootCommand(completing, timedOut);
            });
        return;
    }
    commandStdout += process->readAllStandardOutput();
    commandStderr += process->readAllStandardError();
    FastbootCommandResult result;
    result.exitCode = commandExitCode;
    result.normalExit = commandNormalExit;
    result.timedOut = timedOut;
    result.startFailed = commandStartFailed;
    result.output = decodeCommandOutput(commandStdout, commandStderr);
    if (result.startFailed && result.output.isEmpty()) {
        result.output = QStringLiteral("无法启动 fastboot");
    }
    if (!commandUsesAdb) {
        FastbootDiagnostics::CommandTrace trace;
        trace.source = QStringLiteral("device-check-flash/") + flashStageText();
        trace.serial = operationSerial;
        trace.arguments = commandArguments;
        trace.pid = commandProcessId;
        trace.elapsedMs = commandClock.elapsed();
        trace.exitCode = result.exitCode;
        trace.reason = FastbootDiagnostics::failureName(FastbootDiagnostics::classify(
            result.output, timedOut, result.startFailed, result.exitCode, result.normalExit));
        if (timedOut) trace.reason += QStringLiteral(": ") + commandTimeoutReason;
        trace.output = result.output;
        FastbootDiagnostics::record(trace);
    }
    result.released = releaseOperationProcess(process);
    lastCommandReport = QStringLiteral("%1 | %2 | %3 ms | exit=%4 | %5\n%6")
        .arg(flashStageText(), commandDescription)
        .arg(commandClock.elapsed()).arg(result.exitCode)
        .arg(timedOut ? commandTimeoutReason
                     : (result.normalExit ? QStringLiteral("正常退出") : QStringLiteral("异常退出")),
             outputTail(result.output));
    const bool commandFailed = result.startFailed || timedOut || !result.normalExit || result.exitCode != 0
        || result.output.contains(QStringLiteral("FAILED"), Qt::CaseInsensitive)
        || (flashStep == FlashStep::Write && !flashSucceeded(result))
        || ((flashStep == FlashStep::ProductProbe || flashStep == FlashStep::RetryProbe)
            && !containsFastbootProduct(result.output));
    if (firstCommandFailure.isEmpty() && commandFailed) {
        firstCommandFailure = lastCommandReport;
    }
    commandStdout.clear();
    commandStderr.clear();
    commandExitCode = -1;
    commandNormalExit = false;
    commandStartFailed = false;
    auto done = commandDone;
    commandDone = nullptr;
    if (done) done(result);
}

void DeviceCheckWindow::updateFlashProgressLabel(const QByteArray &chunk)
{
    if (flashStep != FlashStep::Write || chunk.isEmpty()) return;
    const QString text = QString::fromUtf8(chunk);
    const QString display = partitionDisplayName(pendingFlashPartition);
    if (text.contains(QStringLiteral("Sending"), Qt::CaseInsensitive)) {
        setOperationLabel(QStringLiteral("正在发送 %1 镜像…").arg(display));
    } else if (text.contains(QStringLiteral("Writing"), Qt::CaseInsensitive)) {
        setOperationLabel(QStringLiteral("正在写入 %1 分区…").arg(display));
    }
}

void DeviceCheckWindow::setOperationLabel(const QString &text)
{
    if (operationLabelText == text) return;
    operationLabelText = text;
    if (operationInProgress) {
        updateUIForMode(DeviceManager::instance()->currentMode());
    }
}

void DeviceCheckWindow::runFlashProductProbe(const QString &partition,
                                             const QString &imagePath,
                                             bool recoveryTrial)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = recoveryTrial ? FlashStep::RetryProbe : FlashStep::ProductProbe;
    const quint64 generation = operationGeneration;
    const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_PROBE_TIMEOUT_MS", 8000);
    const QString label = recoveryTrial ? QStringLiteral("正在重试刷入…")
                                        : QStringLiteral("正在检查 Fastboot 通道…");
    runFastbootCommand({"getvar", "product"}, timeout, timeout, label,
        [this, generation, partition, imagePath, recoveryTrial](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (result.startFailed) {
                finishOperation();
                UIHelper::showCenteredMessageBox(QMessageBox::Critical, "无法启动 Fastboot",
                    result.output.isEmpty() ? QStringLiteral("fastboot 无法启动。") : result.output,
                    this);
                return;
            }
            if (!result.released) {
                // 旧进程仍占用接口时，再发 reboot-bootloader 只会继续争用；
                // 直接引导用户重进 Fastboot。
                autoRecoveryUsed = true;
                promptManualRecovery(partition, imagePath, result.output, true);
                return;
            }
            const bool productReady = result.normalExit && !result.timedOut
                && result.exitCode == 0 && containsFastbootProduct(result.output);
            if (productReady) {
                // 刚收完 getvar 响应就发 8MB 以上写入容易再次撞到端点超时。
                const int delay = flashTimeoutMs("ORANGE_FASTBOOT_WRITE_DELAY_MS", 500);
                setOperationLabel(QStringLiteral("正在准备写入镜像…"));
                QTimer::singleShot(delay, this,
                    [this, generation, partition, imagePath]() {
                        if (!operationInProgress || generation != operationGeneration) return;
                        startFlashWrite(partition, imagePath);
                    });
                return;
            }
            const FlashFailure failure = classifyFlashFailure(result);
            const bool retryable = failure == FlashFailure::Transport
                || failure == FlashFailure::NoFinish;
            const int recoveryWindow =
                flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_TIMEOUT_MS", 30000);
            if (recoveryTrial && retryable && recoveryProbeFailures < 3
                && recoveryClock.isValid() && recoveryClock.elapsed() < recoveryWindow) {
                ++recoveryProbeFailures;
                setOperationLabel(QStringLiteral("等待 Fastboot 通道恢复…"));
                QTimer::singleShot(1500, this, [this, generation, partition, imagePath]() {
                    if (!operationInProgress || generation != operationGeneration) return;
                    runFlashProductProbe(partition, imagePath, true);
                });
                return;
            }
            handleFlashFailure(failure, result.output, result.timedOut, partition, imagePath);
        });
}

void DeviceCheckWindow::startFlashWrite(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    if (DeviceManager::instance()->externalFastbootRunning()) {
        finishOperation();
        UIHelper::showCenteredMessageBox(QMessageBox::Warning, "Fastboot 通道被占用",
            QStringLiteral("检测到其他终端或工具正在运行 fastboot。\n\n"
                           "请先结束该命令，再重新点击刷入。"), this);
        return;
    }
    flashStep = FlashStep::Write;
    const quint64 generation = operationGeneration;
    const QString display = partitionDisplayName(partition);
    // 真正的 121 会由 fastboot 自己返回；不要把慢速但仍在传输的写入误杀。
    const int idle = flashTimeoutMs("ORANGE_FLASH_IDLE_TIMEOUT_MS", 90000);
    const int total = flashTimeoutMs("ORANGE_FLASH_TOTAL_TIMEOUT_MS", 300000);
    setOperationLabel(QStringLiteral("正在刷入 %1 分区…").arg(display));
    runFastbootCommand({"flash", partition, imagePath}, idle, total,
        QStringLiteral("正在刷入 %1 分区…").arg(display),
        [this, generation, partition, imagePath](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (!result.released) {
                // 旧进程仍占用接口时，再发 reboot-bootloader 只会继续争用；
                // 直接引导用户重进 Fastboot。
                autoRecoveryUsed = true;
                promptManualRecovery(partition, imagePath, result.output, true);
                return;
            }
            if (flashSucceeded(result)) {
                rebootAfterFlash();
                return;
            }
            handleFlashFailure(classifyFlashFailure(result), result.output, result.timedOut,
                               partition, imagePath);
        });
}

bool DeviceCheckWindow::flashSucceeded(const FastbootCommandResult &result)
{
    if (result.startFailed || result.timedOut || !result.normalExit || result.exitCode != 0) {
        return false;
    }
    const QString output = result.output;
    if (output.contains(QStringLiteral("FAILED"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("fastboot: error:"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("error: Command failed"), Qt::CaseInsensitive)) {
        return false;
    }
    return output.contains(QStringLiteral("Finished"), Qt::CaseInsensitive);
}

DeviceCheckWindow::FlashFailure DeviceCheckWindow::classifyFlashFailure(
    const FastbootCommandResult &result)
{
    if (result.startFailed) return FlashFailure::StartFailed;
    if (result.timedOut) return FlashFailure::Transport;
    const QString output = result.output;
    if (isUsbTransportFailure(output)
        || output.contains(QStringLiteral("< waiting for"), Qt::CaseInsensitive)) {
        return FlashFailure::Transport;
    }
    static const QRegularExpression remotePattern(
        QStringLiteral("FAILED\\s*\\(remote:"),
        QRegularExpression::CaseInsensitiveOption);
    if (remotePattern.match(output).hasMatch()
        || output.contains(QStringLiteral("Flashing is not allowed"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("not found"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("does not exist"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("cannot load"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("image is too large"), Qt::CaseInsensitive)
        || output.contains(QStringLiteral("too large"), Qt::CaseInsensitive)) {
        return FlashFailure::Remote;
    }
    if (!result.normalExit || result.exitCode != 0) return FlashFailure::Crash;
    return FlashFailure::NoFinish;
}

QString DeviceCheckWindow::flashStageText() const
{
    switch (flashStep) {
    case FlashStep::ProductProbe:
    case FlashStep::RetryProbe:
        return QStringLiteral("预检阶段");
    case FlashStep::Write:
        return QStringLiteral("写入阶段");
    case FlashStep::RecoveryReboot:
    case FlashStep::WaitReappear:
        return QStringLiteral("重新进入 Fastboot 阶段");
    case FlashStep::SystemReboot:
    case FlashStep::WaitSystem:
    case FlashStep::AdbReboot:
    case FlashStep::WaitSystemFastboot:
        return QStringLiteral("重启到系统恢复阶段");
    case FlashStep::PostReboot:
        return QStringLiteral("重启阶段");
    case FlashStep::Idle:
        break;
    }
    return QStringLiteral("刷写阶段");
}

QString DeviceCheckWindow::flashFailureMessage(FlashFailure failure, const QString &output,
                                               bool autoRetried, bool timedOut) const
{
    const QString display = partitionDisplayName(pendingFlashPartition);
    QString summary;
    switch (failure) {
    case FlashFailure::Transport: {
        const bool deviceTimeout = isUsbWriteTimeout(output);
        if (timedOut && !deviceTimeout) {
            summary = QStringLiteral("fastboot 长时间没有输出，应用已中止等待"
                                     "（不是设备返回的 121）");
        } else if (deviceTimeout) {
            summary = QStringLiteral("Fastboot 报告 USB 超时（Windows 错误 121）");
        } else if (output.contains(QStringLiteral("< waiting for"), Qt::CaseInsensitive)) {
            summary = QStringLiteral("Fastboot 未连接到目标设备");
        } else {
            summary = QStringLiteral("Fastboot USB 通信失败，详见原始输出");
        }
        break;
    }
    case FlashFailure::NoFinish:
        summary = QStringLiteral("命令结束但未出现 Finished，写入结果无法确认");
        break;
    case FlashFailure::Remote:
        summary = QStringLiteral("设备拒绝了刷写命令");
        break;
    case FlashFailure::StartFailed:
        summary = QStringLiteral("无法启动 fastboot");
        break;
    case FlashFailure::Busy:
        summary = QStringLiteral("其他终端正在使用 Fastboot，本条命令未执行");
        break;
    case FlashFailure::Crash:
        summary = QStringLiteral("刷写进程异常结束");
        break;
    }
    QString text = QStringLiteral("%1 分区%2失败：%3。")
                       .arg(display, flashStageText(), summary);
    if (failure == FlashFailure::Transport || failure == FlashFailure::NoFinish) {
        text += QStringLiteral("\n\n建议按以下顺序处理：\n"
                               "1. 重新插拔数据线，直插主机后置 USB 口（避免 Hub、前置口和转接头）。\n"
                               "2. 仍失败可更换数据线或 USB 口。\n"
                               "3. 长按电源键约 10 秒强制关机，再按住音量减+电源键进入 Fastboot。");
    } else if (failure == FlashFailure::Remote) {
        text += QStringLiteral("\n\n请确认 bootloader 已解锁、目标分区存在，且镜像与机型匹配。");
    }
    if (autoRetried) {
        text += QStringLiteral("\n\n自动恢复仍未成功，请先完成上述操作，再点击重试。");
    } else if (failure == FlashFailure::Transport || failure == FlashFailure::NoFinish) {
        text += QStringLiteral("\n\n应用将先重新进入 Fastboot 重试；若仍失败，会自动重启手机到系统，"
                               "等 ADB 就绪后再进入 Fastboot 重试一次（约 1–2 分钟）。");
    }
    if (output.contains(QStringLiteral("avb footer"), Qt::CaseInsensitive)) {
        text += QStringLiteral("\n\n提示：输出中的 avb footer 警告不是本次失败原因。");
    }
    if (lastCommandReport.isEmpty() && !output.isEmpty()) {
        text += QStringLiteral("\n\n原始输出：\n") + outputTail(output);
    }
    text += flashDiagnosticText();
    return text;
}

QString DeviceCheckWindow::flashDiagnosticText() const
{
    QString text;
    if (!firstCommandFailure.isEmpty())
        text += QStringLiteral("\n\n首次失败记录：\n") + firstCommandFailure;
    if (!lastCommandReport.isEmpty() && lastCommandReport != firstCommandFailure)
        text += QStringLiteral("\n\n最近命令记录：\n") + lastCommandReport;
    return text;
}

void DeviceCheckWindow::handleFlashFailure(FlashFailure failure, const QString &output,
                                           bool timedOut, const QString &partition,
                                           const QString &imagePath)
{
    if (failure == FlashFailure::Transport || failure == FlashFailure::NoFinish) {
        if (!autoRecoveryUsed) {
            const QString text = flashFailureMessage(failure, output, false, timedOut);
            if (promptFlashRetry(QStringLiteral("刷入失败"), text,
                                 QStringLiteral("开始自动恢复"),
                                 QStringLiteral("取消"))) {
                startFastbootRecovery(partition, imagePath);
            } else {
                finishOperation();
            }
            return;
        }
        if (!systemRecoveryUsed) {
            // 快速 reboot-bootloader 没有恢复，改走用户验证过的系统往返恢复。
            startSystemRecovery(partition, imagePath);
            return;
        }
        promptManualRecovery(partition, imagePath, output, true);
        return;
    }

    const QString display = partitionDisplayName(pendingFlashPartition);
    QString summary;
    if (failure == FlashFailure::Remote) {
        summary = QStringLiteral("设备拒绝了刷写命令。请确认 bootloader 已解锁、目标分区存在，"
                                 "且镜像与机型匹配。");
    } else if (failure == FlashFailure::Busy) {
        summary = QStringLiteral("其他终端正在运行 Fastboot，请等待其结束后重试。");
    } else if (failure == FlashFailure::StartFailed) {
        summary = QStringLiteral("无法启动 fastboot，请重新解压/部署应用后再试。");
    } else {
        summary = QStringLiteral("刷写进程异常结束，请重新进入 Fastboot 后再试。");
    }
    QString text = QStringLiteral("%1 分区刷入失败：%2").arg(display, summary);
    if (!output.isEmpty() && (lastCommandReport.isEmpty() || failure == FlashFailure::Busy)) {
        text += QStringLiteral("\n\n原始输出：\n") + outputTail(output);
    }
    text += flashDiagnosticText();
    finishOperation();
    UIHelper::showCenteredMessageBox(QMessageBox::Critical, QStringLiteral("刷入失败"), text, this);
}

void DeviceCheckWindow::startFastbootRecovery(const QString &partition,
                                              const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    autoRecoveryUsed = true;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = false;
    flashStep = FlashStep::RecoveryReboot;
    setOperationLabel(QStringLiteral("USB 通道异常，正在重新进入 Fastboot…"));
    const quint64 generation = operationGeneration;
    DeviceManager::instance()->quiesceDeviceChannels(this,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Critical, "USB 通道仍被占用",
                QStringLiteral("旧的 fastboot 进程尚未退出，无法自动重新进入 Fastboot。\n\n"
                               "请重新插拔数据线，或长按电源键约 10 秒后重新进入 Fastboot，再试一次。"),
                this);
            return;
        }
        // 失败进程刚被回收，给 USB 端点一个短暂稳定时间再发恢复命令。
        const int settle = flashTimeoutMs("ORANGE_FASTBOOT_RECOVERY_SETTLE_MS", 1000);
        QTimer::singleShot(settle, this, [this, generation, partition, imagePath]() {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::RecoveryReboot) return;
            const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", 8000);
            runFastbootCommand({"reboot-bootloader"}, timeout, timeout,
                QStringLiteral("正在重新进入 Fastboot…"),
                [this, generation, partition, imagePath](const FastbootCommandResult &result) {
                    if (!operationInProgress || generation != operationGeneration) return;
                    if (result.startFailed) {
                        finishOperation();
                        UIHelper::showCenteredMessageBox(QMessageBox::Critical, "无法启动 Fastboot",
                            result.output.isEmpty() ? QStringLiteral("fastboot 无法启动。") : result.output,
                            this);
                        return;
                    }
                    // 121/超时不代表命令未送达；统一等待设备重新枚举。
                    const bool confirmed = result.normalExit && !result.timedOut
                        && result.exitCode == 0;
                    waitForFastbootReappear(partition, imagePath, confirmed);
                });
        });
    });
}

void DeviceCheckWindow::waitForFastbootReappear(const QString &partition,
                                                 const QString &imagePath,
                                                 bool rebootConfirmed)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::WaitReappear;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = rebootConfirmed;
    recoveryClock.start();
    setOperationLabel(QStringLiteral("等待设备重新进入 Fastboot…"));
    const quint64 generation = operationGeneration;
    QTimer::singleShot(1500, this, [this, generation, partition, imagePath]() {
        if (!operationInProgress || generation != operationGeneration) return;
        pollFastbootReappearance(partition, imagePath, generation);
    });
}

void DeviceCheckWindow::pollFastbootReappearance(const QString &partition,
                                                  const QString &imagePath,
                                                  quint64 generation)
{
    if (!operationInProgress || generation != operationGeneration
        || flashStep != FlashStep::WaitReappear) return;
    const int window = flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_TIMEOUT_MS", 30000);
    if (recoveryClock.elapsed() >= window) {
        escalateFlashRecovery(partition, imagePath, QString());
        return;
    }
    DeviceManager::instance()->probeTargetPresence(
        DeviceManager::Fastboot, operationSerial, this,
        [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                 const QString &) {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::WaitReappear) return;
            if (presence == DeviceManager::TargetPresence::Present) {
                if (!recoverySawAbsent) {
                    const int grace = recoveryRebootConfirmed
                        ? flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_CONFIRMED_GRACE_MS", 2500)
                        : flashTimeoutMs("ORANGE_FASTBOOT_REAPPEAR_GRACE_MS", 8000);
                    if (recoveryClock.elapsed() < grace) {
                        QTimer::singleShot(700, this,
                            [this, generation, partition, imagePath]() {
                                pollFastbootReappearance(partition, imagePath, generation);
                            });
                        return;
                    }
                    if (!recoveryRebootConfirmed) {
                        escalateFlashRecovery(partition, imagePath, QString());
                        return;
                    }
                }
                // 设备已重新出现（或 reboot-bootloader 明确成功且已过稳定期）。
                const int stable = flashTimeoutMs("ORANGE_FASTBOOT_RECOVERY_STABLE_MS", 1500);
                QTimer::singleShot(stable, this, [this, generation, partition, imagePath]() {
                    if (!operationInProgress || generation != operationGeneration
                        || flashStep != FlashStep::WaitReappear) return;
                    runFlashProductProbe(partition, imagePath, true);
                });
                return;
            }
            if (presence == DeviceManager::TargetPresence::Absent) recoverySawAbsent = true;
            QTimer::singleShot(700, this, [this, generation, partition, imagePath]() {
                pollFastbootReappearance(partition, imagePath, generation);
            });
        });
}

void DeviceCheckWindow::escalateFlashRecovery(const QString &partition,
                                               const QString &imagePath,
                                               const QString &output)
{
    if (!operationInProgress) return;
    if (!systemRecoveryUsed) {
        startSystemRecovery(partition, imagePath);
        return;
    }
    promptManualRecovery(partition, imagePath, output, true);
}

void DeviceCheckWindow::startSystemRecovery(const QString &partition,
                                            const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    systemRecoveryUsed = true;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    recoveryRebootConfirmed = false;
    flashStep = FlashStep::SystemReboot;
    setOperationLabel(QStringLiteral("USB 通道卡住，正在重启手机到系统…"));
    const quint64 generation = operationGeneration;
    DeviceManager::instance()->quiesceDeviceChannels(this,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            promptManualRecovery(partition, imagePath, QString(), true);
            return;
        }
        const int settle = flashTimeoutMs("ORANGE_FASTBOOT_RECOVERY_SETTLE_MS", 1000);
        QTimer::singleShot(settle, this, [this, generation, partition, imagePath]() {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::SystemReboot) return;
            const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", 8000);
            runFastbootCommand({"reboot"}, timeout, timeout,
                QStringLiteral("正在重启手机到系统…"),
                [this, generation, partition, imagePath](const FastbootCommandResult &result) {
                    if (!operationInProgress || generation != operationGeneration) return;
                    if (result.startFailed || !result.released) {
                        promptManualRecovery(partition, imagePath, result.output, true);
                        return;
                    }
                    // 121/超时可能已经送达；继续等待系统启动，不重复发送重启命令。
                    waitForAdb(partition, imagePath);
                });
        });
    });
}

void DeviceCheckWindow::waitForAdb(const QString &partition, const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::WaitSystem;
    systemRecoveryClock.start();
    setOperationLabel(QStringLiteral("等待手机进入系统并连接 ADB…"));
    const quint64 generation = operationGeneration;
    QTimer::singleShot(1000, this, [this, generation, partition, imagePath]() {
        if (!operationInProgress || generation != operationGeneration) return;
        pollAdbReappearance(partition, imagePath, generation);
    });
}

void DeviceCheckWindow::pollAdbReappearance(const QString &partition,
                                            const QString &imagePath,
                                            quint64 generation)
{
    if (!operationInProgress || generation != operationGeneration
        || flashStep != FlashStep::WaitSystem) return;
    const int window = flashTimeoutMs("ORANGE_SYSTEM_RECOVERY_ADB_TIMEOUT_MS", 90000);
    if (systemRecoveryClock.elapsed() >= window) {
        promptManualRecovery(partition, imagePath, QString(), true);
        return;
    }
    DeviceManager::instance()->probeTargetPresence(
        DeviceManager::ADB, operationSerial, this,
        [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                 const QString &) {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::WaitSystem) return;
            if (presence == DeviceManager::TargetPresence::Present) {
                startAdbRebootBootloader(partition, imagePath);
                return;
            }
            QTimer::singleShot(1000, this, [this, generation, partition, imagePath]() {
                if (!operationInProgress || generation != operationGeneration) return;
                pollAdbReappearance(partition, imagePath, generation);
            });
        });
}

void DeviceCheckWindow::startAdbRebootBootloader(const QString &partition,
                                                  const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::AdbReboot;
    setOperationLabel(QStringLiteral("正在重新进入 Fastboot…"));
    const quint64 generation = operationGeneration;
    const int timeout = flashTimeoutMs("ORANGE_ADB_REBOOT_TIMEOUT_MS", 8000);
    runFastbootCommand({"reboot", "bootloader"}, timeout, timeout,
        QStringLiteral("正在重新进入 Fastboot…"),
        [this, generation, partition, imagePath](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (result.startFailed || !result.released) {
                promptManualRecovery(partition, imagePath, result.output, true);
                return;
            }
            // adb reboot 报错也常常已经送达；以 Fastboot 是否重新出现为准。
            waitForSystemFastboot(partition, imagePath);
        }, true);
}

void DeviceCheckWindow::waitForSystemFastboot(const QString &partition,
                                               const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::WaitSystemFastboot;
    systemRecoveryClock.start();
    recoverySawAbsent = false;
    setOperationLabel(QStringLiteral("等待手机重新进入 Fastboot…"));
    const quint64 generation = operationGeneration;
    QTimer::singleShot(1500, this, [this, generation, partition, imagePath]() {
        if (!operationInProgress || generation != operationGeneration) return;
        pollSystemFastbootReappearance(partition, imagePath, generation);
    });
}

void DeviceCheckWindow::pollSystemFastbootReappearance(const QString &partition,
                                                        const QString &imagePath,
                                                        quint64 generation)
{
    if (!operationInProgress || generation != operationGeneration
        || flashStep != FlashStep::WaitSystemFastboot) return;
    const int window = flashTimeoutMs("ORANGE_SYSTEM_RECOVERY_FASTBOOT_TIMEOUT_MS", 60000);
    if (systemRecoveryClock.elapsed() >= window) {
        promptManualRecovery(partition, imagePath, QString(), true);
        return;
    }
    DeviceManager::instance()->probeTargetPresence(
        DeviceManager::Fastboot, operationSerial, this,
        [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                 const QString &) {
            if (!operationInProgress || generation != operationGeneration
                || flashStep != FlashStep::WaitSystemFastboot) return;
            if (presence == DeviceManager::TargetPresence::Present) {
                setOperationLabel(QStringLiteral("正在确认 Fastboot 稳定…"));
                const int stable = flashTimeoutMs("ORANGE_SYSTEM_RECOVERY_STABLE_MS", 4000);
                QTimer::singleShot(stable, this, [this, generation, partition, imagePath]() {
                    if (!operationInProgress || generation != operationGeneration
                        || flashStep != FlashStep::WaitSystemFastboot) return;
                    recoveryProbeFailures = 0;
                    runFlashProductProbe(partition, imagePath, true);
                });
                return;
            }
            QTimer::singleShot(700, this, [this, generation, partition, imagePath]() {
                if (!operationInProgress || generation != operationGeneration) return;
                pollSystemFastbootReappearance(partition, imagePath, generation);
            });
        });
}

void DeviceCheckWindow::promptManualRecovery(const QString &partition,
                                              const QString &imagePath,
                                              const QString &output, bool finalFailure)
{
    QString text = QStringLiteral(
        "%1 分区刷写未确认成功。\n\n"
        "自动恢复没有成功，请按以下步骤操作：\n"
        "1. 长按电源键约 10 秒，让手机强制关机；\n"
        "2. 先正常开机进入系统，确认 USB 调试已开启并允许本机授权；\n"
        "3. 再按住音量减键和电源键，直到屏幕出现 Fastboot；\n"
        "4. 保持数据线直插主机后置 USB 口。\n\n"
        "完成后点击“已进入 Fastboot，重试”。").arg(partitionDisplayName(pendingFlashPartition));
    if (finalFailure) {
        text += QStringLiteral("\n\n自动恢复已结束，请先手动恢复设备。");
    }
    if (lastCommandReport.isEmpty() && !output.isEmpty()) {
        text += QStringLiteral("\n\n最近一次输出：\n") + outputTail(output);
    }
    text += flashDiagnosticText();
    if (promptFlashRetry(QStringLiteral("需要手动恢复 Fastboot"), text,
                         QStringLiteral("已进入 Fastboot，重试"),
                         QStringLiteral("取消"))) {
        retryFlashAfterManualRecovery(partition, imagePath);
    } else {
        finishOperation();
    }
}

void DeviceCheckWindow::retryFlashAfterManualRecovery(const QString &partition,
                                                       const QString &imagePath)
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::RetryProbe;
    autoRecoveryUsed = false;
    recoveryProbeFailures = 0;
    recoverySawAbsent = false;
    setOperationLabel(QStringLiteral("正在确认设备是否进入 Fastboot…"));
    const quint64 generation = operationGeneration;
    DeviceManager::instance()->quiesceDeviceChannels(this,
        [this, generation, partition, imagePath](bool ready) {
        if (!operationInProgress || generation != operationGeneration) return;
        if (!ready) {
            finishOperation();
            UIHelper::showCenteredMessageBox(QMessageBox::Critical, "USB 通道仍被占用",
                QStringLiteral("旧的 fastboot 进程尚未退出，无法继续刷写。\n\n"
                               "请重新插拔数据线，或长按电源键约 10 秒后重新进入 Fastboot，再试一次。"),
                this);
            return;
        }
        DeviceManager::instance()->probeTargetPresence(
            DeviceManager::Fastboot, operationSerial, this,
            [this, generation, partition, imagePath](DeviceManager::TargetPresence presence,
                                                     const QString &reason) {
                if (!operationInProgress || generation != operationGeneration) return;
                if (presence != DeviceManager::TargetPresence::Present) {
                    finishOperation();
                    UIHelper::showCenteredMessageBox(QMessageBox::Warning, "未检测到 Fastboot 设备",
                        reason.isEmpty() ? QStringLiteral("请确认手机已进入 Fastboot 模式并保持连接。")
                                         : reason,
                        this);
                    return;
                }
                runFlashProductProbe(partition, imagePath, false);
            });
    });
}

void DeviceCheckWindow::rebootAfterFlash()
{
    if (!operationInProgress || currentProcess) return;
    flashStep = FlashStep::PostReboot;
    const quint64 generation = operationGeneration;
    setOperationLabel(QStringLiteral("正在重启设备…"));
    const int timeout = flashTimeoutMs("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", 8000);
    runFastbootCommand({"reboot"}, timeout, timeout, QStringLiteral("正在重启设备…"),
        [this, generation](const FastbootCommandResult &result) {
            if (!operationInProgress || generation != operationGeneration) return;
            if (!result.startFailed && result.released && result.normalExit
                && result.exitCode == 0 && !result.timedOut) {
                finishOperation();
                return;
            }
            // 刷写已完成，但重启命令可能只是传输报错：复核后再决定是否提示。
            setOperationLabel(QStringLiteral("正在确认设备状态…"));
            const QString serial = operationSerial;
            const QString error = result.output;
            confirmReboot(DeviceManager::Fastboot, serial, [this, error](RebootOutcome outcome) {
                finishOperation();
                if (outcome == RebootOutcome::LeftMode) return;
                showRebootFailureDialog(QStringLiteral("刷写后重启失败"),
                                        QStringLiteral("镜像已写入，但"),
                                        DeviceManager::Fastboot, error,
                                        outcome == RebootOutcome::Unknown);
            });
        });
}

bool DeviceCheckWindow::promptFlashRetry(const QString &title, const QString &text,
                                         const QString &acceptText,
                                         const QString &rejectText)
{
#ifdef ORANGE_DEVICE_OPERATION_TEST_HOOKS
    lastFlashPromptTextForTest = text;
    if (flashRetryPromptForTest) return flashRetryPromptForTest();
#endif
    return UIHelper::showCenteredChoice(title, text, acceptText, rejectText, this);
}

void DeviceCheckWindow::mousePressEvent(QMouseEvent *event)
{
    if (!isWindow()) {
        // 面板内嵌页不支持拖动窗口。
        event->ignore();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        // 拖动时设置不透明，提高流畅度
        setWindowOpacity(1.0);
        isDragging = true;

        // 使用系统原生拖动
        if (windowHandle()) {
            windowHandle()->startSystemMove();
        }
        event->accept();
    }
}

void DeviceCheckWindow::mouseMoveEvent(QMouseEvent *event)
{
    Q_UNUSED(event);
}

void DeviceCheckWindow::mouseReleaseEvent(QMouseEvent *event)
{
    Q_UNUSED(event);
}

void DeviceCheckWindow::moveEvent(QMoveEvent *event)
{
    QWidget::moveEvent(event);

    // 窗口移动时重置定时器，移动停止200ms后恢复透明度
    if (isDragging) {
        opacityTimer->start(200);
    }
}

void DeviceCheckWindow::restoreOpacity()
{
    isDragging = false;
    setWindowOpacity(0.95);  // 恢复到轻微透明
}
