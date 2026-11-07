QT += core gui widgets network concurrent svg testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = RootTests
INCLUDEPATH += $$PWD/../src/services $$PWD/../src/ui $$PWD/../src/app
SOURCES += $$PWD/roottests.cpp \
    $$PWD/../src/services/devicemanager.cpp \
    $$PWD/../src/services/deviceoperationlease.cpp \
    $$PWD/../src/services/processmanager.cpp \
    $$PWD/../src/services/openlistservice.cpp \
    $$PWD/../src/services/ougapackage.cpp \
    $$PWD/../src/services/ougaflashtypes.cpp \
    $$PWD/../src/ui/uihelper.cpp
HEADERS += $$PWD/../src/services/devicemanager.h \
    $$PWD/../src/services/deviceoperationlease.h \
    $$PWD/../src/services/openlistservice.h
RESOURCES += $$PWD/../src/ui/ouga.qrc
include($$PWD/../ougacodecs.pri)
include($$PWD/../src/ui/root.pri)
