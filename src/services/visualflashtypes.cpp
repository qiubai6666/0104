#include "visualflashtypes.h"
#include "ougaflashtypes.h"

#include <QFile>
#include <QRegularExpression>
#include <QSet>

namespace VisualFlash {
namespace {

// 与参考实现一致：userdata/metadata 与基带 NV 归入「保护分区」，
// 由界面开关统一放行；其余高风险名称保持永久只读。
const QSet<QString> &softProtectedNames() {
  static const QSet<QString> names = {
      "userdata",     "metadata",  "persist",   "modemst1",
      "modemst2",     "fsg",       "fsc",       "oplusdycnvbk",
      "oplusstanvbk", "nvdata",    "nvram",     "nvcfg",
      "protect1",     "protect2"};
  return names;
}

}  // namespace

QString formatBytes(qint64 bytes) {
  if (bytes <= 0) return QStringLiteral("--");
  double value = double(bytes);
  const QStringList units = {QStringLiteral("B"), QStringLiteral("KiB"),
                             QStringLiteral("MiB"), QStringLiteral("GiB"),
                             QStringLiteral("TiB")};
  int unit = 0;
  while (value >= 1024.0 && unit < units.size() - 1) {
    value /= 1024.0;
    ++unit;
  }
  return QString::number(value, 'f', unit ? 2 : 0) + " " + units[unit];
}

QString slotOf(const QString &name) {
  const QString lower = name.trimmed().toLower();
  if (lower.endsWith("_a") || lower.endsWith("_b")) return lower.right(1);
  return QStringLiteral("-");
}

QString rowStatusText(RowStatus status) {
  switch (status) {
    case RowStatus::Queued:  return QStringLiteral("排队中");
    case RowStatus::Running: return QStringLiteral("进行中");
    case RowStatus::Ok:      return QStringLiteral("完成");
    case RowStatus::Failed:  return QStringLiteral("失败");
    case RowStatus::Skipped: return QStringLiteral("已跳过");
    case RowStatus::Idle:    break;
  }
  return QStringLiteral("待命");
}

bool validPartitionName(const QString &name) { return Ouga::safeName(name); }

bool validBlockPath(const QString &path, const QString &name) {
  if (!validPartitionName(name)) return false;
  static const QRegularExpression prefix(
      QStringLiteral("^/dev/block/(?:[A-Za-z0-9_.\\-]+/)*by-name/"));
  if (!prefix.match(path).hasMatch()) return false;
  return path.endsWith(QStringLiteral("/") + name);
}

bool softProtectedPartition(const QString &name) {
  return softProtectedNames().contains(Ouga::baseName(name));
}

bool frpPartition(const QString &name) {
  return Ouga::baseName(name) == QStringLiteral("frp");
}

bool containsFrp(const QVector<PartitionEntry> &items) {
  for (const PartitionEntry &item : items)
    if (frpPartition(item.name)) return true;
  return false;
}

bool hardBlockedPartition(const QString &name) {
  // Ouga::blockedImageName 同时把 userdata/metadata 视为禁止镜像；
  // 可视刷写里这两项由「保护分区」开关放行，因此只保留其余硬禁项。
  return Ouga::blockedImageName(name) && !softProtectedPartition(name);
}

void applyProtection(PartitionEntry *entry) {
  if (!entry) return;
  entry->hardBlocked = hardBlockedPartition(entry->name);
  entry->softProtected = softProtectedPartition(entry->name);
  if (entry->hardBlocked)
    entry->note = frpPartition(entry->name)
        ? QStringLiteral("受保护：不允许写入，仅可回读或擦除（擦除需二次确认）")
        : QStringLiteral("受保护：不允许写入或擦除，仅可回读");
  else if (entry->softProtected)
    entry->note = QStringLiteral("保护分区：需关闭「保护分区」后才能写入或擦除");
  if (entry->slot.isEmpty() || entry->slot == QStringLiteral("-"))
    entry->slot = slotOf(entry->name);
}

bool ignoredPartitionName(const QString &name)
{
  static const QStringList wholeDisks = {QStringLiteral("sda"), QStringLiteral("sdb"),
                                         QStringLiteral("sdc"), QStringLiteral("sdd"),
                                         QStringLiteral("sde"), QStringLiteral("sdf")};
  if (name.contains(QStringLiteral("slot"), Qt::CaseInsensitive)) return true;
  return wholeDisks.contains(name.toLower());
}

QVector<PartitionEntry> backupItems(const QVector<PartitionEntry> &visible,
                                    QStringList *skipped)
{
  QVector<PartitionEntry> result;
  result.reserve(visible.size());
  for (const PartitionEntry &entry : visible) {
    if (entry.name.compare(QStringLiteral("userdata"), Qt::CaseInsensitive) == 0) {
      if (skipped) skipped->append(entry.name);
      continue;
    }
    result.append(entry);
  }
  return result;
}

QString writeBlockedReason(const QVector<PartitionEntry> &items, bool protectPartitions,
                           Transport transport, Operation operation) {
  if (items.isEmpty()) return QStringLiteral("请先勾选要操作的分区。");
  QStringList hard, hardWrite, soft, invalid, adbSuper, adbMounted;
  for (const PartitionEntry &item : items) {
    const bool adb = transport == Transport::Adb;
    const bool frp = frpPartition(item.name);
    if (!validPartitionName(item.name))
      invalid.append(item.name.isEmpty() ? QStringLiteral("(空名称)") : item.name);
    else if ((item.hardBlocked || hardBlockedPartition(item.name)) &&
             !(frp && operation == Operation::Erase))
      (frp ? hardWrite : hard).append(item.name);
    else if (adb && Ouga::baseName(item.name) == QStringLiteral("super"))
      adbSuper.append(item.name);
    else if (adb && item.mounted)
      adbMounted.append(item.name);
    else if (protectPartitions && (item.softProtected || softProtectedPartition(item.name)))
      soft.append(item.name);
  }
  if (!invalid.isEmpty())
    return QStringLiteral("分区名不合法：%1").arg(invalid.join(QStringLiteral("、")));
  if (!hard.isEmpty() || !hardWrite.isEmpty()) {
    QStringList reasons;
    if (!hard.isEmpty())
      reasons << QStringLiteral("%1 仅支持回读，不能写入或擦除。")
                     .arg(hard.join(QStringLiteral("、")));
    if (!hardWrite.isEmpty())
      reasons << QStringLiteral("%1 不允许写入，仅可回读或擦除（擦除需二次确认）。")
                     .arg(hardWrite.join(QStringLiteral("、")));
    return reasons.join(QLatin1Char(' '));
  }
  if (!adbSuper.isEmpty())
    return QStringLiteral("%1 在开机 ADB 模式下由动态分区占用，写入或擦除不会生效；"
                          "请改用 Fastboot/FastbootD。")
        .arg(adbSuper.join(QStringLiteral("、")));
  if (!adbMounted.isEmpty())
    return QStringLiteral("%1 当前正在挂载使用，ADB 模式下写入或擦除会被文件系统缓存覆盖；"
                          "请改用 Fastboot/FastbootD（关闭「保护分区」也不能绕过）。")
        .arg(adbMounted.join(QStringLiteral("、")));
  if (!soft.isEmpty())
    return QStringLiteral("%1 属于保护分区，请先关闭「保护分区」并确认风险。")
        .arg(soft.join(QStringLiteral("、")));
  return QString();
}

QString streamErrorLine(const QString &text) {
  static const QRegularExpression pattern(
      QStringLiteral("Input/output error|I/O error|Permission denied|"
                     "Operation not permitted|No space left|Read-only file system|"
                     "Broken pipe|Transport endpoint is not connected|"
                     "Device or resource busy|No such file|No such device|"
                     "cannot open|can't open|failed to open|failed to write|"
                     "failed to read|error writing|write error|read error|"
                     "not a block device|Invalid argument|FAILED|FAILURE"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression newline(QStringLiteral("[\\r\\n]+"));
  const QStringList lines = text.split(newline, Qt::SkipEmptyParts);
  for (const QString &line : lines) {
    const QString trimmed = line.trimmed();
    if (!trimmed.isEmpty() && pattern.match(trimmed).hasMatch())
      return trimmed.left(240);
  }
  return QString();
}

bool isSparseImage(const QString &path) {  if (path.trimmed().isEmpty()) return false;
  const QString lower = path.toLower();
  if (lower.endsWith(QStringLiteral(".sparse")) ||
      lower.contains(QStringLiteral(".sparse.")))
    return true;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return false;
  const QByteArray header = file.read(4);
  return header == QByteArray("\x3A\xFF\x26\xED", 4);
}

}  // namespace VisualFlash
