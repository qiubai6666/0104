QT += core testlib
QT -= gui
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = ProcessManagerTests

INCLUDEPATH += $$PWD/../src/services
SOURCES += \
    $$PWD/processmanagertests.cpp \
    $$PWD/../src/services/processmanager.cpp
HEADERS += $$PWD/../src/services/processmanager.h
SOURCES += $$PWD/../src/services/deviceoperationlease.cpp
HEADERS += $$PWD/../src/services/deviceoperationlease.h

include($$PWD/../protected-release.pri)

# Typed process records and independent fastboot trace observers.
SOURCES += $$PWD/../src/services/fastboot-process-trace.cpp
HEADERS *= $$PWD/../src/services/fastboot-process-trace.h $$PWD/../src/services/processmanager.h
HEADERS *= $$PWD/../src/services/fastbootdiagnostics.h
