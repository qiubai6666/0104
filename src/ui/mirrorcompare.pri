# 「镜像对比」模块：比较服务 + 对话框。
# 放在 src/ui 下，避免在项目根新增构建文件。
# 依赖 visualflash.pri 提供的 VisualFlash::formatBytes。
QT += concurrent
CONFIG += c++17
SOURCES += \
    $$PWD/../services/imagecompare.cpp \
    $$PWD/mirrorcomparedialog.cpp

HEADERS += \
    $$PWD/../services/imagecompare.h \
    $$PWD/mirrorcomparedialog.h
