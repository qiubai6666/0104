QT += core gui widgets testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = ScaledWindowDialogTests
INCLUDEPATH += $$PWD/../src/ui
SOURCES += $$PWD/scaled-window-dialog-tests.cpp \
    $$PWD/../src/ui/scaled-window-content.cpp
HEADERS += $$PWD/../src/ui/scaled-window-content.h

include($$PWD/../src/app/build-options.pri)
