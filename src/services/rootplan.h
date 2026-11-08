#ifndef ROOTPLAN_H
#define ROOTPLAN_H

#include <QByteArray>
#include <QMap>
#include <QJsonObject>
#include <QStringList>

namespace Root {
enum class Family { Unsupported, Magisk, KernelSU, SukiSU, APatch };
struct Manager {
    QString name, title, tag, reason, version, versionCode, channel, path, releaseAsset;
    QJsonObject resourceSet;
    bool automatic = false;
    QString automaticType;
    Family family = Family::Unsupported;
    bool supported() const { return family != Family::Unsupported && reason.isEmpty(); }
};
struct Device {
    QString serial, kernel, kmi, abi, codename, fingerprint, slot;
    QStringList partitions;
};
struct BootHeader {
    quint32 version = 0, kernelSize = 0, ramdiskSize = 0, osVersion = 0;
};
struct LkmRelease {
    QString tag, baseUrl, managerAsset;
};
Manager manager(const QString &filename, const QString &folder = QString());
QString managerPath(const Manager &manager);
bool lkmRelease(const Manager &manager, LkmRelease *release, QString *error = nullptr);
QString kmi(const QString &kernel);
bool kernelMatches(const QByteArray &image, const QString &deviceKernel, QString *error);
bool bootHeader(const QByteArray &header, quint64 imageSize, BootHeader *result, QString *error);
QString selectPartition(Family family, const Device &device, QString *error = nullptr);
QString fastbootValue(const QString &output, const QString &key);
bool flashTarget(const QString &serial, const QString &product, const Device &device,
                 const QString &partition, const QString &userspace, const QString &size,
                 quint64 imageSize, QString *target, QString *error);
bool metadataMatches(const QMap<QString, QString> &metadata, const Device &device, QString *error);
}
#endif
