# Keep the private Qt dependency confined to the whole-application scaling adapter.
# Rebuild and run ScreenScalingTests when upgrading the deployed Qt kit.
QT += gui-private
INCLUDEPATH += $$PWD
SOURCES += $$PWD/screen-scaling.cpp
HEADERS += $$PWD/screen-scaling.h
