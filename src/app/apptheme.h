#ifndef APPTHEME_H
#define APPTHEME_H

#include <QColor>
#include <QString>

class QApplication;

namespace AppTheme {
inline const QColor Ink(0x22, 0x36, 0x4a);
inline const QColor Subtle(0x64, 0x75, 0x85);
inline const QColor Faint(0x8b, 0x9b, 0xa8);
inline const QColor Accent(0x2f, 0x80, 0xed);
inline const QColor AccentStrong(0x1f, 0x63, 0xc7);
inline const QColor Text(0x2c, 0x3e, 0x50);
inline const QColor SecondaryText(0x5e, 0x72, 0x87);
inline const QColor Green(0x1c, 0x9d, 0x5b);
inline const QColor GreenInk(0x12, 0x76, 0x45);
inline const QColor GreenBackground(0xea, 0xf7, 0xf0);
inline const QColor Amber(0xd2, 0x8b, 0x22);
inline const QColor AmberInk(0x8b, 0x5a, 0x0b);
inline const QColor AmberBackground(0xfb, 0xf3, 0xe3);
inline const QColor BlueBackground(0xea, 0xf2, 0xfe);
inline const QColor Field(0xf7, 0xfa, 0xfd);
inline const QColor FieldBorder(0xd7, 0xe3, 0xec);
inline const QColor DisabledField(0xf3, 0xf6, 0xf9);
inline const QColor DisabledBorder(0xe4, 0xeb, 0xf1);
inline const QColor DisabledText(0x8f, 0xa0, 0xae);
inline const QColor OutlineInk(0x2c, 0x43, 0x56);

// Keep the caller's QSS alpha spelling: Qt accepts both integer and decimal forms.
inline QString qssRgba(const QColor &color, const QString &alpha)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red()).arg(color.green()).arg(color.blue()).arg(alpha);
}

inline QString qssRgba(const QColor &color, int alpha)
{
    return qssRgba(color, QString::number(alpha));
}

// Resolve shared colors after each caller has composed its local QSS. Geometry,
// selectors and window-specific states remain beside the corresponding UI.
inline QString style(QString sheet)
{
    sheet.replace(QStringLiteral("${accent}"), Accent.name());
    sheet.replace(QStringLiteral("${accentStrong}"), AccentStrong.name());
    const QString prefix = QStringLiteral("${accent:");
    qsizetype offset = 0;
    while ((offset = sheet.indexOf(prefix, offset)) >= 0) {
        const qsizetype end = sheet.indexOf(QLatin1Char('}'), offset + prefix.size());
        if (end < 0) break;
        const QString rgba = qssRgba(Accent, sheet.mid(offset + prefix.size(), end - offset - prefix.size()));
        sheet.replace(offset, end - offset + 1, rgba);
        offset += rgba.size();
    }
    sheet.replace(QStringLiteral("${text}"), Text.name());
    sheet.replace(QStringLiteral("${subtle}"), Subtle.name());
    sheet.replace(QStringLiteral("${secondaryText}"), SecondaryText.name());
    return sheet;
}

inline QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

inline QString primaryButtonStyle(bool includeFont = false)
{
    const QString font = includeFont ? QStringLiteral(
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px; font-weight:600;") : QString();
    return QStringLiteral(
        "QPushButton { border:2px solid transparent; border-radius:10px; outline:none; color:#ffffff;%1"
        " background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #2771ce,stop:1 %2); }"
        "QPushButton:hover:enabled { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 %2,stop:1 #1955ad); }"
        "QPushButton:pressed:enabled { background:#2465b8; }"
        "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:#b9d5fc; }"
        "QPushButton:disabled { background:#dde8f4; color:#7e93a6; }").arg(font, AccentStrong.name());
}

inline QString outlineButtonStyle(bool includeFont = false)
{
    const QString font = includeFont ? QStringLiteral(
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px; font-weight:600;") : QString();
    return style(QStringLiteral(
        "QPushButton { border:1px solid %1; border-radius:10px; outline:none;"
        " background:rgba(255,255,255,148); color:%2;%3 padding:0 6px; }"
        "QPushButton:hover:enabled { background:${accent:26}; border-color:${accent:97}; color:%4; }"
        "QPushButton:pressed:enabled { background:${accent:44}; }"
        "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:${accentStrong}; }"
        "QPushButton:disabled { background:%5; border-color:%6; color:%7; }")
        .arg(FieldBorder.name(), OutlineInk.name(), font, AccentStrong.name(),
             DisabledField.name(), DisabledBorder.name(), DisabledText.name()));
}

inline QString textButtonStyle()
{
    return style(QStringLiteral(
        "QPushButton { border:1px solid transparent; border-radius:7px; outline:none; background:transparent;"
        " color:${subtle}; padding:0 5px; font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI';"
        " font-size:11px; font-weight:600; }"
        "QPushButton:hover:enabled { background:${accent:20}; color:${accentStrong}; }"
        "QPushButton:pressed:enabled { background:${accent:36}; }"
        "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { border-color:${accentStrong}; color:${accentStrong}; }"
        "QPushButton:disabled { color:#8fa0ae; }"));
}

inline QString inputFieldStyle()
{
    return style(QStringLiteral(
        "QLineEdit { padding:6px 10px; border:1px solid %1; border-radius:10px;"
        " font-family:'Microsoft YaHei UI','Microsoft YaHei','Segoe UI'; font-size:12px;"
        " background:%2; color:${text}; selection-background-color:${accentStrong}; selection-color:#ffffff; }"
        "QLineEdit:focus { border-color:${accentStrong}; background:#ffffff; }"
        "QLineEdit:disabled { background:%3; border-color:%4; color:%5; }")
        .arg(FieldBorder.name(), Field.name(), DisabledField.name(), DisabledBorder.name(), DisabledText.name()));
}

inline QString sheetCloseStyle()
{
    return style(QStringLiteral(
        "QPushButton { border:0; border-radius:9px; outline:none; background:rgba(146,166,181,36); color:%1; padding:0; }"
        "QPushButton:hover { background:${accent:31}; color:%2; }"
        "QPushButton:pressed { background:${accent:51}; }"
        "QPushButton[keyboardFocusVisible=\"true\"]:focus:enabled { background:${accent:26}; color:%2; }").arg(Subtle.name(), AccentStrong.name()));
}
}

// 全应用统一浅色外观。
// Windows 11 深色主题下 Qt 会下发深色调色板，而本项目所有窗口都按浅色绘制，
// 未显式设色的控件（表格、日志、输入框、消息框）会出现白底白字。
void applyLightAppearance(QApplication &application);

#endif  // APPTHEME_H
