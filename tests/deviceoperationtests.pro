QT += core gui widgets network testlib
CONFIG += testcase console
CONFIG -= app_bundle
TARGET = DeviceOperationTests
include($$PWD/../src/app/build-options.pri)
include($$PWD/../src/app/screen-scaling.pri)
include($$PWD/../src/app/application-modules.pri)
SOURCES += \
    $$PWD/deviceoperationtests.cpp \
    $$PWD/fixtures/device-operation-test-support.cpp \
    $$PWD/device-operation-target-tests.cpp \
    $$PWD/device-operation-config-tests.cpp \
    $$PWD/device-operation-payload-tests.cpp \
    $$PWD/device-operation-workspace-tests.cpp \
    $$PWD/device-operation-visual-flash-tests.cpp \
    $$PWD/device-operation-img-tests.cpp \
    $$PWD/device-operation-lifecycle-tests.cpp \
    $$PWD/device-operation-transfer-tests.cpp \
    $$PWD/device-operation-console-tests.cpp \
    $$PWD/device-operation-flash-tests.cpp \
    $$PWD/fixtures/fake-wireless-discovery.cpp
HEADERS += \
    $$PWD/device-operation-tests.h \
    $$PWD/fixtures/device-operation-test-support.h \
    $$PWD/fixtures/process-test-support.h
include($$PWD/../protected-release.pri)
