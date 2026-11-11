#include "deviceoperationlease.h"
#include "ougaflashplanner.h"
#include "ougaflashservice.h"
#include "ougaflashwindow.h"
#include "log-update-buffer.h"
#include "ougapackage.h"
#include "ougapayloadextractor.h"
#include "ougapreparation.h"
#include "ougaromservice.h"
#include "resourceextractor.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPlainTextEdit>
#include <QCoreApplication>
#include <QSettings>
#include <QSaveFile>
#include <QStandardPaths>
#include <QScrollBar>
#include <QTimer>
#include <QUuid>
#include <QtConcurrent>
#include <algorithm>
#include <climits>
using namespace Ouga;
namespace {
std::optional<bool> initialConnectionMode(FlashMode mode) {
  if (mode == FlashMode::OnlyFastbootd) return true;
  if (mode == FlashMode::RepairFastbootd || mode == FlashMode::AfterSalesBootloader) return false;
  return {};
}
QString uniqueWork(const QString &directory, const QString &name) {
  return QDir(directory).filePath(name + "-" +
                                  QUuid::createUuid().toString(QUuid::Id128));
}
// Only choose a new path here. Preparation still validates and creates an empty
// destination, so a collision/race never authorizes overwriting existing files.
QString availablePayloadOutput(const QString &preferred) {
  const QFileInfo target(preferred);
  if (target.isDir() && !target.isSymLink() && !target.isJunction() &&
      !QDir(preferred)
           .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                      QDir::System)
           .isEmpty())
    return uniqueWork(target.absolutePath(), "images");
  return preferred;
}
// Fixed auxiliary images are distributed byte-for-byte from the reference.
QString auxiliaryImage(const QString &name) {
  const QString directory = QDir(QCoreApplication::applicationDirPath()).filePath("tmp");
  const QFileInfo info(directory);
  if (info.isSymLink() || info.isJunction()) return {};
  const QString target = QDir(directory).filePath(name + ".img");
  if (QFileInfo::exists(target)) return target;
  QFile source(":/qiubai/qiubai/tmp/" + name + ".img");
  if (!source.open(QIODevice::ReadOnly) || !QDir().mkpath(directory)) return {};
  const QByteArray data = source.readAll();
  QSaveFile output(target);
  if (source.error() != QFile::NoError || !output.open(QIODevice::WriteOnly) ||
      output.write(data) != data.size() || !output.commit()) return {};
  return target;
}
} // namespace

void OugaFlashWindow::initializeServices(OugaCommandRunner *runner) {
  m_service =
      new OugaFlashService(runner ? runner : new OugaProcessRunner(this), this);
  m_service->setManualWaitResume(true);
  m_prepare = new OugaPreparation(this);
  m_rom = new OugaRomService(this);
  connect(m_service, &OugaFlashService::log, this, &OugaFlashWindow::log);
  connect(m_service, &OugaFlashService::stepStarted, this, &OugaFlashWindow::flashLogStart);
  connect(m_service, &OugaFlashService::stepFinished, this, &OugaFlashWindow::flashLogFinish);
  connect(m_service, &OugaFlashService::deviceWaitStarted, this, [this](const QString &title, int remaining) {
    log(title + QString::number(remaining) + "s");
    m_deviceWaitLogBlock = m_log->document()->lastBlock();
  });
  connect(m_service, &OugaFlashService::deviceWaitUpdated, this, [this](const QString &result, int state) {
    if (!m_deviceWaitLogBlock.isValid()) return;
    QTextCursor cursor(m_deviceWaitLogBlock);
    const int start = m_deviceWaitLogBlock.text().lastIndexOf("...") + 3;
    cursor.setPosition(m_deviceWaitLogBlock.position() + start);
    cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    QTextCharFormat format;
    format.setForeground(QColor(state > 0 ? "#008000" : state < 0 ? "#FF0000" : "#0000FF"));
    format.setFontWeight(state ? QFont::Bold : QFont::DemiBold);
    cursor.insertText(result, format);
    if (state) m_deviceWaitLogBlock = QTextBlock();
    m_logUpdates->requestScroll();
  });
  connect(m_service, &OugaFlashService::coolingProgress, this, [this](int remaining) {
    if (remaining == 120) {
      log("剩余时间：120秒");
      m_coolingLogBlock = m_log->document()->lastBlock();
    }
    if (!m_coolingLogBlock.isValid()) return;
    QTextCursor cursor(m_coolingLogBlock);
    const int start = m_coolingLogBlock.text().indexOf("] ") + 2;
    cursor.setPosition(m_coolingLogBlock.position() + start);
    cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    QTextCharFormat format;
    format.setForeground(QColor(remaining ? "#8A6A32" : "#008000"));
    format.setFontWeight(QFont::Bold);
    cursor.insertText(remaining ? QString("剩余时间：%1秒").arg(remaining)
                                : QString("设备冷却完成"), format);
    if (!remaining) m_coolingLogBlock = QTextBlock();
  });
  connect(m_service, &OugaFlashService::nativeLog, this, &OugaFlashWindow::flashNativeLog);
  connect(m_service, &OugaFlashService::executionFinishing, this, [this] { setExecutionOverlay(false); });
  connect(m_service, &OugaFlashService::resetProgress, this, &OugaFlashWindow::resetFlashProgress);
  for (const Page &page : m_pages) {
    for (QCheckBox *box : {page.wipe, page.reboot})
      connect(box, &QCheckBox::toggled, this, [this] {
        const Page &active = m_pages[m_page];
        m_service->setPostActions(active.wipe->isChecked(), active.reboot->isChecked());
      });
  }
  connect(m_prepare, &OugaPreparation::log, this, &OugaFlashWindow::log);
  connect(m_prepare, &OugaPreparation::archiveProgress, this, [this](int percent) {
    if (!m_stopRequested &&
        (m_task == Task::PayloadArchive || m_task == Task::RescueArchive)) {
      m_progress->setValue(percent);
      m_progress->setProperty("rate", QString("解压中 %1%").arg(percent));
      m_progress->update();
    }
  });
  connect(m_prepare, &OugaPreparation::payloadProgress, this, [this](int percent) {
    if (!m_stopRequested && m_task == Task::PayloadExtract) {
      m_progress->setValue(percent);
      m_progress->setProperty("rate", QString(m_unpackPayload ? "解包中 %1%" : "提取中 %1%").arg(percent));
      m_progress->update();
    }
  });
  connect(m_prepare, &OugaPreparation::payloadListed, this, [this](const QStringList &names) {
    if (m_task != Task::PayloadExtract || m_stopRequested) return;
    log(QString(m_unpackPayload ? "发现 %1 个分区: %2" : "本次将提取 %1 个分区: %2")
            .arg(names.size()).arg(names.join(", ")));
    if (m_unpackPayload) log("开始解包分区...");
  });
  connect(m_prepare, &OugaPreparation::payloadPartitionStarted, this,
          &OugaFlashWindow::payloadLogStart);
  connect(m_prepare, &OugaPreparation::payloadPartitionFinished, this,
          &OugaFlashWindow::payloadLogFinish);
  connect(m_rom, &OugaRomService::log, this, &OugaFlashWindow::log);
  connect(m_service, &OugaFlashService::busyChanged, this,
          &OugaFlashWindow::updateBusy);
  connect(m_prepare, &OugaPreparation::busyChanged, this,
          &OugaFlashWindow::updateBusy);
  connect(m_service, &OugaFlashService::devicesFound, this,
          [this](const QStringList &serials) { m_serials = serials; });
  connect(m_service, &OugaFlashService::deviceReady, this,
          [this](const Device &device) { m_device = device; });
  connect(m_service, &OugaFlashService::finished, this,
          &OugaFlashWindow::serviceFinished);
  connect(m_service, &OugaFlashService::deviceWaitTimedOut, this,
          &OugaFlashWindow::deviceWaitTimedOut, Qt::QueuedConnection);
  connect(m_prepare, &OugaPreparation::prepared, this,
          [this](const QVector<Partition> &images, const QString &directory) {
            QVector<Partition> copy = images;
            if (m_task == Task::Super)
              for (auto &image : copy)
                if (baseName(image.name) != "super")
                  for (const auto &previous : m_pages[m_page].images)
                    if (baseName(previous.name) == baseName(image.name))
                      image.selected = previous.selected;
            display(copy, m_task == Task::Super ? m_pages[m_page].directory
                                                : directory);
          });
  connect(m_prepare, &OugaPreparation::archiveExtracted, this,
          [this](const QString &directory) { m_archiveRoot = directory; });
  connect(m_prepare, &OugaPreparation::finished, this,
          &OugaFlashWindow::preparationFinished);
  connect(m_prepare, &OugaPreparation::adbDevicesFound, this,
          [this](const QStringList &serials) { m_serials = serials; });
  connect(
      m_prepare, &OugaPreparation::arbRead, this,
      [this](const QString &file, quint32 index) {
        m_currentArb = file;
        log(QString("当前槽 xbl_config 镜像 ARB = %1；已保存可信比较基准：%2")
                .arg(index)
                .arg(file));
      });
  connect(m_rom, &OugaRomService::downloaded, this,
          [this](const QString &file) { m_downloaded = file; });
  connect(m_rom, &OugaRomService::finished, this,
          &OugaFlashWindow::networkFinished);
  connect(m_rom, &OugaRomService::progress, this,
          &OugaFlashWindow::transferProgress);
  connect(m_service, &OugaFlashService::progress, this,
          &OugaFlashWindow::executionProgress);
  connect(m_service, &OugaFlashService::transferProgress, this,
          &OugaFlashWindow::transferProgress);
}

void OugaFlashWindow::endTask(bool success, const QString &message) {
  ++m_generation;
  const bool flash = m_flashTask;
  const bool delayedReset = m_fullSession &&
      (m_stopRequested || m_flashCancelled || m_service->needsFlashCompletionDelay());
  setExecutionOverlay(false);
  const bool scan = m_task == Task::Scan;
  if (success && m_task == Task::Scan) {
    log(QString(m_page ? "已加载 %1 个镜像文件" : "成功加载 %1 个镜像文件，已自动全选")
            .arg(m_pages[m_page].images.size()));
  } else if (success && m_task == Task::PayloadExtract) {
    if (m_unpackPayload) {
      log("Payload解包成功！");
      log("解包完成，文件保存在: " + m_payloadOutput);
      log("正在解析分区文件...");
      log(QString("成功加载 %1 个分区文件").arg(m_pages[m_page].images.size()));
    } else {
      log(m_extractNames.size() == 1
              ? "分区 " + m_extractNames.first() + " 提取完成！" : "镜像提取完成！");
      log(QString("已加载 %1 个镜像文件").arg(m_pages[m_page].images.size()));
    }
  } else if (m_task != Task::Execute && !message.isEmpty() && !m_fullSession) {
    log(flash && m_requestedMode == FlashMode::RepairFastbootd
            ? message : (success ? "完成：" : "已停止/失败：") + message);
  } else if (m_fullSession && m_task != Task::Execute && !message.isEmpty() && !m_stopRequested && !m_flashCancelled) {
    log(message);
  }
  if (m_fullSession) m_service->completeFlashSession(m_stopRequested, m_flashCancelled);
  if (m_session && !m_service->busy()) {
    if (m_fullSession && m_restoreMonitoring) flashLogStart("委托主页开始异步设备检测");
    DeviceOperationLease::release(m_service);
    if (m_fullSession && m_restoreMonitoring) flashLogFinish(true);
    m_session = false;
  }
  if (m_fullSession) {
    m_service->saveFlashSession(m_log->toPlainText());
    m_fullSession = false;
  }
  const bool payloadComplete = success && m_task == Task::PayloadExtract;
  m_task = Task::None;
  m_flashTask = false;
  m_fullImages.clear();
  m_stopRequested = false;
  if (flash) {
    const quint64 generation = m_generation;
    if (delayedReset) QTimer::singleShot(3000, this, [this, generation] {
      if (generation == m_generation && !isBusy()) resetFlashProgress();
    });
    else resetFlashProgress();
  } else if (!scan)
    m_progress->setProperty("rate", success ? (payloadComplete ? "完成" : "阶段完成") : "已停止");
  m_progress->update();
  updateBusy();
  m_logUpdates->flush();
}
void OugaFlashWindow::resetFlashProgress() {
  m_progress->setRange(0, 100);
  m_progress->setValue(0);
  m_progress->setProperty("rate", "0MB/s");
  m_progress->setToolTip({});
  m_progressStage = "准备刷写";
  m_transferClock.invalidate();
  m_lastBytes = 0;
  m_progress->update();
}
bool OugaFlashWindow::continueTask(quint64 generation) {
  if (generation != m_generation || m_task == Task::None)
    return false;
  if (m_stopRequested) {
    endTask(false, "已取消后续阶段；已产生的文件保留");
    return false;
  }
  return true;
}
QString OugaFlashWindow::toolPath(const QString &key,
                                  const QString &fallback) const {
  QSettings settings;
  return OugaProcessRunner::resolveToolPath(
      ResourceExtractor::getResourcePath(), QCoreApplication::applicationDirPath(),
      key, settings.value("Ouga/" + key).toString(), fallback);
}
QString OugaFlashWindow::requireTool(const QString &key, const QString &label,
                                     const QString &fallback) {
  QString path = toolPath(key, fallback);
  QFileInfo tool(path);
  if (tool.isFile() && tool.isReadable())
    return path;
  const quint64 generation = m_generation;
  path = QFileDialog::getOpenFileName(this, "选择 " + label, {},
                                      "程序 (*.exe);;所有文件 (*)");
  if (generation != m_generation || m_stopRequested)
    return {};
  QFileInfo selected(path);
  if (!selected.isFile() || !selected.isReadable() || selected.size() == 0)
    return {};
  QSettings settings;
  settings.setValue("Ouga/" + key, selected.absoluteFilePath());
  return selected.absoluteFilePath();
}
void OugaFlashWindow::configureService() {
  m_service->configure(
      toolPath("fastboot", ResourceExtractor::getFastbootPath()),
      m_logDirectory);
}
bool OugaFlashWindow::acceptsFolder(const QString &path) {
  if (!m_page || (QFileInfo(QDir(path).filePath("IMAGES")).isDir() &&
                  QFileInfo(QDir(path).filePath("RADIO")).isDir()))
    return true;
  log("蜡笔，这不是一个散包文件夹哦！");
  return false;
}
void OugaFlashWindow::load(const QString &path) {
  if (isBusy())
    return;
  ++m_generation;
  m_task = Task::Scan;
  m_stopRequested = false;
  m_pages[m_page].images.clear();
  m_pages[m_page].directory.clear();
  m_pages[m_page].folder->setText(path);
  display({}, path);
  updateBusy();
  m_prepare->scan(path, m_page != 0);
}
void OugaFlashWindow::inspectPath(
    const QString &name, const QString &file,
    std::function<void(Partition, const QString &)> ready) {
  const quint64 generation = m_generation;
  struct Checked {
    Partition image;
    QString error;
  };
  auto watcher = new QFutureWatcher<Checked>(this);
  connect(watcher, &QFutureWatcher<Checked>::finished, this,
          [this, watcher, ready, generation] {
            const auto result = watcher->result();
            watcher->deleteLater();
            if (generation == m_generation)
              ready(result.image, result.error);
          });
  watcher->setFuture(QtConcurrent::run([name, file] {
    Checked result;
    OugaPackage::inspect(name, file, &result.image, &result.error);
    return result;
  }));
}

void OugaFlashWindow::extractPayload(bool all) {
  if (isBusy() || (all && m_page))
    return;
  Page &page = m_pages[m_page];
  m_unpackPayload = all;
  m_extractNames.clear();
  if (!all) {
    QString selection = page.preset->currentText().trimmed();
    if (selection == "请选择快捷提取方案 ↓" || selection.isEmpty()) {
      log("错误：请选择或输入要提取的分区名称");
      return;
    }
    if (selection == "高通修复FastbootD关键分区")
      m_extractNames = criticalExtractionImages(Platform::Qualcomm);
    else if (selection == "联发科修复FastbootD关键分区")
      m_extractNames = criticalExtractionImages(Platform::MediaTek);
    else if (selection != "云解包方案-从云端提取线刷文件") {
      if (!safeName(selection)) {
        log("错误：无效的分区名称");
        return;
      }
      m_extractNames = {selection.toLower()};
    }
  }
  const bool cloudUnpack = page.preset->currentText().trimmed() ==
                           "云解包方案-从云端提取线刷文件";
  m_payloadSource = !m_page && (all || !cloudUnpack)
                        ? m_pages[0].payloadFile->text().trimmed()
                        : QString();
  if (m_payloadSource.isEmpty() && !all)
    m_payloadSource = page.url->text().trimmed();
  m_payloadSource.remove(QChar(0x60));
  if (m_payloadSource.isEmpty()) {
    // 所选文件夹本身带 payload.bin 时（扫描结果里已作为镜像列出），
    // 直接复用它，不再要求重复选择文件。
    const QString directory = page.folder->text().trimmed();
    const QString found =
        directory.isEmpty() ? QString() : OugaPackage::findPayload(directory);
    if (found.isEmpty()) {
      log("错误：请先选择Payload.bin文件、全量包ZIP文件，或输入有效的全量包链接");
      return;
    }
    m_payloadSource = found;
    log("已从所选文件夹自动使用 payload.bin：" + found);
  }
  if (all && QUrl(m_payloadSource).scheme() != "https" &&
      QUrl(m_payloadSource).scheme() != "http" &&
      !QFileInfo(m_payloadSource).isFile()) {
    log("错误：本地Payload/ZIP文件不存在；链接请使用快捷云提取");
    return;
  }
  const quint64 generation = ++m_generation;
  m_task = Task::PayloadExtract;
  m_stopRequested = false;
  m_progress->setValue(0);
  m_progress->setProperty("rate", "准备中...");
  updateBusy();
  QString output = all ? m_pages[0].folder->text().trimmed() : QString();
  if (output.isEmpty())
    output = QFileDialog::getExistingDirectory(
        this,
        all ? "选择解包输出目录" : "选择提取文件的保存路径（独立空目录）");
  if (!continueTask(generation))
    return;
  if (output.isEmpty()) {
    endTask(false, "用户取消了输出目录选择");
    return;
  }
  const QDir outputDirectory(output);
  // The field is updated to the actual result directory after extraction.
  // Repeating Unpack must use a sibling, not append /images to that result.
  const bool previousOutput = !m_payloadOutput.isEmpty() &&
      outputDirectory.absolutePath().compare(QDir(m_payloadOutput).absolutePath(),
                                             Qt::CaseInsensitive) == 0;
  m_payloadOutput =
      all && !previousOutput &&
              outputDirectory.dirName().compare("images", Qt::CaseInsensitive) != 0
          ? outputDirectory.filePath("images")
          : output;
  QUrl url(m_payloadSource);
  if (url.scheme() == "https" || url.scheme() == "http") {
    if (!OugaRomService::safeUrl(url)) {
      endTask(false, "无效或不安全的下载地址");
      return;
    }
    log("开始云提取：使用 HTTP Range 按需读取远程 Payload，不下载完整全量包");
    preparePayloadSource();
  } else
    preparePayloadSource();
}
void OugaFlashWindow::preparePayloadSource() {
  const quint64 generation = m_generation;
  if (!continueTask(generation))
    return;
  const QUrl sourceUrl(m_payloadSource);
  if (!m_unpackPayload || sourceUrl.scheme() == "https" ||
      sourceUrl.scheme() == "http") {
    startPayloadPreparation();
    return;
  }
  log("正在判断刷机包对应的机型...");
  m_task = Task::PayloadInspect;
  updateBusy();
  auto watcher = new QFutureWatcher<QString>(this);
  connect(watcher, &QFutureWatcher<QString>::finished, this,
          [this, watcher, generation] {
    const QString model = watcher->result();
    watcher->deleteLater();
    if (!continueTask(generation))
      return;
    if (model.isEmpty()) {
      log("解析刷机包对应机型失败，跳过解析步骤...");
      startPayloadPreparation();
      return;
    }
    log("刷机包对应的机型为" + model + "...");
    log("刷错包会导致设备黑砖，5秒后开始解包...");
    m_task = Task::PayloadModelWait;
    m_progress->setProperty("rate", "5秒后开始解包...");
    m_progress->update();
    updateBusy();
    // Reference warning delay, without sleeping/blocking the GUI thread.
    // The generation guard also invalidates a cancelled task's timer.
    QTimer::singleShot(5000, Qt::PreciseTimer, this, [this, generation] {
      if (continueTask(generation))
        startPayloadPreparation();
    });
  });
  const QString source = m_payloadSource;
  watcher->setFuture(QtConcurrent::run([source] {
    return OugaPackage::payloadDeviceModel(source);
  }));
}
void OugaFlashWindow::startPayloadPreparation() {
  if (!continueTask(m_generation))
    return;
  log(m_unpackPayload ? "开始解包，输出将实时显示在日志窗口中。"
                      : m_extractNames.isEmpty() ? "开始提取镜像..."
                                               : "开始提取分区: " + m_extractNames.join(", "));
  const QUrl sourceUrl(m_payloadSource);
  const bool remote = sourceUrl.scheme() == "https" || sourceUrl.scheme() == "http";
  log("源文件: " + (remote ? sourceUrl.toDisplayString(QUrl::RemoveQuery |
      QUrl::RemoveFragment | QUrl::RemoveUserInfo) : m_payloadSource));
  log("输出目录: " + m_payloadOutput);
  runPayload();
}
void OugaFlashWindow::extractPayloadArchive() {
  const quint64 generation = m_generation;
  {
    QString sevenZip = requireTool("7z", "7z.exe");
    if (!continueTask(generation))
      return;
    if (sevenZip.isEmpty()) {
      endTask(false, "未配置7z，无法读取全量包ZIP");
      return;
    }
    m_archiveRoot = uniqueWork(QFileInfo(m_payloadOutput).absolutePath(),
                               "ouga-payload-source");
    m_task = Task::PayloadArchive;
    m_progress->setValue(0);
    m_progress->setProperty("rate", "解压中...");
    updateBusy();
    m_prepare->extractArchive(sevenZip, m_payloadSource, m_archiveRoot, false);
  }
}
void OugaFlashWindow::runPayload() {
  const quint64 generation = m_generation;
  if (!continueTask(generation))
    return;
  const QUrl sourceUrl(m_payloadSource);
  if (sourceUrl.scheme() == "https" || sourceUrl.scheme() == "http") {
    if (m_unpackPayload) {
      const QString output = availablePayloadOutput(m_payloadOutput);
      if (output != m_payloadOutput)
        log("输出目录已有文件，原文件保留；本次解包输出目录: " + output);
      m_payloadOutput = output;
    }
    m_task = Task::PayloadExtract;
    m_payloadLogBlocks.clear();
    m_progress->setValue(0);
    m_progress->setProperty("rate", "云提取中...");
    updateBusy();
    m_prepare->payloadUrl(sourceUrl, m_payloadOutput, m_extractNames);
    return;
  }
  struct Inspection {
    QString error, output;
    QStringList selected, missing;
    bool archive = false, delta = false, native = false;
  };
  // ZIP lookup, protobuf parsing and extent sorting are all file/CPU work.
  // Keep the task alive until its worker returns, including after Stop.
  m_task = Task::PayloadInspect;
  m_progress->setProperty("rate", "读取分区信息...");
  m_progress->update();
  updateBusy();
  auto watcher = new QFutureWatcher<Inspection>(this);
  connect(watcher, &QFutureWatcher<Inspection>::finished, this,
          [this, watcher, generation] {
    const auto result = watcher->result();
    watcher->deleteLater();
    if (!continueTask(generation))
      return;
    if (!result.error.isEmpty()) {
      endTask(false, result.error);
      return;
    }
    if (result.output != m_payloadOutput) {
      m_payloadOutput = result.output;
      log("输出目录已有文件，原文件保留；本次解包输出目录: " + m_payloadOutput);
    }
    for (const QString &name : result.missing)
      log("警告：未找到分区 '" + name + "'，该ROM可能不包含此分区");
    m_extractNames = result.selected;
    if (result.archive) {
      extractPayloadArchive();
      return;
    }
    QString tool, oldDirectory;
    if (!result.native) {
      if (result.delta) {
        oldDirectory = QFileDialog::getExistingDirectory(
            this, "增量Payload：选择匹配的旧镜像目录");
        if (!continueTask(generation))
          return;
        if (oldDirectory.isEmpty()) {
          endTask(false, "增量Payload缺少旧镜像，拒绝提取");
          return;
        }
      }
      tool = requireTool("payload", "Payload工具",
                         ResourceExtractor::getResourcePath() + "/payload-dumper-go.exe");
      if (!continueTask(generation))
        return;
      if (tool.isEmpty()) {
        endTask(false, "Payload工具不可用");
        return;
      }
    }
    m_task = Task::PayloadExtract;
    m_payloadLogBlocks.clear();
    m_progress->setValue(0);
    m_progress->setProperty("rate", m_unpackPayload ? "解包中..." : "提取中...");
    updateBusy();
    m_prepare->payload(tool, m_payloadSource, m_payloadOutput, m_extractNames,
                       oldDirectory);
  });
  const QString source = m_payloadSource;
  const QStringList requested = m_extractNames;
  const QString preferredOutput = m_payloadOutput;
  const bool unpack = m_unpackPayload;
  watcher->setFuture(QtConcurrent::run([source, requested, preferredOutput, unpack] {
    Inspection result;
    result.output = unpack ? availablePayloadOutput(preferredOutput) : preferredOutput;
    result.selected = requested;
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) {
      result.error = "源文件无法读取";
      return result;
    }
    const QByteArray magic = file.read(4);
    file.close();
    if (magic.startsWith("PK") ||
        QFileInfo(source).suffix().compare("zip", Qt::CaseInsensitive) == 0) {
      quint64 offset = 0, size = 0;
      if (OugaPayloadExtractor::locate(source, &offset, &size) !=
          OugaPayloadExtractor::Zip::Stored) {
        result.archive = true;
        return result;
      }
    }
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    if (!OugaPackage::payloadManifest(source, &entries, &delta, &result.error,
                                      &layout))
      return result;
    if (!requested.isEmpty()) {
      QSet<QString> available;
      for (const auto &entry : entries)
        available.insert(entry.name);
      result.selected.clear();
      for (const QString &name : requested)
        if (available.contains(name))
          result.selected << name;
        else
          result.missing << name;
      if (result.selected.isEmpty()) {
        result.error = "Payload中没有所请求分区";
        return result;
      }
    }
    // An unselected delta partition must not require a baseline.
    for (const auto &entry : entries)
      if (result.selected.isEmpty() || result.selected.contains(entry.name))
        result.delta |= entry.requiresOldImage;
    result.native = !result.delta &&
        OugaPayloadExtractor::supported(entries, result.selected, layout);
    // The external tool only accepts a plain payload.bin.
    result.archive = !result.native && layout.base != 0;
    return result;
  }));
}
void OugaFlashWindow::preparationFinished(bool success,
                                          const QString &message) {
  if (m_task == Task::None)
    return;
  // Successful Payload stages have the reference-style messages above; keep
  // validation diagnostics on failures without adding duplicate success lines.
  if (!success || (m_task != Task::PayloadArchive && m_task != Task::PayloadExtract))
    log(message);
  if (!success || m_stopRequested) {
    endTask(false,
            m_stopRequested ? "用户已请求停止；准备输出予以保留" : message);
    return;
  }
  const Task completed = m_task;
  const quint64 generation = m_generation;
  QTimer::singleShot(0, this, [this, completed, generation] {
    if (generation != m_generation)
      return;
    if (m_stopRequested) {
      endTask(false, "用户已请求停止");
      return;
    }
    if (completed == Task::PayloadArchive) {
      QStringList candidates;
      QDirIterator it(m_archiveRoot, {"payload.bin"}, QDir::Files,
                      QDirIterator::Subdirectories);
      while (it.hasNext())
        candidates << it.next();
      if (candidates.size() != 1) {
        endTask(false, candidates.isEmpty()
                           ? "ZIP中没有payload.bin"
                           : "ZIP中有多个payload.bin，请消除歧义");
        return;
      }
      m_payloadSource = candidates.first();
      runPayload();
    } else if (completed == Task::RescueArchive) {
      m_pages[1].fb->setChecked(true);
      m_requestedMode = FlashMode::AfterSalesBootloader;
      prepareFlash();
    } else if (completed == Task::ArbDiscover) {
      if (m_serials.isEmpty()) {
        endTask(false, "没有已授权ADB设备；Fastboot不能可靠回读xbl_config");
        return;
      }
      bool accepted = true;
      QString serial =
          m_serials.size() == 1
              ? m_serials.first()
              : QInputDialog::getItem(this, "选择ARB检测设备",
                                      "仅回读所选已授权设备的当前槽镜像：",
                                      m_serials, 0, false, &accepted);
      if (!continueTask(generation))
        return;
      if (!accepted || serial.isEmpty()) {
        endTask(false, "用户取消ADB设备选择");
        return;
      }
      QString output = QFileDialog::getSaveFileName(
          this, "保存当前槽xbl_config（独立新文件，不自动删除）",
          "xbl_config-current.img", "镜像 (*.img)");
      if (!continueTask(generation))
        return;
      if (output.isEmpty()) {
        endTask(false, "用户取消镜像保存");
        return;
      }
      m_currentArb.clear();
      m_currentArbSerial = serial;
      m_task = Task::Arb;
      m_prepare->readCurrentArb(m_adbTool, serial, output);
    } else if (completed == Task::Super)
      discoverDevice();
    else {
      if (completed == Task::PayloadExtract)
        m_progress->setValue(100);
      endTask(true, completed == Task::Arb
                        ? "镜像索引检测完成；不代表完整硬件熔断状态或整包安全"
                        : "文件已准备；尚未写入设备");
    }
  });
}
void OugaFlashWindow::networkFinished(bool success, const QString &message) {
  if (m_task == Task::RescueSelection)
    return;
  if (m_task != Task::RescueDownload)
    return;
  log(message);
  if (!success || m_stopRequested || m_downloaded.isEmpty()) {
    endTask(false, m_stopRequested ? "下载已取消，断点文件保留" : message);
    return;
  }
  const quint64 generation = m_generation;
  QTimer::singleShot(0, this, [this, generation] {
    if (!continueTask(generation))
      return;
    QString tool = requireTool("7z", "7z.exe");
    if (!continueTask(generation))
      return;
    if (tool.isEmpty()) {
      endTask(false, "下载包已保留；未配置7z，无法解压");
      return;
    }
    QString output =
        QFileDialog::getExistingDirectory(this, "选择售后包独立空解压目录");
    if (!continueTask(generation))
      return;
    if (output.isEmpty()) {
      endTask(false, "下载包已保留，用户取消解压");
      return;
    }
    m_task = Task::RescueArchive;
    m_progress->setValue(0);
    m_progress->setProperty("rate", "解压中...");
    m_prepare->extractArchive(tool, m_downloaded, output);
  });
}

void OugaFlashWindow::startFlash(bool repair) {
  if (isBusy())
    return;
  if (!repair && m_page && m_pages[1].rescue->isChecked()) {
    rescueDialog();
    return;
  }
  Page &page = m_pages[m_page];
  if (!m_page && !repair) {
    QString error;
    if (page.images.isEmpty())
      error = "分区表为空，请先选择解包完成的镜像文件夹后再开始线刷.";
    else {
      bool selected = false, valid = false, unpacked = false;
      for (const Partition &image : page.images) {
        if (!image.selected) continue;
        selected = true;
        const QFileInfo file(image.path.trimmed());
        unpacked |= file.fileName().compare("payload.bin", Qt::CaseInsensitive) == 0 ||
                    file.suffix().compare("zip", Qt::CaseInsensitive) == 0;
        valid |= !image.path.trimmed().isEmpty() && !image.path.contains("(缺失)", Qt::CaseInsensitive) && file.exists();
      }
      if (!selected) error = "分区表中没有已勾选的镜像文件，请先勾选需要刷写的分区.";
      else if (unpacked) error = "检测到未解包的Payload.bin或全量包Zip文件，请先解包Payload并加载镜像分区后再开始线刷.";
      else if (!valid) error = "分区表中没有已勾选且文件有效的镜像，请重新选择解包完成的镜像文件夹.";
    }
    if (!error.isEmpty()) { log(error); return; }
  }
  if (!repair && (page.images.isEmpty() || page.directory.isEmpty())) {
    log("错误：请先选择并加载有效的刷写文件夹");
    return;
  }
  if (!repair && QDir::cleanPath(page.folder->text().trimmed()) !=
      QDir::cleanPath(page.directory)) {
    log("错误：目录输入已改变，请先完成重新扫描，不使用旧分区表刷写");
    return;
  }
  if (repair)
    m_requestedMode = FlashMode::RepairFastbootd;
  else if (m_page) {
    if (!page.fb->isChecked() && !page.fbd->isChecked()) {
      log("错误：请选择FBD模式、FB模式或自动救砖模式");
      return;
    }
    m_requestedMode = page.fb->isChecked() ? FlashMode::AfterSalesBootloader
                                           : FlashMode::AfterSalesFastbootd;
  } else
    m_requestedMode = page.ab->isChecked()        ? FlashMode::BothSlots
                      : page.force->isChecked()   ? FlashMode::Force
                      : page.onlyFbd->isChecked() ? FlashMode::OnlyFastbootd
                                                  : FlashMode::Normal;
  ++m_generation;
  m_task = Task::Discover;
  m_stopRequested = false;
  m_selectedTargetSlot.clear();
  m_device = Device();
  m_plan = Plan();
  m_fullSession = !m_page && !repair;
  m_flashTask = true;
  m_fullImages.clear();
  m_flashCancelled = false;
  m_restoreMonitoring = m_monitoringEnabled && m_monitoringEnabled();
  if (m_fullSession) {
    configureService();
    m_service->beginFlashSession(m_requestedMode, page.directory);
    setExecutionOverlay(true);
  }
  resetFlashProgress();
  if (repair) {
    log("开始修复FastbootD...");
    log("此功能用于无法从Fastboot模式重启到FastbootD模式的情况，需要使用和变砖前系统版本一致的全量包进行修复，若不知道变砖前的系统版本，可使用快捷云提取功能.");
  }
  updateBusy();
  prepareFlash();
}
void OugaFlashWindow::prepareFlash() {
  const quint64 generation = m_generation;
  if (!continueTask(generation))
    return;
  m_flashTask = true;
  QString error;
  if (m_fullSession) flashLogStart("委托主页停止异步设备检测");
  if (!DeviceOperationLease::acquire(m_service, &error, DeviceOperationLease::OperationKind::Fastboot)) {
    if (m_fullSession) flashLogFinish(false);
    endTask(false, error);
    return;
  }
  if (m_fullSession) flashLogFinish(true);
  m_session = true;
  if (m_requestedMode == FlashMode::BothSlots) {
    m_selectedTargetSlot = selectTargetSlot();
    if (!continueTask(generation)) return;
    if (m_selectedTargetSlot.isEmpty()) {
      log("用户取消了操作");
      m_flashCancelled = true;
      endTask(false, {});
      return;
    }
    log("用户选择的启动槽位：" + m_selectedTargetSlot.toUpper());
  }
  if (m_fullSession && !prepareFullImages()) return;
  const bool repair = m_requestedMode == FlashMode::RepairFastbootd;
  QString fastboot = repair ? toolPath("fastboot", ResourceExtractor::getFastbootPath())
                           : requireTool("fastboot", "fastboot.exe", ResourceExtractor::getFastbootPath());
  if (!continueTask(generation))
    return;
  if (fastboot.isEmpty() || (repair && !QFileInfo(fastboot).isFile())) {
    if (repair) log("错误: 未找到fastboot.exe文件");
    endTask(false, repair ? QString() : QString("Fastboot工具不可用"));
    return;
  }
  configureService();
  if (m_requestedMode == FlashMode::AfterSalesBootloader) {
    const QString directory = m_pages[m_page].directory;
    if (!QFileInfo(QDir(directory).filePath("violet")).isFile()) {
      QString tool = requireTool("lpmake", "lpmake.exe");
      if (!continueTask(generation)) return;
      if (tool.isEmpty()) {
        endTask(false, "lpmake不可用，不能生成Super");
        return;
      }
      const QString output = QDir(directory).filePath("IMAGES");
      m_task = Task::Super;
      m_progress->setProperty("rate", "生成Super...");
      updateBusy();
      m_prepare->makeSuper(tool, directory, output, true);
      return;
    }
    log("检测到刷机包已合并，跳过制作步骤...");
  }
  discoverDevice();
}
void OugaFlashWindow::discoverDevice() {
  if (m_stopRequested) {
    endTask(false, "已取消设备读取");
    return;
  }
  m_task = Task::Discover;
  m_serials.clear();
  updateBusy();
  m_service->discover(m_preferredSerial ? m_preferredSerial() : QString(), initialConnectionMode(m_requestedMode),
                      m_requestedMode == FlashMode::RepairFastbootd);
}
void OugaFlashWindow::serviceFinished(bool success, const QString &message) {
  if (m_task == Task::None)
    return;
  if (m_task == Task::Execute) {
    endTask(success && !m_stopRequested, message);
    return;
  }
  if (!m_fullSession && m_requestedMode != FlashMode::RepairFastbootd) log(message);
  if (!success || m_stopRequested) {
    endTask(false,
            m_stopRequested ? "已在命令边界停止；已写内容不会回滚" : message);
    return;
  }
  const Task completed = m_task;
  if (completed == Task::Execute) {
    endTask(true, message);
    return;
  }
  QString error;
  if (!DeviceOperationLease::acquire(m_service, &error, DeviceOperationLease::OperationKind::Fastboot)) {
    endTask(false, error);
    return;
  }
  m_session = true;
  const quint64 generation = m_generation;
  QTimer::singleShot(0, this, [this, completed, generation] {
    if (generation != m_generation)
      return;
    if (m_stopRequested) {
      endTask(false, "用户取消后续步骤");
      return;
    }
    if (completed == Task::Discover) {
      if (m_serials.isEmpty()) {
        endTask(false, "没有检测到Fastboot设备，请连接设备后重试");
        return;
      }
      const QString serial = m_serials.first();
      m_task = Task::Probe;
      m_service->probe(serial, !m_page && m_requestedMode != FlashMode::RepairFastbootd,
                       initialConnectionMode(m_requestedMode), false,
                       m_requestedMode == FlashMode::RepairFastbootd);
      return;
    }
    if (completed == Task::PartitionTable || completed == Task::Slot) {
      if (completed == Task::Slot && m_requestedMode == FlashMode::BothSlots)
        log("设备当前启动槽位：" + m_device.slot.toUpper() + "槽");
      buildAndExecute();
      return;
    }
    if (completed != Task::Probe && completed != Task::Switch) {
      endTask(false, "意外的设备准备状态，拒绝继续");
      return;
    }
    const bool userspace = startsInFastbootd(m_requestedMode);
    const bool independent = m_page || m_requestedMode == FlashMode::RepairFastbootd;
    if (!independent) {
      log("设备解锁状态..." + QString(!m_device.unlockKnown ? "检测失败" : m_device.unlocked ? "已解锁" : "未解锁"));
      if (!m_device.unlockKnown || !m_device.unlocked) {
        log(!m_device.unlockKnown ? "设备Fastboot通信链路堵塞，为了防止变砖，请重新插拔数据线或更换USB接口后重试."
                                 : "请将BL锁解开后再尝试刷入!!!");
        endTask(false, {});
        return;
      }
      const bool slotKnown = m_device.slot == "a" || m_device.slot == "b";
      log("设备当前启动槽位：" + (slotKnown ? m_device.slot.toUpper() + "槽" : "未知槽位"));
      if (!slotKnown) {
        log("为了本次的刷写安全，请确保你的设备为A/B槽位设备，不支持非A/B槽位设备，如果你的设备为A/B槽位设备却出现此报错，请检查数据线或连接接口后重试.");
        endTask(false, {});
        return;
      }
      if (completed == Task::Probe)
        log("设备是否处于FastbootD模式..." + QString(m_device.userspace ? "是" : "否"));
      if (m_requestedMode == FlashMode::OnlyFastbootd && !m_device.userspace) {
        log("仅FastbootD线刷要求设备已进入FastbootD模式.");
        endTask(false, {});
        return;
      }
    }
    if (!m_device.modeKnown) {
      endTask(false, "无法确定 Fastboot/FastbootD 模式");
      return;
    }
    if (m_device.userspace != userspace) {
      if (completed == Task::Switch) {
        endTask(false, "模式准备结果与请求不符，拒绝继续");
        return;
      }
      m_task = Task::Switch;
      m_service->prepareMode(m_device.serial, userspace);
      return;
    }
    if (!independent) {
      m_task = Task::PartitionTable;
      m_service->readPartitionTable(m_device);
    } else {
      buildAndExecute();
    }
  });
}
void OugaFlashWindow::buildAndExecute() {
  const quint64 taskGeneration = m_generation;
  if (!continueTask(taskGeneration))
    return;
  Page &page = m_pages[m_page];
  if (!m_page && m_requestedMode != FlashMode::RepairFastbootd && m_task != Task::Slot) {
    if (!validateProcessorFeatures()) return;
    if (m_validateOn->isChecked()) {
      QString error;
      if (!OugaFlashPlanner::compatibleTable(m_fullImages, m_device, &error)) {
        endTask(false, error);
        return;
      }
      log("分区表效验通过，固件包与设备分区表匹配.");
    }
    m_task = Task::Slot;
    m_service->resolveFullSlot(m_device, m_requestedMode == FlashMode::Normal);
    return;
  }
  QVector<Partition> planImages = m_fullSession ? m_fullImages : page.images;
  if (m_requestedMode == FlashMode::RepairFastbootd) {
    const QString directory = page.folder->text().trimmed();
    if (directory.isEmpty()) {
      log(m_page ? "错误: 请先选择售后散包文件夹..." : "错误: 请先选择解包好的镜像文件夹...");
      endTask(false, {});
      return;
    }
    if (!QFileInfo(directory).isDir()) {
      log("错误: 选择的文件夹路径不存在，请重新选择");
      endTask(false, {});
      return;
    }
    planImages = OugaPackage::repairSources(directory,
        QDir::cleanPath(directory) == QDir::cleanPath(page.directory) ? page.images : QVector<Partition>(), m_page != 0);
    const bool lk = std::any_of(planImages.cbegin(), planImages.cend(),
        [](const Partition &image) { return image.name == "lk"; });
    m_device.platform = lk ? Platform::MediaTek : Platform::Qualcomm;
  } else if (m_requestedMode == FlashMode::AfterSalesBootloader) {
    planImages = OugaPackage::saleBootloaderSources(page.directory);
    m_device.platform = QFileInfo(QDir(page.directory).filePath("IMAGES/lk.img")).exists()
        ? Platform::MediaTek : Platform::Qualcomm;
  }
  if (m_requestedMode == FlashMode::AfterSalesBootloader) {
    // The fixed super path is independent of the selected partition rows.
    const QString superPath = QDir(page.directory).filePath("IMAGES/super.img");
    Partition super;
    if (QFileInfo::exists(superPath)) {
      super.name = "super";
      super.path = superPath;
      super.bytes = super.expandedBytes = QFileInfo(superPath).size();
      for (int i = planImages.size() - 1; i >= 0; --i)
        if (baseName(planImages[i].name) == "super") planImages.removeAt(i);
      planImages << super;
    } else {
      // The mandatory source is independent of table selections.
      for (auto &image : planImages)
        if (baseName(image.name) == "super") image.selected = true;
    }
  }
  Options options;
  options.mode = m_requestedMode;
  options.clearData =
      options.mode != FlashMode::RepairFastbootd && page.wipe->isChecked();
  options.autoReboot =
      options.mode != FlashMode::RepairFastbootd && page.reboot->isChecked();
  options.validateTable = !m_page &&
                          options.mode != FlashMode::RepairFastbootd &&
                          m_validateOn->isChecked();
  options.targetSlot = m_selectedTargetSlot;
  options.packageDirectory = page.directory;
  if (m_device.platform == Platform::Qualcomm ||
      options.mode == FlashMode::AfterSalesBootloader ||
      options.mode == FlashMode::AfterSalesFastbootd) {
    const QString misc = auxiliaryImage("misc");
    if (QFileInfo::exists(misc)) {
      options.miscImage.name = "misc";
      options.miscImage.path = QFileInfo(misc).canonicalFilePath();
      options.miscImage.bytes = QFileInfo(misc).size();
      options.miscImage.expandedBytes = options.miscImage.bytes;
    }
  }
  QString error;
  if (!OugaFlashPlanner::build(planImages, m_device, options, &m_plan, &error)) {
    endTask(false, error);
    return;
  }
  m_task = Task::Execute;
  updateBusy();
  m_service->setLogContext(page.directory, m_log->toPlainText());
  m_service->execute(m_plan);
}

bool OugaFlashWindow::prepareFullImages() {
  for (Partition image : m_pages[m_page].images) {
    const QFileInfo file(image.path.trimmed());
    if (!image.selected || image.path.trimmed().isEmpty() ||
        image.path.contains("(缺失)", Qt::CaseInsensitive) || !file.exists()) continue;
    image.bytes = file.size();
    m_fullImages << image;
  }
  if (m_fullImages.isEmpty()) {
    endTask(false, "错误：分区表中没有已勾选且文件有效的镜像");
    return false;
  }
  if (needsAdditionalImages(m_requestedMode)) {
    QStringList missing;
    QVector<Partition> additional;
    for (const QString name : {"my_company", "my_preload"}) {
      const QString file = auxiliaryImage(name);
      if (!QFileInfo::exists(file)) {
        missing << "tmp\\" + name + ".img";
        continue;
      }
      Partition image;
      image.name = name;
      image.path = file;
      image.bytes = image.expandedBytes = QFileInfo(file).size();
      additional << image;
    }
    if (!missing.isEmpty()) {
      const QString mode = m_requestedMode == FlashMode::BothSlots ? "AB通刷"
          : m_requestedMode == FlashMode::Force ? "强力线刷" : "仅FBD线刷";
      endTask(false, mode + "必须额外刷写 " + missing.join(QChar(0x3001)) + "，文件缺失，已终止任务.");
      return false;
    }
    for (int i = m_fullImages.size() - 1; i >= 0; --i)
      if (baseName(m_fullImages[i].name) == "my_company" || baseName(m_fullImages[i].name) == "my_preload")
        m_fullImages.removeAt(i);
    m_fullImages += additional;
  }
  qint64 total = 0;
  for (const Partition &image : m_fullImages) {
    if (image.bytes > LLONG_MAX - total) { endTask(false, "刷写总大小溢出"); return false; }
    total += image.bytes;
  }
  if (total <= 0) { endTask(false, {}); return false; }
  return true;
}

bool OugaFlashWindow::validateProcessorFeatures() {
  const quint64 generation = m_generation;
  flashLogStart("校验刷写文件处理器类型");
  bool hasLk = false, hasXbl = false;
  for (const Partition &image : m_pages[m_page].images) {
    const QString path = image.path.trimmed();
    if (path.isEmpty() || path.contains("(缺失)", Qt::CaseInsensitive) || !QFileInfo::exists(path)) continue;
    const QString name = baseName(image.name), file = baseName(QFileInfo(path).fileName());
    hasLk |= name == "lk" || file == "lk";
    hasXbl |= name == "xbl" || file == "xbl";
  }
  QString error;
  if (hasLk && hasXbl)
    error = "已安全终止任务，用户选择的刷写文件中同时包含联发科特征文件lk和高通骁龙特征文件xbl，请使用正确的刷写文件.";
  else if (m_device.platform == Platform::Qualcomm && hasLk)
    error = "已安全终止任务，设备分区表检测结果为高通骁龙（设备连接不稳定会误判），但刷写文件中无高通特征文件xbl，刷写文件与设备处理器不匹配，若确定刷写文件与设备匹配，请检查数据线或连接接口后重试.";
  else if (m_device.platform == Platform::MediaTek && hasXbl)
    error = "已安全终止任务，设备分区表检测结果为联发科（设备连接不稳定会误判），但刷写文件中无联发科特征文件lk，刷写文件与设备处理器不匹配，若确定刷写文件与设备匹配，请检查数据线或连接接口后重试.";
  if (!error.isEmpty()) {
    flashLogFinish(false);
    log(error);
    endTask(false, {});
    return false;
  }
  if (!hasLk && !hasXbl) {
    flashLogFinish(false);
    log("已安全终止任务，用户选择的刷写文件中不包含联发科特征文件lk和高通特征文件xbl，刷机包不完整.");
    const bool accepted = confirmIncompletePackage();
    if (!continueTask(generation)) return false;
    if (!accepted) { endTask(false, {}); return false; }
    log("用户已确认继续刷入，将继续使用设备分区表检测到的处理器类型.");
  } else {
    flashLogFinish(true);
  }
  log("设备处理器：" + QString(m_device.platform == Platform::MediaTek ? "联发科" : "高通骁龙"));
  return true;
}

void OugaFlashWindow::deviceWaitTimedOut(const QString &title, int timeoutSeconds) {
  if (m_waitPromptOpen || m_task == Task::None || !m_service->busy() ||
      !m_service->waitPaused())
    return;
  if (isMinimized()) showNormal();
  raise();
  activateWindow();
  m_waitPromptOpen = true;
  const bool resume = confirmWaitTimeout(title, timeoutSeconds);
  m_waitPromptOpen = false;
  if (!m_service->busy() || !m_service->waitPaused())
    return;
  if (m_stopRequested) {
    requestStop();
    return;
  }
  if (resume) m_service->resumeDeviceWait();
  else requestStop();
}

void OugaFlashWindow::requestStop() {
  if (!isBusy()) { log("当前无可停止的任务"); return; }
  if (m_stopRequested) {
    if (m_service->busy()) m_service->requestStop();
    else log("已收到停止请求，将在当前分区刷入完成后结束任务");
    return;
  }
  m_stopRequested = true;
  updateBusy();
  if (m_service->busy()) {
    m_service->requestStop();
    return;
  }
  log("已请求停止，将在 当前分区 刷入完成后终止后续分区任务");
  if (m_prepare->busy()) m_prepare->cancel();
  else if (m_rom->busy()) m_rom->cancel();
  else if (m_task != Task::PathCheck && m_task != Task::PayloadInspect && m_task != Task::Arb)
    endTask(false, "任务已按用户请求停止.");
}
