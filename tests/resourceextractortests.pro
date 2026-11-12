QT += core testlib
QT -= gui
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = ResourceExtractorTests

include($$PWD/../resources.pri)

INCLUDEPATH += $$PWD/../src/services $$PWD/../src/app

SOURCES += \
    $$PWD/resourceextractortests.cpp \
    $$PWD/../src/services/resourceextractor.cpp

HEADERS += \
    $$PWD/../src/services/resourceextractor.h \
    $$PWD/../src/app/version.h

include($$PWD/../protected-release.pri)

include($$PWD/../src/app/build-options.pri)
