isEmpty(ORANGE_DEVICE_MANAGER_INCLUDED) {
    ORANGE_DEVICE_MANAGER_INCLUDED = 1
    QT += concurrent network
    SOURCES += $$PWD/devicemanager.cpp $$PWD/device-probe.cpp \
               $$PWD/device-information-query.cpp $$PWD/device-console-monitor.cpp \
               $$PWD/device-adb-tracker.cpp
    HEADERS += $$PWD/devicemanager.h $$PWD/device-probe.h \
               $$PWD/device-information-query.h $$PWD/device-console-monitor.h \
               $$PWD/device-monitor-support.h $$PWD/device-adb-tracker.h
    include($$PWD/fastbootdiagnostics.pri)
}
