#include "visualflashtable.h"
#include "ougaflashtypes.h"

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace VisualFlash {
namespace {

const QRegularExpression &spacePattern() {
  static const QRegularExpression pattern(QStringLiteral("\\s+"));
  return pattern;
}

QStringList tokens(const QString &text) {
  return text.split(spacePattern(), Qt::SkipEmptyParts);
}

// /proc/mounts 用 \040 之类的八进制转义表示空格等字符。
QString decodeMountToken(const QString &token) {
  QString out;
  out.reserve(token.size());
  for (int i = 0; i < token.size(); ++i) {
    const QChar ch = token.at(i);
    if (ch != QLatin1Char('\\') || i + 3 >= token.size()) {
      out.append(ch);
      continue;
    }
    bool ok = false;
    const int value = token.mid(i + 1, 3).toInt(&ok, 8);
    if (!ok || value <= 0 || value > 0xFF) {
      out.append(ch);
      continue;
    }
    out.append(QChar(value));
    i += 3;
  }
  return out;
}

}  // namespace

QString adbTableScript() {
  // 单个脚本一次采集，避免为每个字段单独启动 adb。
  // $r 由设备端 shell 展开，因此脚本整体作为单个参数交给 adb shell。
  return QStringLiteral(
      "echo __QF_SLOT__; getprop ro.boot.slot_suffix\n"
      "echo __QF_PRODUCT__; getprop ro.product.device\n"
      "echo __QF_LOCKED__; getprop ro.boot.flash.locked\n"
      "echo __QF_LS__; for r in /dev/block/by-name /dev/block/bootdevice/by-name; do "
      "if [ -d \"$r\" ]; then echo \"__QF_ROOT=$r\"; ls -l \"$r\"; break; fi; done\n"
      "echo __QF_PROC__; cat /proc/partitions\n"
      "echo __QF_MOUNTS__; cat /proc/mounts");
}

TableSnapshot parseFastbootTable(const QString &serial, const QString &output) {
  TableSnapshot table;
  table.serial = serial;
  const Ouga::Device device = Ouga::parseDevice(serial, output);
  table.product = device.product;
  table.currentSlot = device.slot;
  table.unlocked = device.unlocked;
  table.unlockKnown = device.unlockKnown;
  table.mode = device.userspace ? QStringLiteral("FastbootD") : QStringLiteral("Fastboot");

  QStringList names = device.partitions.values();
  names.sort(Qt::CaseInsensitive);
  for (const QString &name : names) {
    PartitionEntry entry;
    entry.name = name;
    entry.bytes = qint64(device.sizes.value(name));
    entry.type = device.variables.value(QStringLiteral("partition-type:") + name,
                                        QStringLiteral("raw"));
    entry.logical = device.logical.contains(name);
    entry.blockPath = QStringLiteral("/dev/block/by-name/") + name;
    entry.slot = slotOf(name);
    const QString hasSlot = device.variables.value(QStringLiteral("has-slot:") + name);
    if (entry.slot == QStringLiteral("-") && hasSlot == QStringLiteral("yes") &&
        !device.slot.isEmpty())
      entry.slot = device.slot;
    applyProtection(&entry);
    table.partitions.append(entry);
  }

  if (table.partitions.isEmpty())
    table.warnings.append(
        QStringLiteral("未从 getvar all 读取到分区，请确认设备处于 Fastboot 或 FastbootD 模式。"));
  if (!device.unlockKnown)
    table.warnings.append(QStringLiteral("无法确认设备解锁状态，请自行核对后再写入。"));
  else if (!device.unlocked)
    table.warnings.append(QStringLiteral("设备处于上锁状态，写入分区可能被拒绝。"));
  return table;
}

bool parseAdbTable(const QString &output, TableSnapshot *table, QString *error) {
  if (!table) return false;
  TableSnapshot parsed;
  parsed.mode = QStringLiteral("ADB");

  enum class Field { None, Slot, Product, Locked, Listing, Proc, Mounts };
  Field field = Field::None;
  QString root;
  QString slotSuffix, product, locked;
  QVector<QPair<QString, QString>> links;
  QHash<QString, qint64> blockSizes;
  QSet<QString> mountedNodes;
  QSet<QString> mountedNames;
  QSet<QString> mountedMountNames;
  bool sawListing = false;
  bool sawMounts = false;
  int mountLineCount = 0;

  const QStringList lines = output.split(QLatin1Char('\n'));
  for (const QString &raw : lines) {
    const QString line = raw.trimmed();
    if (line == QStringLiteral("__QF_SLOT__")) { field = Field::Slot; continue; }
    if (line == QStringLiteral("__QF_PRODUCT__")) { field = Field::Product; continue; }
    if (line == QStringLiteral("__QF_LOCKED__")) { field = Field::Locked; continue; }
    if (line == QStringLiteral("__QF_LS__")) { field = Field::Listing; sawListing = true; continue; }
    if (line == QStringLiteral("__QF_PROC__")) { field = Field::Proc; continue; }
    if (line == QStringLiteral("__QF_MOUNTS__")) { field = Field::Mounts; sawMounts = true; continue; }
    if (line.startsWith(QStringLiteral("__QF_ROOT="))) {
      root = line.mid(QStringLiteral("__QF_ROOT=").size()).trimmed();
      continue;
    }

    switch (field) {
      case Field::Slot:
        slotSuffix = line;
        field = Field::None;
        break;
      case Field::Product:
        product = line;
        field = Field::None;
        break;
      case Field::Locked:
        locked = line;
        field = Field::None;
        break;
      case Field::Listing: {
        const int arrow = line.indexOf(QStringLiteral("->"));
        if (arrow < 0) break;
        const QStringList left = tokens(line.left(arrow));
        if (left.isEmpty()) break;
        const QString name = left.last();
        const QStringList right = tokens(line.mid(arrow + 2));
        if (right.isEmpty() || !validPartitionName(name)) break;
        links.append({name, right.first()});
        break;
      }
      case Field::Proc: {
        const QStringList fields = tokens(line);
        if (fields.size() < 4) break;
        bool ok = false;
        const qint64 blocks = fields.at(2).toLongLong(&ok);
        if (!ok) break;
        blockSizes.insert(fields.at(3), blocks * 1024);
        break;
      }
      case Field::Mounts: {
        ++mountLineCount;
        const QStringList fields = tokens(line);
        if (fields.size() < 2) break;
        const QString source = decodeMountToken(fields.at(0));
        const QString mountPoint = decodeMountToken(fields.at(1));
        // 只认块设备源；tmpfs/overlay/rootfs 的挂载点同名不代表分区已挂载。
        if (!source.startsWith(QStringLiteral("/dev/"))) break;
        const QString sourceName = QFileInfo(source).fileName().toLower();
        if (sourceName.isEmpty()) break;
        mountedNodes.insert(sourceName);
        if (source.contains(QStringLiteral("/by-name/")) ||
            source.contains(QStringLiteral("/mapper/")))
          mountedNames.insert(sourceName);
        const QString point = mountPoint.toLower();
        if (point == QStringLiteral("/data"))
          mountedMountNames.insert(QStringLiteral("userdata"));
        if (!point.isEmpty() && point != QStringLiteral("/")) {
          const QString pointName = QFileInfo(point).fileName().toLower();
          if (!pointName.isEmpty()) mountedMountNames.insert(pointName);
        }
        break;
      }
      case Field::None:
        break;
    }
  }

  if (error) error->clear();
  if (!sawListing) {
    if (error)
      *error = QStringLiteral("adb 输出不完整，未找到 by-name 分区列表；"
                              "请确认设备已连接并授予 USB 调试授权。");
    return false;
  }
  if (links.isEmpty()) {
    if (error)
      *error = QStringLiteral("未读取到 /dev/block/by-name 分区列表；"
                              "开机系统下读取分区表通常需要 Root。");
    return false;
  }

  parsed.product = product;
  parsed.currentSlot = slotSuffix;
  while (parsed.currentSlot.startsWith(QLatin1Char('_')))
    parsed.currentSlot.remove(0, 1);
  if (!locked.isEmpty()) {
    parsed.unlockKnown = true;
    parsed.unlocked = locked.trimmed() == QStringLiteral("0");
  }

  const QString prefix = root.isEmpty() ? QStringLiteral("/dev/block/by-name") : root;
  QStringList ignored;
  for (const auto &link : links) {
    // 与参考实现保持一致：by-name 里的整盘节点（sda..sdf）和带 slot 的条目不算分区。
    if (ignoredPartitionName(link.first)) {
      ignored.append(link.first);
      continue;
    }
    PartitionEntry entry;
    entry.name = link.first;
    const QString node = QFileInfo(link.second).fileName().toLower();
    const QString lowerName = entry.name.toLower();
    const QString base = Ouga::baseName(entry.name);
    entry.bytes = blockSizes.value(node, 0);
    entry.logical = link.second.contains(QStringLiteral("dm-")) ||
                    node.startsWith(QStringLiteral("dm-"));
    entry.type = entry.logical ? QStringLiteral("logical") : QStringLiteral("raw");
    entry.blockPath = prefix + QLatin1Char('/') + entry.name;
    entry.slot = slotOf(entry.name);
    entry.mounted = sawMounts &&
        (mountedNodes.contains(node) || mountedNames.contains(lowerName) ||
         mountedNames.contains(base) || mountedMountNames.contains(lowerName) ||
         mountedMountNames.contains(base));
    applyProtection(&entry);
    parsed.partitions.append(entry);
  }

  std::sort(parsed.partitions.begin(), parsed.partitions.end(),
            [](const PartitionEntry &a, const PartitionEntry &b) {
              return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
            });
  if (!ignored.isEmpty())
    parsed.warnings.append(QStringLiteral("已忽略 %1 个非分区条目：%2")
                               .arg(ignored.size())
                               .arg(ignored.join(QStringLiteral("、"))));
  if (!sawMounts || mountLineCount == 0) {
    parsed.warnings.append(QStringLiteral("未读取到 /proc/mounts，无法确认分区挂载状态；"
                                          "ADB 写入前请自行确认。"));
  } else {
    QStringList mounted;
    for (const PartitionEntry &entry : parsed.partitions)
      if (entry.mounted) mounted.append(entry.name);
    if (!mounted.isEmpty()) {
      const QString preview = mounted.mid(0, 8).join(QStringLiteral("、")) +
                              (mounted.size() > 8 ? QStringLiteral(" 等") : QString());
      parsed.warnings.append(
          QStringLiteral("检测到 %1 个分区正在挂载使用（ADB 模式下不可写入/擦除）：%2")
              .arg(mounted.size())
              .arg(preview));
    }
  }
  if (!parsed.unlockKnown)
    parsed.warnings.append(QStringLiteral("无法确认设备解锁状态，请自行核对后再写入。"));
  *table = parsed;
  return true;
}

FastbootLine parseFastbootLine(const QString &line) {
  static const QRegularExpression action(
      QStringLiteral("^(Sending|Writing|Erasing)\\s+(?:sparse\\s+)?'([^']+)'"
                     "(?:\\s+\\d+/\\d+)?(?:\\s+\\((\\d+)\\s+KB\\))?"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression failure(
      QStringLiteral("FAILED\\s*(?:\\(([^)]*)\\))?"), QRegularExpression::CaseInsensitiveOption);

  FastbootLine result;
  const QString trimmed = line.trimmed();
  if (trimmed.isEmpty()) return result;

  const QRegularExpressionMatch fail = failure.match(trimmed);
  if (fail.hasMatch()) {
    result.kind = FastbootLine::Failed;
    result.detail = fail.captured(1).trimmed();
    if (result.detail.isEmpty()) result.detail = trimmed;
    return result;
  }

  const QRegularExpressionMatch match = action.match(trimmed);
  if (match.hasMatch()) {
    const QString verb = match.captured(1).toLower();
    result.partition = match.captured(2);
    if (!match.captured(3).isEmpty()) result.bytes = match.captured(3).toLongLong() * 1024;
    result.kind = verb == QStringLiteral("sending")   ? FastbootLine::Sending
                  : verb == QStringLiteral("writing") ? FastbootLine::Writing
                                                      : FastbootLine::Erasing;
    return result;
  }

  if (trimmed.startsWith(QStringLiteral("OKAY"), Qt::CaseInsensitive))
    result.kind = FastbootLine::Okay;
  return result;
}

int weightedPercent(qint64 done, qint64 current, qint64 total, double fraction) {
  if (total <= 0) return -1;
  const double clamped = qBound(0.0, fraction, 1.0);
  const double value = (double(done) + double(current) * clamped) * 100.0 / double(total);
  return qBound(0, int(value), 99);
}

}  // namespace VisualFlash
