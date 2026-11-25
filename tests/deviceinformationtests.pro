QT += core gui widgets testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = DeviceInformationTests
DEFINES += ORANGE_DEVICE_POLL_MEASUREMENT
SOURCES += $$PWD/../src/ui/device-check-window-ui.cpp
HEADERS += $$PWD/../src/ui/widgets/device-check-widgets.h
INCLUDEPATH += $$PWD/../src/app $$PWD/../src/ui $$PWD/../src/services
# Only task-private fake tools are linked; never extract or execute real device tools.
SOURCES += $$PWD/deviceinformationtests.cpp \
    $$PWD/../src/services/processmanager.cpp \
    $$PWD/../src/services/deviceoperationlease.cpp \
    $$PWD/../src/ui/deviceinfowindow.cpp \
    $$PWD/../src/ui/devicecheckwindow.cpp \
    $$PWD/../src/ui/uihelper.cpp
HEADERS += $$PWD/../src/services/processmanager.h \
    $$PWD/../src/services/deviceoperationlease.h \
    $$PWD/../src/ui/deviceinfowindow.h \
    $$PWD/../src/ui/devicecheckwindow.h \
    $$PWD/../src/ui/uihelper.h

include($$PWD/../src/services/devicemanager.pri)

include($$PWD/../protected-release.pri)

include($$PWD/../src/ui/floatingmenu.pri)

# Device-check flash pipeline, independent of widget presentation.
SOURCES += $$PWD/../src/services/device-flash-controller.cpp
HEADERS += $$PWD/../src/services/device-flash-controller.h $$PWD/../src/services/device-reboot-support.h

SOURCES += $$PWD/../src/services/fastboot-process-trace.cpp
HEADERS *= $$PWD/../src/services/fastboot-process-trace.h $$PWD/../src/services/processmanager.h
INCLUDEPATH += $$PWD/../src/app

include($$PWD/../src/app/build-options.pri)
