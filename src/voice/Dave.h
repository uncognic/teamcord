#pragma once

#include "model/Types.h"

#include <QByteArray>
#include <QHash>
#include <QSet>

#include <functional>

struct DAVESessionHandle_s;
struct DAVEEncryptorHandle_s;
struct DAVEDecryptorHandle_s;

namespace tc {

// discord's end to end encryption for a call (DAVE), around libdave: the MLS group the call's
// members share, the key we encrypt our audio with, and one per person for theirs.
// protocol version 0 means no encryption, frames go through as they are
class Dave
{
public:
    Dave(Snowflake selfId, Snowflake channelId);
    ~Dave();
    Dave(const Dave &) = delete;
    Dave &operator=(const Dave &) = delete;

    static int maxVersion();
    int version() const { return protocolVersion; }
    // our frames go out encrypted (we have our key), not passed through as they are
    bool encrypting() const { return sealing; }

    // a new group at this version (version 0 turns encryption off). gives our key package, to send
    QByteArray start(int version);
    void setExternalSender(const QByteArray &data);
    // the proposals message as it came (its first byte says append or revoke). gives the commit and
    // welcome to send, or nothing
    QByteArray processProposals(const QByteArray &data);
    // false when it couldn't be used: the server is told, and the group starts over
    bool processCommit(const QByteArray &commit);
    bool processWelcome(const QByteArray &welcome);

    // who's in the call, so their keys are accepted
    void addUser(Snowflake userId);
    void removeUser(Snowflake userId);

    // a commit or welcome was processed, or a version change announced: the keys switch over on
    // execute, or right away for transition 0
    void prepareTransition(int transitionId, int newVersion);
    // false if it wasn't the transition we were waiting for
    bool executeTransition(int transitionId);
    int pendingTransition() const { return pending; }

    // our opus frame for this ssrc, encrypted. empty when it can't be sent yet
    QByteArray encrypt(quint32 ssrc, const QByteArray &frame, bool video = false);
    // someone's frame, decrypted. empty if it doesn't decrypt
    QByteArray decrypt(Snowflake userId, const QByteArray &frame, bool video = false);

    // the code to compare out loud with someone, to know nobody's in between
    void fingerprint(Snowflake userId, std::function<void(const QByteArray &)> done);

private:
    void applyKeys();
    DAVEDecryptorHandle_s *decryptorFor(Snowflake userId);

    Snowflake self;
    Snowflake channel;
    int protocolVersion = 0;
    bool sealing = false;
    int pending = -1;
    int pendingVersion = 0;
    DAVESessionHandle_s *session = nullptr;
    DAVEEncryptorHandle_s *encryptor = nullptr;
    QHash<Snowflake, DAVEDecryptorHandle_s *> decryptors;
    QSet<Snowflake> users;
};

} // namespace tc
