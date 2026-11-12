QT += core gui widgets network concurrent testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = OugaTests
HEADERS += $$PWD/ouga-tests.h $$PWD/fixtures/ouga-test-support.h
SOURCES += $$PWD/fixtures/ouga-test-support.cpp \
    $$PWD/ouga-support-tests.cpp \
    $$PWD/ouga-reference-tests.cpp \
    $$PWD/ouga-gates-tests.cpp \
    $$PWD/ouga-package-tests.cpp \
    $$PWD/ouga-planning-tests.cpp \
    $$PWD/ouga-execution-tests.cpp \
    $$PWD/ouga-repair-tests.cpp \
    $$PWD/ouga-payload-tests.cpp \
    $$PWD/ouga-runner-tests.cpp \
    $$PWD/ouga-widget-package-tests.cpp \
    $$PWD/ouga-widget-workflow-tests.cpp \
    $$PWD/ouga-preparation-tests.cpp
INCLUDEPATH += $$PWD/../src/app $$PWD/../src/ui $$PWD/../src/services
include($$PWD/../ouga.pri)
SOURCES += $$PWD/ougatests.cpp $$PWD/ougapayloadfixtures.cpp $$PWD/../src/services/deviceoperationlease.cpp $$PWD/../src/ui/uihelper.cpp
HEADERS += $$PWD/../src/services/deviceoperationlease.h
# No embedded platform-tools, no production ResourceExtractor. The tests supply isolated paths.

include($$PWD/../protected-release.pri)

include($$PWD/../src/ui/floatingmenu.pri)

include($$PWD/../src/app/build-options.pri)
