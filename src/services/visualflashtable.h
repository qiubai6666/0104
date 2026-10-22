#ifndef VISUALFLASHTABLE_H
#define VISUALFLASHTABLE_H

#include "visualflashtypes.h"

// 分区表采集与外部命令输出解析；不启动进程，便于单元测试。
namespace VisualFlash {

// ADB 模式一次 shell 采集槽位、机型、解锁状态、by-name 链接与 /proc/partitions。
QString adbTableScript();

TableSnapshot parseFastbootTable(const QString &serial, const QString &output);
bool parseAdbTable(const QString &output, TableSnapshot *table, QString *error);

struct FastbootLine {
  enum Kind { Other, Sending, Writing, Erasing, Okay, Failed };
  Kind kind = Other;
  QString partition;
  qint64 bytes = 0;
  QString detail;
};

FastbootLine parseFastbootLine(const QString &line);

// 按字节加权计算总进度；total<=0 时返回 -1，表示无法估算。
int weightedPercent(qint64 done, qint64 current, qint64 total, double fraction);

}  // namespace VisualFlash

#endif  // VISUALFLASHTABLE_H
