#pragma once

#include "model/Types.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QSet>

namespace tc {

// one row of a guild's sidebar member list, as the gateway sends it
struct MemberListRow {
    bool group = false;
    QString groupId; // "online", "offline" or a role id
    int count = 0;   // group rows only
    Snowflake userId = 0;
};

// a folder in the server sidebar. id 0 is a lone server that isn't really in a folder
struct GuildFolder {
    qint64 id = 0;
    QString name;
    QColor color; // invalid when the folder has none
    QList<Snowflake> guildIds;
};

// everything the client knows about, filled by the gateway
class Store : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

    Snowflake selfId = 0;
    bool selfPremium = false; // nitro: custom emoji from any server, animated ones too
    QHash<Snowflake, User> users;
    QHash<Snowflake, Guild> guilds;
    QList<Snowflake> guildOrder;     // sidebar order, folders flattened
    QList<GuildFolder> guildFolders; // as the user arranged them, from their settings
    QHash<Snowflake, Channel> channels;
    QList<Snowflake> dmOrder;
    QHash<Snowflake, QList<Message>> messages;           // per channel, oldest first
    QSet<Snowflake> historyLoaded;                       // channels whose recent history was fetched
    QSet<Snowflake> historyComplete;                     // channels scrolled back to the very first message
    QSet<Snowflake> detached;                            // showing an older stretch, not up to the newest message
    QHash<Snowflake, QHash<Snowflake, Member>> members;  // per guild
    QHash<Snowflake, VoiceState> voiceStates;            // per user in a server voice channel
    QHash<Snowflake, QList<ScheduledEvent>> events;      // per server, soonest first
    QHash<Snowflake, QList<AppCommand>> commands;        // slash commands, per server (or dm channel)
    QHash<Snowflake, QDateTime> slowUntil;               // slowmode: when a channel takes our next message
    QHash<Snowflake, QList<SoundboardSound>> soundboard; // per server, 0 for discord's own
    QHash<Snowflake, QList<MemberListRow>> memberLists;  // per guild, the list for the viewed channel
    QHash<Snowflake, QHash<Snowflake, qint64>> typing;   // channel -> user -> expiry (ms since epoch)
    QHash<Snowflake, Relationship> relationships;        // friends, requests and blocks, per user
    QHash<Snowflake, QList<Snowflake>> calls;            // a dm's call going on: who it's ringing
    QHash<Snowflake, QList<Snowflake>> callMembers;      // and who's in it

    // the message log: kept for as long as teamcord runs, never written anywhere, and not cleared by
    // a reconnect (clear() leaves it), only when another account logs in
    QHash<Snowflake, QMap<Snowflake, Message>> deletedLog;                // channel -> id -> the message
    QHash<Snowflake, QList<std::pair<QDateTime, QString>>> editLog;       // message id -> earlier versions
    Snowflake logOwner = 0;

    // friend requests waiting for us to answer
    int incomingRequests() const;

    void clear();

    const User *user(Snowflake id) const;
    const Channel *channel(Snowflake id) const;
    const Message *message(Snowflake channelId, Snowflake id) const;
    Message *messageMut(Snowflake channelId, Snowflake id);

    // nick if the guild has one, else display name
    QString nameIn(Snowflake guildId, Snowflake userId) const;
    // color of the highest colored role, invalid if none
    QColor colorIn(Snowflake guildId, Snowflake userId) const;
    // highest hoisted role, nullptr if none
    const Role *hoistedRole(Snowflake guildId, Snowflake userId) const;
    const Role *role(Snowflake guildId, Snowflake roleId) const;

    // "#general" or the dm partner names
    QString channelTitle(Snowflake channelId) const;
    QStringList typingNames(Snowflake channelId) const;
};

} // namespace tc
