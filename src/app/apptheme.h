#ifndef APPTHEME_H
#define APPTHEME_H

class QApplication;

// 全应用统一浅色外观。
// Windows 11 深色主题下 Qt 会下发深色调色板，而本项目所有窗口都按浅色绘制，
// 未显式设色的控件（表格、日志、输入框、消息框）会出现白底白字。
void applyLightAppearance(QApplication &application);

#endif  // APPTHEME_H
