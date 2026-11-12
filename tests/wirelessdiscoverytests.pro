QT += core network testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = WirelessDiscoveryTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/wirelessdiscoverytests.cpp $$PWD/../src/services/wirelessdiscovery.cpp
HEADERS += $$PWD/../src/services/wirelessdiscovery.h

include($$PWD/../src/app/build-options.pri)
