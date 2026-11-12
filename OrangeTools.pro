QT += core gui widgets network

CONFIG += c++17
QT += concurrent
include($$PWD/src/app/screen-scaling.pri)
HEADERS += $$PWD/src/app/startuppreparation.h $$PWD/src/services/asyncprocess.h
HEADERS += $$PWD/src/services/fastbootdiagnostics.h

# 应用名称与输出文件名统一；引号保留名称中的空格。
TARGET = "Orange Tools"

# 源码按职责分层；旧的本地头文件名保持不变。
INCLUDEPATH += $$PWD/src/app $$PWD/src/ui $$PWD/src/services

# 投屏导航条用 DWM 可见边框跟随窗口，避免 GetWindowRect 的不可见缩放边框。
# shell32/ole32 用于通过系统 Shell 打开下载工具（UAC、控制台窗口、文件关联）。
win32: LIBS += -ldwmapi -lshell32 -lole32

# 设置程序图标和资源
win32 {
    RC_FILE = app.rc
}

# 嵌入qiubai文件夹资源
include(resources.pri)

SOURCES += \
    src/app/main.cpp \
    src/app/apptheme.cpp \
    src/ui/passworddialog.cpp \
    src/ui/menuwidget.cpp \
    src/ui/devicepicker.cpp \
    src/services/screencastcontroller.cpp \
    src/services/wirelessdiscovery.cpp \
    src/ui/wirelesscastwindow.cpp \
    src/ui/screencastnavbar.cpp \
    src/ui/repairwindow.cpp \
    src/ui/tool-workspace-window.cpp \
    src/ui/payloadwindow.cpp \
    src/ui/payload-zip-model.cpp \
    src/ui/devicecheckwindow.cpp \
    src/ui/configwindow.cpp \
    src/services/processmanager.cpp \
    src/services/resourceextractor.cpp \
    src/ui/uihelper.cpp \
    src/services/devicemanager.cpp \
    src/services/integritychecker.cpp \
    src/services/externallauncher.cpp

HEADERS += \
    src/app/apptheme.h \
    src/ui/menuwidget.h \
    src/ui/devicepicker.h \
    src/ui/elidedlabel.h \
    src/services/screencastcontroller.h \
    src/services/wirelessdiscovery.h \
    src/ui/wirelesscastwindow.h \
    src/ui/screencastnavbar.h \
    src/ui/passworddialog.h \
    src/ui/repairwindow.h \
    src/ui/tool-workspace-window.h \
    src/ui/payloadwindow.h \
    src/ui/payload-zip-model.h \
    src/ui/devicecheckwindow.h \
    src/ui/deviceinfoformat.h \
    src/ui/configwindow.h \
    src/services/downloadfilewriter.h \
    src/services/processmanager.h \
    src/services/shellcommand.h \
    src/services/resourceextractor.h \
    src/app/version.h \
    src/app/app-logging.h \
    src/ui/uihelper.h \
    src/services/devicemanager.h \
    src/services/integritychecker.h \
    src/services/externallauncher.h

include($$PWD/ouga.pri)
SOURCES += $$PWD/src/services/deviceoperationlease.cpp
HEADERS += $$PWD/src/services/deviceoperationlease.h
include($$PWD/xiaomi.pri)

include($$PWD/protected-release.pri)
HEADERS += $$PWD/src/app/encodedstring.h $$PWD/src/app/sensitivestrings.h

include($$PWD/openlist.pri)

include($$PWD/src/ui/floatingmenu.pri)

include($$PWD/src/ui/visualflash.pri)

include($$PWD/src/ui/mirrorcompare.pri)

# Device-check flash pipeline, independent of widget presentation.
SOURCES += $$PWD/src/services/device-flash-controller.cpp
HEADERS += $$PWD/src/services/device-flash-controller.h $$PWD/src/services/device-reboot-support.h

SOURCES += $$PWD/src/services/config-io-service.cpp
HEADERS += $$PWD/src/services/config-io-service.h
SOURCES += $$PWD/src/services/application-shutdown.cpp
HEADERS += $$PWD/src/services/application-shutdown.h

# Typed process records and independent fastboot trace observers.
SOURCES += $$PWD/src/services/fastboot-process-trace.cpp
HEADERS *= $$PWD/src/services/fastboot-process-trace.h $$PWD/src/services/processmanager.h

# Window construction and self-painted widget extraction.
SOURCES += $$PWD/src/ui/device-check-window-ui.cpp
HEADERS *= $$PWD/src/ui/widgets/device-check-widgets.h
SOURCES += $$PWD/src/ui/menu-widget-ui.cpp $$PWD/src/ui/wireless-cast-window-ui.cpp $$PWD/src/services/img-extraction-service.cpp
HEADERS *= $$PWD/src/ui/widgets/menu-widgets.h $$PWD/src/ui/widgets/wireless-cast-widgets.h $$PWD/src/ui/widgets/status-pill.h $$PWD/src/services/img-extraction-service.h
