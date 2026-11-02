#include "resourceextractor.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

// 持有拒绝写入/删除共享的只读句柄，模拟运行中 exe 的镜像锁定。
class LockedFile
{
public:
    explicit LockedFile(const QString &path)
    {
#ifdef Q_OS_WIN
        const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        m_handle = CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
        Q_UNUSED(path);
#endif
    }

    ~LockedFile() { release(); }

    bool isValid() const
    {
#ifdef Q_OS_WIN
        return m_handle != INVALID_HANDLE_VALUE;
#else
        return false;
#endif
    }

    void release()
    {
#ifdef Q_OS_WIN
        if (m_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_handle);
            m_handle = INVALID_HANDLE_VALUE;
        }
#endif
    }

private:
#ifdef Q_OS_WIN
    HANDLE m_handle = INVALID_HANDLE_VALUE;
#endif
};

QByteArray embeddedBytes(const QString &relativePath)
{
    QFile file(":/qiubai/qiubai/" + relativePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QByteArray fileBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

bool writeBytes(const QString &path, const QByteArray &data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(data) == data.size() && file.flush();
}

QString sha256(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QByteArray alteredCopy(QByteArray data)
{
    if (!data.isEmpty()) {
        data[0] = char(data.at(0) ^ 0x01);
    }
    return data;
}

}  // namespace

class ResourceExtractorTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void extractsAllResources();
    void cmdBatKeepsGbkMenuAndUtf8CommandOutput();
    void rewritesChangedUnlockedFile();
    void keepsLockedIdenticalFile();
    void reportsLockedChangedFile();
    void reportsLockedNeilImage();

private:
    QTemporaryDir *m_work = nullptr;
    QString m_target;
    QString m_neil;
};

void ResourceExtractorTests::initTestCase()
{
    const QString tempRoot = QDir::cleanPath(QDir::fromNativeSeparators(QDir::tempPath()));
    QVERIFY2(tempRoot.contains(QStringLiteral("/TEMP/"), Qt::CaseInsensitive),
             "Set TEMP/TMP to a private project TEMP subdirectory");
}

void ResourceExtractorTests::init()
{
    m_work = new QTemporaryDir(QDir::tempPath() + QStringLiteral("/resource-extractor-XXXXXX"));
    QVERIFY(m_work->isValid());
    m_target = m_work->path() + QStringLiteral("/resources");
    m_neil = m_work->path() + QStringLiteral("/Neil.jpg");
}

void ResourceExtractorTests::cleanup()
{
    delete m_work;
    m_work = nullptr;
    m_target.clear();
    m_neil.clear();
}

void ResourceExtractorTests::extractsAllResources()
{
    QStringList failed;
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil, &failed));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral(", "))));
    for (const QString &name : {QStringLiteral("adb.exe"), QStringLiteral("fastboot.exe"),
                                QStringLiteral("source.properties"),
                                QStringLiteral("bin/manifest.json")}) {
        QVERIFY2(QFileInfo::exists(m_target + "/" + name), qPrintable(name));
    }
    QVERIFY(QFileInfo::exists(m_neil));
}

void ResourceExtractorTests::cmdBatKeepsGbkMenuAndUtf8CommandOutput()
{
    const QByteArray bytes = embeddedBytes(QStringLiteral("CMD.bat"));
    QVERIFY(!bytes.isEmpty());
    QVERIFY(!bytes.startsWith(QByteArray::fromHex("EFBBBF")));
    for (int index = 0; index < bytes.size(); ++index) {
        if (bytes.at(index) == '\n') {
            QVERIFY2(index > 0 && bytes.at(index - 1) == '\r', "CMD.bat must keep CRLF");
        }
    }
    // “查看设备”的 GBK 字节；UTF-8/转码回归会立刻破坏这段。
    QVERIFY(bytes.contains(QByteArray::fromHex("B2E9BFB4C9E8B1B8")));
    const int chcpUtf8 = bytes.indexOf(QByteArrayLiteral("chcp 65001"));
    const int command = bytes.indexOf(QByteArrayLiteral("%cmd%"));
    const int result = bytes.indexOf(QByteArrayLiteral("set \"cmd_rc=%ERRORLEVEL%\""));
    const int restore = bytes.indexOf(QByteArrayLiteral("chcp %orig_cp%"));
    QVERIFY(chcpUtf8 >= 0);
    QVERIFY(command > chcpUtf8);
    QVERIFY(result > command);
    QVERIFY(restore > result);
    QVERIFY(bytes.contains(QByteArrayLiteral(
        "for /f \"tokens=2 delims=:\" %%A in ('chcp')")));
    QVERIFY(bytes.contains(QByteArrayLiteral("if not defined orig_cp set \"orig_cp=936\"")));

    QStringList failed;
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil, &failed));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral(", "))));
    QCOMPARE(fileBytes(m_target + QStringLiteral("/CMD.bat")), bytes);
}

void ResourceExtractorTests::rewritesChangedUnlockedFile()
{
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil));
    const QString path = m_target + QStringLiteral("/source.properties");
    QVERIFY(writeBytes(path, QByteArrayLiteral("corrupted")));

    QStringList failed;
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil, &failed));
    QVERIFY(failed.isEmpty());
    QCOMPARE(sha256(fileBytes(path)), sha256(embeddedBytes(QStringLiteral("source.properties"))));
}

void ResourceExtractorTests::keepsLockedIdenticalFile()
{
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil));
    const QString adb = m_target + QStringLiteral("/adb.exe");
    const QString fastboot = m_target + QStringLiteral("/fastboot.exe");
    const QString manifest = m_target + QStringLiteral("/bin/manifest.json");
    const QString stale = m_target + QStringLiteral("/stale.txt");
    const QByteArray adbBefore = fileBytes(adb);
    QVERIFY(!adbBefore.isEmpty());

    LockedFile lock(adb);
    QVERIFY(lock.isValid());
    QVERIFY2(!QFile::remove(adb), "The test lock must deny delete/write sharing");
    QVERIFY(QFile::remove(fastboot));
    QVERIFY(QFile::remove(manifest));
    QVERIFY(writeBytes(stale, QByteArrayLiteral("stale")));

    QStringList failed;
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil, &failed));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral(", "))));
    QCOMPARE(sha256(fileBytes(adb)), sha256(adbBefore));
    QVERIFY(QFileInfo::exists(fastboot));
    QVERIFY(QFileInfo::exists(manifest));
    QVERIFY(!QFileInfo::exists(stale));

    lock.release();
    QVERIFY(QDir(m_target).removeRecursively());
}

void ResourceExtractorTests::reportsLockedChangedFile()
{
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil));
    const QString path = m_target + QStringLiteral("/source.properties");
    const QString fastboot = m_target + QStringLiteral("/fastboot.exe");
    const QByteArray changed = alteredCopy(fileBytes(path));
    QVERIFY(!changed.isEmpty());
    QVERIFY(writeBytes(path, changed));

    LockedFile lock(path);
    QVERIFY(lock.isValid());
    QVERIFY(QFile::remove(fastboot));

    QStringList failed;
    QVERIFY(!ResourceExtractor::extractResources(m_target, m_neil, &failed));
    QCOMPARE(failed, QStringList{QStringLiteral("source.properties")});
    QCOMPARE(fileBytes(path), changed);
    QVERIFY(QFileInfo::exists(fastboot));

    lock.release();
    QVERIFY(QDir(m_target).removeRecursively());
}

void ResourceExtractorTests::reportsLockedNeilImage()
{
    QVERIFY(ResourceExtractor::extractResources(m_target, m_neil));
    const QByteArray changed = alteredCopy(fileBytes(m_neil));
    QVERIFY(!changed.isEmpty());
    QVERIFY(writeBytes(m_neil, changed));

    LockedFile lock(m_neil);
    QVERIFY(lock.isValid());

    QStringList failed;
    QVERIFY(!ResourceExtractor::extractResources(m_target, m_neil, &failed));
    QCOMPARE(failed, QStringList{QStringLiteral("Neil.jpg")});
    QCOMPARE(fileBytes(m_neil), changed);

    lock.release();
    QVERIFY(QDir(m_target).removeRecursively());
    QVERIFY(QFile::remove(m_neil));
}

QTEST_GUILESS_MAIN(ResourceExtractorTests)
#include "resourceextractortests.moc"
