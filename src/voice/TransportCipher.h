#pragma once

#include <QByteArray>

namespace tc {

// AES-256-GCM for the voice transport (discord's aead_aes256_gcm_rtpsize): with the system's
// crypto, bcrypt on windows and openssl elsewhere
class TransportCipher
{
public:
    TransportCipher();
    ~TransportCipher();
    TransportCipher(const TransportCipher &) = delete;
    TransportCipher &operator=(const TransportCipher &) = delete;

    // the 32 byte secret_key from the session description
    bool setKey(const QByteArray &key);
    bool ready() const { return keyed; }

    // nonce is 12 bytes. out gets the ciphertext followed by the 16 byte tag
    bool encrypt(const QByteArray &nonce, const QByteArray &aad, const char *plain, qsizetype plainSize, QByteArray &out);
    // in is ciphertext followed by the tag. false if it doesn't authenticate
    bool decrypt(const QByteArray &nonce, const QByteArray &aad, const char *in, qsizetype inSize, QByteArray &out);

    static constexpr int TagSize = 16;

private:
    struct State;
    State *d;
    bool keyed = false;
};

} // namespace tc
