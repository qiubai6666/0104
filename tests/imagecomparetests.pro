QT += core testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = ImageCompareTests
INCLUDEPATH += $$PWD/../src/services
SOURCES += $$PWD/imagecomparetests.cpp $$PWD/../src/services/imagecompare.cpp
HEADERS += $$PWD/../src/services/imagecompare.h

include($$PWD/../src/app/build-options.pri)
