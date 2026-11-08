#ifndef ROOTCATALOG_H
#define ROOTCATALOG_H

#include "rootplan.h"
#include <QDateTime>
#include <QList>

namespace Root::Catalog {
// RS256 signs the exact decoded UTF-8 payload bytes, never reserialized JSON.
bool verifyEnvelope(const QByteArray &envelope, const QJsonObject &trustedKeys,
                    qint64 highestSequence, QJsonObject *catalog, QString *error = nullptr,
                    const QDateTime &now = QDateTime::currentDateTimeUtc());
bool validatePayload(const QJsonObject &catalog, qint64 highestSequence,
                     QString *error = nullptr,
                     const QDateTime &now = QDateTime::currentDateTimeUtc());
bool validateTrustedKeys(const QJsonObject &trustedKeys, QString *error = nullptr);
// Executed Windows engines are pinned by this application, never by a server.
bool compatibleTools(const QJsonObject &set, QString *error = nullptr);
QString familyName(Family family);
QJsonObject selectSet(const QJsonObject &catalog, const QString &family, const QString &kmi,
                      const QString &id = QString(), QString *error = nullptr);
QJsonObject selectSet(const QJsonObject &catalog, Family family, const QString &kmi,
                      const QString &id = QString(), QString *error = nullptr);
QList<Manager> managers(const QJsonObject &catalog, const QString &kmi,
                       bool automaticEntries = true);
}

#endif
