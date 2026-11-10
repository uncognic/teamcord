#include "voice/TransportCipher.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace tc {

#ifdef Q_OS_WIN

struct TransportCipher::State {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
};

TransportCipher::TransportCipher()
    : d(new State)
{
    if (BCryptOpenAlgorithmProvider(&d->alg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0) {
        d->alg = nullptr;
        return;
    }
    BCryptSetProperty(d->alg, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(const_cast<wchar_t *>(BCRYPT_CHAIN_MODE_GCM)),
                      sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
}

TransportCipher::~TransportCipher()
{
    if (d->key)
        BCryptDestroyKey(d->key);
    if (d->alg)
        BCryptCloseAlgorithmProvider(d->alg, 0);
    delete d;
}

bool TransportCipher::setKey(const QByteArray &key)
{
    if (!d->alg || key.size() != 32)
        return false;
    if (d->key) {
        BCryptDestroyKey(d->key);
        d->key = nullptr;
    }
    keyed = BCryptGenerateSymmetricKey(d->alg, &d->key, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char *>(key.data())),
                                       ULONG(key.size()), 0)
            >= 0;
    return keyed;
}

namespace {

BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO modeInfo(const QByteArray &nonce, const QByteArray &aad, UCHAR *tag)
{
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = reinterpret_cast<PUCHAR>(const_cast<char *>(nonce.data()));
    info.cbNonce = ULONG(nonce.size());
    info.pbAuthData = aad.isEmpty() ? nullptr : reinterpret_cast<PUCHAR>(const_cast<char *>(aad.data()));
    info.cbAuthData = ULONG(aad.size());
    info.pbTag = tag;
    info.cbTag = TransportCipher::TagSize;
    return info;
}

} // namespace

bool TransportCipher::encrypt(const QByteArray &nonce, const QByteArray &aad, const char *plain, qsizetype plainSize, QByteArray &out)
{
    if (!keyed)
        return false;
    out.resize(plainSize + TagSize);
    auto *buf = reinterpret_cast<UCHAR *>(out.data());
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info = modeInfo(nonce, aad, buf + plainSize);
    ULONG written = 0;
    const NTSTATUS st = BCryptEncrypt(d->key, reinterpret_cast<PUCHAR>(const_cast<char *>(plain)), ULONG(plainSize), &info, nullptr, 0,
                                      buf, ULONG(plainSize), &written, 0);
    return st >= 0 && written == ULONG(plainSize);
}

bool TransportCipher::decrypt(const QByteArray &nonce, const QByteArray &aad, const char *in, qsizetype inSize, QByteArray &out)
{
    if (!keyed || inSize < TagSize)
        return false;
    const qsizetype size = inSize - TagSize;
    out.resize(size);
    UCHAR tag[TagSize];
    memcpy(tag, in + size, TagSize);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info = modeInfo(nonce, aad, tag);
    ULONG written = 0;
    const NTSTATUS st = BCryptDecrypt(d->key, reinterpret_cast<PUCHAR>(const_cast<char *>(in)), ULONG(size), &info, nullptr, 0,
                                      reinterpret_cast<PUCHAR>(out.data()), ULONG(size), &written, 0);
    return st >= 0;
}

#else

struct TransportCipher::State {
    QByteArray key;
    EVP_CIPHER_CTX *ctx = nullptr;
};

TransportCipher::TransportCipher()
    : d(new State)
{
    d->ctx = EVP_CIPHER_CTX_new();
}

TransportCipher::~TransportCipher()
{
    EVP_CIPHER_CTX_free(d->ctx);
    delete d;
}

bool TransportCipher::setKey(const QByteArray &key)
{
    if (key.size() != 32 || !d->ctx)
        return false;
    d->key = key;
    keyed = true;
    return true;
}

bool TransportCipher::encrypt(const QByteArray &nonce, const QByteArray &aad, const char *plain, qsizetype plainSize, QByteArray &out)
{
    if (!keyed)
        return false;
    EVP_CIPHER_CTX *ctx = d->ctx;
    const auto *key = reinterpret_cast<const unsigned char *>(d->key.constData());
    const auto *iv = reinterpret_cast<const unsigned char *>(nonce.constData());
    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
        || EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, int(nonce.size()), nullptr) != 1
        || EVP_EncryptInit_ex(ctx, nullptr, nullptr, key, iv) != 1)
        return false;
    int len = 0;
    if (!aad.isEmpty()
        && EVP_EncryptUpdate(ctx, nullptr, &len, reinterpret_cast<const unsigned char *>(aad.constData()), int(aad.size())) != 1)
        return false;
    out.resize(plainSize + TagSize);
    auto *buf = reinterpret_cast<unsigned char *>(out.data());
    if (EVP_EncryptUpdate(ctx, buf, &len, reinterpret_cast<const unsigned char *>(plain), int(plainSize)) != 1)
        return false;
    int fin = 0;
    if (EVP_EncryptFinal_ex(ctx, buf + len, &fin) != 1)
        return false;
    return EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, TagSize, buf + plainSize) == 1;
}

bool TransportCipher::decrypt(const QByteArray &nonce, const QByteArray &aad, const char *in, qsizetype inSize, QByteArray &out)
{
    if (!keyed || inSize < TagSize)
        return false;
    EVP_CIPHER_CTX *ctx = d->ctx;
    const auto *key = reinterpret_cast<const unsigned char *>(d->key.constData());
    const auto *iv = reinterpret_cast<const unsigned char *>(nonce.constData());
    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
        || EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, int(nonce.size()), nullptr) != 1
        || EVP_DecryptInit_ex(ctx, nullptr, nullptr, key, iv) != 1)
        return false;
    int len = 0;
    if (!aad.isEmpty()
        && EVP_DecryptUpdate(ctx, nullptr, &len, reinterpret_cast<const unsigned char *>(aad.constData()), int(aad.size())) != 1)
        return false;
    const qsizetype size = inSize - TagSize;
    out.resize(size);
    auto *buf = reinterpret_cast<unsigned char *>(out.data());
    if (EVP_DecryptUpdate(ctx, buf, &len, reinterpret_cast<const unsigned char *>(in), int(size)) != 1)
        return false;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, TagSize, const_cast<char *>(in + size)) != 1)
        return false;
    int fin = 0;
    return EVP_DecryptFinal_ex(ctx, buf + len, &fin) == 1;
}

#endif

} // namespace tc
