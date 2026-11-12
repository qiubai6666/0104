QT += core network testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = ConfigDownloadTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/configdownloadtests.cpp
HEADERS += $$PWD/../src/services/downloadfilewriter.h

SOURCES += $$PWD/../src/services/config-io-service.cpp
HEADERS += $$PWD/../src/services/config-io-service.h

include($$PWD/../src/app/build-options.pri)
