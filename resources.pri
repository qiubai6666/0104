# 主程序和测试共用资源及压缩设置；解包后的文件内容保持不变。
RESOURCES += $$PWD/resources.qrc

# 默认保留原始资源，由部署阶段的 UPX 统一压缩，供用户再用 RAR 分发。
# compressed_resources 可显式恢复 zlib；两个选项不能同时使用。
contains(CONFIG, compressed_resources):contains(CONFIG, uncompressed_resources) {
    error("compressed_resources and uncompressed_resources cannot be used together")
}
contains(CONFIG, compressed_resources) {
    QMAKE_RESOURCE_FLAGS += --compress-algo zlib --compress 9 --threshold 0
} else {
    QMAKE_RESOURCE_FLAGS += --no-compress
    CONFIG += resources_big
}

# 资源配置修改后重新生成 RCC 源码，避免沿用旧构建目录的资源数据。
rcc.depends += $$PWD/resources.pri
