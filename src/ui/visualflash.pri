# 「可视刷写」模块：服务层 + 分区表模型 + 独立窗口。
# 放在 src/ui 下，避免在项目根新增构建文件。
SOURCES += \
    $$PWD/../services/visualflashtypes.cpp \
    $$PWD/../services/visualflashtable.cpp \
    $$PWD/../services/visualflashservice.cpp \
    $$PWD/partitiontablemodel.cpp \
    $$PWD/visualflashwindow.cpp

HEADERS += \
    $$PWD/../services/visualflashtypes.h \
    $$PWD/../services/visualflashtable.h \
    $$PWD/../services/visualflashservice.h \
    $$PWD/partitiontablemodel.h \
    $$PWD/visualflashpartitiondelegate.h \
    $$PWD/visualflashwindow.h
HEADERS *= $$PWD/log-update-buffer.h
