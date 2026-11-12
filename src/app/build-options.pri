# Shared language level and compiler prefix for all application/test projects.
CONFIG -= c++11 c++14
CONFIG += c++17 precompile_header
PRECOMPILED_HEADER = $$PWD/precompiled.h
HEADERS *= $$PWD/app-logging.h $$PWD/precompiled.h
INCLUDEPATH *= $$PWD
