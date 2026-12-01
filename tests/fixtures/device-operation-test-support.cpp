#include "../device-operation-tests.h"

namespace DeviceOperationTestSupport {
QString fixturePath;
QString fastbootOverride;
QString adbOverride;

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
bool putFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
void zipLe16(QByteArray &b, int at, quint16 v)
{
    qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
void zipLe32(QByteArray &b, int at, quint32 v)
{
    qToLittleEndian(v, reinterpret_cast<uchar *>(b.data() + at));
}
// Stored-only OTA ZIP with correct central-directory CRC values; the UI test
// only needs the generic ZIP mode, real DEFLATE is covered by OugaTests.
QByteArray storedZip(const QVector<QPair<QByteArray, QByteArray>> &entries)
{
    QByteArray out, cd;
    for (const auto &entry : entries) {
        const quint32 crc = quint32(crc32(crc32(0L, Z_NULL, 0),
            reinterpret_cast<const Bytef *>(entry.second.constData()),
            uInt(entry.second.size())));
        QByteArray local(30, 0);
        zipLe32(local, 0, 0x04034b50);
        zipLe16(local, 4, 20);
        zipLe16(local, 6, 0x800);
        zipLe32(local, 14, crc);
        zipLe32(local, 18, quint32(entry.second.size()));
        zipLe32(local, 22, quint32(entry.second.size()));
        zipLe16(local, 26, quint16(entry.first.size()));
        QByteArray central(46, 0);
        zipLe32(central, 0, 0x02014b50);
        zipLe16(central, 4, 20);
        zipLe16(central, 6, 20);
        zipLe16(central, 8, 0x800);
        zipLe32(central, 16, crc);
        zipLe32(central, 20, quint32(entry.second.size()));
        zipLe32(central, 24, quint32(entry.second.size()));
        zipLe16(central, 28, quint16(entry.first.size()));
        zipLe32(central, 42, quint32(out.size()));
        cd += central + entry.first;
        out += local + entry.first + entry.second;
    }
    QByteArray end(22, 0);
    zipLe32(end, 0, 0x06054b50);
    zipLe16(end, 8, quint16(entries.size()));
    zipLe16(end, 10, quint16(entries.size()));
    zipLe32(end, 12, quint32(cd.size()));
    zipLe32(end, 16, quint32(out.size()));
    return out + cd + end;
}
QByteArray payloadTestImage()
{
    QByteArray image(8192, 0);
    for (int i = 0; i < image.size(); ++i)
        image[i] = char((i * 31 + 7) & 0xff);
    return image;
}
QByteArray payloadVarint(quint64 value)
{
    QByteArray out;
    while (value >= 0x80) {
        out.append(char((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.append(char(value));
    return out;
}
QByteArray payloadField(int field, const QByteArray &data)
{
    QByteArray out = payloadVarint(quint64(field) << 3 | 2);
    out += payloadVarint(quint64(data.size()));
    out += data;
    return out;
}
QByteArray payloadVarintField(int field, quint64 value)
{
    return payloadVarint(quint64(field) << 3) + payloadVarint(value);
}
QByteArray payloadWithImage(const QByteArray &name, const QByteArray &image)
{
    const QByteArray hash =
        QCryptographicHash::hash(image, QCryptographicHash::Sha256);
    QByteArray info = payloadVarintField(1, quint64(image.size()));
    info += payloadField(2, hash);
    QByteArray extent = payloadVarintField(1, 0);
    extent += payloadVarintField(2, quint64(image.size() / 4096));
    QByteArray operation = payloadVarintField(1, 0); // REPLACE
    operation += payloadVarintField(2, 0);          // data_offset
    operation += payloadVarintField(3, quint64(image.size()));
    operation += payloadField(6, extent);
    operation += payloadField(8, hash);
    QByteArray partition = payloadField(1, name) + payloadField(7, info);
    partition += payloadField(8, operation);
    QByteArray manifest = payloadVarintField(3, 4096);
    manifest += payloadField(13, partition);
    QByteArray header(24, 0);
    header.replace(0, 4, "CrAU");
    qToBigEndian<quint64>(2, reinterpret_cast<uchar *>(header.data() + 4));
    qToBigEndian<quint64>(quint64(manifest.size()),
                          reinterpret_cast<uchar *>(header.data() + 12));
    return header + manifest + image;
}
} // namespace DeviceOperationTestSupport

using namespace DeviceOperationTestSupport;

// 测试专用链接替身：所有业务进程只能启动隔离目录内的本测试程序副本。
QString ResourceExtractor::getResourcePath() { return fixturePath; }
QString ResourceExtractor::getAdbPath()
{
    return adbOverride.isEmpty() ? fixturePath + "/adb.exe" : adbOverride;
}
QString ResourceExtractor::getFastbootPath()
{
    return fastbootOverride.isEmpty() ? fixturePath + "/fastboot.exe" : fastbootOverride;
}
QString ResourceExtractor::getNeilImagePath() { return fixturePath + "/Neil.jpg"; }

void DeviceOperationTests::initTestCase()
{
    // All UI tests are offline, including lazily-opened Openlist pages.
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 1));
    // Device enumeration must use the fake tools even when a real ADB server is running.
    qputenv("ADB_SERVER_SOCKET", "tcp:0");
    QCoreApplication::setOrganizationName("OrangeToolsTests");
    QCoreApplication::setApplicationName("DeviceOperationTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::tempPath()+"/settings");
    DeviceOperationLease::setIdleCheck([] {
        return !ProcessManager::hasActiveDeviceProcesses();
    });
    DeviceOperationLease::setReadyCheck([](QObject *context, DeviceOperationLease::ReadyCallback done) {
        DeviceManager::instance()->whenChannelsReady(context, std::move(done));
    });
    connect(DeviceOperationLease::instance(), &DeviceOperationLease::changed, this, [](bool held) {
        if (held) DeviceManager::instance()->pauseMonitoring();
        else DeviceManager::instance()->resumeMonitoring();
    });
}

void DeviceOperationTests::init()
{
    DeviceRebootSupport::cleanupToolsForTest() = [](const QStringList &, QObject *context,
                                                 std::function<void()> done) {
        QTimer::singleShot(0, context, std::move(done));
    };
    fixture.reset(new QTemporaryDir(QDir::tempPath() + "/OrangeOperationTests-XXXXXX"));
    QVERIFY(fixture->isValid());
    fixture->setAutoRemove(false); // Keep test evidence for manual cleanup.
    fixturePath = fixture->path();
    fastbootOverride.clear();
    adbOverride.clear();
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), ResourceExtractor::getAdbPath()));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), ResourceExtractor::getFastbootPath()));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/scrcpy.exe"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),
                        fixturePath + "/payload-dumper-go.exe"));
    QFile::remove(fixturePath + "/payload-behavior.txt");
    QVERIFY(putFile(fixturePath + "/mode.txt", "fastboot"));
    QVERIFY(putFile(fixturePath + "/behavior.txt", "hang"));
    messages = 0;
    lastMessage.clear();
    connect(&messageCloser, &QTimer::timeout, this, [this]() {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
            if (auto *message = qobject_cast<QMessageBox *>(widget)) {
                if (message->isVisible()) { ++messages; lastMessage = message->text(); message->accept(); }
            }
        }
    });
    messageCloser.start(10);
}

void DeviceOperationTests::cleanup()
{
    QTRY_VERIFY_WITH_TIMEOUT(!ConfigIoService::hasPendingTasks(), 20000);
    messageCloser.stop();
    disconnect(&messageCloser, nullptr, this, nullptr);
    auto *manager = DeviceManager::instance();
    const bool sessionLeaked = manager->consoleSessionActive();
    if (sessionLeaked) manager->endConsoleSession(nullptr);
    if (manager->manuallyPaused()) manager->setManualPause(false);
    manager->stopMonitoring();
    ProcessTestSupport::stopAllProcesses();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(manager->m_fullModeRefCount, 0);
    // Native tool windows are released after their retained launcher is deleted.
    QTRY_COMPARE(manager->m_adbOnlyRefCount, 0);
    QTRY_COMPARE(manager->m_connectionRefCount, 0);
    manager->m_runState = DeviceManager::RunState::Running;
    manager->m_probe->phase = DeviceProbe::Phase::Idle;
    manager->setDetectedDevice(DeviceManager::None, {});
    manager->m_snapshot = {};
    PayloadWindow::setOutputRootForTest(QString());
    PayloadWindow::setLocalProbeHookForTest({});
    fixture.reset();
    DeviceRebootSupport::cleanupToolsForTest() = {};
    QVERIFY2(!sessionLeaked, "CMD console session leaked across tests");
}

void DeviceOperationTests::awaitFastboot(DeviceCheckWindow &window)
{
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::Fastboot, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_probe->active(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_information->active(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->m_information->process->state(), QProcess::NotRunning, 5000);
    DeviceManager::instance()->m_probe->pollTimer->stop();
    window.updateUIForMode(DeviceManager::Fastboot);
}

void DeviceOperationTests::awaitAdb(DeviceCheckWindow &window)
{
    QVERIFY(putFile(fixturePath + "/mode.txt", "adb"));
    window.show();
    QTRY_COMPARE_WITH_TIMEOUT(DeviceManager::instance()->currentMode(), DeviceManager::ADB, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_probe->active(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!DeviceManager::instance()->m_information->active(), 5000);
    DeviceManager::instance()->m_probe->pollTimer->stop();
    window.updateUIForMode(DeviceManager::ADB);
}

bool DeviceOperationTests::awaitFlashStarted(DeviceCheckWindow &window)
{
    // 预检 getvar 会先短暂占用 currentProcess，必须等真正的 flash 阶段，
    // 否则测试会捕获探测进程或在进程切换时解引用空指针。
    const bool reachedFlash = QTest::qWaitFor([this]() {
        return QFile::exists(fixturePath + "/flash-started.txt");
    }, 5000);
    if (!reachedFlash) return false;
    return QTest::qWaitFor([&window]() {
        return window.flashController->currentProcess && window.flashController->currentProcess->state() == QProcess::Running;
    }, 5000);
}

bool DeviceOperationTests::writeFakeCmdBat()
{
    return putFile(fixturePath + "/CMD.bat",
                   "@echo off\r\nping -n 60 127.0.0.1 >nul\r\n");
}

int DeviceOperationTests::deviceCommandCount() const
{
    int count = 0;
    for (const QString &file : QDir(fixturePath).entryList({"command-*.json"}, QDir::Files)) {
        const QJsonArray record = QJsonDocument::fromJson(
            readFile(fixturePath + "/" + file)).array();
        if (record.isEmpty()) continue;
        const QString tool = record.at(0).toString();
        if (tool == QStringLiteral("adb") || tool == QStringLiteral("fastboot")) ++count;
    }
    return count;
}

int DeviceOperationTests::scrcpyCommandCount() const
{
    int count = 0;
    for (const QString &file : QDir(fixturePath).entryList({"command-*.json"}, QDir::Files)) {
        const QJsonArray record = QJsonDocument::fromJson(
            readFile(fixturePath + "/" + file)).array();
        if (!record.isEmpty() && record.at(0).toString() == QStringLiteral("scrcpy")) ++count;
    }
    return count;
}

bool DeviceOperationTests::dropFiles(QWidget &window, const QList<QUrl> &urls)
{
    QMimeData mime;
    mime.setUrls(urls);
    QDragEnterEvent enter(QPoint(30, 80), Qt::CopyAction | Qt::MoveAction, &mime,
                          Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    if (!enter.isAccepted()) return false;
    if (enter.dropAction() != Qt::CopyAction) return false;
    QDropEvent drop(QPointF(30, 80), Qt::CopyAction | Qt::MoveAction, &mime,
                    Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

QList<QJsonArray> DeviceOperationTests::pushes() const
{
    QList<QJsonArray> result;
    for (const QFileInfo &file : QDir(fixturePath).entryInfoList({"command-*.json"}, QDir::Files)) {
        const QJsonArray command = QJsonDocument::fromJson(readFile(file.absoluteFilePath())).array();
        if (command.contains("push")) result.append(command);
    }
    return result;
}

QString DeviceOperationTests::audit() const
{
    QString result;
    // 配置工具在 config-tools/<编号> 内启动，审计文件需递归收集。
    QDirIterator it(fixturePath, {"command-*.json"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext())
        result += QString::fromUtf8(readFile(it.next())) + '\n';
    return result;
}
