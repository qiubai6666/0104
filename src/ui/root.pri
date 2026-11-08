QT += concurrent network
CONFIG += c++17
win32: LIBS += -lbcrypt
RESOURCES += $$PWD/root.qrc
SOURCES += $$PWD/rootwindow.cpp \
    $$PWD/../services/rootcatalog.cpp \
    $$PWD/../services/rootcatalogclient.cpp \
    $$PWD/../services/rootresourcecache.cpp \
    $$PWD/../services/rootplan.cpp \
    $$PWD/../services/rootworker.cpp \
    $$PWD/../services/rootservice.cpp
HEADERS += $$PWD/rootwindow.h \
    $$PWD/../services/rootcatalog.h \
    $$PWD/../services/rootcatalogclient.h \
    $$PWD/../services/rootresourcecache.h \
    $$PWD/../services/rootplan.h \
    $$PWD/../services/rootworker.h \
    $$PWD/../services/rootservice.h
