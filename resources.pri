# 主程序和测试共用资源及压缩设置；解包后的文件内容保持不变。
RESOURCES += $$PWD/resources.qrc

# 默认压缩内嵌资源，减小 exe 和部署目录的磁盘占用。
# uncompressed_resources 可显式选择由外层 7z 统一压缩的下载方案。
contains(CONFIG, uncompressed_resources) {
    contains(CONFIG, compressed_resources) {
        error("compressed_resources and uncompressed_resources cannot be used together")
    }
    QMAKE_RESOURCE_FLAGS += --no-compress
} else {
    QMAKE_RESOURCE_FLAGS += --compress-algo zlib --compress 9 --threshold 0
}

# 资源配置修改后重新生成 RCC 源码，避免沿用旧构建目录的资源数据。
rcc.depends += $$PWD/resources.pri
