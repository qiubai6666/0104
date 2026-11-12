QT += core gui widgets network testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = DeviceOperationTests
DEFINES += ORANGE_PAYLOAD_TEST_HOOKS
DEFINES += ORANGE_DEVICE_OPERATION_TEST_HOOKS
INCLUDEPATH += $$PWD/../src/app $$PWD/../src/ui $$PWD/../src/services
include($$PWD/../src/app/screen-scaling.pri)
# 投屏导航条用 DWM 可见边框跟随窗口。
# shell32/ole32 用于 ConfigWindow 的 Shell 启动回退。
win32: LIBS += -ldwmapi -lshell32 -lole32
# 路径由测试替身提供；绝不链接资源提取器、访问真实 ADB 或下载网络配置。
SOURCES += $$PWD/deviceoperationtests.cpp \
    $$PWD/fixtures/fake-wireless-discovery.cpp \
    $$PWD/../src/services/processmanager.cpp \
    $$PWD/../src/services/devicemanager.cpp \
    $$PWD/../src/ui/devicecheckwindow.cpp \
    $$PWD/../src/ui/menuwidget.cpp \
    $$PWD/../src/ui/devicepicker.cpp \
    $$PWD/../src/ui/screencastnavbar.cpp \
    $$PWD/../src/ui/wirelesscastwindow.cpp \
    $$PWD/../src/ui/repairwindow.cpp \
    $$PWD/../src/ui/tool-workspace-window.cpp \
    $$PWD/../src/services/screencastcontroller.cpp \
    $$PWD/../src/ui/configwindow.cpp \
    $$PWD/../src/ui/payloadwindow.cpp \
    $$PWD/../src/ui/payload-zip-model.cpp \
    $$PWD/../src/ui/uihelper.cpp \
    $$PWD/../src/services/externallauncher.cpp
HEADERS += $$PWD/../src/services/devicemanager.h \
    $$PWD/../src/services/wirelessdiscovery.h \
    $$PWD/../src/services/processmanager.h \
    $$PWD/../src/services/shellcommand.h \
    $$PWD/../src/ui/devicecheckwindow.h \
    $$PWD/../src/ui/menuwidget.h \
    $$PWD/../src/ui/devicepicker.h \
    $$PWD/../src/ui/screencastnavbar.h \
    $$PWD/../src/ui/wirelesscastwindow.h \
    $$PWD/../src/ui/repairwindow.h \
    $$PWD/../src/ui/tool-workspace-window.h \
    $$PWD/../src/services/screencastcontroller.h \
    $$PWD/../src/ui/configwindow.h \
    $$PWD/../src/ui/payloadwindow.h \
    $$PWD/../src/ui/payload-zip-model.h \
    $$PWD/../src/services/externallauncher.h

include($$PWD/../ouga.pri)
SOURCES += $$PWD/../src/services/deviceoperationlease.cpp
HEADERS += $$PWD/../src/services/deviceoperationlease.h
include($$PWD/../xiaomi.pri)

include($$PWD/../protected-release.pri)

include($$PWD/../openlist.pri)

include($$PWD/../src/ui/floatingmenu.pri)

include($$PWD/../src/ui/visualflash.pri)

include($$PWD/../src/ui/mirrorcompare.pri)

# Device-check flash pipeline, independent of widget presentation.
SOURCES += $$PWD/../src/services/device-flash-controller.cpp
HEADERS += $$PWD/../src/services/device-flash-controller.h $$PWD/../src/services/device-reboot-support.h

SOURCES += $$PWD/../src/services/config-io-service.cpp
HEADERS += $$PWD/../src/services/config-io-service.h
SOURCES += $$PWD/../src/services/application-shutdown.cpp
HEADERS += $$PWD/../src/services/application-shutdown.h

# Typed process records and independent fastboot trace observers.
SOURCES += $$PWD/../src/services/fastboot-process-trace.cpp
HEADERS *= $$PWD/../src/services/fastboot-process-trace.h $$PWD/../src/services/processmanager.h
HEADERS *= $$PWD/../src/services/fastbootdiagnostics.h

# Window construction and self-painted widget extraction.
SOURCES += $$PWD/../src/ui/device-check-window-ui.cpp
HEADERS *= $$PWD/../src/ui/widgets/device-check-widgets.h
SOURCES += $$PWD/../src/ui/menu-widget-ui.cpp $$PWD/../src/ui/wireless-cast-window-ui.cpp $$PWD/../src/services/img-extraction-service.cpp
HEADERS *= $$PWD/../src/ui/widgets/menu-widgets.h $$PWD/../src/ui/widgets/wireless-cast-widgets.h $$PWD/../src/ui/widgets/status-pill.h $$PWD/../src/services/img-extraction-service.h
