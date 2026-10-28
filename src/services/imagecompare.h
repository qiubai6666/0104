#ifndef IMAGECOMPARE_H
#define IMAGECOMPARE_H

#include <QString>
#include <QtGlobal>
#include <atomic>

namespace ImageCompare {

enum class Status {
    Identical,
    Different,
    Error,
    Cancelled,
};

// 工作线程与界面共享的取消/进度状态；调用方须保证其生命周期覆盖 compare()。
struct Control {
    std::atomic_bool cancel{false};
    std::atomic_int progress{0};
};

struct Result {
    Status status = Status::Error;
    qint64 sizeA = -1;
    qint64 sizeB = -1;
    QString sha256A;
    QString sha256B;
    qint64 firstDiffOffset = -1;  // 从 0 开始计数；-1 表示无差异
    bool diffAtShorterEnd = false;  // 公共前缀相同，差异来自长度不同
    QString error;
};

// 逐字节比较两个文件，并分别计算 SHA-256；control 为空时同步执行。
Result compare(const QString &pathA, const QString &pathB, Control *control = nullptr);

}  // namespace ImageCompare

#endif  // IMAGECOMPARE_H
