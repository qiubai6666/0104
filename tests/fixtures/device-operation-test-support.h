#ifndef DEVICE_OPERATION_TEST_SUPPORT_H
#define DEVICE_OPERATION_TEST_SUPPORT_H

#include <QtTest>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QPixmap>
#include <QFontInfo>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QWindow>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QThread>
#include <QSemaphore>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include "devicecheckwindow.h"
#include "device-flash-controller.h"
#include "screencastcontroller.h"
#include "wirelesscastwindow.h"
#include "menuwidget.h"
#include "repairwindow.h"
#include "tool-workspace-window.h"
#include "payloadwindow.h"
#include "payload-zip-model.h"
#include "img-extraction-service.h"
#include <QListView>
#include <QAbstractItemModelTester>
#include "uihelper.h"
#include "ougapackage.h"
#include "configwindow.h"
#include <QLineEdit>
#include <QDragMoveEvent>
#include <QCheckBox>
#include <QLabel>
#include "devicemanager.h"
#include "device-probe.h"
#include "device-information-query.h"
#include "processmanager.h"
#include "process-test-support.h"
#include "application-shutdown.h"
#include "screen-scaling.h"
#include "scaled-window-content.h"
#include "resourceextractor.h"
#include "shellcommand.h"
#include "ougaflashwindow.h"
#include "xiaomiflashwindow.h"
#include "visualflashwindow.h"
#include "visualflashservice.h"
#include "visualflashtable.h"
#include "partitiontablemodel.h"
#include "openlistwindow.h"
#include "openlistinstaller.h"
#include "deviceoperationlease.h"
#include "externallauncher.h"
#include <QSettings>
#include <QUuid>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QNetworkProxy>
#include <QPushButton>
#include <QHeaderView>
#include <QTableView>
#include <QLockFile>
#include <QVBoxLayout>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QPlainTextEdit>
#include <QRadioButton>
#include <QHash>
#include <QSet>
#include <QtEndian>
#include <zlib.h>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

class ScopedFlashTimeouts
{
public:
    ScopedFlashTimeouts()
    {
        set("ORANGE_FASTBOOT_PROBE_TIMEOUT_MS", "800");
        set("ORANGE_FASTBOOT_SETTLE_MS", "50");
        set("ORANGE_FASTBOOT_REBOOT_TIMEOUT_MS", "1200");
        set("ORANGE_FASTBOOT_REAPPEAR_TIMEOUT_MS", "5000");
        set("ORANGE_FASTBOOT_REAPPEAR_CONFIRMED_GRACE_MS", "300");
        set("ORANGE_FASTBOOT_REAPPEAR_GRACE_MS", "1200");
        set("ORANGE_FLASH_IDLE_TIMEOUT_MS", "5000");
        set("ORANGE_FLASH_TOTAL_TIMEOUT_MS", "15000");
        set("ORANGE_FASTBOOT_WRITE_DELAY_MS", "20");
        set("ORANGE_FASTBOOT_RECOVERY_SETTLE_MS", "20");
        set("ORANGE_FASTBOOT_RECOVERY_STABLE_MS", "20");
        set("ORANGE_SYSTEM_RECOVERY_ADB_TIMEOUT_MS", "3000");
        set("ORANGE_SYSTEM_RECOVERY_FASTBOOT_TIMEOUT_MS", "3000");
        set("ORANGE_SYSTEM_RECOVERY_STABLE_MS", "20");
        set("ORANGE_ADB_REBOOT_TIMEOUT_MS", "1200");
    }
    ~ScopedFlashTimeouts()
    {
        for (auto it = m_previous.constBegin(); it != m_previous.constEnd(); ++it) {
            if (m_wasSet.contains(it.key())) qputenv(it.key().constData(), it.value());
            else qunsetenv(it.key().constData());
        }
    }
    void set(const char *name, const QByteArray &value)
    {
        const QByteArray key(name);
        if (!m_previous.contains(key)) {
            m_previous.insert(key, qgetenv(name));
            if (qEnvironmentVariableIsSet(name)) m_wasSet.insert(key);
        }
        qputenv(name, value);
    }
private:
    QHash<QByteArray, QByteArray> m_previous;
    QSet<QByteArray> m_wasSet;
};

namespace DeviceOperationTestSupport {
extern QString fixturePath;
extern QString fastbootOverride;
extern QString adbOverride;
QByteArray readFile(const QString &path);
bool putFile(const QString &path, const QByteArray &data);
void zipLe16(QByteArray &b, int at, quint16 v);
void zipLe32(QByteArray &b, int at, quint32 v);
QByteArray storedZip(const QVector<QPair<QByteArray, QByteArray>> &entries);
QByteArray payloadTestImage();
QByteArray payloadVarint(quint64 value);
QByteArray payloadField(int field, const QByteArray &data);
QByteArray payloadVarintField(int field, quint64 value);
QByteArray payloadWithImage(const QByteArray &name, const QByteArray &image);

class PayloadRangeServer : public QTcpServer
{
public:
    explicit PayloadRangeServer(const QByteArray &bytes) : source(bytes)
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket *socket = nextPendingConnection();
                auto input = std::make_shared<QByteArray>();
                auto handled = std::make_shared<bool>(false);
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this,
                        [this, socket, input, handled] {
                    *input += socket->readAll();
                    if (*handled || !input->contains("\r\n\r\n"))
                        return;
                    *handled = true;
                    const auto match = QRegularExpression(
                        "Range: bytes=([0-9]+)-([0-9]+)",
                        QRegularExpression::CaseInsensitiveOption)
                        .match(QString::fromLatin1(*input));
                    if (!match.hasMatch()) {
                        socket->write("HTTP/1.1 400 Bad Request\r\n"
                                      "Content-Length: 0\r\n\r\n");
                        socket->disconnectFromHost();
                        return;
                    }
                    const quint64 begin = match.captured(1).toULongLong();
                    const quint64 end = match.captured(2).toULongLong();
                    if (begin > end || end >= quint64(source.size())) {
                        socket->write("HTTP/1.1 416 Range Not Satisfiable\r\n"
                                      "Content-Length: 0\r\n\r\n");
                        socket->disconnectFromHost();
                        return;
                    }
                    const QByteArray body =
                        source.mid(qsizetype(begin), qsizetype(end - begin + 1));
                    QByteArray header =
                        "HTTP/1.1 206 Partial Content\r\nConnection: close\r\n";
                    header += "Content-Range: bytes " + QByteArray::number(begin) +
                              "-" + QByteArray::number(end) + "/" +
                              QByteArray::number(source.size()) + "\r\n";
                    header += "ETag: \"fixture\"\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n";
                    socket->write(header + body);
                    socket->disconnectFromHost();
                });
            }
        });
        if (!listen(QHostAddress::LocalHost, 0))
            qFatal("Payload Range fixture cannot listen");
    }
    QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/payload.bin")
                        .arg(serverPort()));
    }

private:
    QByteArray source;
};
} // namespace DeviceOperationTestSupport

#endif
