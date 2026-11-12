QT += core gui widgets network concurrent
TARGET = "Orange Tools"
win32: RC_FILE = app.rc
include($$PWD/src/app/build-options.pri)
include($$PWD/src/app/screen-scaling.pri)
include($$PWD/resources.pri)
include($$PWD/src/app/application-modules.pri)
SOURCES += $$PWD/src/app/main.cpp $$PWD/src/app/apptheme.cpp \
           $$PWD/src/ui/passworddialog.cpp $$PWD/src/services/resourceextractor.cpp \
           $$PWD/src/services/integritychecker.cpp $$PWD/src/services/wirelessdiscovery.cpp
HEADERS += $$PWD/src/app/apptheme.h $$PWD/src/app/startuppreparation.h \
           $$PWD/src/ui/passworddialog.h $$PWD/src/services/resourceextractor.h \
           $$PWD/src/services/integritychecker.h $$PWD/src/app/version.h \
           $$PWD/src/app/encodedstring.h $$PWD/src/app/sensitivestrings.h
include($$PWD/protected-release.pri)
