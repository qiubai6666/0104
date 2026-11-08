QT += core testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = RootCatalogTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/rootcatalogtests.cpp $$PWD/../src/services/rootcatalog.cpp
HEADERS += $$PWD/../src/services/rootcatalog.h $$PWD/../src/services/rootplan.h $$PWD/rootcatalogtestsupport.h
win32: LIBS += -lbcrypt
