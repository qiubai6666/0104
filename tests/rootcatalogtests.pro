QT += core network testlib
QT -= gui
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = RootCatalogTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/rootcatalogtests.cpp $$PWD/../src/services/rootcatalog.cpp \
    $$PWD/../src/services/rootcatalogclient.cpp $$PWD/../src/services/openlistservice.cpp
HEADERS += $$PWD/../src/services/rootcatalog.h $$PWD/../src/services/rootplan.h $$PWD/rootcatalogtestsupport.h \
    $$PWD/../src/services/rootcatalogclient.h $$PWD/../src/services/openlistservice.h
win32: LIBS += -lbcrypt
