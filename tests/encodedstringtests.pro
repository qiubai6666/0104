QT += core testlib
QT -= gui
CONFIG += c++17 testcase console
TARGET = EncodedStringTests
INCLUDEPATH += $$PWD/../src/app
SOURCES += $$PWD/encodedstringtests.cpp
include($$PWD/../protected-release.pri)

include($$PWD/../src/app/build-options.pri)
