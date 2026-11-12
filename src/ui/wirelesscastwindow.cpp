#include "wirelesscastwindow.h"
#include "screencastcontroller.h"
#include "devicemanager.h"
#include "deviceoperationlease.h"
#include "processmanager.h"
#include "asyncprocess.h"
#include "resourceextractor.h"
#include "wirelessdiscovery.h"
#include "uihelper.h"
#include "elidedlabel.h"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDir>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QEvent>
#include <QFocusEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <functional>

#include "widgets/wireless-cast-widgets.h"

using namespace WirelessCastUi;


WirelessCastWindow::WirelessCastWindow(QWidget *parent, ScreenCastController *castController)
    : QWidget(parent)
    , m_castController(castController)
{
    if (!parentWidget()) {
        UIHelper::applyFloatingSurface(this);
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground);
        setWindowTitle(QStringLiteral("无线投屏"));
    }
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFixedSize(UIHelper::DrawerWidth, 406);
    m_discovery = new WirelessDiscovery(this);
    connect(m_discovery, &WirelessDiscovery::finished, this, [this](const QString &services) {
        if (isVisible() && m_view == View::Direct && !m_adbBusy
            && (!m_castController || m_castController->state() == ScreenCastController::Idle))
            handleDiscoveryOutput(services);
    });
    setupUI();
}

WirelessCastWindow::~WirelessCastWindow()
{
    m_discovery->stop();
    m_reconnectTimer.stop();
    m_adbTimeout.stop();
    m_toastTimer.stop();
    if (m_adbProcess) {
        disconnect(m_adbProcess, nullptr, this, nullptr);
        if (m_adbProcess->state() != QProcess::NotRunning) {
            AsyncProcess::dispose(m_adbProcess);
        }
        else m_adbProcess->deleteLater();
    }
}











void WirelessCastWindow::setView(View view)
{
    m_view = view;
    if (m_stack) m_stack->setCurrentIndex(static_cast<int>(view));

    if (view == View::Connecting) {
        const bool restoring = m_reconnecting;
        const QString sub = restoring ? QStringLiteral("正在恢复投屏，请稍候") :
            (m_sessionSerial.isEmpty() ? QStringLiteral("正在建立无线调试连接") : m_sessionSerial);
        updateHeroTone(QStringLiteral("blue"), QStringLiteral("wifi"), AppTheme::Accent,
                       restoring ? QStringLiteral("正在恢复投屏") : QStringLiteral("正在连接手机"),
                       sub, QStringLiteral("连接中"), QStringLiteral("info"));
        if (m_connectingTitle)
            m_connectingTitle->setText(restoring ? QStringLiteral("正在恢复投屏")
                                                 : QStringLiteral("正在连接手机"));
        if (m_connectingSub)
            m_connectingSub->setText(restoring
                ? QStringLiteral("投屏已断开，正在重新连接…\n请保持手机屏幕亮起")
                : QStringLiteral("连接成功后会自动启动投屏\n请保持手机屏幕亮起"));
        setFootText(restoring ? QStringLiteral("正在恢复投屏，请保持手机亮屏")
                              : QStringLiteral("通常需要 3–10 秒，请保持手机亮屏"),
                    QStringLiteral("blue"));
    } else if (view == View::Streaming) {
        updateHeroTone(QStringLiteral("green"), QStringLiteral("monitor-smartphone"), AppTheme::GreenInk,
                       QStringLiteral("无线投屏中"), m_sessionSerial,
                       QStringLiteral("投屏中"), QStringLiteral("ok"));
        updateStreamAddress();
        setFootText(QStringLiteral("关闭画面窗口后会尝试恢复投屏"), QStringLiteral("green"));
    } else if (view == View::Error) {
        updateHeroTone(QStringLiteral("amber"), QStringLiteral("alert-triangle"), AppTheme::Amber,
                       QStringLiteral("连接没有完成"), QStringLiteral("请检查 IP 和端口"),
                       QStringLiteral("连接失败"), QStringLiteral("warn"));
        setFootText(QStringLiteral("无线调试关闭或重启后会分配新端口"), QStringLiteral("amber"));
    } else {
        const bool hasAddress = validIp(m_ipEdit ? m_ipEdit->text().trimmed() : QString());
        updateHeroTone(QStringLiteral("blue"), QStringLiteral("wifi"), AppTheme::Accent,
                       QStringLiteral("无线调试投屏"),
                       hasAddress ? QStringLiteral("IP 已带入 · 确认端口")
                                  : QStringLiteral("填写手机无线调试地址"),
                       QStringLiteral("待连接"), QStringLiteral("info"));
        setFootText(QStringLiteral("无线调试关闭或重启后，端口会变化"), QStringLiteral("blue"));
    }
}

void WirelessCastWindow::updateHeroTone(const QString &tone, const QString &iconName,
                                        const QColor &iconColor, const QString &title,
                                        const QString &subtitle, const QString &pill,
                                        const QString &pillTone)
{
    if (!m_hero) return;
    QString top = QStringLiteral("#FEFFFF");
    QString bottom = QStringLiteral("#F6FBFE");
    QString border = QStringLiteral("rgba(108,147,173,56)");
    QString wellBg = QStringLiteral("rgba(47,128,237,26)");
    QString wellBorder = QStringLiteral("rgba(47,128,237,46)");
    if (tone == QStringLiteral("green")) {
        bottom = QStringLiteral("#F4FAF7");
        border = QStringLiteral("rgba(28,157,91,51)");
        wellBg = QStringLiteral("rgba(234,247,240,199)");
        wellBorder = QStringLiteral("rgba(28,157,91,46)");
    } else if (tone == QStringLiteral("amber")) {
        bottom = QStringLiteral("#FDFAF4");
        border = QStringLiteral("rgba(210,139,34,56)");
        wellBg = QStringLiteral("rgba(251,243,227,209)");
        wellBorder = QStringLiteral("rgba(210,139,34,51)");
    }
    m_hero->setStyleSheet(QStringLiteral(
        "QFrame#wirelessHero { background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        " stop:0 %1, stop:1 %2); border:1px solid %3; border-radius:14px; }")
        .arg(top, bottom, border));
    if (m_heroIcon) {
        m_heroIcon->setStyleSheet(QStringLiteral(
            "QLabel { background:%1; border:1px solid %2; border-radius:11px; }")
            .arg(wellBg, wellBorder));
        m_heroIcon->setPixmap(toneIcon(iconName, iconColor, m_heroIcon).pixmap(17, 17));
    }
    m_heroTitle->setText(title);
    m_heroSub->setText(subtitle);
    m_heroSub->setFont(UIHelper::uiFont(kFontBody));
    setTextColor(m_heroSub, AppTheme::Subtle);
    auto *statusPill = static_cast<StatusPill *>(m_heroPill);
    if (statusPill) statusPill->setState(pillTone, pill);
}

void WirelessCastWindow::setFootText(const QString &text, const QString &tone)
{
    if (m_footText) m_footText->setText(text);
    if (!m_footDot) return;
    QColor color = AppTheme::Accent;
    if (tone == QStringLiteral("green")) color = AppTheme::Green;
    else if (tone == QStringLiteral("amber")) color = AppTheme::Amber;
    m_footDot->setStyleSheet(QStringLiteral(
        "background:rgb(%1,%2,%3); border-radius:2px;")
        .arg(color.red()).arg(color.green()).arg(color.blue()));
}

void WirelessCastWindow::setFieldsEnabled(bool enabled)
{
    if (m_ipEdit) m_ipEdit->setEnabled(enabled);
    if (m_portEdit) m_portEdit->setEnabled(enabled);
    if (m_connectButton) m_connectButton->setEnabled(enabled);
    if (m_errorIpEdit) m_errorIpEdit->setEnabled(enabled);
    if (m_errorPortEdit) m_errorPortEdit->setEnabled(enabled);
    if (m_retryButton) m_retryButton->setEnabled(enabled);
}

void WirelessCastWindow::setDirectHelper(const QString &text, const QString &tone)
{
    if (!m_directHelper) return;
    m_directHelper->setText(text);
    m_directHelper->setFont(UIHelper::uiFont(kFontCaption));
    m_directHelper->setStyleSheet(QString());
    setTextColor(m_directHelper, tone == QStringLiteral("is-error") ? AppTheme::AmberInk :
                                 tone == QStringLiteral("ok") ? AppTheme::GreenInk : AppTheme::Faint);
}

void WirelessCastWindow::setErrorHelper(const QString &text, const QString &tone)
{
    if (!m_errorHelper) return;
    m_errorHelper->setText(text);
    m_errorHelper->setFont(UIHelper::uiFont(kFontCaption));
    m_errorHelper->setStyleSheet(QString());
    setTextColor(m_errorHelper, tone == QStringLiteral("is-error") ? AppTheme::AmberInk :
                                 tone == QStringLiteral("ok") ? AppTheme::GreenInk : AppTheme::Faint);
}

void WirelessCastWindow::setPairError(const QString &text)
{
    if (!m_pairError) return;
    m_pairError->setText(text);
    m_pairError->setVisible(!text.isEmpty());
}

void WirelessCastWindow::setPairBusy(bool busy)
{
    if (!m_pairButton) return;
    m_pairButton->setText(busy ? QStringLiteral("配对中…") : QStringLiteral("配对设备"));
    m_pairButton->setEnabled(!busy);
    if (m_pairAddressEdit) m_pairAddressEdit->setReadOnly(busy);
    if (m_pairCodeEdit) m_pairCodeEdit->setReadOnly(busy);
    if (busy) setPairError(QString());
}

void WirelessCastWindow::updateSessionFromManager()
{
    if (m_sessionSerial.isEmpty()) return;
    const auto entries = DeviceManager::instance()->deviceEntries();
    for (const auto &entry : entries) {
        if (entry.serial == m_sessionSerial && !entry.model.trimmed().isEmpty()) {
            m_sessionNameText = entry.model.trimmed();
            break;
        }
    }
    updateStreamAddress();
}

void WirelessCastWindow::updateStreamAddress()
{
    if (m_sessionAddress) m_sessionAddress->setText(m_sessionSerial);
    if (m_sessionName)
        m_sessionName->setText(m_sessionNameText.isEmpty() ? QStringLiteral("无线设备")
                                                           : m_sessionNameText);
}

void WirelessCastWindow::showToast(const QString &text)
{
    if (!m_toast) return;
    m_toast->setText(text);
    m_toast->adjustSize();
    if (m_toast->width() > 262) m_toast->setFixedWidth(262);
    const int x = (width() - m_toast->width()) / 2;
    const int y = height() - m_toast->height() - 28;
    m_toast->move(qMax(8, x), qMax(8, y));
    m_toast->show();
    m_toast->raise();
    m_toastTimer.start();
}

bool WirelessCastWindow::validIp(const QString &ip)
{
    const QStringList parts = ip.trimmed().split(QLatin1Char('.'));
    if (parts.size() != 4) return false;
    for (const QString &part : parts) {
        if (part.isEmpty() || part.size() > 3) return false;
        for (const QChar ch : part) if (!ch.isDigit()) return false;
        const int value = part.toInt();
        if (value < 0 || value > 255) return false;
    }
    return true;
}

bool WirelessCastWindow::validPort(const QString &port)
{
    const QString value = port.trimmed();
    if (value.isEmpty() || value.size() > 5) return false;
    for (const QChar ch : value) if (!ch.isDigit()) return false;
    const int number = value.toInt();
    return number > 0 && number <= 65535;
}

bool WirelessCastWindow::validAddress(const QString &address)
{
    const int separator = address.lastIndexOf(QLatin1Char(':'));
    if (separator <= 0) return false;
    return validIp(address.left(separator)) && validPort(address.mid(separator + 1));
}

bool WirelessCastWindow::validateIpPort(const QString &ip, const QString &port, QString *error) const
{
    if (!validIp(ip)) {
        if (error) *error = QStringLiteral("IP 格式应为 192.168.x.x");
        return false;
    }
    if (!validPort(port)) {
        if (error) *error = QStringLiteral("端口应为 1–65535");
        return false;
    }
    return true;
}

bool WirelessCastWindow::validatePairInput(QString *error) const
{
    if (!m_pairAddressEdit || !m_pairCodeEdit) return false;
    const QString address = m_pairAddressEdit->text().trimmed();
    const QString code = m_pairCodeEdit->text().trimmed();
    if (!validAddress(address)) {
        if (error) *error = QStringLiteral("配对地址格式应为 IP:端口");
        return false;
    }
    if (!QRegularExpression(QStringLiteral("\\d{6}")).match(code).hasMatch()) {
        if (error) *error = QStringLiteral("配对码应为 6 位数字");
        return false;
    }
    return true;
}

void WirelessCastWindow::startConnect()
{
    if (!m_ipEdit || !m_portEdit) return;
    if (m_adbBusy) {
        showToast(QStringLiteral("ADB 正在处理上一个操作，请稍候"));
        return;
    }
    m_discovery->stop();
    if (m_castController && m_castController->state() != ScreenCastController::Idle) {
        setErrorState(QStringLiteral("当前已有投屏会话"),
                      QStringLiteral("请先停止当前投屏，再连接无线设备"),
                      m_castController->currentSerial());
        m_wantsSession = false;
        return;
    }
    const QString ip = m_ipEdit->text().trimmed();
    const QString port = m_portEdit->text().trimmed();
    QString error;
    const bool ok = validateIpPort(ip, port, &error);
    auto *ipBox = fieldBoxFor(m_ipEdit);
    if (ipBox) ipBox->setInvalid(!validIp(ip));
    const bool portOk = validPort(port);
    if (m_portEdit->property("invalid").toBool() != !portOk) {
        m_portEdit->setProperty("invalid", !portOk);
        m_portEdit->style()->unpolish(m_portEdit);
        m_portEdit->style()->polish(m_portEdit);
    }
    if (!ok) {
        setDirectHelper(error, QStringLiteral("is-error"));
        (validIp(ip) ? m_portEdit : m_ipEdit)->setFocus();
        return;
    }
    m_userEditedAddress = true;
    setDirectHelper(QString::fromUtf8(kDefaultHelper));
    startConnectTo(ip, port);
}

void WirelessCastWindow::startConnectTo(const QString &ip, const QString &port)
{
    m_discovery->stop();
    if (m_adbProcess || m_adbBusy) {
        showToast(QStringLiteral("ADB 正在处理上一个操作，请稍候"));
        return;
    }
    if (m_castController && m_castController->state() != ScreenCastController::Idle) {
        setErrorState(QStringLiteral("当前已有投屏会话"),
                      QStringLiteral("请先停止当前投屏，再连接无线设备"),
                      m_castController->currentSerial());
        m_wantsSession = false;
        return;
    }
    m_sessionSerial = ip + QLatin1Char(':') + port;
    m_sessionNameText.clear();
    m_sessionNameText = QStringLiteral("无线设备");
    m_wantsSession = true;
    m_userStopping = false;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_lastCastError.clear();
    m_reconnectTimer.stop();
    setView(View::Connecting);
    startAdb(AdbAction::Connect, {QStringLiteral("connect"), m_sessionSerial}, 12000);
}

void WirelessCastWindow::cancelConnection()
{
    m_userStopping = true;
    m_wantsSession = false;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    cancelPendingConnect();
    if (m_castController &&
        (m_castController->state() == ScreenCastController::Starting ||
         m_castController->state() == ScreenCastController::Streaming)) {
        m_castController->stop();
    }
    resetToDirect();
    showToast(QStringLiteral("已取消连接"));
}

void WirelessCastWindow::startPair()
{
    if (!m_pairAddressEdit || !m_pairCodeEdit) return;
    QString error;
    const bool ok = validatePairInput(&error);
    const QString address = m_pairAddressEdit->text().trimmed();
    const QString code = m_pairCodeEdit->text().trimmed();
    auto *addressBox = fieldBoxFor(m_pairAddressEdit);
    auto *codeBox = fieldBoxFor(m_pairCodeEdit);
    if (addressBox) addressBox->setInvalid(!validAddress(address));
    if (codeBox) codeBox->setInvalid(!QRegularExpression(QStringLiteral("\\d{6}")).match(code).hasMatch());
    if (!ok) {
        setPairError(error);
        (validAddress(address) ? m_pairCodeEdit : m_pairAddressEdit)->setFocus();
        return;
    }
    if (m_castController && m_castController->state() != ScreenCastController::Idle) {
        setPairError(QStringLiteral("请先停止当前投屏"));
        return;
    }
    m_discovery->stop();
    if (m_adbProcess || m_adbBusy) {
        setPairError(QStringLiteral("ADB 正在处理上一个操作，请稍候"));
        return;
    }
    setPairError();
    setPairBusy(true);
    startAdb(AdbAction::Pair, {QStringLiteral("pair"), address, code}, 25000);
}

void WirelessCastWindow::completePairing(const QString &pairAddress)
{
    const int separator = pairAddress.lastIndexOf(QLatin1Char(':'));
    const QString ip = separator > 0 ? pairAddress.left(separator) : QString();
    if (!validIp(ip)) {
        setPairBusy(false);
        setPairError(QStringLiteral("配对返回的 IP 无效，请重新配对"));
        return;
    }
    setPairBusy(false);
    if (m_pairCodeEdit) m_pairCodeEdit->clear();
    m_ipEdit->setText(ip);
    m_userEditedAddress = false;
    m_sessionNameText.clear();
    saveAddress();
    closePairSheet();
    setView(View::Direct);
    setDirectHelper(QStringLiteral("配对成功，请填写手机显示的端口"), QStringLiteral("ok"));
    m_portEdit->setFocus();
    m_portEdit->selectAll();
    startDiscovery();
    showToast(QStringLiteral("配对成功"));
}

void WirelessCastWindow::startDiscovery()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (!isVisible() || m_discovery->isActive()) return;
    if (m_adbProcess || m_adbBusy || m_userEditedAddress) return;
    if (m_castController && m_castController->state() != ScreenCastController::Idle) return;
    if (m_view != View::Direct) return;
    setDirectHelper(QStringLiteral("正在自动查找无线调试设备…"));
    m_discovery->start();
}

void WirelessCastWindow::startDisconnect()
{
    if (m_sessionSerial.isEmpty() || m_adbProcess || m_adbBusy) return;
    startAdb(AdbAction::Disconnect,
             {QStringLiteral("disconnect"), m_sessionSerial}, 5000);
}

void WirelessCastWindow::startAdb(AdbAction action, const QStringList &arguments, int timeoutMs)
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (m_adbProcess) return;
    m_adbAction = action;
    m_adbOutput.clear();
    m_adbBusy = true;
    auto *process = ProcessManager::createProcess(this);
    m_adbProcess = process;
    process->setWorkingDirectory(ResourceExtractor::getResourcePath());
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process == m_adbProcess) m_adbOutput += process->readAllStandardOutput();
    });
    ProcessManager::connectBusiness(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process == m_adbProcess) m_adbOutput += process->readAllStandardError();
    });
    ProcessManager::connectBusiness(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process, action](int exitCode, QProcess::ExitStatus exitStatus) {
        if (process != m_adbProcess) return;
        m_adbOutput += process->readAllStandardOutput();
        m_adbOutput += process->readAllStandardError();
        m_adbTimeout.stop();
        m_adbProcess = nullptr;
        m_adbAction = AdbAction::None;
        m_adbBusy = false;
        ProcessManager::disconnectBusiness(process);
        process->deleteLater();
        handleAdbFinished(action, exitCode, exitStatus, m_adbOutput);
    });
    ProcessManager::connectBusiness(process, &QProcess::errorOccurred, this,
            [this, process, action](QProcess::ProcessError error) {
        if (process != m_adbProcess || error != QProcess::FailedToStart) return;
        m_adbTimeout.stop();
        m_adbProcess = nullptr;
        m_adbAction = AdbAction::None;
        m_adbBusy = false;
        ProcessManager::disconnectBusiness(process);
        process->deleteLater();
        handleAdbFailure(action, QStringLiteral("无法启动 ADB，请检查工具文件"));
    });
    m_adbTimeout.start(timeoutMs);
    process->start(ResourceExtractor::getAdbPath(), arguments);
}

void WirelessCastWindow::cancelAdb()
{
    m_adbTimeout.stop();
    QProcess *process = m_adbProcess;
    m_adbProcess = nullptr;
    m_adbAction = AdbAction::None;
    m_adbBusy = false;
    if (!process) return;
    ProcessManager::disconnectBusiness(process);
    if (process->state() != QProcess::NotRunning) {
        AsyncProcess::dispose(process);
        return;
    }
    process->deleteLater();
}

void WirelessCastWindow::handleAdbFinished(AdbAction action, int exitCode,
                                           QProcess::ExitStatus exitStatus, const QString &output)
{
    const bool ok = exitStatus == QProcess::NormalExit && exitCode == 0;
    if (action == AdbAction::Pair) {
        if (ok && output.contains(QStringLiteral("successfully paired"), Qt::CaseInsensitive))
            handlePairSuccess(m_pairAddressEdit ? m_pairAddressEdit->text().trimmed() : QString());
        else
            handlePairFailure(output);
        return;
    }
    if (action == AdbAction::Connect) {
        const QString lower = output.toLower();
        const bool connected = ok && (lower.contains(QStringLiteral("connected to")) ||
            lower.contains(QStringLiteral("already connected to"))) &&
            !lower.contains(QStringLiteral("failed")) && !lower.contains(QStringLiteral("cannot"));
        if (connected) handleConnectSuccess();
        else handleConnectFailure(output);
        return;
    }
    if (action == AdbAction::Disconnect) {
        if (!ok) showToast(QStringLiteral("无线连接已在本地停止"));
    }
}

void WirelessCastWindow::handleAdbFailure(AdbAction action, const QString &message)
{
    if (action == AdbAction::Pair) {
        setPairBusy(false);
        setPairError(message);
    } else if (action == AdbAction::Connect) {
        m_awaitingStream = false;
        m_reconnecting = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("连接失败"), message, m_sessionSerial);
    }
}

void WirelessCastWindow::handleConnectSuccess()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    m_awaitingStream = true;
    m_lastCastError.clear();
    m_userEditedAddress = false;
    saveAddress();
    updateStreamAddress();
    if (!m_castController) {
        m_awaitingStream = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("投屏启动失败"),
                      QStringLiteral("投屏控制器不可用"), m_sessionSerial);
        return;
    }
    QString error;
    if (!m_castController->startWireless(m_sessionSerial, &error)) {
        m_awaitingStream = false;
        m_reconnecting = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("投屏启动失败"), error, m_sessionSerial);
        return;
    }
}

void WirelessCastWindow::handleConnectFailure(const QString &output)
{
    m_reconnecting = false;
    m_awaitingStream = false;
    m_wantsSession = false;
    m_sessionStarted = false;
    const QString lower = output.toLower();
    QString title = QStringLiteral("连接失败");
    QString message = QStringLiteral("请确认无线调试仍开启，并检查 IP 和端口");
    QString helper = QString::fromUtf8(kErrorHelper);
    if (lower.contains(QStringLiteral("authenticate")) ||
        lower.contains(QStringLiteral("unauthorized")) ||
        lower.contains(QStringLiteral("failed to authenticate"))) {
        title = QStringLiteral("设备尚未授权");
        message = QStringLiteral("请先在手机上通过配对码完成一次配对");
        helper = QStringLiteral("配对后再回到本页重试连接");
    } else if (lower.contains(QStringLiteral("cannot")) ||
               lower.contains(QStringLiteral("failed to connect")) ||
               lower.contains(QStringLiteral("refused")) ||
               lower.contains(QStringLiteral("timed out"))) {
        title = QStringLiteral("连接失败：地址或端口不可达");
        message = QStringLiteral("请以手机当前显示为准，端口可能会变化");
    }
    setErrorState(title, message, m_sessionSerial);
    setErrorHelper(helper);
    if (m_errorPairButton) m_errorPairButton->setVisible(true);
}

void WirelessCastWindow::handlePairSuccess(const QString &pairAddress)
{
    setPairBusy(false);
    completePairing(pairAddress);
}

void WirelessCastWindow::handlePairFailure(const QString &output)
{
    setPairBusy(false);
    const QString lower = output.toLower();
    if (lower.contains(QStringLiteral("wrong")) ||
        lower.contains(QStringLiteral("incorrect")) ||
        lower.contains(QStringLiteral("password")) ||
        lower.contains(QStringLiteral("auth"))) {
        setPairError(QStringLiteral("配对码不正确，请以手机当前显示为准"));
    } else if (lower.contains(QStringLiteral("cannot")) ||
               lower.contains(QStringLiteral("failed to connect")) ||
               lower.contains(QStringLiteral("refused")) ||
               lower.contains(QStringLiteral("timed out"))) {
        setPairError(QStringLiteral("无法连接配对端口，请确认手机配对页面仍打开"));
    } else {
        setPairError(QStringLiteral("配对失败，请检查配对地址和配对码"));
    }
}

void WirelessCastWindow::handleDiscoveryOutput(const QString &output)
{
    if (m_userEditedAddress) return;
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QRegularExpression endpoint(QStringLiteral("(\\d{1,3}(?:\\.\\d{1,3}){3}):(\\d{1,5})"));
    QString firstIp;
    QString firstPort;
    QString matchingIp;
    QString matchingPort;
    const QString currentIp = m_ipEdit ? m_ipEdit->text().trimmed() : QString();
    for (const QString &line : lines) {
        if (!line.contains(QStringLiteral("_adb-tls-connect._tcp."))) continue;
        const QRegularExpressionMatch match = endpoint.match(line);
        if (!match.hasMatch()) continue;
        const QString ip = match.captured(1);
        const QString port = match.captured(2);
        if (!validIp(ip) || !validPort(port)) continue;
        if (firstIp.isEmpty()) {
            firstIp = ip;
            firstPort = port;
        }
        if (!currentIp.isEmpty() && ip == currentIp) {
            matchingIp = ip;
            matchingPort = port;
            break;
        }
    }
    const QString ip = matchingIp.isEmpty() ? firstIp : matchingIp;
    const QString port = matchingIp.isEmpty() ? firstPort : matchingPort;
    if (ip.isEmpty()) {
        if (m_ipEdit && m_ipEdit->text().trimmed().isEmpty())
            setDirectHelper(QStringLiteral("未自动发现设备；请填写手机无线调试主页地址"));
        else
            setDirectHelper(QString::fromUtf8(kDefaultHelper));
        return;
    }
    applyDiscoveredAddress(ip, port);
}

void WirelessCastWindow::applyDiscoveredAddress(const QString &ip, const QString &port)
{
    if (m_userEditedAddress) return;
    if (!validIp(ip) || !validPort(port)) return;
    m_ipEdit->setText(ip);
    m_portEdit->setText(port);
    auto *ipBox = fieldBoxFor(m_ipEdit);
    if (ipBox) ipBox->setInvalid(false);
    if (m_portEdit->property("invalid").toBool()) {
        m_portEdit->setProperty("invalid", false);
        m_portEdit->style()->unpolish(m_portEdit);
        m_portEdit->style()->polish(m_portEdit);
    }
    setDirectHelper(QStringLiteral("已自动发现 %1:%2").arg(ip, port));
    setView(View::Direct);
}

void WirelessCastWindow::handleCastStateChanged()
{
    if (!m_castController) return;
    const ScreenCastController::State state = m_castController->state();
    if (state == ScreenCastController::Starting) {
        if (m_wantsSession && !m_userStopping) setView(View::Connecting);
        return;
    }
    if (state == ScreenCastController::Streaming) {
        if (!m_wantsSession || m_userStopping || !m_castController->isWireless()) return;
        m_sessionSerial = m_castController->currentSerial();
        m_sessionStarted = true;
        m_awaitingStream = false;
        m_reconnecting = false;
        m_lastCastError.clear();
        updateSessionFromManager();
        setView(View::Streaming);
        return;
    }
    if (state == ScreenCastController::Stopping) return;
    if (state != ScreenCastController::Idle) return;

    if (!m_wantsSession || m_userStopping) {
        if (m_view == View::Connecting || m_view == View::Streaming) resetToDirect();
        return;
    }
    if (m_sessionStarted) {
        m_sessionStarted = false;
        if (!m_lastCastError.isEmpty()) {
            const QString message = m_lastCastError;
            m_lastCastError.clear();
            m_wantsSession = false;
            setErrorState(QStringLiteral("投屏已结束"), message, m_sessionSerial);
        } else {
            scheduleReconnect();
        }
    } else if (m_awaitingStream) {
        m_awaitingStream = false;
        m_wantsSession = false;
        const QString message = m_lastCastError.isEmpty()
            ? QStringLiteral("无法启动投屏，请重试") : m_lastCastError;
        m_lastCastError.clear();
        setErrorState(QStringLiteral("投屏启动失败"), message, m_sessionSerial);
    }
}

void WirelessCastWindow::handleCastStartFailed(const QString &message)
{
    m_lastCastError = message;
}

void WirelessCastWindow::scheduleReconnect()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (!m_wantsSession || m_userStopping || m_reconnecting) return;
    m_reconnecting = true;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_lastCastError.clear();
    setView(View::Connecting);
    m_reconnectTimer.start();
}

void WirelessCastWindow::beginReconnect()
{
    if (m_applicationShuttingDown || DeviceOperationLease::applicationShuttingDown()) return;
    if (!m_wantsSession || m_userStopping) {
        m_reconnecting = false;
        return;
    }
    if (m_adbProcess || m_adbBusy) {
        m_reconnectTimer.start(600);
        return;
    }
    if (!validAddress(m_sessionSerial)) {
        m_reconnecting = false;
        m_wantsSession = false;
        setErrorState(QStringLiteral("投屏已断开"),
                      QStringLiteral("无线调试地址无效，请重新连接"), m_sessionSerial);
        return;
    }
    m_lastCastError.clear();
    setView(View::Connecting);
    startAdb(AdbAction::Connect,
             {QStringLiteral("connect"), m_sessionSerial}, 12000);
}

void WirelessCastWindow::stopWirelessSession(bool disconnect)
{
    const QString serial = m_sessionSerial;
    m_userStopping = true;
    m_wantsSession = false;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    cancelPendingConnect();
    if (m_castController && m_castController->state() != ScreenCastController::Idle)
        m_castController->stop();
    resetToDirect();
    if (disconnect && !serial.isEmpty()) {
        startDisconnect();
        showToast(QStringLiteral("已断开无线连接"));
    } else {
        showToast(QStringLiteral("已停止投屏"));
    }
}

void WirelessCastWindow::resetToDirect()
{
    m_reconnectTimer.stop();
    m_reconnecting = false;
    m_awaitingStream = false;
    m_sessionStarted = false;
    setView(View::Direct);
    setDirectHelper(QString::fromUtf8(kDefaultHelper));
    auto *ipBox = m_ipEdit ? fieldBoxFor(m_ipEdit) : nullptr;
    if (ipBox) ipBox->setInvalid(false);
    if (m_portEdit && m_portEdit->property("invalid").toBool()) {
        m_portEdit->setProperty("invalid", false);
        m_portEdit->style()->unpolish(m_portEdit);
        m_portEdit->style()->polish(m_portEdit);
    }
}

void WirelessCastWindow::setErrorState(const QString &title, const QString &message,
                                       const QString &address)
{
    m_awaitingStream = false;
    m_reconnecting = false;
    if (m_errorTitle) m_errorTitle->setText(title);
    if (m_errorDesc) m_errorDesc->setText(message);
    QString ip;
    QString port;
    if (!address.isEmpty()) {
        const int separator = address.lastIndexOf(QLatin1Char(':'));
        if (separator > 0) {
            ip = address.left(separator);
            port = address.mid(separator + 1);
        } else if (validIp(address)) {
            ip = address;
        }
    }
    if (ip.isEmpty() && m_ipEdit) ip = m_ipEdit->text().trimmed();
    if (port.isEmpty() && m_portEdit) port = m_portEdit->text().trimmed();
    if (m_errorIpEdit && validIp(ip)) m_errorIpEdit->setText(ip);
    if (m_errorPortEdit && validPort(port)) m_errorPortEdit->setText(port);
    auto *errorBox = m_errorIpEdit
        ? fieldBoxFor(m_errorIpEdit) : nullptr;
    if (errorBox) errorBox->setInvalid(false);
    if (m_errorPortEdit && m_errorPortEdit->property("invalid").toBool()) {
        m_errorPortEdit->setProperty("invalid", false);
        m_errorPortEdit->style()->unpolish(m_errorPortEdit);
        m_errorPortEdit->style()->polish(m_errorPortEdit);
    }
    setErrorHelper(QString::fromUtf8(kErrorHelper));
    setView(View::Error);
}

void WirelessCastWindow::cancelPendingConnect()
{
    m_discovery->stop();
    if (m_adbAction == AdbAction::Connect || m_adbAction == AdbAction::Pair) {
        cancelAdb();
    }
}

void WirelessCastWindow::openPairSheet()
{
    if (!m_pairOverlay || !m_pairSheet) return;
    m_discovery->stop();
    closeHelpSheet();
    const QString ip = m_ipEdit ? m_ipEdit->text().trimmed() : QString();
    if (validIp(ip) && m_pairAddressEdit) {
        const QString current = m_pairAddressEdit->text().trimmed();
        const QString currentIp = current.section(QLatin1Char(':'), 0, 0);
        if (current.isEmpty() || currentIp != ip)
            m_pairAddressEdit->setText(ip + QLatin1Char(':'));
    }
    setPairError();
    positionOverlays();
    m_pairOverlay->show();
    m_pairOverlay->raise();
    if (m_pairAddressEdit) {
        m_pairAddressEdit->setFocus();
        m_pairAddressEdit->setCursorPosition(m_pairAddressEdit->text().size());
    }
}

void WirelessCastWindow::closePairSheet()
{
    if (m_adbAction == AdbAction::Pair) cancelAdb();
    setPairBusy(false);
    if (m_pairOverlay) m_pairOverlay->hide();
    if (m_view == View::Error) {
        if (m_errorPairButton) m_errorPairButton->setFocus();
    } else if (m_pairEntryButton) {
        m_pairEntryButton->setFocus();
    }
}

void WirelessCastWindow::openHelpSheet()
{
    if (!m_helpOverlay || !m_helpSheet) return;
    closePairSheet();
    positionOverlays();
    m_helpOverlay->show();
    m_helpOverlay->raise();
    if (m_helpCloseButton) m_helpCloseButton->setFocus();
}

void WirelessCastWindow::closeHelpSheet()
{
    if (m_helpOverlay) m_helpOverlay->hide();
    if (m_view == View::Error) {
        if (m_errorHelpButton) m_errorHelpButton->setFocus();
    } else if (m_helpEntryButton) {
        m_helpEntryButton->setFocus();
    }
}

bool WirelessCastWindow::dismissOverlay()
{
    if (m_helpOverlay && m_helpOverlay->isVisible()) {
        closeHelpSheet();
        return true;
    }
    if (m_pairOverlay && m_pairOverlay->isVisible()) {
        closePairSheet();
        return true;
    }
    return false;
}

bool WirelessCastWindow::hasOpenOverlay() const
{
    return (m_pairOverlay && m_pairOverlay->isVisible()) ||
           (m_helpOverlay && m_helpOverlay->isVisible());
}

void WirelessCastWindow::positionOverlays()
{
    const QRect area = rect();
    if (m_pairOverlay) m_pairOverlay->setGeometry(area);
    if (m_helpOverlay) m_helpOverlay->setGeometry(area);
    if (m_pairSheet) m_pairSheet->setMaximumHeight(qMax(240, height() - 20));
    if (m_helpSheet) m_helpSheet->setFixedHeight(qMax(240, height() - 20));
}

void WirelessCastWindow::loadSavedAddress()
{
    QSettings settings;
    QString ip = settings.value(QStringLiteral("WirelessCast/LastIp")).toString().trimmed();
    QString port = settings.value(QStringLiteral("WirelessCast/LastPort")).toString().trimmed();
    if (!validIp(ip)) ip.clear();
    if (!validPort(port)) port.clear();
    if (ip.isEmpty()) {
        const auto entries = DeviceManager::instance()->deviceEntries();
        for (const auto &entry : entries) {
            const int separator = entry.serial.lastIndexOf(QLatin1Char(':'));
            if (separator <= 0) continue;
            const QString candidateIp = entry.serial.left(separator);
            const QString candidatePort = entry.serial.mid(separator + 1);
            if (validIp(candidateIp) && validPort(candidatePort)) {
                ip = candidateIp;
                port = candidatePort;
                break;
            }
        }
    }
    m_userEditedAddress = false;
    if (m_ipEdit) m_ipEdit->setText(ip);
    if (m_portEdit) m_portEdit->setText(port);
}

void WirelessCastWindow::saveAddress()
{
    if (!m_ipEdit || !m_portEdit) return;
    const QString ip = m_ipEdit->text().trimmed();
    const QString port = m_portEdit->text().trimmed();
    if (!validIp(ip)) return;
    QSettings settings;
    settings.setValue(QStringLiteral("WirelessCast/LastIp"), ip);
    if (validPort(port))
        settings.setValue(QStringLiteral("WirelessCast/LastPort"), port);
}

void WirelessCastWindow::prepareForShow()
{
    if (!m_castController) {
        if (m_view != View::Error) setView(View::Direct);
        return;
    }
    const ScreenCastController::State state = m_castController->state();
    if (state != ScreenCastController::Idle && m_castController->isWireless()) {
        m_sessionSerial = m_castController->currentSerial();
        m_wantsSession = true;
        m_userStopping = false;
        if (state == ScreenCastController::Streaming) {
            m_sessionStarted = true;
            m_awaitingStream = false;
            m_reconnecting = false;
            updateSessionFromManager();
            setView(View::Streaming);
        } else if (state == ScreenCastController::Starting) {
            m_awaitingStream = true;
            setView(View::Connecting);
        } else {
            m_wantsSession = false;
            m_userStopping = true;
            resetToDirect();
        }
        return;
    }
    if (state != ScreenCastController::Idle) {
        if (m_view != View::Error) {
            m_wantsSession = false;
            m_userStopping = true;
            setErrorState(QStringLiteral("当前已有投屏会话"),
                          QStringLiteral("请先在主菜单停止当前投屏"), QString());
        }
        return;
    }
    if (m_adbProcess || m_adbBusy) return;
    if (m_wantsSession) return;
    if (m_view == View::Error) return;
    setView(View::Direct);
}

void WirelessCastWindow::notifyExternalCastStop()
{
    m_wantsSession = false;
    m_userStopping = true;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    if (m_view == View::Connecting || m_view == View::Streaming) resetToDirect();
}

void WirelessCastWindow::prepareForApplicationShutdown()
{
    m_applicationShuttingDown = true;
    m_wantsSession = false;
    m_userStopping = true;
    m_sessionStarted = false;
    m_awaitingStream = false;
    m_reconnecting = false;
    m_reconnectTimer.stop();
    m_discovery->stop();
    m_toastTimer.stop();
    // Retain a running QProcess for ProcessManager's subsequent drain. Do not
    // issue adb disconnect or start another command while exiting.
    cancelAdb();
}

void WirelessCastWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    positionOverlays();
    prepareForShow();
    if (m_view == View::Direct && !m_userEditedAddress && !m_adbBusy &&
        (!m_castController || m_castController->state() == ScreenCastController::Idle)) {
        startDiscovery();
    }
}

void WirelessCastWindow::hideEvent(QHideEvent *event)
{
    m_discovery->stop();
    closePairSheet();
    closeHelpSheet();
    QWidget::hideEvent(event);
}

void WirelessCastWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionOverlays();
}
