#include "mirrorcomparedialog.h"
#include "../app/apptheme.h"

#include "visualflashtypes.h"

#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QLocale>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

const char *const PathAKey = "MirrorCompare/PathA";
const char *const PathBKey = "MirrorCompare/PathB";

QString cardStyle()
{
    return QStringLiteral("QFrame#compareCard { background:#FAFBFD; border:1px solid #E2E8F0;"
                          " border-radius:10px; }");
}

QString cardTitleStyle()
{
    return QStringLiteral("font-size:11px; font-weight:600; letter-spacing:0.6px; color:#7B8B99;"
                          " background:transparent; border:none;");
}

QString metaKeyStyle()
{
    return QStringLiteral("font-size:11.5px; color:#7F8F9D; background:transparent; border:none;");
}

QString metaValueStyle()
{
    return QStringLiteral("font-size:12px; color:#263142; background:transparent; border:none;");
}

QString pathStyle()
{
    return QStringLiteral(
        "QLineEdit { background:#FFFFFF; border:1px solid #D9E2EC; border-radius:8px;"
        " padding:0 10px; font-size:12px; color:#334155; }"
        "QLineEdit[dropActive=\"true\"] { border:1px dashed #9CC2EC; background:#F7FBFF; }");
}

QString hashStyle()
{
    return QStringLiteral(
        "QLineEdit { background:#F8FAFC; border:1px solid #E2E8F0; border-radius:7px;"
        " padding:0 8px; font-family:'Cascadia Mono','Consolas','Courier New',monospace;"
        " font-size:10px; color:#41566A; }");
}

QString ghostButtonStyle()
{
    return QStringLiteral(
        "QPushButton { background:#FFFFFF; border:1px solid #CBD5E1; border-radius:8px;"
        " font-size:12.5px; color:#475569; }"
        "QPushButton:hover { background:#F6F9FB; }"
        "QPushButton:disabled { color:#A9B6C1; border-color:#E2E8F0; }");
}

QString primaryButtonStyle()
{
    return AppTheme::style(QStringLiteral(
        "QPushButton { background:${accent}; border:1px solid ${accent}; border-radius:8px;"
        " font-size:12.5px; font-weight:600; color:#FFFFFF; }"
        "QPushButton:hover { background:#2673D9; }"
        "QPushButton:disabled { background:#D6E3F2; border-color:#D6E3F2; color:#8FA6BD; }"));
}

QString plainButtonStyle()
{
    return QStringLiteral(
        "QPushButton { background:#FFFFFF; border:1px solid #CBD5E1; border-radius:8px;"
        " font-size:12.5px; color:#475569; }"
        "QPushButton:hover { background:#F6F9FB; }"
        "QPushButton:disabled { color:#A9B6C1; border-color:#E2E8F0; }");
}

QString progressStyle()
{
    return AppTheme::style(QStringLiteral(
        "QProgressBar { background:#E9EFF5; border:none; border-radius:3px; }"
        "QProgressBar::chunk { background:${accent}; border-radius:3px; }"));
}

QString sizeText(qint64 bytes)
{
    if (bytes < 0) return QStringLiteral("—");
    const QString exact = QLocale().toString(bytes);
    const QString human = bytes == 0 ? QStringLiteral("0 B") : VisualFlash::formatBytes(bytes);
    return QStringLiteral("%1 字节（%2）").arg(exact, human);
}

QString offsetText(qint64 offset, bool atShorterEnd)
{
    if (offset < 0) return QStringLiteral("—");
    const int width = offset > qint64(0xFFFFFFFF) ? 16 : 8;
    const QString hex = QString::number(offset, 16).toUpper().rightJustified(width, QLatin1Char('0'));
    QString text = QStringLiteral("%1 字节（0x%2）").arg(QLocale().toString(offset), hex);
    if (atShorterEnd) text += QStringLiteral("；公共部分相同，较短文件在此结束");
    return text;
}

// 只接受恰好一个本地普通文件；目录、多个文件和远程 URL 一律拒绝。
QString droppedFilePath(const QMimeData *mimeData)
{
    if (!mimeData || !mimeData->hasUrls()) return QString();
    const QList<QUrl> urls = mimeData->urls();
    if (urls.size() != 1 || !urls.first().isLocalFile()) return QString();
    const QFileInfo info(urls.first().toLocalFile());
    return info.isFile() ? info.absoluteFilePath() : QString();
}

class DropPathEdit : public QLineEdit
{
public:
    explicit DropPathEdit(QWidget *parent) : QLineEdit(parent)
    {
        setReadOnly(true);
        setAcceptDrops(true);
    }

protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (droppedFilePath(event->mimeData()).isEmpty()) {
            event->ignore();
            return;
        }
        setDropActive(true);
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (droppedFilePath(event->mimeData()).isEmpty()) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        setDropActive(false);
        QLineEdit::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent *event) override
    {
        setDropActive(false);
        const QString path = droppedFilePath(event->mimeData());
        if (path.isEmpty()) {
            event->ignore();
            return;
        }
        setText(QDir::toNativeSeparators(path));
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }

private:
    void setDropActive(bool active)
    {
        if (m_dropActive == active) return;
        m_dropActive = active;
        setProperty("dropActive", active);
        style()->unpolish(this);
        style()->polish(this);
        update();
    }

    bool m_dropActive = false;
};

QFrame *createCard(QWidget *parent, const QString &title, QVBoxLayout **body)
{
    auto *card = new QFrame(parent);
    card->setObjectName(QStringLiteral("compareCard"));
    card->setStyleSheet(cardStyle());
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 13, 14, 14);
    layout->setSpacing(0);
    auto *label = new QLabel(title, card);
    label->setStyleSheet(cardTitleStyle());
    layout->addWidget(label);
    layout->addSpacing(10);
    *body = layout;
    return card;
}

}  // namespace

MirrorCompareDialog::MirrorCompareDialog(QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("MirrorCompareDialog"));
    setWindowTitle(QStringLiteral("镜像对比"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setModal(true);
    setFixedWidth(600);
    setStyleSheet(QStringLiteral("QDialog { background:#FFFFFF; }"));

    setupUi();

    m_watcher = new QFutureWatcher<ImageCompare::Result>(this);
    connect(m_watcher, &QFutureWatcher<ImageCompare::Result>::finished,
            this, &MirrorCompareDialog::onTaskFinished);
    m_progressTimer = new QTimer(this);
    m_progressTimer->setInterval(120);
    connect(m_progressTimer, &QTimer::timeout, this, &MirrorCompareDialog::onProgressTick);

    connect(m_start, &QPushButton::clicked, this, &MirrorCompareDialog::startCompare);
    connect(m_close, &QPushButton::clicked, this, &MirrorCompareDialog::cancelCompare);
    connect(m_browseA, &QPushButton::clicked, this, [this] { chooseFile(true); });
    connect(m_browseB, &QPushButton::clicked, this, [this] { chooseFile(false); });
    connect(m_pathA, &QLineEdit::textChanged, this, &MirrorCompareDialog::onPathChanged);
    connect(m_pathB, &QLineEdit::textChanged, this, &MirrorCompareDialog::onPathChanged);

    clearResult();
    restoreSettings();
    updateStartState();
}

MirrorCompareDialog::~MirrorCompareDialog()
{
    if (m_control) m_control->cancel.store(true);
}

void MirrorCompareDialog::setupUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 18);
    layout->setSpacing(0);

    auto *heading = new QLabel(QStringLiteral("镜像对比"), this);
    heading->setStyleSheet(QStringLiteral("font-size:17px; font-weight:600; color:#263142;"));
    layout->addWidget(heading);

    layout->addSpacing(7);
    auto *sub = new QLabel(
        QStringLiteral("逐字节比较两个本地镜像文件，并显示双方 SHA-256；"
                       "不解析 sparse / 分区格式。对比期间请勿修改文件。"),
        this);
    sub->setWordWrap(true);
    sub->setStyleSheet(QStringLiteral("font-size:11.5px; color:#718192;"));
    layout->addWidget(sub);

    QVBoxLayout *fileLayout = nullptr;
    layout->addSpacing(14);
    layout->addWidget(createCard(this, QStringLiteral("镜像文件"), &fileLayout));

    m_pathA = new DropPathEdit(this);
    m_pathA->setObjectName(QStringLiteral("mirrorPathA"));
    m_pathA->setPlaceholderText(QStringLiteral("未选择文件，可直接拖入"));
    m_pathA->setStyleSheet(pathStyle());
    m_pathA->setFixedHeight(34);
    m_browseA = createGhostButton(this, QStringLiteral("选择"), QStringLiteral("mirrorBrowseA"));

    m_pathB = new DropPathEdit(this);
    m_pathB->setObjectName(QStringLiteral("mirrorPathB"));
    m_pathB->setPlaceholderText(QStringLiteral("未选择文件，可直接拖入"));
    m_pathB->setStyleSheet(pathStyle());
    m_pathB->setFixedHeight(34);
    m_browseB = createGhostButton(this, QStringLiteral("选择"), QStringLiteral("mirrorBrowseB"));

    const auto addFileRow = [&](const QString &tag, QLineEdit *edit, QPushButton *browse) {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(9);
        auto *label = new QLabel(tag, this);
        label->setFixedWidth(46);
        label->setStyleSheet(metaValueStyle());
        row->addWidget(label);
        row->addWidget(edit, 1);
        row->addWidget(browse);
        fileLayout->addLayout(row);
    };
    addFileRow(QStringLiteral("镜像 A"), m_pathA, m_browseA);
    fileLayout->addSpacing(8);
    addFileRow(QStringLiteral("镜像 B"), m_pathB, m_browseB);
    fileLayout->addSpacing(9);

    auto *hint = new QLabel(
        QStringLiteral("可直接把镜像文件拖到路径框；两个路径框都支持，一次只接受一个文件。"),
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("font-size:10.5px; color:#93A5B2;"));
    fileLayout->addWidget(hint);

    QVBoxLayout *resultLayout = nullptr;
    layout->addSpacing(12);
    layout->addWidget(createCard(this, QStringLiteral("对比结果"), &resultLayout));

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("mirrorStatusLabel"));
    auto *statusRow = new QHBoxLayout;
    statusRow->setContentsMargins(0, 0, 0, 0);
    statusRow->addWidget(m_status);
    statusRow->addStretch(1);
    resultLayout->addLayout(statusRow);
    resultLayout->addSpacing(11);

    const auto addMetaRow = [&](const QString &key, QWidget *value) {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(8);
        auto *label = new QLabel(key, this);
        label->setFixedWidth(66);
        label->setStyleSheet(metaKeyStyle());
        row->addWidget(label, 0, Qt::AlignVCenter);
        row->addWidget(value, 1);
        resultLayout->addLayout(row);
        resultLayout->addSpacing(8);
    };

    m_sizeA = new QLabel(this);
    m_sizeA->setObjectName(QStringLiteral("mirrorSizeA"));
    m_sizeA->setStyleSheet(metaValueStyle());
    addMetaRow(QStringLiteral("镜像 A"), m_sizeA);

    m_shaA = createHashField(this, QStringLiteral("mirrorSha256A"));
    addMetaRow(QStringLiteral("SHA-256 A"), m_shaA);

    m_sizeB = new QLabel(this);
    m_sizeB->setObjectName(QStringLiteral("mirrorSizeB"));
    m_sizeB->setStyleSheet(metaValueStyle());
    addMetaRow(QStringLiteral("镜像 B"), m_sizeB);

    m_shaB = createHashField(this, QStringLiteral("mirrorSha256B"));
    addMetaRow(QStringLiteral("SHA-256 B"), m_shaB);

    m_diff = new QLabel(this);
    m_diff->setObjectName(QStringLiteral("mirrorDiffOffset"));
    m_diff->setWordWrap(true);
    m_diff->setStyleSheet(metaValueStyle());
    addMetaRow(QStringLiteral("首个差异"), m_diff);

    m_errorBox = new QFrame(this);
    m_errorBox->setObjectName(QStringLiteral("mirrorErrorBox"));
    m_errorBox->setStyleSheet(QStringLiteral(
        "QFrame#mirrorErrorBox { background:#FFF7F6; border:1px solid #F3D3CF; border-radius:8px; }"));
    auto *errorLayout = new QVBoxLayout(m_errorBox);
    errorLayout->setContentsMargins(10, 8, 10, 8);
    m_error = new QLabel(m_errorBox);
    m_error->setObjectName(QStringLiteral("mirrorErrorLabel"));
    m_error->setWordWrap(true);
    m_error->setStyleSheet(QStringLiteral(
        "font-size:11.5px; color:#9F2F2B; background:transparent; border:none;"));
    errorLayout->addWidget(m_error);
    m_errorBox->hide();
    resultLayout->addSpacing(3);
    resultLayout->addWidget(m_errorBox);

    m_progressRow = new QWidget(this);
    auto *progressLayout = new QVBoxLayout(m_progressRow);
    progressLayout->setContentsMargins(0, 14, 0, 0);
    progressLayout->setSpacing(7);
    auto *progressHead = new QHBoxLayout;
    progressHead->setContentsMargins(0, 0, 0, 0);
    m_progressText = new QLabel(QStringLiteral("正在读取并比较…"), m_progressRow);
    m_progressText->setStyleSheet(QStringLiteral("font-size:11px; color:#7F8F9D;"));
    m_progressValue = new QLabel(QStringLiteral("0%"), m_progressRow);
    m_progressValue->setObjectName(QStringLiteral("mirrorProgressValue"));
    m_progressValue->setStyleSheet(QStringLiteral("font-size:11.5px; font-weight:600; color:#41566A;"));
    progressHead->addWidget(m_progressText);
    progressHead->addStretch(1);
    progressHead->addWidget(m_progressValue);
    progressLayout->addLayout(progressHead);
    m_progress = new QProgressBar(m_progressRow);
    m_progress->setObjectName(QStringLiteral("mirrorProgress"));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    m_progress->setStyleSheet(progressStyle());
    progressLayout->addWidget(m_progress);
    m_progressRow->hide();
    layout->addWidget(m_progressRow);

    auto *actions = new QHBoxLayout;
    actions->setContentsMargins(0, 16, 0, 0);
    actions->setSpacing(10);
    actions->addStretch(1);
    m_start = new QPushButton(QStringLiteral("开始对比"), this);
    m_start->setObjectName(QStringLiteral("mirrorStartButton"));
    m_start->setCursor(Qt::PointingHandCursor);
    m_start->setFixedSize(104, 34);
    m_start->setStyleSheet(primaryButtonStyle());
    m_start->setDefault(true);
    m_close = new QPushButton(QStringLiteral("关闭"), this);
    m_close->setObjectName(QStringLiteral("mirrorCancelButton"));
    m_close->setCursor(Qt::PointingHandCursor);
    m_close->setFixedSize(88, 34);
    m_close->setStyleSheet(plainButtonStyle());
    actions->addWidget(m_start);
    actions->addWidget(m_close);
    layout->addLayout(actions);

    layout->addSpacing(12);
    auto *note = new QLabel(
        QStringLiteral("只读取本地文件，不占用设备通道；取消在读取块边界生效。"), this);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("font-size:10px; color:#A0AEBA;"));
    layout->addWidget(note);
}

QLineEdit *MirrorCompareDialog::createHashField(QWidget *parent, const QString &objectName)
{
    auto *field = new QLineEdit(parent);
    field->setObjectName(objectName);
    field->setReadOnly(true);
    field->setFixedHeight(30);
    field->setPlaceholderText(QStringLiteral("尚未计算"));
    field->setStyleSheet(hashStyle());
    field->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    return field;
}

QPushButton *MirrorCompareDialog::createGhostButton(QWidget *parent, const QString &text,
                                                    const QString &objectName)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(72, 34);
    button->setStyleSheet(ghostButtonStyle());
    return button;
}

void MirrorCompareDialog::setStatus(const QString &color, const QString &text)
{
    m_status->setStyleSheet(QStringLiteral(
        "font-size:13px; font-weight:600; color:%1; background:transparent; border:none;").arg(color));
    m_status->setText(QStringLiteral("● %1").arg(text));
}

void MirrorCompareDialog::clearResult()
{
    setStatus(QStringLiteral("#64748B"), QStringLiteral("尚未开始对比"));
    m_sizeA->setText(QStringLiteral("—"));
    m_sizeB->setText(QStringLiteral("—"));
    m_shaA->clear();
    m_shaB->clear();
    m_diff->setText(QStringLiteral("—（偏移从 0 开始计数）"));
    m_error->clear();
    m_errorBox->hide();
    if (m_progress) m_progress->setValue(0);
    if (m_progressValue) m_progressValue->setText(QStringLiteral("0%"));
    resizeToContent();
}

void MirrorCompareDialog::showResult(const ImageCompare::Result &result)
{
    m_error->clear();
    m_errorBox->hide();
    m_sizeA->setText(sizeText(result.sizeA));
    m_sizeB->setText(sizeText(result.sizeB));
    m_shaA->clear();
    m_shaB->clear();
    m_diff->setText(QStringLiteral("—"));

    switch (result.status) {
    case ImageCompare::Status::Identical: {
        setStatus(QStringLiteral("#15803D"), QStringLiteral("文件完全一致"));
        m_shaA->setText(result.sha256A);
        m_shaB->setText(result.sha256B);
        m_shaA->setCursorPosition(0);
        m_shaB->setCursorPosition(0);
        const QString canonicalA = QFileInfo(m_pathA->text().trimmed()).canonicalFilePath();
        const QString canonicalB = QFileInfo(m_pathB->text().trimmed()).canonicalFilePath();
        const bool sameFile = !canonicalA.isEmpty()
            && canonicalA.compare(canonicalB, Qt::CaseInsensitive) == 0;
        m_diff->setText(sameFile ? QStringLiteral("无差异（两个路径指向同一文件）")
                                 : QStringLiteral("无差异"));
        break;
    }
    case ImageCompare::Status::Different:
        setStatus(QStringLiteral("#B45309"), QStringLiteral("文件不一致"));
        m_shaA->setText(result.sha256A);
        m_shaB->setText(result.sha256B);
        m_shaA->setCursorPosition(0);
        m_shaB->setCursorPosition(0);
        m_diff->setText(offsetText(result.firstDiffOffset, result.diffAtShorterEnd));
        break;
    case ImageCompare::Status::Cancelled:
        setStatus(QStringLiteral("#64748B"), QStringLiteral("已取消"));
        m_diff->setText(QStringLiteral("未判定"));
        break;
    case ImageCompare::Status::Error:
    default:
        setStatus(QStringLiteral("#B91C1C"), QStringLiteral("对比失败"));
        m_error->setText(QStringLiteral("对比失败：%1").arg(result.error));
        m_errorBox->setVisible(true);
        break;
    }
    resizeToContent();
}

void MirrorCompareDialog::setRunning(bool running)
{
    m_running = running;
    m_browseA->setEnabled(!running);
    m_browseB->setEnabled(!running);
    // 对比期间保留路径可读，仅禁止拖入新文件。
    m_pathA->setAcceptDrops(!running);
    m_pathB->setAcceptDrops(!running);
    m_close->setText(running ? QStringLiteral("取消") : QStringLiteral("关闭"));
    m_close->setEnabled(true);
    if (running) {
        m_progressRow->setVisible(true);
        m_progress->setValue(0);
        m_progressValue->setText(QStringLiteral("0%"));
        m_progressText->setText(QStringLiteral("正在读取并比较…"));
        m_progressTimer->start();
        m_start->setText(QStringLiteral("对比中…"));
        if (m_errorBox->isVisible()) m_errorBox->hide();
    } else {
        m_progressTimer->stop();
        m_progressRow->hide();
        m_start->setText(QStringLiteral("开始对比"));
        updateStartState();
    }
    resizeToContent();
}

void MirrorCompareDialog::startCompare()
{
    if (m_running) return;
    const QString a = m_pathA->text().trimmed();
    const QString b = m_pathB->text().trimmed();
    if (!QFileInfo(a).isFile() || !QFileInfo(b).isFile()) {
        clearResult();
        setStatus(QStringLiteral("#B91C1C"), QStringLiteral("无法开始对比"));
        m_error->setText(QStringLiteral("对比失败：请选择两个存在且可读取的镜像文件。"));
        m_errorBox->setVisible(true);
        resizeToContent();
        return;
    }

    clearResult();
    saveSettings();
    m_control = QSharedPointer<ImageCompare::Control>::create();
    m_control->progress.store(0);
    setRunning(true);
    m_watcher->setFuture(QtConcurrent::run([a, b, control = m_control] {
        return ImageCompare::compare(a, b, control.data());
    }));
}

void MirrorCompareDialog::cancelCompare()
{
    if (!m_running) {
        reject();
        return;
    }
    if (m_control) m_control->cancel.store(true);
    m_close->setEnabled(false);
    m_progressText->setText(QStringLiteral("正在取消…"));
    setStatus(QStringLiteral("#64748B"), QStringLiteral("正在取消…"));
}

void MirrorCompareDialog::onTaskFinished()
{
    const ImageCompare::Result result = m_watcher->result();
    m_control.reset();
    setRunning(false);
    showResult(result);
}

void MirrorCompareDialog::onProgressTick()
{
    if (!m_running || !m_control) return;
    const int value = m_control->progress.load();
    if (value > m_progress->value()) m_progress->setValue(value);
    m_progressValue->setText(QStringLiteral("%1%").arg(value));
}

void MirrorCompareDialog::onPathChanged()
{
    for (QLineEdit *edit : {m_pathA, m_pathB}) {
        edit->setToolTip(edit->text().trimmed());
    }
    if (m_running) return;
    clearResult();
    updateStartState();
}

void MirrorCompareDialog::resizeToContent()
{
    // 显示/隐藏行后，嵌套布局的缓存 sizeHint 不会立即失效；全部失效再激活，
    // 才能让对话框高度一次调整到内容大小。
    const QList<QLayout *> children = findChildren<QLayout *>();
    for (QLayout *child : children) child->invalidate();
    QLayout *current = layout();
    if (!current) return;
    current->invalidate();
    current->activate();
    resize(width(), current->sizeHint().height());
}

void MirrorCompareDialog::updateStartState()
{
    if (!m_start) return;
    m_start->setEnabled(!m_running
        && !m_pathA->text().trimmed().isEmpty()
        && !m_pathB->text().trimmed().isEmpty());
}

void MirrorCompareDialog::chooseFile(bool first)
{
    QLineEdit *edit = first ? m_pathA : m_pathB;
    QString start = QFileInfo(edit->text().trimmed()).absolutePath();
    if (start.isEmpty() || !QFileInfo(start).isDir()) start = QDir::homePath();
    const QString path = QFileDialog::getOpenFileName(
        this, first ? QStringLiteral("选择镜像 A") : QStringLiteral("选择镜像 B"), start,
        QStringLiteral("镜像文件 (*.img *.bin *.raw *.sparse);;所有文件 (*.*)"));
    if (path.isEmpty()) return;
    edit->setText(QDir::toNativeSeparators(path));
}

void MirrorCompareDialog::restoreSettings()
{
    QSettings settings;
    const QList<QPair<QLineEdit *, const char *>> fields = {
        {m_pathA, PathAKey}, {m_pathB, PathBKey}};
    for (const auto &field : fields) {
        const QString value = settings.value(QString::fromLatin1(field.second)).toString();
        if (value.isEmpty() || !QFileInfo(value).isFile()) continue;
        field.first->setText(QDir::toNativeSeparators(value));
        field.first->setToolTip(field.first->text());
    }
}

void MirrorCompareDialog::saveSettings() const
{
    QSettings settings;
    settings.setValue(QString::fromLatin1(PathAKey), m_pathA->text().trimmed());
    settings.setValue(QString::fromLatin1(PathBKey), m_pathB->text().trimmed());
}

void MirrorCompareDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (m_placed) return;
    m_placed = true;
    QScreen *screen = nullptr;
    if (QWidget *owner = parentWidget()) {
        screen = QGuiApplication::screenAt(owner->frameGeometry().center());
    }
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    // 首次打开时在所在屏幕水平、垂直居中；按外框偏移校正标题栏。
    const QRect area = screen->availableGeometry();
    const QPoint frameOffset = frameGeometry().topLeft() - geometry().topLeft();
    move(area.center().x() - width() / 2 - frameOffset.x(),
         area.center().y() - height() / 2 - frameOffset.y());
}

void MirrorCompareDialog::closeEvent(QCloseEvent *event)
{
    if (m_running && m_control) m_control->cancel.store(true);
    QDialog::closeEvent(event);
}
