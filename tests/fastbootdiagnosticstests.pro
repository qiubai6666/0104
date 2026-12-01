QT += core testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = FastbootDiagnosticsTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/fastbootdiagnosticstests.cpp $$PWD/../src/services/deviceoperationlease.cpp
HEADERS += $$PWD/../src/services/deviceoperationlease.h

include($$PWD/../src/services/fastbootdiagnostics.pri)
include($$PWD/../src/app/build-options.pri)
