QT += core gui widgets network testlib svg
CONFIG += c++17 testcase console
TARGET = OpenListTests
win32:LIBS += -lpsapi
DEFINES += ORANGE_OPENLIST_TESTS
INCLUDEPATH += $$PWD/../src/ui $$PWD/../src/services $$PWD/../src/app
include($$PWD/../openlist.pri)
SOURCES += $$PWD/openlisttests.cpp $$PWD/../src/services/processmanager.cpp \
           $$PWD/../src/services/deviceoperationlease.cpp \
           $$PWD/../src/ui/uihelper.cpp
HEADERS += $$PWD/../src/services/deviceoperationlease.h
include($$PWD/../src/services/devicemanager.pri)
# Command runner base and existing adapter provide their MOC definitions; no flash service is used.
HEADERS += $$PWD/../src/services/ougacommandrunner.h

SOURCES += $$PWD/../src/services/ougacommandrunner.cpp

SOURCES += $$PWD/../src/services/fastboot-process-trace.cpp
HEADERS *= $$PWD/../src/services/fastboot-process-trace.h $$PWD/../src/services/processmanager.h
INCLUDEPATH += $$PWD/../src/app

include($$PWD/../src/app/build-options.pri)
