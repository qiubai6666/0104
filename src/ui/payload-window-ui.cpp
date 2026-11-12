#include "payloadwindow.h"
#include "../app/apptheme.h"
#include "payload-zip-model.h"
#include "uihelper.h"
#include <QFrame>
#include <QListView>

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
