isEmpty(ORANGE_DEVICE_MANAGER_INCLUDED) {
    ORANGE_DEVICE_MANAGER_INCLUDED = 1
    QT += concurrent
    SOURCES += $$PWD/devicemanager.cpp $$PWD/device-probe.cpp \
               $$PWD/device-information-query.cpp $$PWD/device-console-monitor.cpp
    HEADERS += $$PWD/devicemanager.h $$PWD/device-probe.h \
               $$PWD/device-information-query.h $$PWD/device-console-monitor.h \
               $$PWD/device-monitor-support.h
}
