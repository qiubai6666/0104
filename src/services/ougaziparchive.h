#ifndef OUGAZIPARCHIVE_H
#define OUGAZIPARCHIVE_H
#include "ougapayloadreader.h"
#include <atomic>
#include <functional>

// Central-directory view of an OTA ZIP, used when the archive has no usable
// payload.bin (for example MIUI recovery packages with .new.dat.br images).
// Remote archives stay random-access: only the directory and the bytes of the
// selected entries are requested, never the whole archive.
struct OugaZipEntry {
  QByteArray nameBytes; // Raw central-directory name, used to validate the
                        // local header of the same entry.
  QString name;         // UTF-8 display name with '/' separators.
  quint16 flags = 0;
  quint16 method = 0;
  quint32 crc32 = 0;
  quint64 compressed = 0;
  quint64 uncompressed = 0;
  quint64 localHeader = 0;
};

class OugaZipArchive {
public:
  enum class List { NotZip, Ok, Other };
  // Other covers malformed or ambiguous archives; like locate(), a structural
  // failure leaves error empty so callers can keep their own message. Read
  // failures do set it.
  static List list(const OugaRandomAccessReader &reader,
                   QVector<OugaZipEntry> *entries, quint64 *cdOffset = nullptr,
                   QString *error = nullptr);
  // Validate the local header against its central-directory entry and return
  // the first data byte. Structural mismatch leaves error empty.
  static bool dataOffset(const OugaRandomAccessReader &reader,
                         const OugaZipEntry &entry, quint64 cdOffset,
                         quint64 *offset, QString *error = nullptr);
  struct Callbacks {
    std::function<void(const QString &)> started;
    std::function<void(const QString &)> finished;
    std::function<void(const QString &, quint64 done, quint64 total)>
        entryProgress;
    std::function<void(quint64 done, quint64 total)> progress;
  };
  // Sequential STORED / raw-DEFLATE extraction under output, preserving each
  // entry's relative path. Every file is size- and CRC-verified and published
  // through <name>.partial, so a failure or cancel never leaves a truncated
  // file under the final name.
  static QString extract(
      const QSharedPointer<OugaRandomAccessReader> &reader,
      const QVector<OugaZipEntry> &entries, quint64 cdOffset,
      const QString &output, const std::atomic_bool &cancel,
      const Callbacks &callbacks);
};
#endif
