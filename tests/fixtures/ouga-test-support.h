#ifndef OUGA_TEST_SUPPORT_H
#define OUGA_TEST_SUPPORT_H

#include "deviceoperationlease.h"
#include "ougaziparchive.h"
#include "ougaflashplanner.h"
#include "ougaflashservice.h"
#include "ougaflashwindow.h"
#include "ougapayloadextractor.h"
#include "ougapreparation.h"
#include "resourceextractor.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QMutex>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTcpServer>
#include <QTcpSocket>
#include <QRegularExpression>
#include <QRadioButton>
#include <QUuid>
#include <QtEndian>
#include <QtTest>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <thread>
using namespace Ouga;
namespace OugaTestSupport {
extern QString testRoot, testResourceDirectory;
QByteArray read(const QString &p);
bool put(const QString &p, const QByteArray &b);
class AuxiliaryFixture {
public:
  bool install(const QStringList &names);
  ~AuxiliaryFixture();
private:
  QMap<QString, QByteArray> previous;
};
void le16(QByteArray &b, int at, quint16 v);
void le32(QByteArray &b, int at, quint32 v);
void le64(QByteArray &b, int at, quint64 v);
QByteArray sparse();
QByteArray arb(quint32 value);
QByteArray vi(quint64 v);
QByteArray pb(int n, const QByteArray &v);
// Manifest-only fixtures; extraction is performed by this test executable.
QByteArray payloadPartition(const QByteArray &name, int type,
                            bool oldMetadata = false,
                            const QByteArray &operationExtras = {});
QByteArray payloadCounterPartition(const QByteArray &name, int operations);
QByteArray payloadContainer(const QByteArray &manifest);
QByteArray payloadBytes(bool delta = false, quint64 minorVersion = 0,
                        bool oldMetadata = false);
QByteArray mixedPayloadBytes();
// Real, decodable full payload for the in-process extractor (block size 4096).
struct NativeOp {
  int type;
  quint64 start, blocks;
  QByteArray data;
};
QByteArray sha(const QByteArray &b);
// Encoders live in ougapayloadfixtures.cpp: codec headers declare a global
// read() that would shadow this file's ::read helper.
} // namespace
QByteArray xzBytes(const QByteArray &in);
QByteArray bzBytes(const QByteArray &in);
QByteArray zstdCompressedBytes();
QByteArray zstdBytes(const QByteArray &in, bool unknownSize = false,
                     bool rle = false);
namespace OugaTestSupport {
// image: expected partition contents; ops: data already encoded per type.
QByteArray nativePartition(const QByteArray &name, const QByteArray &image,
                           const QVector<NativeOp> &ops, QByteArray *blob);
QByteArray nativeImage(int blocks, char seed);
// boot: REPLACE + REPLACE_XZ + ZERO; vendor: REPLACE_BZ.
QByteArray nativePayloadBytes(QByteArray *boot, QByteArray *vendor);
// Real ZSTD compressed block + RAW/RLE + unknown-size, multi-block frames.
QByteArray nativeZstdPayloadBytes(QMap<QString, QByteArray> *expected);
// Minimal single-entry ZIP; method 0 stores, 8 claims deflate.
QByteArray zipBytes(const QByteArray &name, const QByteArray &data,
                    quint16 method = 0, bool duplicate = false);
QByteArray zip64PayloadBytes(const QByteArray &payload);
// Generic OTA ZIP fixtures. zlib.h cannot be included here: its unistd.h
// read() shadows this file's ::read helper. The DEFLATE payload below was
// produced once with raw deflate (level 9) over deflateFixtureData().
quint32 crcOf(const QByteArray &data);
QByteArray deflateFixtureData();
QByteArray deflateFixturePayload();
struct ZipFixtureEntry {
  QByteArray name;
  QByteArray data;    // Uncompressed bytes, used for the CRC.
  QByteArray stored;  // Bytes placed in the archive.
  quint16 method;
};
QByteArray zipFixture(const QVector<ZipFixtureEntry> &items);
// Local-only Range fixture: records exactly what extraction asked for. No
// production ROM service, adb or fastboot is involved in these tests.
class PayloadRangeServer : public QTcpServer {
public:
  QByteArray source;
  QString fault;
  quint64 bytesSent = 0;
  int requests = 0, missingRange = 0, missingIdentity = 0;
  QList<QPair<quint64, quint64>> ranges;
  PayloadRangeServer(const QByteArray &bytes, const QString &mode = {});
  QUrl url() const;
};
QByteArray superBytes();
Device fixtureDevice(Platform platform = Platform::Qualcomm,
                     const QString &slot = "a", bool userspace = true);
Device cowCapacityDevice(Platform platform, const QString &slot);
QString dump(const Device &d);
QStringList commands(const Plan &p);
class FakeRunner final : public OugaCommandRunner {
public:
  Device device = fixtureDevice();
  QStringList trace, boundTrace;
  QList<int> readTimeouts;
  QList<QPair<int, bool>> controlledPolicies;
  QString failAt, failOutput = "FAILED (remote: test failure)";
  int failCode = 1;
  bool normal = true, holdFlash = false, stuckMode = false, failOnce = false,
       disconnected = false, multipleDevices = true;
  std::function<void(const QStringList &)> after;
  std::function<void(Device &, int)> beforeProbe;
  std::function<QString(int)> deviceList;
  std::function<QString()> userspaceOutput;
  std::function<QString()> allOutput;
  std::function<QString()> unlockedOutput, oemOutput;
  std::function<QString(int)> slotOutput;
  std::function<QString()> hasSlotOutput;
  int slotQueries = 0, slotExitCode = 0;
  bool slotNormal = true, holdSlot = false;
  int deviceLists = 0;
  int probes = 0, outputStyle = 0;
  bool markedOutput = false;
  bool active = false;
  void runWithPolicy(const QString &program, const QStringList &args, int timeoutMs, bool acceptOkay) override;
  void run(const QString &, const QStringList &args, int readTimeoutMs) override;
  void complete(int c, bool n, const QString &out);
  bool running() const override;
};
} // namespace

#endif
