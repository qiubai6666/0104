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
    entry->note = QStringLiteral("受保护：不允许写入或擦除，仅可回读");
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

QString writeBlockedReason(const QVector<PartitionEntry> &items, bool protectPartitions) {
  if (items.isEmpty()) return QStringLiteral("请先勾选要操作的分区。");
  QStringList hard, soft, invalid;
  for (const PartitionEntry &item : items) {
    if (!validPartitionName(item.name))
      invalid.append(item.name.isEmpty() ? QStringLiteral("(空名称)") : item.name);
    else if (item.hardBlocked || hardBlockedPartition(item.name))
      hard.append(item.name);
    else if (protectPartitions && (item.softProtected || softProtectedPartition(item.name)))
      soft.append(item.name);
  }
  if (!invalid.isEmpty())
    return QStringLiteral("分区名不合法：%1").arg(invalid.join(QStringLiteral("、")));
  if (!hard.isEmpty())
    return QStringLiteral("%1 仅支持回读，不能写入或擦除。")
        .arg(hard.join(QStringLiteral("、")));
  if (!soft.isEmpty())
    return QStringLiteral("%1 属于保护分区，请先关闭「保护分区」并确认风险。")
        .arg(soft.join(QStringLiteral("、")));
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
