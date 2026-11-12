QT += core gui widgets testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = ScreenScalingTests
INCLUDEPATH += $$PWD/../src/app $$PWD/../src/ui
include($$PWD/../src/app/screen-scaling.pri)
SOURCES += $$PWD/screen-scaling-tests.cpp \
    $$PWD/../src/ui/passworddialog.cpp \
    $$PWD/../src/app/apptheme.cpp
HEADERS += $$PWD/../src/ui/passworddialog.h $$PWD/../src/app/apptheme.h

include($$PWD/../src/app/build-options.pri)
