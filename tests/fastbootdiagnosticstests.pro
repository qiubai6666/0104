QT += core testlib
CONFIG += c++11 testcase console
CONFIG -= app_bundle
TARGET = FastbootDiagnosticsTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/fastbootdiagnosticstests.cpp $$PWD/../src/services/deviceoperationlease.cpp
HEADERS += $$PWD/../src/services/fastbootdiagnostics.h $$PWD/../src/services/deviceoperationlease.h
