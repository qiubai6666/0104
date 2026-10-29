#ifndef VISUALFLASHTYPES_H
#define VISUALFLASHTYPES_H

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

// 「可视刷写」的共享数据模型与纯函数。
// 保护规则只约束写/擦；回读永远允许，避免误操作同时保留取证能力。
namespace VisualFlash {

enum class JobKind { ReadTable, Flash, Erase, Readback };

enum class RowStatus { Idle, Queued, Running, Ok, Failed, Skipped };

// Fastboot 同时覆盖 FastbootD；ADB 指开机系统下的 exec-in/exec-out。
enum class Transport { Adb, Fastboot };

// 写和擦共用保护规则，但 frp 只对擦除放行，因此调用点必须显式声明操作。
enum class Operation { Write, Erase };

struct PartitionEntry {
  QString name;                 // boot_a
  qint64 bytes = 0;             // 0 表示大小未知
  QString type = QStringLiteral("raw");
  QString slot;                 // a / b / -
  QString blockPath;            // /dev/block/by-name/boot_a
  QString imagePath;            // 本地镜像
  QString note;                 // 最近一次状态补充说明
  bool selected = false;
  bool logical = false;
  bool mounted = false;         // ADB 读表时 /proc/mounts 显示已挂载
  bool hardBlocked = false;     // 永久禁止写入；frp 例外允许擦除
  bool softProtected = false;   // 关闭「保护分区」后可写/擦
  RowStatus status = RowStatus::Idle;
};

struct TableSnapshot {
  QVector<PartitionEntry> partitions;
  QString mode;                 // ADB / Fastboot / FastbootD
  QString serial;
  QString product;
  QString currentSlot;
  bool unlocked = false;
  bool unlockKnown = false;
  QStringList warnings;
};

struct Request {
  JobKind kind = JobKind::ReadTable;
  QString serial;              // 读表时的设备，禁止在确认后重新选择目标
  QString mode;                // 读表时的传输模式
  QVector<PartitionEntry> items;
  QString outputDirectory;
  QString extension = QStringLiteral(".img");
  bool protectPartitions = true;
};

QString formatBytes(qint64 bytes);
QString slotOf(const QString &name);
QString rowStatusText(RowStatus status);

// 分区名与块路径双重校验，避免把外部输入直接拼进 adb/fastboot 命令。
bool validPartitionName(const QString &name);
bool validBlockPath(const QString &path, const QString &name);

bool hardBlockedPartition(const QString &name);
bool softProtectedPartition(const QString &name);
bool frpPartition(const QString &name);
bool containsFrp(const QVector<PartitionEntry> &items);
void applyProtection(PartitionEntry *entry);

// 返回空串表示可以执行该操作；否则给出面向用户的拒绝原因。
// 回读不经过此判断，受保护分区仍然可以被读取。
// frp 写入始终拒绝，擦除放行；其余硬禁分区写入和擦除都拒绝。
QString writeBlockedReason(const QVector<PartitionEntry> &items, bool protectPartitions,
                           Transport transport, Operation operation);

// 设备端输出中第一条明确的错误行；空串表示未发现错误。
QString streamErrorLine(const QString &text);

// Android sparse 镜像不能在 ADB 模式下直接 dd，判定同时看魔数与扩展名。
bool isSparseImage(const QString &path);

// 参考实现的分区过滤规则：名字含 "slot" 的条目、以及整盘节点 sda..sdf 不计入分区表。
bool ignoredPartitionName(const QString &name);
// 字库备份范围：当前视图内的分区，按参考实现跳过 userdata。
QVector<PartitionEntry> backupItems(const QVector<PartitionEntry> &visible,
                                    QStringList *skipped = nullptr);

}  // namespace VisualFlash

Q_DECLARE_METATYPE(VisualFlash::TableSnapshot)

#endif  // VISUALFLASHTYPES_H
