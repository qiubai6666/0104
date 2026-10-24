#include "processmanager.h"
#include "payloadwindow.h"
#include "resourceextractor.h"
#include "uihelper.h"
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QGuiApplication>
#include <QDesktopServices>
#include <QThread>
#include <QtConcurrent>
#include <QUrl>
#include <algorithm>
#include <atomic>
#include <memory>
#include "ougapackage.h"
#include "ougapayloadextractor.h"
#include "ougapayloadreader.h"

namespace {
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
QString s_outputRootOverride;
bool s_openOutput = true;
#endif

constexpr qint64 copyChunkSize = 1024 * 1024;
constexpr int maxErrorBytes = 64 * 1024;

struct LocalExpected {
    QHash<QString, QByteArray> hashes;
    QHash<QString, quint64> sizes;
    QStringList missing;
    bool parsed = false;
};

LocalExpected readLocalExpected(const QString &source, const QStringList &targets)
{
    LocalExpected expected;
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString error;
    if (!OugaPackage::payloadManifest(source, &entries, &delta, &error, &layout))
        return expected;
    expected.parsed = true;
    for (const QString &name : targets) {
        const auto it = std::find_if(entries.cbegin(), entries.cend(),
                                     [&name](const OugaPayloadEntry &entry) {
                                         return entry.name == name;
                                     });
        if (it == entries.cend()) {
            expected.missing << name;
            continue;
        }
        expected.hashes.insert(name, it->hash);
        expected.sizes.insert(name, it->size);
    }
    return expected;
}

bool validExpectedHashes(const QHash<QString, QByteArray> &hashes,
                         const QStringList &targets)
{
    for (const QString &name : targets) {
        if (hashes.value(name).size() != 32)
            return false;
    }
    return true;
}

PayloadExtractionResult commitStagedImages(
    const QString &stagingDir, const QString &outputPath, const QStringList &targets,
    const QHash<QString, QByteArray> &expectedHashes,
    const QHash<QString, quint64> &expectedSizes, bool verifyHashes,
    const QSharedPointer<PayloadTaskState> &state)
{
    PayloadExtractionResult result;
    QDir outDir(outputPath);
    for (int index = 0; index < targets.size(); ++index) {
        if (state->cancel.load()) {
            result.cancelled = true;
            result.uncommitted = targets.mid(index);
            return result;
        }
        const QString name = targets.at(index);
        const QString source = QDir(stagingDir).filePath(name + ".img");
        const QString target = outDir.filePath(name + ".img");
        const QFileInfo sourceInfo(source);
        if (!sourceInfo.exists() || !sourceInfo.isFile() || sourceInfo.isSymLink()) {
            result.error = QStringLiteral("提取工具未生成有效的 %1 镜像").arg(name);
            result.uncommitted = targets.mid(index);
            return result;
        }
        const QFileInfo targetInfo(target);
        if (targetInfo.exists() && (targetInfo.isSymLink() || !targetInfo.isFile())) {
            result.error = QStringLiteral("输出位置不是普通文件，拒绝替换：%1").arg(target);
            result.uncommitted = targets.mid(index);
            return result;
        }

        QFile input(source);
        if (!input.open(QIODevice::ReadOnly)) {
            result.error = QStringLiteral("无法读取暂存镜像：%1（%2）")
                               .arg(source, input.errorString());
            result.uncommitted = targets.mid(index);
            return result;
        }
        QSaveFile output(target);
        output.setDirectWriteFallback(false);
        if (!output.open(QIODevice::WriteOnly)) {
            result.error = QStringLiteral("无法安全写入 %1（%2）")
                               .arg(target, output.errorString());
            result.uncommitted = targets.mid(index);
            return result;
        }

        QCryptographicHash hasher(QCryptographicHash::Sha256);
        quint64 copied = 0;
        QString copyError;
        bool cancelled = false;
        while (true) {
            if (state->cancel.load()) {
                cancelled = true;
                break;
            }
            const QByteArray chunk = input.read(copyChunkSize);
            if (chunk.isEmpty()) {
                if (input.error() != QFileDevice::NoError)
                    copyError = input.errorString();
                break;
            }
            if (output.write(chunk) != chunk.size()) {
                copyError = output.errorString();
                break;
            }
            hasher.addData(chunk);
            copied += quint64(chunk.size());
        }
        if (cancelled) {
            output.cancelWriting();
            result.cancelled = true;
            result.uncommitted = targets.mid(index);
            return result;
        }
        if (!copyError.isEmpty()) {
            output.cancelWriting();
            result.error = QStringLiteral("写入 %1 失败：%2").arg(target, copyError);
            result.uncommitted = targets.mid(index);
            return result;
        }
        if (verifyHashes) {
            const QByteArray expected = expectedHashes.value(name);
            if (expected.size() != 32 || copied != expectedSizes.value(name) ||
                hasher.result() != expected) {
                output.cancelWriting();
                result.error = QStringLiteral(
                                   "新镜像校验失败：%1 的长度或 SHA-256 与源清单不一致，"
                                   "已保留旧文件")
                                   .arg(name);
                result.uncommitted = targets.mid(index);
                return result;
            }
        }
        if (!state->cancel.load())
            state->progress.store(99);
        if (!output.commit()) {
            result.error = QStringLiteral("无法安全替换 %1（%2）")
                               .arg(target, output.errorString());
            result.uncommitted = targets.mid(index);
            return result;
        }
        result.committed << name;
    }
    state->progress.store(100);
    return result;
}

PayloadExtractionResult runRemoteExtraction(
    const QUrl &url, const QStringList &targets, const QString &outputPath,
    const QSharedPointer<PayloadTaskState> &state)
{
    PayloadExtractionResult result;
    if (!QDir().mkpath(outputPath)) {
        result.error = QStringLiteral("无法创建输出目录");
        return result;
    }
    QTemporaryDir staging(outputPath + "/.payload-stage-XXXXXX");
    if (!staging.isValid()) {
        result.error = QStringLiteral("无法创建提取暂存目录");
        return result;
    }
    QString error;
    auto reader = OugaHttpRangeReader::create(url, &state->cancel, &error);
    if (!reader) {
        if (state->cancel.load())
            result.cancelled = true;
        else
            result.error = error;
        return result;
    }
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    if (!OugaPackage::payloadManifest(*reader, &entries, &delta, &error, &layout)) {
        result.error = error;
        return result;
    }
    if (delta) {
        result.error = QStringLiteral("远程增量 Payload 需要匹配的旧镜像，无法按需提取");
        return result;
    }

    QHash<QString, QByteArray> hashes;
    QHash<QString, quint64> sizes;
    QVector<OugaPayloadEntry> chosenEntries;
    QStringList missing;
    for (const QString &name : targets) {
        const auto it = std::find_if(entries.cbegin(), entries.cend(),
                                     [&name](const OugaPayloadEntry &entry) {
                                         return entry.name == name;
                                     });
        if (it == entries.cend()) {
            missing << name;
            continue;
        }
        hashes.insert(name, it->hash);
        sizes.insert(name, it->size);
    }
    if (!missing.isEmpty()) {
        result.error = QStringLiteral("Payload 中没有所请求的分区：%1")
                           .arg(missing.join(QStringLiteral(", ")));
        return result;
    }
    if (!OugaPayloadExtractor::supported(entries, targets, layout)) {
        result.error = QStringLiteral("远程 Payload 含不支持或无效的操作，无法流式提取");
        return result;
    }
    for (const auto &entry : entries) {
        if (targets.contains(entry.name))
            chosenEntries << entry;
    }

    OugaPayloadExtractor::Callbacks callbacks;
    callbacks.progress = [state](quint64 done, quint64 total) {
        state->determinate.store(true);
        const int percent = total
            ? int(qMin<quint64>(99, done * 100 / total))
            : 0;
        int previous = state->progress.load();
        while (percent > previous &&
               !state->progress.compare_exchange_weak(previous, percent)) {
        }
    };
    const int workers = qMax(1, QThread::idealThreadCount());
    const QString extractError = OugaPayloadExtractor::extract(
        reader, layout, chosenEntries, staging.path(), workers, state->cancel, callbacks);
    if (state->cancel.load()) {
        result.cancelled = true;
        result.uncommitted = targets;
        return result;
    }
    if (!extractError.isEmpty()) {
        result.error = extractError;
        return result;
    }
    return commitStagedImages(staging.path(), outputPath, targets, hashes, sizes,
                              true, state);
}

void setDeterminateProgress(const QSharedPointer<PayloadTaskState> &state, int value)
{
    state->determinate.store(true);
    int previous = state->progress.load();
    while (value > previous &&
           !state->progress.compare_exchange_weak(previous, value)) {
    }
}
}

PayloadWindow::PayloadWindow(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle("Payload 提取");
    if (!parentWidget()) {
        setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        UIHelper::applyFloatingSurface(this);
    } else {
        // 嵌入控制中心面板：作为普通子页翻页展示。
        setWindowFlags(Qt::Widget);
    }
    setupUI();
    if (!parentWidget()) adjustSize();
}

PayloadWindow::~PayloadWindow()
{
    requestCancellation();
    if (m_localProcess) {
        m_localProcess->disconnect(this);
        if (m_localProcess->state() != QProcess::NotRunning) {
            m_localProcess->kill();
            m_localProcess->waitForFinished(500);
        }
    }
    m_staging.clear();
}

#ifdef ORANGE_PAYLOAD_TEST_HOOKS
void PayloadWindow::setOutputRootForTest(const QString &path)
{
    s_outputRootOverride = path;
    s_openOutput = path.isEmpty();
}
#endif

void PayloadWindow::setupUI()
{
    QWidget *container = this;
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(UIHelper::DrawerHorizontalMargin, UIHelper::DrawerVerticalMargin,
                                   UIHelper::DrawerHorizontalMargin, UIHelper::DrawerVerticalMargin);
    mainLayout->setSpacing(6);
    if (isWindow()) {
        // 独立窗口保留页内标题；嵌入控制中心时面板头部已显示页标题。
        QLabel *titleLabel = new QLabel("Payload 分区提取", container);
        titleLabel->setStyleSheet("color:#2c3e50; background:transparent; font-size:17px; font-weight:normal;");
        mainLayout->addWidget(titleLabel);
        mainLayout->addSpacing(3);
    }
    // URL 输入
    QLabel *urlLabel = new QLabel("Payload 文件：", container);
    urlLabel->setStyleSheet("QLabel { color: #2c3e50; background: transparent; font-size: 13px; }");
    mainLayout->addWidget(urlLabel);

    urlEdit = new QLineEdit(container);
    urlEdit->setObjectName("PayloadUrlEdit");
    urlEdit->setPlaceholderText("粘贴 payload.bin 或 OTA ZIP 文件路径");
    urlEdit->setMinimumHeight(34);
    urlEdit->setStyleSheet(R"(
        QLineEdit {
            padding: 6px 10px;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 12px;
            background-color: #F7FAFD;
            color: #2c3e50;
        }
        QLineEdit:focus {
            border: 1px solid #83AECA;
            background-color: #FFFFFF;
        }
    )");
    mainLayout->addWidget(urlEdit);

    // 提取镜像：boot / init_boot 可任意勾选（支持双选），并可自定义分区名。
    QLabel *imageLabel = new QLabel("提取镜像：", container);
    imageLabel->setStyleSheet("QLabel { color: #2c3e50; background: transparent; font-size: 13px; }");
    mainLayout->addWidget(imageLabel);

    const QString checkStyle = QStringLiteral(
        "QCheckBox { color:#2c3e50; background:transparent; font-size:12.5px; spacing:6px; }"
        "QCheckBox::indicator { width:16px; height:16px; border:1.5px solid #B9C6D2;"
        "border-radius:4px; background:#FFFFFF; }"
        "QCheckBox::indicator:hover { border-color:#2F80ED; }"
        "QCheckBox::indicator:checked { background:#2F80ED; border-color:#2F80ED; }");
    QHBoxLayout *checkRow = new QHBoxLayout();
    checkRow->setSpacing(16);
    bootCheck = new QCheckBox("boot", container);
    bootCheck->setObjectName("PayloadBootCheck");
    bootCheck->setStyleSheet(checkStyle);
    bootCheck->setChecked(false);
    bootCheck->setCursor(Qt::PointingHandCursor);
    initBootCheck = new QCheckBox("init_boot", container);
    initBootCheck->setObjectName("PayloadInitBootCheck");
    initBootCheck->setStyleSheet(checkStyle);
    initBootCheck->setChecked(false);
    initBootCheck->setCursor(Qt::PointingHandCursor);
    checkRow->addWidget(bootCheck);
    checkRow->addWidget(initBootCheck);
    checkRow->addStretch();
    mainLayout->addLayout(checkRow);

    // 自定义分区：支持英文逗号分隔的多个分区名。
    customEdit = new QLineEdit(container);
    customEdit->setObjectName("PayloadCustomPartitionsEdit");
    customEdit->setPlaceholderText("自定义分区名，多个用英文逗号分隔（如 vbmeta,dtbo）");
    customEdit->setMinimumHeight(34);
    customEdit->setStyleSheet(R"(
        QLineEdit {
            padding: 6px 10px;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 12px;
            background-color: #F7FAFD;
            color: #2c3e50;
        }
        QLineEdit:focus {
            border: 1px solid #83AECA;
            background-color: #FFFFFF;
        }
    )");
    mainLayout->addWidget(customEdit);

    // 提取进度
    progressBar = new QProgressBar(container);
    progressBar->setRange(0, 100);
    progressBar->setValue(0);
    progressBar->setTextVisible(true);
    progressBar->setFixedHeight(20);
    progressBar->setStyleSheet(R"(
        QProgressBar {
            background-color: #FFFFFF;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 11px;
            color: #2c3e50;
            text-align: center;
        }
        QProgressBar::chunk {
            background-color: #2F80ED;
            border-radius: 5px;
        }
    )");
    progressBar->hide();
    mainLayout->addWidget(progressBar);

    // 提示信息
    QLabel *infoLabel = new QLabel("输出路径：桌面/IMG 文件夹", container);
    infoLabel->setStyleSheet("QLabel { color: #647585; background: transparent; font-size: 11px; }");
    mainLayout->addWidget(infoLabel);

    mainLayout->addStretch();

    // 按钮：通栏两枚，取消为次级、提取为主操作
    QHBoxLayout *buttonLayout = new QHBoxLayout();
    buttonLayout->setSpacing(10);

    cancelButton = new QPushButton("取消", container);
    cancelButton->setObjectName("PayloadCancelButton");
    cancelButton->setFixedHeight(UIHelper::DrawerButtonHeight);
    cancelButton->setCursor(Qt::PointingHandCursor);
    cancelButton->setStyleSheet(R"(
        QPushButton {
            padding: 6px 12px;
            background-color: #F3F7FB;
            color: #2c3e50;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 13px;
            font-weight: normal;
        }
        QPushButton:hover {
            background-color: #EAF2F9;
        }
        QPushButton:pressed {
            background-color: #DEEAF5;
        }
        QPushButton:focus {
            border-color: #83AECA;
        }
    )");

    extractButton = new QPushButton("开始提取", container);
    extractButton->setObjectName("PayloadExtractButton");
    extractButton->setFixedHeight(UIHelper::DrawerButtonHeight);
    extractButton->setCursor(Qt::PointingHandCursor);
    extractButton->setStyleSheet(R"(
        QPushButton {
            padding: 6px 12px;
            background-color: #2F80ED;
            color: white;
            border: none;
            border-radius: 6px;
            font-size: 13px;
            font-weight: 600;
        }
        QPushButton:hover {
            background-color: #2A73D1;
        }
        QPushButton:pressed {
            background-color: #2465B8;
        }
        QPushButton:focus {
            outline: none;
        }
        QPushButton:disabled {
            background-color: #A9C7F1;
            color: white;
        }
    )");

    buttonLayout->addWidget(cancelButton, 1);
    buttonLayout->addWidget(extractButton, 1);

    mainLayout->addLayout(buttonLayout);

    m_watcher = new QFutureWatcher<PayloadExtractionResult>(this);
    m_progressTimer = new QTimer(this);
    m_progressTimer->setInterval(120);
    connect(m_progressTimer, &QTimer::timeout, this, &PayloadWindow::onProgressTick);
    connect(m_watcher, &QFutureWatcher<PayloadExtractionResult>::finished,
            this, &PayloadWindow::onTaskFinished);

    // 连接信号
    connect(extractButton, &QPushButton::clicked, this, &PayloadWindow::onExtractClicked);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
}

QString PayloadWindow::getOutputPath()
{
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
    if (!s_outputRootOverride.isEmpty()) {
        QDir().mkpath(s_outputRootOverride);
        return s_outputRootOverride;
    }
#endif
    // 获取桌面路径
    QString desktopPath = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    QString outputPath = desktopPath + "/IMG";

    // 创建 IMG 文件夹
    QDir dir;
    if (!dir.exists(outputPath)) {
        dir.mkpath(outputPath);
    }

    return outputPath;
}

void PayloadWindow::reject()
{
    requestCancellation();
    QDialog::reject();
}

void PayloadWindow::onExtractClicked()
{
    if (m_taskRunning)
        return;

    QString url = urlEdit->text().trimmed();

    if (url.isEmpty()) {
        QMessageBox::warning(this, "警告", "请输入 Payload 文件路径！");
        return;
    }

    // 收集提取目标：勾选的 boot / init_boot + 自定义分区名（支持双选与多分区）。
    QStringList targets;
    if (bootCheck->isChecked())
        targets << QStringLiteral("boot");
    if (initBootCheck->isChecked())
        targets << QStringLiteral("init_boot");
    const QStringList customNames =
        customEdit->text().split(QRegularExpression("[,，\\s]+"), Qt::SkipEmptyParts);
    for (QString name : customNames) {
        name = name.trimmed().toLower();
        if (name.isEmpty())
            continue;
        if (!QRegularExpression("^[a-z0-9_.-]+$").match(name).hasMatch()) {
            QMessageBox::warning(this, "警告",
                QString("自定义分区名无效：%1\n仅允许字母、数字、下划线、点和中划线。").arg(name));
            return;
        }
        targets << name;
    }
    targets.removeDuplicates();
    if (targets.isEmpty()) {
        QMessageBox::warning(this, "警告", "请至少勾选一个镜像或输入自定义分区名！");
        return;
    }

    // 远程链接：HTTP Range 流式云提取，不落盘完整文件。
    if (url.startsWith("http://", Qt::CaseInsensitive) ||
        url.startsWith("https://", Qt::CaseInsensitive)) {
        startRemoteExtraction(url, targets);
        return;
    }

    runExtractor(url, targets);
}

void PayloadWindow::beginTask()
{
    m_taskRunning = true;
    m_localFinishHandled = false;
    m_progressBuffer.clear();
    m_stderrTail.clear();
    m_state = QSharedPointer<PayloadTaskState>::create();
    extractButton->setEnabled(false);
    extractButton->setText("提取中...");
    cancelButton->setEnabled(true);
    progressBar->setRange(0, 100);
    progressBar->setValue(0);
    progressBar->show();
    m_progressTimer->start();
}

void PayloadWindow::completeTask(const PayloadExtractionResult &result)
{
    if (!m_taskRunning)
        return;
    m_taskRunning = false;
    m_progressTimer->stop();
    if (m_localProcess) {
        m_localProcess->disconnect(this);
        m_localProcess->deleteLater();
        m_localProcess = nullptr;
    }
    m_staging.clear();
    extractButton->setEnabled(true);
    extractButton->setText("开始提取");
    cancelButton->setEnabled(true);
    progressBar->setRange(0, 100);
    progressBar->setValue(0);
    progressBar->hide();

    if (result.cancelled) {
        if (!result.committed.isEmpty()) {
            QMessageBox::information(this, "已取消",
                QStringLiteral("提取已取消。以下镜像在取消前已完成安全替换：\n%1")
                    .arg(result.committed.join(QStringLiteral("\n"))));
        }
        return;
    }
    if (!result.error.isEmpty()) {
        QString detail = result.error;
        if (!result.uncommitted.isEmpty()) {
            detail += QStringLiteral("\n未替换的分区：%1")
                          .arg(result.uncommitted.join(QStringLiteral(", ")));
        }
        QMessageBox::critical(this, "错误", detail);
        return;
    }
    progressBar->show();
    progressBar->setValue(100);
    if (!result.warning.isEmpty())
        QMessageBox::warning(this, "提示", result.warning);
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
    if (s_openOutput)
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_outputPath));
    accept();
}

void PayloadWindow::requestCancellation()
{
    if (!m_taskRunning)
        return;
    if (m_state)
        m_state->cancel.store(true);
    if (m_localProcess && !m_localFinishHandled &&
        m_localProcess->state() != QProcess::NotRunning) {
        QProcess *process = m_localProcess;
        process->terminate();
        QTimer::singleShot(1000, process, [process] {
            if (process->state() != QProcess::NotRunning)
                process->kill();
        });
    }
}

void PayloadWindow::onProgressTick()
{
    if (!m_taskRunning || !m_state || !m_state->determinate.load())
        return;
    if (progressBar->maximum() == 0)
        progressBar->setRange(0, 100);
    const int value = m_state->progress.load();
    if (value > progressBar->value())
        progressBar->setValue(value);
}

void PayloadWindow::consumeProgressChunk(const QByteArray &chunk)
{
    if (!m_taskRunning)
        return;
    m_progressBuffer += chunk;
    if (m_progressBuffer.size() > 8192)
        m_progressBuffer = m_progressBuffer.right(8192);
    static const QRegularExpression percentPattern("(\\d+(?:\\.\\d+)?)\\s*%");
    QRegularExpressionMatchIterator it =
        percentPattern.globalMatch(QString::fromLocal8Bit(m_progressBuffer));
    while (it.hasNext()) {
        bool ok = false;
        const double value = it.next().captured(1).toDouble(&ok);
        if (!ok)
            continue;
        const int percent = qBound(0, qRound(value), 100);
        if (percent > progressBar->value())
            progressBar->setValue(percent);
    }
    const int lastPercent = m_progressBuffer.lastIndexOf('%');
    if (lastPercent >= 0)
        m_progressBuffer = m_progressBuffer.mid(lastPercent + 1);
}

void PayloadWindow::appendErrorOutput(const QByteArray &chunk)
{
    m_stderrTail += chunk;
    if (m_stderrTail.size() > maxErrorBytes)
        m_stderrTail = m_stderrTail.right(maxErrorBytes);
}

void PayloadWindow::startRemoteExtraction(const QString &url, const QStringList &targets)
{
    m_outputPath = getOutputPath();
    m_targets = targets;
    m_expectedHashes.clear();
    m_expectedSizes.clear();
    m_hasExpectedHashes = false;
    beginTask();
    // 读取远程 payload 清单阶段耗时不定，先显示繁忙态。
    progressBar->setRange(0, 0);
    const QUrl source(url);
    const QSharedPointer<PayloadTaskState> state = m_state;
    m_watcher->setFuture(QtConcurrent::run([source, targets, output = m_outputPath, state] {
        return runRemoteExtraction(source, targets, output, state);
    }));
}

void PayloadWindow::runExtractor(const QString &localPayloadFile, const QStringList &targets)
{
    const QString payloadTool =
        ResourceExtractor::getResourcePath() + "/payload-dumper-go.exe";
    if (!QFile::exists(payloadTool)) {
        QMessageBox::warning(this, "错误", "找不到 payload-dumper-go.exe 文件！");
        return;
    }

    m_outputPath = getOutputPath();
    m_targets = targets;
    const LocalExpected expected = readLocalExpected(localPayloadFile, targets);
    if (expected.parsed && !expected.missing.isEmpty()) {
        QMessageBox::warning(this, "警告",
            QStringLiteral("Payload 中没有所请求的分区：%1")
                .arg(expected.missing.join(QStringLiteral(", "))));
        return;
    }
    m_expectedHashes = expected.hashes;
    m_expectedSizes = expected.sizes;
    m_hasExpectedHashes =
        expected.parsed && validExpectedHashes(expected.hashes, targets);

    beginTask();
    m_staging = QSharedPointer<QTemporaryDir>::create(
        m_outputPath + "/.payload-stage-XXXXXX");
    if (!m_staging->isValid()) {
        PayloadExtractionResult failure;
        failure.error = QStringLiteral("无法创建提取暂存目录");
        completeTask(failure);
        return;
    }

    QProcess *process = ProcessManager::createProcess(this);
    m_localProcess = process;
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());

    QStringList args;
    // -p：仅提取所选分区（boot / init_boot / 自定义），避免全量解包。
    args << "--output" << m_staging->path();
    args << "-p" << targets.join(",");
    args << localPayloadFile;

    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process != m_localProcess)
            return;
        consumeProgressChunk(process->readAllStandardOutput());
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process != m_localProcess)
            return;
        const QByteArray chunk = process->readAllStandardError();
        appendErrorOutput(chunk);
        consumeProgressChunk(chunk);
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
        if (process != m_localProcess || m_localFinishHandled)
            return;
        if (error != QProcess::FailedToStart)
            return;
        m_localFinishHandled = true;
        m_localProcess = nullptr;
        PayloadExtractionResult failure;
        failure.error = QStringLiteral("无法启动提取工具：%1").arg(process->errorString());
        process->deleteLater();
        completeTask(failure);
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        if (process != m_localProcess || m_localFinishHandled)
            return;
        m_localFinishHandled = true;
        consumeProgressChunk(process->readAllStandardOutput());
        appendErrorOutput(process->readAllStandardError());
        finishLocalProcess(exitCode, exitStatus);
    });

    process->start(payloadTool, args);
}

void PayloadWindow::finishLocalProcess(int exitCode, QProcess::ExitStatus exitStatus)
{
    QProcess *process = m_localProcess;
    m_localProcess = nullptr;
    if (process)
        process->deleteLater();
    if (m_state && m_state->cancel.load()) {
        PayloadExtractionResult result;
        result.cancelled = true;
        result.uncommitted = m_targets;
        completeTask(result);
        return;
    }
    if (exitCode != 0 || exitStatus != QProcess::NormalExit) {
        PayloadExtractionResult result;
        result.error = QStringLiteral("提取工具失败（退出码 %1）").arg(exitCode);
        if (!m_stderrTail.trimmed().isEmpty())
            result.error += QStringLiteral("\n%1")
                                .arg(QString::fromLocal8Bit(m_stderrTail).trimmed());
        result.uncommitted = m_targets;
        completeTask(result);
        return;
    }
    startLocalCommit();
}

void PayloadWindow::startLocalCommit()
{
    const auto staging = m_staging;
    const QString stagingPath = staging->path();
    const QString outputPath = m_outputPath;
    const QStringList targets = m_targets;
    const QHash<QString, QByteArray> expectedHashes = m_expectedHashes;
    const QHash<QString, quint64> expectedSizes = m_expectedSizes;
    const bool verifyHashes = m_hasExpectedHashes;
    const QSharedPointer<PayloadTaskState> state = m_state;
    setDeterminateProgress(state, 0);
    m_watcher->setFuture(QtConcurrent::run(
        [staging, stagingPath, outputPath, targets, expectedHashes, expectedSizes,
         verifyHashes, state]() -> PayloadExtractionResult {
            Q_UNUSED(staging);
            PayloadExtractionResult result = commitStagedImages(
                stagingPath, outputPath, targets, expectedHashes, expectedSizes,
                verifyHashes, state);
            if (result.error.isEmpty() && !result.cancelled && !verifyHashes) {
                result.warning = QStringLiteral(
                    "已完成安全替换，但当前输入格式无法读取源清单，"
                    "未能核验镜像 SHA-256。");
            }
            return result;
        }));
}

void PayloadWindow::onTaskFinished()
{
    if (!m_taskRunning || !m_watcher->isFinished())
        return;
    completeTask(m_watcher->result());
}
