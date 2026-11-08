#ifndef ROOTCATALOGTESTSUPPORT_H
#define ROOTCATALOGTESTSUPPORT_H

#include <QByteArray>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstring>
#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#endif

inline QString rootCatalogToolHash(const QString &role)
{
    if (role == "magiskboot") return "c46497e35823cf1336a0b3b3b224fd7e08b084476544ba8a8c2515b9de664808";
    if (role == "ksud") return "c259b0111a4fc6ab21f0f1a6d56b66cf87b377e3f87325340c8221fff904b88f";
    if (role == "kptools") return "a65fbd0acb34a2e1e775184a50275437496669ce48cd1541b954d9336a194bd6";
    return {};
}

// Ephemeral test-only RSA key. The private key never leaves the BCrypt handle.
class RootCatalogTestSigner {
public:
    explicit RootCatalogTestSigner(unsigned int bits = 3072)
    {
#ifdef Q_OS_WIN
        if (BCryptOpenAlgorithmProvider(&m_algorithm, BCRYPT_RSA_ALGORITHM, nullptr, 0) < 0 ||
            BCryptGenerateKeyPair(m_algorithm, &m_key, bits, 0) < 0 || BCryptFinalizeKeyPair(m_key, 0) < 0) return;
        ULONG required = 0;
        if (BCryptExportKey(m_key, nullptr, BCRYPT_RSAPUBLIC_BLOB, nullptr, 0, &required, 0) < 0) return;
        QByteArray blob(required, 0);
        if (BCryptExportKey(m_key, nullptr, BCRYPT_RSAPUBLIC_BLOB, reinterpret_cast<PUCHAR>(blob.data()), required, &required, 0) < 0) return;
        BCRYPT_RSAKEY_BLOB header{}; std::memcpy(&header, blob.constData(), sizeof(header));
        const QJsonObject key{{"id", "test-key"}, {"exponent", base64(blob.mid(sizeof(header), header.cbPublicExp))},
            {"modulus", base64(blob.mid(sizeof(header) + header.cbPublicExp, header.cbModulus))}};
        m_keys = {{"keys", QJsonArray{key}}};
#else
        Q_UNUSED(bits)
#endif
    }
    ~RootCatalogTestSigner()
    {
#ifdef Q_OS_WIN
        if (m_key) BCryptDestroyKey(m_key);
        if (m_algorithm) BCryptCloseAlgorithmProvider(m_algorithm, 0);
#endif
    }
    RootCatalogTestSigner(const RootCatalogTestSigner &) = delete;
    RootCatalogTestSigner &operator=(const RootCatalogTestSigner &) = delete;
    bool valid() const { return !m_keys.isEmpty(); }
    QJsonObject keys() const { return m_keys; }
    static QString base64(const QByteArray &bytes)
    {
        return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    }
    QByteArray sign(const QByteArray &payload) const
    {
#ifdef Q_OS_WIN
        if (!valid()) return {};
        QByteArray hash = QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
        BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
        ULONG required = 0;
        if (BCryptSignHash(m_key, &padding, reinterpret_cast<PUCHAR>(hash.data()), ULONG(hash.size()), nullptr, 0, &required, BCRYPT_PAD_PKCS1) < 0) return {};
        QByteArray signature(required, 0);
        if (BCryptSignHash(m_key, &padding, reinterpret_cast<PUCHAR>(hash.data()), ULONG(hash.size()), reinterpret_cast<PUCHAR>(signature.data()), required, &required, BCRYPT_PAD_PKCS1) < 0) return {};
        signature.resize(required); return signature;
#else
        Q_UNUSED(payload) return {};
#endif
    }
    QByteArray envelope(const QJsonObject &payload) const
    {
        const QByteArray bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
        return QJsonDocument(QJsonObject{{"algorithm", "RS256"}, {"keyId", "test-key"},
            {"payload", base64(bytes)}, {"signature", base64(sign(bytes))}}).toJson(QJsonDocument::Compact);
    }
private:
    QJsonObject m_keys;
#ifdef Q_OS_WIN
    BCRYPT_ALG_HANDLE m_algorithm = nullptr;
    BCRYPT_KEY_HANDLE m_key = nullptr;
#endif
};

#endif
