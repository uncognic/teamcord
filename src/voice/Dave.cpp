#include "voice/Dave.h"

#include <dave/dave.h>

#include <QDebug>

namespace tc {

namespace {

void mlsFailure(const char *source, const char *reason, void *)
{
    qWarning("dave: %s: %s", source, reason);
}

QByteArray take(uint8_t *data, size_t length)
{
    QByteArray out(reinterpret_cast<const char *>(data), qsizetype(length));
    daveFree(data);
    return out;
}

QByteArray idText(Snowflake id)
{
    return QByteArray::number(id);
}

// libdave says everything it does on stderr unless told otherwise: only what went wrong, through qt
void logSink(DAVELoggingSeverity severity, const char *file, int line, const char *message)
{
    if (severity == DAVE_LOGGING_SEVERITY_ERROR)
        qWarning("dave error (%s:%d): %s", file, line, message);
    else if (severity == DAVE_LOGGING_SEVERITY_WARNING)
        qWarning("dave: %s", message);
}

} // namespace

Dave::Dave(Snowflake selfId, Snowflake channelId)
    : self(selfId), channel(channelId)
{
    static const bool quiet = [] {
        daveSetLogSinkCallback(logSink);
        return true;
    }();
    Q_UNUSED(quiet);
    session = daveSessionCreate(nullptr, nullptr, mlsFailure, nullptr);
    encryptor = daveEncryptorCreate();
    // nothing to encrypt with until the group has keys: frames go out as they are meanwhile
    daveEncryptorSetPassthroughMode(encryptor, true);
}

Dave::~Dave()
{
    for (DAVEDecryptorHandle d : std::as_const(decryptors))
        daveDecryptorDestroy(d);
    daveEncryptorDestroy(encryptor);
    daveSessionDestroy(session);
}

int Dave::maxVersion()
{
    return daveMaxSupportedProtocolVersion();
}

QByteArray Dave::start(int version)
{
    protocolVersion = version;
    if (version == 0) {
        daveSessionReset(session);
        pending = -1;
        daveEncryptorSetPassthroughMode(encryptor, true);
        sealing = false;
        for (DAVEDecryptorHandle d : std::as_const(decryptors))
            daveDecryptorTransitionToPassthroughMode(d, true);
        return {};
    }
    // the group is the call: its channel
    daveSessionInit(session, uint16_t(version), channel, idText(self).constData());
    for (Snowflake u : std::as_const(users))
        daveSessionAddRecognizedUser(session, idText(u).constData());
    uint8_t *kp = nullptr;
    size_t len = 0;
    daveSessionGetMarshalledKeyPackage(session, &kp, &len);
    return kp ? take(kp, len) : QByteArray();
}

void Dave::setExternalSender(const QByteArray &data)
{
    daveSessionSetExternalSender(session, reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()));
}

QByteArray Dave::processProposals(const QByteArray &data)
{
    uint8_t *out = nullptr;
    size_t len = 0;
    daveSessionProcessProposals(session, reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()), &out, &len);
    return out ? take(out, len) : QByteArray();
}

bool Dave::processCommit(const QByteArray &commit)
{
    DAVECommitResultHandle r = daveSessionProcessCommit(session, reinterpret_cast<const uint8_t *>(commit.constData()), size_t(commit.size()));
    if (!r)
        return false;
    const bool failed = daveCommitResultIsFailed(r);
    daveCommitResultDestroy(r);
    return !failed;
}

bool Dave::processWelcome(const QByteArray &welcome)
{
    DAVEWelcomeResultHandle r = daveSessionProcessWelcome(session, reinterpret_cast<const uint8_t *>(welcome.constData()), size_t(welcome.size()));
    if (!r)
        return false;
    daveWelcomeResultDestroy(r);
    return true;
}

void Dave::addUser(Snowflake userId)
{
    if (userId == self || users.contains(userId))
        return;
    users.insert(userId);
    daveSessionAddRecognizedUser(session, idText(userId).constData());
}

void Dave::removeUser(Snowflake userId)
{
    users.remove(userId);
    daveSessionRemoveRecognizedUser(session, idText(userId).constData());
    if (DAVEDecryptorHandle d = decryptors.take(userId))
        daveDecryptorDestroy(d);
}

void Dave::prepareTransition(int transitionId, int newVersion)
{
    pending = transitionId;
    pendingVersion = newVersion;
    // the first one, when we join: nobody to wait for
    if (transitionId == 0)
        executeTransition(0);
}

bool Dave::executeTransition(int transitionId)
{
    if (transitionId != pending)
        return false;
    pending = -1;
    protocolVersion = pendingVersion;
    if (protocolVersion == 0) {
        daveEncryptorSetPassthroughMode(encryptor, true);
        sealing = false;
        for (DAVEDecryptorHandle d : std::as_const(decryptors))
            daveDecryptorTransitionToPassthroughMode(d, true);
        return true;
    }
    applyKeys();
    return true;
}

void Dave::applyKeys()
{
    // the library copies what it's given, so each one goes right after
    if (DAVEKeyRatchetHandle mine = daveSessionGetKeyRatchet(session, idText(self).constData())) {
        daveEncryptorSetKeyRatchet(encryptor, mine);
        daveEncryptorSetPassthroughMode(encryptor, false);
        sealing = true;
        daveKeyRatchetDestroy(mine);
    }
    for (Snowflake u : std::as_const(users)) {
        DAVEKeyRatchetHandle theirs = daveSessionGetKeyRatchet(session, idText(u).constData());
        if (!theirs)
            continue;
        DAVEDecryptorHandle d = decryptorFor(u);
        daveDecryptorTransitionToKeyRatchet(d, theirs);
        daveKeyRatchetDestroy(theirs);
    }
}

DAVEDecryptorHandle Dave::decryptorFor(Snowflake userId)
{
    DAVEDecryptorHandle &d = decryptors[userId];
    if (!d) {
        d = daveDecryptorCreate();
        if (protocolVersion == 0)
            daveDecryptorTransitionToPassthroughMode(d, true);
    }
    return d;
}

QByteArray Dave::encrypt(quint32 ssrc, const QByteArray &frame, bool video)
{
    if (protocolVersion == 0)
        return frame;
    // video keeps its nal headers readable (libdave knows which bytes), so it can still be packetized
    const DAVEMediaType type = video ? DAVE_MEDIA_TYPE_VIDEO : DAVE_MEDIA_TYPE_AUDIO;
    daveEncryptorAssignSsrcToCodec(encryptor, ssrc, video ? DAVE_CODEC_H264 : DAVE_CODEC_OPUS);
    QByteArray out(qsizetype(daveEncryptorGetMaxCiphertextByteSize(encryptor, type, size_t(frame.size()))), Qt::Uninitialized);
    size_t written = 0;
    const DAVEEncryptorResultCode r = daveEncryptorEncrypt(encryptor, type, ssrc, reinterpret_cast<const uint8_t *>(frame.constData()),
                                                          size_t(frame.size()), reinterpret_cast<uint8_t *>(out.data()), size_t(out.size()), &written);
    if (r != DAVE_ENCRYPTOR_RESULT_CODE_SUCCESS)
        return {};
    out.truncate(qsizetype(written));
    return out;
}

QByteArray Dave::decrypt(Snowflake userId, const QByteArray &frame, bool video)
{
    const DAVEMediaType type = video ? DAVE_MEDIA_TYPE_VIDEO : DAVE_MEDIA_TYPE_AUDIO;
    if (protocolVersion == 0 && !decryptors.contains(userId))
        return frame;
    DAVEDecryptorHandle d = decryptorFor(userId);
    QByteArray out(qsizetype(daveDecryptorGetMaxPlaintextByteSize(d, type, size_t(frame.size()))), Qt::Uninitialized);
    size_t written = 0;
    const DAVEDecryptorResultCode r = daveDecryptorDecrypt(d, type, reinterpret_cast<const uint8_t *>(frame.constData()),
                                                          size_t(frame.size()), reinterpret_cast<uint8_t *>(out.data()), size_t(out.size()), &written);
    if (r != DAVE_DECRYPTOR_RESULT_CODE_SUCCESS)
        return {};
    out.truncate(qsizetype(written));
    return out;
}

void Dave::fingerprint(Snowflake userId, std::function<void(const QByteArray &)> done)
{
    auto *keep = new std::function<void(const QByteArray &)>(std::move(done));
    daveSessionGetPairwiseFingerprint(
        session, uint16_t(protocolVersion), idText(userId).constData(),
        [](const uint8_t *fp, size_t length, void *user) {
            auto *fn = static_cast<std::function<void(const QByteArray &)> *>(user);
            (*fn)(QByteArray(reinterpret_cast<const char *>(fp), qsizetype(length)));
            delete fn;
        },
        keep);
}

} // namespace tc
