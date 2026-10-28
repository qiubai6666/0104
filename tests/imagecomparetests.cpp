#include <QtTest>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "imagecompare.h"

namespace {

QByteArray patternData(int size, int seed)
{
    QByteArray data(size, Qt::Uninitialized);
    for (int i = 0; i < size; ++i) {
        data[i] = char((i * 31 + seed * 17) % 251);
    }
    return data;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QString expectedHash(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

}  // namespace

class ImageCompareTests : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void identicalFiles();
    void differentSameSizeReportsFirstOffset();
    void differenceAcrossChunkBoundary();
    void differentSizeSamePrefix();
    void differentSizeEarlyDifference();
    void emptyFiles();
    void emptyVersusNonEmpty();
    void missingAndDirectoryReportErrors();
    void samePathComparedOnce();
    void presetCancelStopsWithoutHashes();

private:
    QString path(const QString &name) const { return m_dir->path() + "/" + name; }
    std::unique_ptr<QTemporaryDir> m_dir;
};

void ImageCompareTests::init()
{
    m_dir.reset(new QTemporaryDir(QDir::tempPath() + "/ImageCompareTests-XXXXXX"));
    QVERIFY(m_dir->isValid());
}

void ImageCompareTests::cleanup()
{
    m_dir.reset();
}

void ImageCompareTests::identicalFiles()
{
    QVERIFY(QDir().mkpath(path("镜像 目录")));
    const QByteArray data = patternData(2 * 1024 * 1024 + 345, 3);
    const QString a = path("镜像 目录/系统 镜像.img");
    const QString b = path("镜像 目录/copy.img");
    QVERIFY(writeFile(a, data));
    QVERIFY(writeFile(b, data));

    ImageCompare::Control control;
    const ImageCompare::Result result = ImageCompare::compare(a, b, &control);
    QCOMPARE(result.status, ImageCompare::Status::Identical);
    QCOMPARE(result.sizeA, qint64(data.size()));
    QCOMPARE(result.sizeB, qint64(data.size()));
    QCOMPARE(result.firstDiffOffset, qint64(-1));
    QVERIFY(!result.diffAtShorterEnd);
    QCOMPARE(result.sha256A, expectedHash(data));
    QCOMPARE(result.sha256B, expectedHash(data));
    QCOMPARE(result.sha256A.size(), 64);
    QCOMPARE(result.sha256A, result.sha256A.toLower());
    QCOMPARE(control.progress.load(), 100);
    QVERIFY(result.error.isEmpty());
}

void ImageCompareTests::differentSameSizeReportsFirstOffset()
{
    QByteArray left = patternData(1024 * 1024 + 64, 5);
    QByteArray right = left;
    right[700000] = char(right[700000] ^ 0x5A);
    const QString a = path("a.img");
    const QString b = path("b.img");
    QVERIFY(writeFile(a, left));
    QVERIFY(writeFile(b, right));

    const ImageCompare::Result result = ImageCompare::compare(a, b);
    QCOMPARE(result.status, ImageCompare::Status::Different);
    QCOMPARE(result.firstDiffOffset, qint64(700000));
    QVERIFY(!result.diffAtShorterEnd);
    QCOMPARE(result.sha256A, expectedHash(left));
    QCOMPARE(result.sha256B, expectedHash(right));
}

void ImageCompareTests::differenceAcrossChunkBoundary()
{
    const qint64 offset = 1024 * 1024 + 7;
    QByteArray left = patternData(int(offset) + 512, 7);
    QByteArray right = left;
    right[int(offset)] = char(right[int(offset)] ^ 0xFF);
    QVERIFY(writeFile(path("a.bin"), left));
    QVERIFY(writeFile(path("b.bin"), right));

    const ImageCompare::Result result = ImageCompare::compare(path("a.bin"), path("b.bin"));
    QCOMPARE(result.status, ImageCompare::Status::Different);
    QCOMPARE(result.firstDiffOffset, offset);
}

void ImageCompareTests::differentSizeSamePrefix()
{
    const QByteArray prefix = patternData(3 * 1024 * 1024, 11);
    const QByteArray tail = patternData(1024 * 1024 + 23, 13);
    const QString a = path("short.img");
    const QString b = path("long.img");
    QVERIFY(writeFile(a, prefix));
    QVERIFY(writeFile(b, prefix + tail));

    const ImageCompare::Result result = ImageCompare::compare(a, b);
    QCOMPARE(result.status, ImageCompare::Status::Different);
    QCOMPARE(result.firstDiffOffset, qint64(prefix.size()));
    QVERIFY(result.diffAtShorterEnd);
    QCOMPARE(result.sha256A, expectedHash(prefix));
    QCOMPARE(result.sha256B, expectedHash(prefix + tail));
}

void ImageCompareTests::differentSizeEarlyDifference()
{
    QByteArray left = patternData(3 * 1024 * 1024, 17);
    QByteArray right = left;
    right[123] = char(right[123] ^ 0x11);
    right += patternData(2 * 1024 * 1024, 19);
    const QString a = path("a.img");
    const QString b = path("b.img");
    QVERIFY(writeFile(a, left));
    QVERIFY(writeFile(b, right));

    const ImageCompare::Result result = ImageCompare::compare(a, b);
    QCOMPARE(result.status, ImageCompare::Status::Different);
    QCOMPARE(result.firstDiffOffset, qint64(123));
    QVERIFY(!result.diffAtShorterEnd);
    QCOMPARE(result.sha256A, expectedHash(left));
    QCOMPARE(result.sha256B, expectedHash(right));
}

void ImageCompareTests::emptyFiles()
{
    const QString a = path("empty-a.img");
    const QString b = path("empty-b.img");
    QVERIFY(writeFile(a, QByteArray()));
    QVERIFY(writeFile(b, QByteArray()));

    ImageCompare::Control control;
    const ImageCompare::Result result = ImageCompare::compare(a, b, &control);
    QCOMPARE(result.status, ImageCompare::Status::Identical);
    QCOMPARE(result.sizeA, qint64(0));
    QCOMPARE(result.sizeB, qint64(0));
    QCOMPARE(result.firstDiffOffset, qint64(-1));
    QCOMPARE(result.sha256A,
             QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(result.sha256B, result.sha256A);
    QCOMPARE(control.progress.load(), 100);
}

void ImageCompareTests::emptyVersusNonEmpty()
{
    const QByteArray data = patternData(64, 23);
    QVERIFY(writeFile(path("empty.img"), QByteArray()));
    QVERIFY(writeFile(path("data.img"), data));

    const ImageCompare::Result result = ImageCompare::compare(path("empty.img"), path("data.img"));
    QCOMPARE(result.status, ImageCompare::Status::Different);
    QCOMPARE(result.sizeA, qint64(0));
    QCOMPARE(result.sizeB, qint64(data.size()));
    QCOMPARE(result.firstDiffOffset, qint64(0));
    QVERIFY(result.diffAtShorterEnd);
    QCOMPARE(result.sha256A,
             QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(result.sha256B, expectedHash(data));
}

void ImageCompareTests::missingAndDirectoryReportErrors()
{
    QVERIFY(writeFile(path("real.img"), patternData(128, 29)));
    ImageCompare::Result result = ImageCompare::compare(path("missing.img"), path("real.img"));
    QCOMPARE(result.status, ImageCompare::Status::Error);
    QVERIFY(result.error.contains(QStringLiteral("镜像 A")));
    result = ImageCompare::compare(path("real.img"), path("missing.img"));
    QCOMPARE(result.status, ImageCompare::Status::Error);
    QVERIFY(result.error.contains(QStringLiteral("镜像 B")));
    result = ImageCompare::compare(m_dir->path(), path("real.img"));
    QCOMPARE(result.status, ImageCompare::Status::Error);
    QVERIFY(result.error.contains(QStringLiteral("镜像 A")));
}

void ImageCompareTests::samePathComparedOnce()
{
    const QByteArray data = patternData(1024 * 1024 + 9, 31);
    const QString a = path("same.img");
    QVERIFY(writeFile(a, data));

    ImageCompare::Control control;
    const ImageCompare::Result result = ImageCompare::compare(a, a, &control);
    QCOMPARE(result.status, ImageCompare::Status::Identical);
    QCOMPARE(result.firstDiffOffset, qint64(-1));
    QCOMPARE(result.sha256A, expectedHash(data));
    QCOMPARE(result.sha256B, result.sha256A);
    QCOMPARE(control.progress.load(), 100);
}

void ImageCompareTests::presetCancelStopsWithoutHashes()
{
    QVERIFY(writeFile(path("a.img"), patternData(4096, 37)));
    QVERIFY(writeFile(path("b.img"), patternData(4096, 37)));
    ImageCompare::Control control;
    control.cancel.store(true);
    const ImageCompare::Result result = ImageCompare::compare(path("a.img"), path("b.img"), &control);
    QCOMPARE(result.status, ImageCompare::Status::Cancelled);
    QVERIFY(result.sha256A.isEmpty());
    QVERIFY(result.sha256B.isEmpty());
    QCOMPARE(control.progress.load(), 0);
}

QTEST_GUILESS_MAIN(ImageCompareTests)
#include "imagecomparetests.moc"
