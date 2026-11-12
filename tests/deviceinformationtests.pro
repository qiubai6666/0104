QT += core gui widgets testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = DeviceInformationTests
INCLUDEPATH += $$PWD/../src/app $$PWD/../src/ui $$PWD/../src/services
# Only task-private fake tools are linked; never extract or execute real device tools.
SOURCES += $$PWD/deviceinformationtests.cpp \
    $$PWD/../src/services/devicemanager.cpp \
    $$PWD/../src/services/processmanager.cpp \
    $$PWD/../src/services/deviceoperationlease.cpp \
    $$PWD/../src/ui/deviceinfowindow.cpp \
    $$PWD/../src/ui/devicecheckwindow.cpp \
    $$PWD/../src/ui/uihelper.cpp
HEADERS += $$PWD/../src/services/devicemanager.h \
    $$PWD/../src/services/processmanager.h \
    $$PWD/../src/services/deviceoperationlease.h \
    $$PWD/../src/ui/deviceinfowindow.h \
    $$PWD/../src/ui/devicecheckwindow.h \
    $$PWD/../src/ui/uihelper.h

include($$PWD/../protected-release.pri)

include($$PWD/../src/ui/floatingmenu.pri)

# Device-check flash pipeline, independent of widget presentation.
SOURCES += $$PWD/../src/services/device-flash-controller.cpp
HEADERS += $$PWD/../src/services/device-flash-controller.h $$PWD/../src/services/device-reboot-support.h

# Typed process records and independent fastboot trace observers.
SOURCES += $$PWD/../src/services/fastboot-process-trace.cpp
HEADERS *= $$PWD/../src/services/fastboot-process-trace.h $$PWD/../src/services/processmanager.h
HEADERS *= $$PWD/../src/services/fastbootdiagnostics.h

# Window construction and self-painted widget extraction.
SOURCES += $$PWD/../src/ui/device-check-window-ui.cpp
HEADERS *= $$PWD/../src/ui/widgets/device-check-widgets.h
