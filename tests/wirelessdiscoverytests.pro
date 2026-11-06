QT += core network testlib
CONFIG += c++11 testcase console
CONFIG -= app_bundle
TARGET = WirelessDiscoveryTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/wirelessdiscoverytests.cpp $$PWD/../src/services/wirelessdiscovery.cpp
HEADERS += $$PWD/../src/services/wirelessdiscovery.h
