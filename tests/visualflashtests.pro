QT += core gui widgets testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = VisualFlashTests
INCLUDEPATH += $$PWD/../src/app $$PWD/../src/ui $$PWD/../src/services
# 只测纯解析、保护判定与模型；不启动真实 adb/fastboot。
SOURCES += $$PWD/visualflashtests.cpp \
    $$PWD/../src/app/apptheme.cpp \
    $$PWD/../src/services/visualflashtypes.cpp \
    $$PWD/../src/services/visualflashtable.cpp \
    $$PWD/../src/services/ougaflashtypes.cpp \
    $$PWD/../src/ui/partitiontablemodel.cpp
HEADERS += $$PWD/../src/app/apptheme.h \
    $$PWD/../src/services/visualflashtypes.h \
    $$PWD/../src/services/visualflashtable.h \
    $$PWD/../src/services/ougaflashtypes.h \
    $$PWD/../src/ui/partitiontablemodel.h

include($$PWD/../src/app/build-options.pri)
