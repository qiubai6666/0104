# The application and integration suites compile the same production modules.
# Main entry points, embedded device tools and test substitutes stay in callers.
isEmpty(ORANGE_APPLICATION_MODULES_INCLUDED) {
ORANGE_APPLICATION_MODULES_INCLUDED = 1
QT += core gui widgets network concurrent
INCLUDEPATH += $$PWD $$PWD/../ui $$PWD/../services
win32: LIBS += -ldwmapi -lshell32 -lole32 -lshcore

SOURCES += \
    $$PWD/../ui/menuwidget.cpp \
    $$PWD/../ui/menu-widget-ui.cpp \
    $$PWD/../ui/devicepicker.cpp \
    $$PWD/../services/screencastcontroller.cpp \
    $$PWD/../ui/wirelesscastwindow.cpp \
    $$PWD/../ui/wireless-cast-window-ui.cpp \
    $$PWD/../ui/screencastnavbar.cpp \
    $$PWD/../ui/screencast-window-state.cpp \
    $$PWD/../ui/repairwindow.cpp \
    $$PWD/../ui/tool-workspace-window.cpp \
    $$PWD/../ui/devicecheckwindow.cpp \
    $$PWD/../ui/device-check-window-ui.cpp \
    $$PWD/../ui/configwindow.cpp \
    $$PWD/../services/processmanager.cpp \
    $$PWD/../ui/uihelper.cpp \
    $$PWD/../services/externallauncher.cpp \
    $$PWD/../services/deviceoperationlease.cpp \
    $$PWD/../services/device-flash-controller.cpp \
    $$PWD/../services/config-io-service.cpp \
    $$PWD/../services/application-shutdown.cpp \
    $$PWD/../services/fastboot-process-trace.cpp \
    $$PWD/../services/img-extraction-service.cpp
HEADERS += \
    $$PWD/../ui/menuwidget.h \
    $$PWD/../ui/page-transition.h \
    $$PWD/../ui/devicepicker.h \
    $$PWD/../ui/elidedlabel.h \
    $$PWD/../services/screencastcontroller.h \
    $$PWD/../services/wirelessdiscovery.h \
    $$PWD/../ui/wirelesscastwindow.h \
    $$PWD/../ui/screencastnavbar.h \
    $$PWD/../ui/screencast-window-state.h \
    $$PWD/../ui/repairwindow.h \
    $$PWD/../ui/tool-workspace-window.h \
    $$PWD/../ui/devicecheckwindow.h \
    $$PWD/../ui/deviceinfoformat.h \
    $$PWD/../ui/widgets/device-check-widgets.h \
    $$PWD/../ui/widgets/menu-widgets.h \
    $$PWD/../ui/widgets/wireless-cast-widgets.h \
    $$PWD/../ui/widgets/status-pill.h \
    $$PWD/../ui/configwindow.h \
    $$PWD/../services/downloadfilewriter.h \
    $$PWD/../services/processmanager.h \
    $$PWD/../services/asyncprocess.h \
    $$PWD/../services/shellcommand.h \
    $$PWD/../ui/uihelper.h \
    $$PWD/../services/externallauncher.h \
    $$PWD/../services/deviceoperationlease.h \
    $$PWD/../services/device-flash-controller.h \
    $$PWD/../services/device-reboot-support.h \
    $$PWD/../services/config-io-service.h \
    $$PWD/../services/application-shutdown.h \
    $$PWD/../services/fastboot-process-trace.h \
    $$PWD/../services/img-extraction-service.h \
    $$PWD/../services/fastbootdiagnostics.h

include($$PWD/../services/devicemanager.pri)
include($$PWD/../../ouga.pri)
include($$PWD/../../xiaomi.pri)
include($$PWD/../../openlist.pri)
include($$PWD/../ui/payload.pri)
include($$PWD/../ui/floatingmenu.pri)
include($$PWD/../ui/visualflash.pri)
include($$PWD/../ui/mirrorcompare.pri)
}
