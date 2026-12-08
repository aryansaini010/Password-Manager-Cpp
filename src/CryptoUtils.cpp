#include "CryptoUtils.h"
#include <QMessageAuthenticationCode>
#include <QCryptographicHash>
#include <QRandomGenerator>

#include <openssl/evp.h>
#include <memory>

namespace {
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
const unsigned char* bytes(const QByteArray& b) { return reinterpret_cast<const unsigned char*>(b.constData()); }
unsigned char* bytes(QByteArray& b) { return reinterpret_cast<unsigned char*>(b.data()); }
}

QByteArray CryptoUtils::hmacSha256(const QByteArray& key, const QByteArray& data) {
    QMessageAuthenticationCode mac(QCryptographicHash::Sha256);
    mac.setKey(key);
    mac.addData(data);
    return mac.result();
}

QByteArray CryptoUtils::deriveKey(const QString& password, const QByteArray& salt, int iterations, int keyLength) {
    const QByteArray pw = password.toUtf8();
    QByteArray key(keyLength, 0);
    if (PKCS5_PBKDF2_HMAC(pw.constData(), pw.size(), bytes(salt), salt.size(), iterations,
                          EVP_sha256(), keyLength, bytes(key)) != 1) {
        return QByteArray();
    }
    return key;
}

QByteArray CryptoUtils::generateRandomBytes(int size) {
    QByteArray result;
    result.resize(size);
    for (int i = 0; i < size; ++i) {
        result[i] = static_cast<char>(QRandomGenerator::system()->generate() % 256);
    }
    return result;
}

// AES-256-GCM. Output layout: 12-byte nonce | ciphertext | 16-byte tag
QByteArray CryptoUtils::encrypt(const QByteArray& data, const QByteArray& key) {
    if (key.size() != 32) return QByteArray();
    const QByteArray nonce = generateRandomBytes(12);
    QByteArray out(data.size(), 0);
    QByteArray tag(16, 0);
    int len = 0;

    CipherContext ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!ctx
        || EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce)) != 1
        || EVP_EncryptUpdate(ctx.get(), bytes(out), &len, bytes(data), data.size()) != 1
        || EVP_EncryptFinal_ex(ctx.get(), bytes(out) + len, &len) != 1
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, 16, tag.data()) != 1) {
        return QByteArray();
    }
    return nonce + out + tag;
}

QByteArray CryptoUtils::decrypt(const QByteArray& blob, const QByteArray& key, bool& ok) {
    ok = false;
    if (key.size() != 32 || blob.size() < 12 + 16) return QByteArray();
    const QByteArray nonce = blob.left(12);
    const QByteArray cipher = blob.mid(12, blob.size() - 28);
    QByteArray tag = blob.right(16);
    QByteArray out(cipher.size(), 0);
    int len = 0;

    CipherContext ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!ctx
        || EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce)) != 1
        || EVP_DecryptUpdate(ctx.get(), bytes(out), &len, bytes(cipher), cipher.size()) != 1
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, 16, tag.data()) != 1
        || EVP_DecryptFinal_ex(ctx.get(), bytes(out) + len, &len) != 1) {
        return QByteArray(); // wrong password or tampered vault
    }
    ok = true;
    return out;
}

// Only used once, to open and convert vaults made by the older version
QByteArray CryptoUtils::decryptLegacy(const QByteArray& dataWithMac, const QByteArray& key, bool& ok) {
    ok = false;
    if (dataWithMac.size() < 16 + 32) return QByteArray(); // Need at least IV + MAC
    
    int dataSize = dataWithMac.size() - 32;
    QByteArray payload = dataWithMac.left(dataSize);
    QByteArray receivedMac = dataWithMac.right(32);
    
    QByteArray expectedMac = hmacSha256(key, payload);
    if (expectedMac != receivedMac) {
        return QByteArray(); // Authentication failed
    }
    
    QByteArray iv = payload.left(16);
    QByteArray encrypted = payload.mid(16);
    QByteArray decrypted = encrypted;
    
    for (int i = 0; i < decrypted.size(); ++i) {
        if (i % 32 == 0) {
            QByteArray blockData = iv + QByteArray::number(i / 32);
            QByteArray keystream = hmacSha256(key, blockData);
            for (int j = 0; j < 32 && i + j < decrypted.size(); ++j) {
                decrypted[i + j] = decrypted[i + j] ^ keystream[j];
            }
        }
    }
    
    ok = true;
    return decrypted;
}
