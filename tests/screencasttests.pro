QT += core gui widgets network testlib
CONFIG += testcase console
CONFIG -= app_bundle
TARGET = ScreenCastTests
include($$PWD/../src/app/build-options.pri)
include($$PWD/../src/app/application-modules.pri)
SOURCES += $$PWD/screencasttests.cpp $$PWD/fixtures/fake-wireless-discovery.cpp
HEADERS += $$PWD/fixtures/process-test-support.h
include($$PWD/../protected-release.pri)
