QT += core gui widgets svg
SOURCES += $$PWD/src/services/xiaomiflashservice.cpp $$PWD/src/ui/xiaomiflashwindow.cpp
HEADERS += $$PWD/src/services/xiaomiflashservice.h $$PWD/src/ui/xiaomiflashwindow.h
HEADERS *= $$PWD/src/ui/log-update-buffer.h
include($$PWD/src/services/fastbootdiagnostics.pri)
