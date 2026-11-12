#include "processmanager.h"
#include "../app/apptheme.h"
#include "asyncprocess.h"
#include "payloadwindow.h"
#include "payload-zip-model.h"
#include <QListView>
#include "resourceextractor.h"
#include "uihelper.h"
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QGuiApplication>
#include <QDesktopServices>
#include <QThread>
#include <QtConcurrent>
#include <QUrl>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <utility>
#include "ougapackage.h"
#include "ougapayloadextractor.h"
#include "ougapayloadreader.h"

namespace {
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
QString s_outputRootOverride;
bool s_openOutput = true;
std::function<void()> s_localProbeHook;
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

PayloadExtractionResult prepareLocalSource(
    const QString &source, const QStringList &targets,
    const QSharedPointer<PayloadTaskState> &state, quint64 generation)
{
    PayloadExtractionResult result;
    result.generation = generation;
    if (state->cancel.load()) {
        result.cancelled = true;
        return result;
    }
    OugaLocalFileReader reader(source, nullptr);
    quint64 offset = 0, size = 0;
    if (reader.valid() && OugaPayloadExtractor::locate(reader, &offset, &size) ==
                              OugaPayloadExtractor::Zip::Other &&
        !state->cancel.load()) {
        if (OugaZipArchive::list(reader, &result.zipEntries) ==
                OugaZipArchive::List::Ok && !result.zipEntries.isEmpty())
            result.zipMode = true;
    }
    if (!result.zipMode && !targets.isEmpty() && !state->cancel.load()) {
        const LocalExpected expected = readLocalExpected(source, targets);
        result.manifestParsed = expected.parsed;
        result.expectedHashes = expected.hashes;
        result.expectedSizes = expected.sizes;
        result.missingPartitions = expected.missing;
    }
    result.cancelled = state->cancel.load();
    return result;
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
        // 没有可用的 payload.bin 时按 ZIP 目录列出条目；结构损坏的 ZIP
        // 仍保留原来的 payload 错误，避免把伪 ZIP 当成可下载包。
        QVector<OugaZipEntry> zipEntries;
        quint64 cdOffset = 0;
        QString zipError;
        if (OugaZipArchive::list(*reader, &zipEntries, &cdOffset, &zipError) ==
                OugaZipArchive::List::Ok &&
            !zipEntries.isEmpty()) {
            result.zipMode = true;
            result.zipEntries = zipEntries;
            return result;
        }
        result.error = error;
        return result;
    }
    if (delta) {
        result.error = QStringLiteral("远程增量 Payload 需要匹配的旧镜像，无法按需提取");
        return result;
    }
    if (targets.isEmpty()) {
        result.error = QStringLiteral("请至少勾选一个镜像或输入自定义分区名！");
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
        ProcessManager::disconnectBusiness(m_localProcess);
        if (m_localProcess->state() != QProcess::NotRunning) {
            // Retain the stage until the dumper has stopped writing to it.
            const auto staging = m_staging;
            connect(m_localProcess, &QObject::destroyed, qApp, [staging] {});
            AsyncProcess::dispose(m_localProcess);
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

void PayloadWindow::setLocalProbeHookForTest(std::function<void()> hook)
{
    s_localProbeHook = std::move(hook);
}
#endif

void PayloadWindow::setupUI()
{
    QWidget *container = this;
    mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(UIHelper::DrawerHorizontalMargin, UIHelper::DrawerVerticalMargin,
                                   UIHelper::DrawerHorizontalMargin, UIHelper::DrawerVerticalMargin);
    mainLayout->setSpacing(6);
    if (isWindow()) {
        // 独立窗口保留页内标题；嵌入控制中心时面板头部已显示页标题。
        QLabel *titleLabel = new QLabel("Payload 分区提取", container);
        titleLabel->setStyleSheet(AppTheme::style(QStringLiteral("color:${text}; background:transparent; font-size:17px; font-weight:normal;")));
        mainLayout->addWidget(titleLabel);
        mainLayout->addSpacing(3);
    }
    // URL 输入
    QLabel *urlLabel = new QLabel("Payload 文件：", container);
    urlLabel->setStyleSheet(AppTheme::style(QStringLiteral("QLabel { color: ${text}; background: transparent; font-size: 13px; }")));
    mainLayout->addWidget(urlLabel);

    urlEdit = new QLineEdit(container);
    urlEdit->setObjectName("PayloadUrlEdit");
    urlEdit->setPlaceholderText("粘贴 payload.bin 或 OTA ZIP 文件路径");
    urlEdit->setMinimumHeight(34);
    urlEdit->setStyleSheet(AppTheme::style(QStringLiteral(R"(
        QLineEdit {
            padding: 6px 10px;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 12px;
            background-color: #F7FAFD;
            color: ${text};
        }
        QLineEdit:focus {
            border: 1px solid #83AECA;
            background-color: #FFFFFF;
        }
    )")));
    mainLayout->addWidget(urlEdit);

    // 提取镜像：boot / init_boot 可任意勾选（支持双选），并可自定义分区名。
    // 整块作为 payload 模式区域，通用 ZIP 模式下整体隐藏。
    payloadSection = new QWidget(container);
    QVBoxLayout *payloadLayout = new QVBoxLayout(payloadSection);
    payloadLayout->setContentsMargins(0, 0, 0, 0);
    payloadLayout->setSpacing(6);
    QLabel *imageLabel = new QLabel("提取镜像：", payloadSection);
    imageLabel->setStyleSheet(AppTheme::style(QStringLiteral("QLabel { color: ${text}; background: transparent; font-size: 13px; }")));
    payloadLayout->addWidget(imageLabel);

    const QString checkStyle = AppTheme::style(QStringLiteral(
        "QCheckBox { color:${text}; background:transparent; font-size:12.5px; spacing:6px; }"
        "QCheckBox::indicator { width:16px; height:16px; border:1.5px solid #B9C6D2;"
        "border-radius:4px; background:#FFFFFF; }"
        "QCheckBox::indicator:hover { border-color:${accent}; }"
        "QCheckBox::indicator:checked { background:${accent}; border-color:${accent}; }"));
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
    payloadLayout->addLayout(checkRow);

    // 自定义分区：支持英文逗号分隔的多个分区名。
    customEdit = new QLineEdit(container);
    customEdit->setObjectName("PayloadCustomPartitionsEdit");
    customEdit->setPlaceholderText("自定义分区名，多个用英文逗号分隔（如 vbmeta,dtbo）");
    customEdit->setMinimumHeight(34);
    customEdit->setStyleSheet(AppTheme::style(QStringLiteral(R"(
        QLineEdit {
            padding: 6px 10px;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 12px;
            background-color: #F7FAFD;
            color: ${text};
        }
        QLineEdit:focus {
            border: 1px solid #83AECA;
            background-color: #FFFFFF;
        }
    )")));
    payloadLayout->addWidget(customEdit);
    mainLayout->addWidget(payloadSection);

    // 通用 ZIP 模式：无 payload.bin 时列出目录条目，勾选后按 Range 下载。
    zipPanel = new QWidget(container);
    zipPanel->setObjectName("PayloadZipPanel");
    QVBoxLayout *zipLayout = new QVBoxLayout(zipPanel);
    zipLayout->setContentsMargins(0, 0, 0, 0);
    zipLayout->setSpacing(6);

    QHBoxLayout *zipNoticeRow = new QHBoxLayout();
    zipNoticeRow->setSpacing(6);
    QLabel *zipTag = new QLabel("通用 ZIP", zipPanel);
    zipTag->setStyleSheet(
        AppTheme::style(QStringLiteral("QLabel { color:${accent}; background:#E8F1FD; border-radius:4px;"
        " padding:2px 5px; font-size:10px; font-weight:600; }")));
    zipNoticeLabel = new QLabel(zipPanel);
    zipNoticeLabel->setStyleSheet(
        AppTheme::style(QStringLiteral("QLabel { color:${subtle}; background:transparent; font-size:11px; }")));
    zipNoticeRow->addWidget(zipTag);
    zipNoticeRow->addWidget(zipNoticeLabel, 1);
    zipLayout->addLayout(zipNoticeRow);

    QFrame *zipListBox = new QFrame(zipPanel);
    zipListBox->setObjectName("PayloadZipListBox");
    zipListBox->setStyleSheet(
        "QFrame#PayloadZipListBox { background:#FFFFFF; border:1px solid #D0DEEB;"
        " border-radius:8px; }");
    QVBoxLayout *zipListLayout = new QVBoxLayout(zipListBox);
    zipListLayout->setContentsMargins(0, 0, 0, 0);
    zipListLayout->setSpacing(0);

    QWidget *zipHead = new QWidget(zipListBox);
    zipHead->setFixedHeight(26);
    QHBoxLayout *zipHeadLayout = new QHBoxLayout(zipHead);
    zipHeadLayout->setContentsMargins(9, 5, 9, 4);
    zipHeadLayout->setSpacing(10);
    QLabel *zipListTitle = new QLabel("ZIP 目录", zipHead);
    zipListTitle->setStyleSheet(
        AppTheme::style(QStringLiteral("QLabel { color:${subtle}; background:transparent; font-size:11px; }")));
    const QString zipLinkStyle = AppTheme::style(QStringLiteral(
        "QPushButton { background:transparent; border:none; color:${accent};"
        " font-size:11px; padding:0; }"
        "QPushButton:hover { color:#2A73D1; }"
        "QPushButton:pressed { color:#2465B8; }"
        "QPushButton:disabled { color:#A9C7F1; }"));
    zipSelectAllButton = new QPushButton("全选", zipHead);
    zipSelectAllButton->setObjectName("PayloadZipSelectAll");
    zipSelectAllButton->setEnabled(false);
    zipSelectAllButton->setStyleSheet(zipLinkStyle);
    zipSelectAllButton->setCursor(Qt::PointingHandCursor);
    zipClearButton = new QPushButton("清空", zipHead);
    zipClearButton->setObjectName("PayloadZipClear");
    zipClearButton->setEnabled(false);
    zipClearButton->setStyleSheet(zipLinkStyle);
    zipClearButton->setCursor(Qt::PointingHandCursor);
    zipHeadLayout->addWidget(zipListTitle);
    zipHeadLayout->addStretch(1);
    zipHeadLayout->addWidget(zipSelectAllButton);
    zipHeadLayout->addWidget(zipClearButton);
    zipListLayout->addWidget(zipHead);

    QFrame *zipDivider = new QFrame(zipListBox);
    zipDivider->setFixedHeight(1);
    zipDivider->setStyleSheet("background:#EDF3F8; border:none;");
    zipListLayout->addWidget(zipDivider);

    zipList = new QListView(zipListBox);
    zipList->setObjectName("PayloadZipList");
    zipList->setFrameShape(QFrame::NoFrame);
    zipList->setUniformItemSizes(true);
    zipList->setSelectionMode(QAbstractItemView::NoSelection);
    zipList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    zipList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    zipList->setResizeMode(QListView::Adjust);
    zipList->setMouseTracking(true);
    zipList->setCursor(Qt::PointingHandCursor);
    zipList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    zipList->setStyleSheet(QStringLiteral(
        "QListView { background:transparent; border:none; outline:none; }"
        "QListView::item { border:none; }"
        "QScrollBar:vertical { background:transparent; width:6px; margin:0; }"
        "QScrollBar::handle:vertical { background:rgba(105,142,162,71);"
        " border-radius:3px; min-height:24px; }"
        "QScrollBar::handle:vertical:hover { background:rgba(105,142,162,120); }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical"
        " { background:transparent; }"));
    m_zipModel = new PayloadZipModel(this);
    zipList->setModel(m_zipModel);
    zipList->setItemDelegate(new PayloadZipDelegate(zipList));
    zipListLayout->addWidget(zipList, 1);
    connect(m_zipModel, &PayloadZipModel::selectionChanged, this, &PayloadWindow::updateZipSelection);
    zipLayout->addWidget(zipListBox, 1);

    QHBoxLayout *zipSummaryRow = new QHBoxLayout();
    zipSummaryRow->setContentsMargins(1, 0, 1, 0);
    zipCountLabel = new QLabel(zipPanel);
    zipCountLabel->setObjectName("PayloadZipCount");
    zipCountLabel->setTextFormat(Qt::RichText);
    zipCountLabel->setStyleSheet(
        AppTheme::style(QStringLiteral("QLabel { color:${subtle}; background:transparent; font-size:11px; }")));
    zipTotalLabel = new QLabel(zipPanel);
    zipTotalLabel->setObjectName("PayloadZipTotal");
    zipTotalLabel->setTextFormat(Qt::RichText);
    zipTotalLabel->setStyleSheet(
        AppTheme::style(QStringLiteral("QLabel { color:${subtle}; background:transparent; font-size:11px; }")));
    zipSummaryRow->addWidget(zipCountLabel);
    zipSummaryRow->addStretch(1);
    zipSummaryRow->addWidget(zipTotalLabel);
    zipLayout->addLayout(zipSummaryRow);
    zipPanel->hide();
    m_zipPanelIndex = mainLayout->count();
    mainLayout->addWidget(zipPanel, 0);
    connect(zipSelectAllButton, &QPushButton::clicked, this, [this] {
        m_zipModel->setAllChecked(true);
    });
    connect(zipClearButton, &QPushButton::clicked, this, [this] {
        m_zipModel->setAllChecked(false);
    });
    connect(urlEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (m_preparingLocal && text.trimmed() != m_taskSource)
            requestCancellation();
        if (m_zipMode && !m_taskRunning &&
            text.trimmed() != m_zipSource)
            leaveZipMode();
    });

    // 提取进度
    progressBar = new QProgressBar(container);
    progressBar->setRange(0, 100);
    progressBar->setValue(0);
    progressBar->setTextVisible(true);
    progressBar->setFixedHeight(20);
    progressBar->setStyleSheet(AppTheme::style(QStringLiteral(R"(
        QProgressBar {
            background-color: #FFFFFF;
            border: 1px solid #D0DEEB;
            border-radius: 6px;
            font-size: 11px;
            color: ${text};
            text-align: center;
        }
        QProgressBar::chunk {
            background-color: ${accent};
            border-radius: 5px;
        }
    )")));
    progressBar->hide();
    mainLayout->addWidget(progressBar);

    // 提示信息
    infoLabel = new QLabel("输出路径：桌面/IMG 文件夹", container);
    infoLabel->setStyleSheet(AppTheme::style(QStringLiteral("QLabel { color: ${subtle}; background: transparent; font-size: 11px; }")));
    mainLayout->addWidget(infoLabel);

    m_stretchIndex = mainLayout->count();
    mainLayout->addStretch(1);

    // 按钮：通栏两枚，取消为次级、提取为主操作
    QHBoxLayout *buttonLayout = new QHBoxLayout();
    buttonLayout->setSpacing(10);

    cancelButton = new QPushButton("取消", container);
    cancelButton->setObjectName("PayloadCancelButton");
    cancelButton->setFixedHeight(UIHelper::DrawerButtonHeight);
    cancelButton->setCursor(Qt::PointingHandCursor);
    cancelButton->setStyleSheet(AppTheme::style(QStringLiteral(R"(
        QPushButton {
            padding: 6px 12px;
            background-color: #F3F7FB;
            color: ${text};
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
    )")));

    extractButton = new QPushButton("开始提取", container);
    extractButton->setObjectName("PayloadExtractButton");
    extractButton->setFixedHeight(UIHelper::DrawerButtonHeight);
    extractButton->setCursor(Qt::PointingHandCursor);
    extractButton->setStyleSheet(AppTheme::style(QStringLiteral(R"(
        QPushButton {
            padding: 6px 12px;
            background-color: ${accent};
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
    )")));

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

    if (m_zipMode) {
        const QStringList names = selectedZipNames();
        if (names.isEmpty()) {
            QMessageBox::warning(this, "警告", "请至少勾选一个条目！");
            return;
        }
        startZipDownload(m_zipSource, names);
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

    const bool remote = url.startsWith("http://", Qt::CaseInsensitive) ||
                        url.startsWith("https://", Qt::CaseInsensitive);
    // 远程链接：HTTP Range 流式云提取，不落盘完整文件。
    if (remote) {
        startRemoteExtraction(url, targets);
        return;
    }

    startLocalPreparation(url, targets);
}

void PayloadWindow::startLocalPreparation(const QString &path,
                                          const QStringList &targets)
{
    m_taskSource = path;
    m_targets = targets;
    beginTask();
    m_preparingLocal = true;
    extractButton->setText(QStringLiteral("读取中..."));
    progressBar->setRange(0, 0);
    const auto state = m_state;
    const quint64 generation = m_taskGeneration;
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
    const auto hook = s_localProbeHook;
#endif
    m_watcher->setFuture(QtConcurrent::run([path, targets, state, generation
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
                                           , hook
#endif
    ] {
#ifdef ORANGE_PAYLOAD_TEST_HOOKS
        if (hook) hook();
#endif
        return prepareLocalSource(path, targets, state, generation);
    }));
}

void PayloadWindow::enterZipMode(const QVector<OugaZipEntry> &entries,
                                 const QString &source)
{
    m_zipMode = true;
    m_zipSource = source;
    m_zipModel->setEntries(entries);
    zipNoticeLabel->setText(
        QStringLiteral("未检测到 payload.bin · 共 %1 个条目").arg(entries.size()));
    payloadSection->hide();
    zipPanel->show();
    if (m_zipPanelIndex >= 0)
        mainLayout->setStretch(m_zipPanelIndex, 1);
    if (m_stretchIndex >= 0)
        mainLayout->setStretch(m_stretchIndex, 0);
    extractButton->setText(QStringLiteral("开始下载"));
    infoLabel->setText(
        QStringLiteral("输出路径：桌面/IMG 文件夹（保留 ZIP 内目录结构）"));
    progressBar->hide();
    updateZipSelection();
}

void PayloadWindow::leaveZipMode()
{
    if (!m_zipMode)
        return;
    m_zipMode = false;
    m_zipSource.clear();
    m_zipModel->setEntries({});
    zipPanel->hide();
    payloadSection->show();
    if (m_zipPanelIndex >= 0)
        mainLayout->setStretch(m_zipPanelIndex, 0);
    if (m_stretchIndex >= 0)
        mainLayout->setStretch(m_stretchIndex, 1);
    if (!m_taskRunning) {
        extractButton->setText(QStringLiteral("开始提取"));
        extractButton->setEnabled(true);
    }
    infoLabel->setText(QStringLiteral("输出路径：桌面/IMG 文件夹"));
}

void PayloadWindow::updateZipSelection()
{
    const int count = m_zipModel->checkedCount();
    zipCountLabel->setText(QStringLiteral("已选 <b>%1</b> 项").arg(count));
    zipTotalLabel->setText(QStringLiteral("合计 <b>%1</b>").arg(PayloadZipModel::formatSize(m_zipModel->checkedBytes())));
    zipSelectAllButton->setEnabled(!m_taskRunning && count < m_zipModel->rowCount());
    zipClearButton->setEnabled(!m_taskRunning && count > 0);
    if (m_zipMode) extractButton->setEnabled(count > 0 && !m_taskRunning);
}

QStringList PayloadWindow::selectedZipNames() const
{
    return m_zipModel->checkedNames();
}

void PayloadWindow::startZipDownload(const QString &source,
                                     const QStringList &names)
{
    m_taskSource = source;
    m_outputPath = getOutputPath();
    m_targets = names;
    beginTask();
    extractButton->setText(QStringLiteral("下载中..."));
    progressBar->setRange(0, 100);
    const QSharedPointer<PayloadTaskState> state = m_state;
    const QUrl url(source);
    const bool remote = source.startsWith("http://", Qt::CaseInsensitive) ||
                        source.startsWith("https://", Qt::CaseInsensitive);
    m_watcher->setFuture(QtConcurrent::run(
        [remote, url, source, names, output = m_outputPath, state] {
            PayloadExtractionResult result;
            QString error;
            QSharedPointer<OugaRandomAccessReader> reader;
            if (remote) {
                reader = OugaHttpRangeReader::create(url, &state->cancel, &error);
            } else {
                auto local =
                    QSharedPointer<OugaLocalFileReader>::create(source, &error);
                if (local->valid())
                    reader = local;
            }
            if (reader.isNull()) {
                if (state->cancel.load())
                    result.cancelled = true;
                else
                    result.error = error.isEmpty()
                        ? QStringLiteral("ZIP 源不可读") : error;
                return result;
            }
            // List again: the archive may have changed since the switch.
            QVector<OugaZipEntry> entries;
            quint64 cdOffset = 0;
            QString listError;
            if (OugaZipArchive::list(*reader, &entries, &cdOffset, &listError) !=
                OugaZipArchive::List::Ok) {
                result.error = listError.isEmpty()
                    ? QStringLiteral("ZIP 目录读取失败，源可能已变化")
                    : listError;
                return result;
            }
            QVector<OugaZipEntry> chosen;
            QStringList missing;
            for (const QString &name : names) {
                const auto it = std::find_if(
                    entries.cbegin(), entries.cend(),
                    [&name](const OugaZipEntry &entry) {
                        return entry.name == name;
                    });
                if (it == entries.cend())
                    missing << name;
                else
                    chosen << *it;
            }
            if (!missing.isEmpty()) {
                result.error = QStringLiteral("ZIP 中已没有所选条目：%1")
                                   .arg(missing.join(QStringLiteral(", ")));
                return result;
            }
            QStringList completed;
            OugaZipArchive::Callbacks callbacks;
            callbacks.started = [state](const QString &name) {
                state->setLabel(QStringLiteral("正在下载：%1").arg(name));
            };
            callbacks.entryProgress = [state](const QString &name, quint64 done,
                                              quint64 total) {
                state->setLabel(QStringLiteral("正在下载：%1（%2 / %3）")
                                    .arg(name, PayloadZipModel::formatSize(done), PayloadZipModel::formatSize(total)));
            };
            callbacks.finished = [&completed](const QString &name) {
                completed << name;
            };
            callbacks.progress = [state](quint64 done, quint64 total) {
                state->determinate.store(true);
                const int percent = total
                    ? int(qMin<quint64>(99, done * 100 / total)) : 0;
                int previous = state->progress.load();
                while (percent > previous &&
                       !state->progress.compare_exchange_weak(previous, percent)) {
                }
            };
            const QString extractError = OugaZipArchive::extract(
                reader, chosen, cdOffset, output, state->cancel, callbacks);
            result.committed = completed;
            if (state->cancel.load()) {
                result.cancelled = true;
                return result;
            }
            if (!extractError.isEmpty()) {
                result.error = extractError;
                return result;
            }
            state->progress.store(100);
            state->setLabel(QString());
            return result;
        }));
}

void PayloadWindow::beginTask()
{
    ++m_taskGeneration;
    m_taskRunning = true;
    m_preparingLocal = false;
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
    if (m_zipMode) updateZipSelection();
}

void PayloadWindow::completeTask(const PayloadExtractionResult &result)
{
    if (!m_taskRunning)
        return;
    m_taskRunning = false;
    m_preparingLocal = false;
    m_progressTimer->stop();
    if (m_localProcess) {
        ProcessManager::disconnectBusiness(m_localProcess);
        m_localProcess->deleteLater();
        m_localProcess = nullptr;
    }
    m_staging.clear();
    extractButton->setEnabled(true);
    extractButton->setText(m_zipMode ? QStringLiteral("开始下载")
                                     : QStringLiteral("开始提取"));
    cancelButton->setEnabled(true);
    progressBar->setRange(0, 100);
    progressBar->setValue(0);
    progressBar->hide();
    infoLabel->setText(m_zipMode
        ? QStringLiteral("输出路径：桌面/IMG 文件夹（保留 ZIP 内目录结构）")
        : QStringLiteral("输出路径：桌面/IMG 文件夹"));
    if (m_zipMode) updateZipSelection();

    if (result.cancelled) {
        if (!result.committed.isEmpty()) {
            QMessageBox::information(this, "已取消",
                (m_zipMode
                     ? QStringLiteral("下载已取消。以下文件在取消前已完成：\n%1")
                     : QStringLiteral("提取已取消。以下镜像在取消前已完成安全替换：\n%1"))
                    .arg(result.committed.join(QStringLiteral("\n"))));
        }
        return;
    }
    // Bind the directory to the captured source, even if the input changed.
    if (result.zipMode) {
        if (urlEdit->text().trimmed() == m_taskSource)
            enterZipMode(result.zipEntries, m_taskSource);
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
    ++m_taskGeneration;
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
    if (!m_taskRunning || !m_state)
        return;
    if (m_zipMode) {
        const QString label = m_state->currentLabel();
        if (!label.isEmpty())
            infoLabel->setText(label);
    }
    if (!m_state->determinate.load())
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
    m_taskSource = url;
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
        PayloadExtractionResult cancelled;
        cancelled.cancelled = true;
        completeTask(cancelled);
        QMessageBox::warning(this, "错误", "找不到 payload-dumper-go.exe 文件！");
        return;
    }

    m_outputPath = getOutputPath();
    m_targets = targets;
    extractButton->setText(QStringLiteral("提取中..."));
    progressBar->setRange(0, 100);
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

    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process != m_localProcess)
            return;
        consumeProgressChunk(process->readAllStandardOutput());
    });
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process != m_localProcess)
            return;
        const QByteArray chunk = process->readAllStandardError();
        appendErrorOutput(chunk);
        consumeProgressChunk(chunk);
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
        if (process != m_localProcess || m_localFinishHandled)
            return;
        if (error != QProcess::FailedToStart)
            return;
        m_localFinishHandled = true;
        m_localProcess = nullptr;
        PayloadExtractionResult failure;
        failure.error = QStringLiteral("无法启动提取工具：%1").arg(process->errorString());
        ProcessManager::disconnectBusiness(process);
        process->deleteLater();
        completeTask(failure);
    });
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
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
    if (process) {
        ProcessManager::disconnectBusiness(process);
        process->deleteLater();
    }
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
    PayloadExtractionResult result = m_watcher->result();
    if (m_state && m_state->cancel.load()) result.cancelled = true;
    if (m_preparingLocal) {
        m_preparingLocal = false;
        if (result.generation != m_taskGeneration ||
            m_taskSource != urlEdit->text().trimmed())
            result.cancelled = true;
        if (result.cancelled || result.zipMode) {
            completeTask(result);
            return;
        }
        QString warning;
        if (m_targets.isEmpty())
            warning = QStringLiteral("请至少勾选一个镜像或输入自定义分区名！");
        else if (result.manifestParsed && !result.missingPartitions.isEmpty())
            warning = QStringLiteral("Payload 中没有所请求的分区：%1")
                          .arg(result.missingPartitions.join(QStringLiteral(", ")));
        if (!warning.isEmpty()) {
            result.cancelled = true;
            completeTask(result);
            QMessageBox::warning(this, "警告", warning);
            return;
        }
        m_expectedHashes = result.expectedHashes;
        m_expectedSizes = result.expectedSizes;
        m_hasExpectedHashes = result.manifestParsed &&
            validExpectedHashes(result.expectedHashes, m_targets);
        runExtractor(m_taskSource, m_targets);
        return;
    }
    completeTask(result);
}
