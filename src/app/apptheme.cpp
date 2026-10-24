#include "apptheme.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyleHints>

void applyLightAppearance(QApplication &application)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // 先让 Qt 自己切到浅色配色，避免样式引擎继续按深色派生图标/调色板。
    if (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light)
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
#endif

    // 再显式固定调色板：样式表只覆盖了部分控件，表格/日志/输入框等仍取调色板颜色。
    QPalette palette = QApplication::palette();
    const QColor ink(QStringLiteral("#1F2937"));
    const QColor surface(QStringLiteral("#FFFFFF"));
    const QColor canvas(QStringLiteral("#F7F8FC"));
    const QColor muted(QStringLiteral("#9AA5B1"));

    palette.setColor(QPalette::Window, canvas);
    palette.setColor(QPalette::WindowText, ink);
    palette.setColor(QPalette::Base, surface);
    palette.setColor(QPalette::AlternateBase, QColor(QStringLiteral("#FAFBFD")));
    palette.setColor(QPalette::Text, ink);
    palette.setColor(QPalette::Button, surface);
    palette.setColor(QPalette::ButtonText, ink);
    palette.setColor(QPalette::BrightText, QColor(QStringLiteral("#D92D20")));
    palette.setColor(QPalette::ToolTipBase, surface);
    palette.setColor(QPalette::ToolTipText, ink);
    palette.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#94A3B8")));
    palette.setColor(QPalette::Highlight, QColor(QStringLiteral("#2F80ED")));
    palette.setColor(QPalette::HighlightedText, surface);
    palette.setColor(QPalette::Link, QColor(QStringLiteral("#2F80ED")));

    palette.setColor(QPalette::Disabled, QPalette::WindowText, muted);
    palette.setColor(QPalette::Disabled, QPalette::Text, muted);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, muted);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(QStringLiteral("#D7DEE8")));
    palette.setColor(QPalette::Disabled, QPalette::HighlightedText, muted);

    application.setPalette(palette);
}
