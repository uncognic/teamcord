#pragma once

#include "model/MessageLog.h"
#include "model/Store.h"
#include "net/Gateway.h"
#include "net/Rest.h"

#include <QJsonArray>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <functional>
#include <optional>

namespace tc {

class Http;

// one page of a channel's threads, found with searchThreads
struct ThreadPage {
    QList<Snowflake> threads; // newest activity first, all in the store now
    bool hasMore = false;
    QString error;
};

// one logged in account: talks to discord and keeps the Store up to date
class Client : public QObject
{
    Q_OBJECT
public:
    Client(Store *store, Http *http, QObject *parent = nullptr);

    void login(const QString &token);
    // disconnects and forgets the session here. the token itself stays valid on discord's side
    void logout();
    // the app's quitting: out of any call and offline right away, not when discord notices we're
    // gone. finished() says when it's safe to exit
    void shutdown();
    bool finished() const { return gateway.closed(); }
    Gateway::State state() const { return gateway.state(); }

    // the channel on screen. fetches its recent history the first time, marks it read
    void openChannel(Snowflake channelId);
    // also on screen (a split): loaded and read, the active channel stays as it was
    void viewChannel(Snowflake channelId);
    // a split closed: no longer on screen
    void unviewChannel(Snowflake channelId);
    // read up to the newest message, here and on discord
    void markRead(Snowflake channelId, bool byHand = true);
    // this message and the ones after it are unread again, here and on discord. while we look at
    // the channel it stays that way, until we leave it or mark it read by hand. gives the new
    // last read message, for the "new" line
    Snowflake markUnread(Snowflake channelId, Snowflake messageId);
    // mute a server (channelId 0), a channel, or a dm (guildId 0). seconds: 0 unmutes, -1 until turned back on
    void setMuted(Snowflake guildId, Snowflake channelId, int seconds);
    // 0 all messages, 1 only mentions, 2 nothing
    void setNotifyLevel(Snowflake guildId, int level);
    // whether @everyone and @here, or our roles, count as mentioning us in this server
    void setSuppress(Snowflake guildId, bool everyone, bool roles);
    void leaveGuild(Snowflake guildId);
    // close a dm (it comes back when someone writes) or leave a group dm
    void closeDm(Snowflake channelId);
    // a friend request to someone we know the id of, or accepting theirs: discord tells which
    void addFriend(Snowflake userId);
    // a friend request by username. done says whether it went, and why not
    void sendFriendRequest(const QString &username, std::function<void(bool ok, const QString &error)> done);
    // unfriend, ignore their request, take ours back, or unblock: all the same to discord
    void removeRelationship(Snowflake userId);
    void blockUser(Snowflake userId);
    // an invite to this channel. maxAge in seconds, 0 never expires. done gets the code, or empty and why not
    void createInvite(Snowflake channelId, int maxAge, std::function<void(const QString &code, const QString &error)> done);
    // bring a message into the store, fetching the page around it if it isn't there. jumped()
    // says when, the view then scrolls to it
    void jumpTo(Snowflake channelId, Snowflake messageId);
    // a channel's pinned messages, newest pin first
    void fetchPins(Snowflake channelId, std::function<void(const QList<Message> &, const QString &error)> done);
    // search the server the channel is in, or the dm itself. the query can carry from:name,
    // in:#channel and has:link/image/file/embed/video/sound like discord's search box
    struct SearchResult {
        QList<Message> messages; // newest first
        int total = 0;
        QString error;
    };
    void searchMessages(Snowflake channelId, const QString &query, int offset, std::function<void(const SearchResult &)> done);
    // someone's bio from their profile (the server one if they set one there), empty if none
    // what a profile adds to what the gateway sends: about me, pronouns, what we have in common
    struct Profile {
        QString bio;
        QString pronouns;
        QList<Snowflake> mutualGuilds;
        QList<Snowflake> mutualFriends;
    };
    void fetchProfile(Snowflake userId, Snowflake guildId, std::function<void(const Profile &)> done);
    // ours: display name (empty for none), pronouns, about me, and a new picture if given (png)
    void updateProfile(const QString &globalName, const QString &pronouns, const QString &bio, const QByteArray &avatarPng,
                       std::function<void(const QString &error)> done);
    // the custom status under our name: text, an emoji, when it clears itself (ms since the epoch, 0 never)
    struct CustomStatus {
        QString text;
        QString emoji;
        qint64 expiresMs = 0;
        bool isEmpty() const { return text.isEmpty() && emoji.isEmpty(); }
    };
    CustomStatus customStatus() const { return myCustom; }
    void setCustomStatus(const CustomStatus &custom);
    // the dm with someone, made if there isn't one yet. done gets its id, 0 if it failed
    void openDm(Snowflake userId, std::function<void(Snowflake)> done);
    // messages that mentioned us lately, anywhere
    void fetchMentions(std::function<void(const QList<Message> &, const QString &error)> done);
    // after a jump back in time: the newest messages again
    void jumpToPresent(Snowflake channelId);
    // our status everywhere: "online", "idle", "dnd" or "invisible"
    void setStatus(const QString &status);
    QString status() const { return myStatus; }
    // no input for a while: online shows as idle in this session until input comes back
    void setIdle(bool idle);
    // the proxy preferences, into the http worker and the gateway
    void applyProxy();
    // the member list for this channel is scrolled to these rows, have discord send them
    void requestMemberRows(Snowflake channelId, int first, int last);
    // a whole server, category or the dm list at once, in as few requests as discord allows
    void markAllRead(const QList<Snowflake> &channelIds);
    // while the window isn't focused, new messages in the open channel count as unread
    void setWindowActive(bool active);
    bool isLoading(Snowflake channelId) const { return loading.contains(channelId); }
    // the page of messages before the oldest we have, unless we're at the start already
    void loadOlder(Snowflake channelId);
    // posts as us. it shows at once, greyed out until discord confirms it
    // replyTo makes it a reply, mentionReplied pings that message's author
    void sendMessage(Snowflake channelId, const QString &text, Snowflake replyTo = 0, bool mentionReplied = true,
                     const QList<OutgoingFile> &files = {});
    // shows the new text at once, puts the old one back if discord refuses
    void editMessage(Snowflake channelId, Snowflake messageId, const QString &text);
    // tries a refused message again
    void resendMessage(Snowflake channelId, Snowflake messageId);
    // deletes on discord, or only here for one that never went through
    void deleteMessage(Snowflake channelId, Snowflake messageId);
    // adds ours to the message's reaction at index, or takes it back if it's there
    void toggleReaction(Snowflake channelId, Snowflake messageId, int index);
    // a channel's active or archived threads, 25 a page. a forum's can be only those with a tag
    void searchThreads(Snowflake channelId, bool archived, int offset, Snowflake tagId, std::function<void(const ThreadPage &)> done);
    // a new thread: from a message (fromMessage), an empty one in a text channel, or a forum post
    // (content is its first message, forums need one). done gets the thread's id, 0 if it failed
    void createThread(Snowflake channelId, Snowflake fromMessage, const QString &name, const QString &content,
                      const QList<Snowflake> &tags, std::function<void(Snowflake)> done);
    // whether a message in this server mentions us: by name, by a role we have, or @everyone,
    // minus what our settings for the server leave out
    bool mentionsUs(const Message &m, Snowflake guildId) const;
    // a logged deleted message goes for good
    void forgetDeleted(Snowflake channelId, Snowflake messageId);
    // calls: into a voice channel or a dm's call, out again, and our mute and deafen there
    // a dm: start its call (it rings the others) or join the one going on
    void startCall(Snowflake channelId);
    // an incoming call we don't want: it stops ringing for us
    void declineCall(Snowflake channelId);
    void joinVoice(Snowflake channelId);
    // why we can't join this voice channel (no permission, full), empty when we can
    QString cantJoinVoice(Snowflake channelId) const;
    // someone's go live in the call we're in: watch it (its key back, empty when we're in no
    // call), and stop
    QString watchStream(Snowflake ownerId);
    // a copy of a message, marked forwarded, into another channel
    void forwardMessage(Snowflake fromChannel, Snowflake messageId, Snowflake toChannel);
    // discord's own soundboard sounds and a server's (soundboardLoaded as each arrives)
    void fetchSoundboard(Snowflake guildId);
    // for everyone in our call to hear
    void playSoundboard(const SoundboardSound &sound);
    // the slash commands usable in a channel (commandsLoaded when they're in the store)
    void fetchCommands(Snowflake channelId);
    // "/name sub option:value ...": sent to the bot. what's wrong with it, or empty when it went
    QString runCommand(Snowflake channelId, const QString &text);
    // an app's command from a user's or message's menu, used on that user or message
    void runAppCommand(Snowflake channelId, const AppCommand &cmd, Snowflake targetId);
    // a bot's form, filled in: each field's custom id and what was written
    void submitModal(const QJsonObject &modal, Snowflake channelId, const QList<std::pair<QString, QString>> &values);
    // a bot's button clicked, or a select menu's choice (values), on a message
    void useComponent(Snowflake channelId, Snowflake messageId, int row, int index, const QStringList &values = {});
    // our vote in a poll, all of it (empty takes it back)
    void votePoll(Snowflake channelId, Snowflake messageId, const QList<int> &answerIds);
    // stopping watching, or (our own key) ending our stream
    void stopWatching(const QString &key);
    // go live in the call we're in: its key, empty when we're in none. streamServerReady follows
    QString startStream();
    QString streamKey(Snowflake ownerId) const;
    // on a stage: us asking to speak (or back to the audience), or a moderator moving someone
    void setStageSpeaker(Snowflake channelId, Snowflake userId, bool speak);
    bool canModerateStage(Snowflake channelId) const;
    // a permission of ours in a server channel (discord's bit)
    bool hasPermission(Snowflake channelId, quint64 bit) const;
    // a moderator's: "mute", "deaf" (true or false) or "channel_id" (a channel, or null to disconnect)
    void moderateVoice(Snowflake guildId, Snowflake userId, const QString &field, const QJsonValue &value);
    // a server's events, fresh, with how many are interested (eventsChanged when they're in)
    void fetchEvents(Snowflake guildId);
    void setInterested(Snowflake guildId, Snowflake eventId, bool interested);
    void leaveVoice();
    void setVoiceMuted(bool mute, bool deaf);
    // our camera's on in the call (the camera icon others see)
    void setVoiceVideo(bool on);
    Snowflake voiceChannel() const { return voiceChannelId; }
    bool voiceMuted() const { return voiceMute; }
    bool voiceDeafened() const { return voiceDeaf; }
    // moderated forum tags, archiving and locking other people's threads
    bool canManageThreads(Snowflake channelId) const;
    // join or leave a thread: it shows in the tree or stops showing
    void setThreadJoined(Snowflake threadId, bool join);
    // a thread we only know the id of, put in the store so it can be opened
    void fetchThread(Snowflake threadId, std::function<void(bool ok)> done);
    // reacts with this emoji, nothing if we already did
    void addReaction(Snowflake channelId, Snowflake messageId, const Reaction &emoji);
    // whether we may delete other people's messages in this channel
    bool canManageMessages(Snowflake channelId) const;
    // slowmode doesn't apply to us here (dms have none, moderators skip it)
    bool slowmodeExempt(Snowflake channelId) const;
    // the user is typing here. tells discord, which shows it to others for a few seconds
    void startedTyping(Snowflake channelId);

signals:
    void stateChanged(Gateway::State state);
    void latencyChanged(int ms);
    // the token was rejected or the session can't go on, nothing will retry
    void loginFailed(const QString &reason);
    // READY arrived and the store was refilled
    void ready();
    // servers or channels were added, removed or reordered
    void structureChanged();
    // store->messages for this channel was refilled
    void historyLoaded(Snowflake channelId);
    // a loadOlder finished. older messages may have gone in at the front of store->messages
    void olderLoaded(Snowflake channelId);
    // member entries (nicknames, roles) arrived for this guild
    void membersChanged(Snowflake guildId);
    // store->memberLists for this guild changed
    void memberListChanged(Snowflake guildId);
    // someone went online, idle, offline or changed their status text. 0 when many did at once
    void presenceChanged(Snowflake userId);
    // store->relationships changed: a friend, request or block came or went
    void relationshipsChanged();
    // discord said where to connect for the call we asked to join (again when it moves us)
    void voiceServerReady(const tc::VoiceServer &server);
    // we're out of the call: we left, were disconnected, or the channel went
    void voiceEnded();
    // ended because we joined a call on another device
    void voiceTakenOver();
    // ours, set here or on another device
    void customStatusChanged();
    // slash commands for a server (or dm channel) arrived
    void commandsLoaded(Snowflake scope);
    // we posted in a slowmode channel, store->slowUntil has when we can again
    void slowmodeStarted(Snowflake channelId);
    // a bot wants a form filled in (the modal as discord sent it)
    void modalWanted(const QJsonObject &modal);
    void soundboardLoaded(Snowflake guildId);
    // a soundboard sound played in our call, to play here
    void soundboardPlayed(Snowflake userId, Snowflake soundId, double volume);
    // a server's scheduled events changed
    void eventsChanged(Snowflake guildId);
    // a stream we asked to watch: where to connect, or that it's over (discord's reason:
    // stream_ended, stream_full, unauthorized, user_requested...)
    void streamServerReady(const tc::VoiceServer &server);
    void streamEnded(const QString &key, const QString &reason);
    void streamPaused(const QString &key, bool paused);
    // who's watching a stream (ours, mostly), as discord last said
    void streamViewers(const QString &key, const QList<Snowflake> &viewers);
    // a dm's call started, changed who it rings, or ended. ringingUs when it's calling us
    void callChanged(Snowflake channelId, bool ringingUs);
    // someone else's message was deleted or edited and went into the message log
    void messageLogged(const tc::messagelog::Entry &entry);
    // who's sitting in this voice channel changed
    void voiceChanged(Snowflake channelId);
    // live changes to a channel's messages, only for channels whose history is loaded
    void messageAdded(Snowflake channelId, Snowflake messageId);
    // every message that arrives, in any channel (for the chat logs)
    void messageCreated(const tc::Message &m);
    void messageChanged(Snowflake channelId, Snowflake messageId);
    void messageRemoved(Snowflake channelId, Snowflake messageId);
    // unread, mentions or (for dms) position changed
    void channelStateChanged(Snowflake channelId);
    // something we asked discord to do didn't happen, says what and why
    void requestFailed(const QString &message);
    // the message is in the store now (the list may have been replaced by the page around it)
    void jumped(Snowflake channelId, Snowflake messageId);
    // the status we chose, here or on another device
    void statusChanged(const QString &status);
    // someone started or stopped typing here, see store->typingNames
    void typingChanged(Snowflake channelId);
    // someone else's message that mentions us or came in a dm, in a channel that isn't muted.
    // for taskbar flashing and notifications, whether or not the channel is loaded
    void notableMessage(const tc::Message &message);

private:
    void onDispatch(const QString &type, const QJsonObject &d);
    QSet<Snowflake> heldUnread; // marked unread by hand, looking at them doesn't read them
    // the call we're in or joining
    Snowflake voiceChannelId = 0;
    Snowflake voiceGuildId = 0;
    QString voiceSessionId;
    bool voiceMute = false;
    bool voiceDeaf = false;
    bool voiceVideo = false;
    VoiceServer voiceServer; // what VOICE_SERVER_UPDATE said, until our session id is known too
    void handleOwnVoiceState(const QJsonObject &d);
    static VoiceState readVoiceState(const QJsonObject &vs);
    void voiceMaybeReady();
    CustomStatus myCustom;
    QTimer customExpiry;
    QByteArray statusSettings() const;
    void writeStatusSettings();
    void applyCustomStatus();
    QHash<QString, VoiceServer> watching; // streams, by key: what's known of their server so far
    QSet<Snowflake> alsoShown;            // channels in splits, read as they come like the active one
    void streamMaybeReady(const QString &key);
    void applyStageInstance(const QJsonObject &s, bool gone);
    void sortEvents(Snowflake guildId);
    void handleEvent(const QString &type, const QJsonObject &d);
    void handleCall(const QString &type, const QJsonObject &d);
    void handleVoiceServer(const QJsonObject &d);
    void storeRelationship(const QJsonObject &r);
    // the logged deleted messages and edit histories back into a list that was just refilled
    void restoreLog(Snowflake channelId);
    // into the file, when the preference says so. before is the text an edit replaced
    void logToFile(const Message &m, bool deleted, const QString &before);
    void handleReady(const QJsonObject &d);

    void storeUser(const QJsonObject &u);
    void storeMember(Snowflake guildId, const QJsonObject &m);
    void addGuild(const QJsonObject &g, const QJsonArray &selfMember);
    // live changes to servers, channels, roles and our own membership
    void handleGuildCreate(const QJsonObject &d);
    void handleGuildUpdate(const QJsonObject &d);
    void removeGuild(Snowflake guildId);
    void handleChannelCreate(const QJsonObject &d);
    void handleChannelUpdate(const QJsonObject &d);
    void handleChannelDelete(const QJsonObject &d);
    // a thread object from READY, GUILD_CREATE or a THREAD_ event. joined overrides what the
    // object says, for the events that report membership on their own
    void storeThread(Snowflake guildId, const QJsonObject &t, std::optional<bool> joined = {});
    void handleThreadEvent(const QString &type, const QJsonObject &d);
    // the thread object a message carries, if it started one
    void storeMessageThread(const QJsonObject &message);
    void runSearch(const QString &path, std::function<void(const SearchResult &)> done, int tries);
    void runThreadSearch(Snowflake channelId, bool archived, int offset, Snowflake tagId, std::function<void(const ThreadPage &)> done,
                         int tries);
    void handleRole(const QJsonObject &d, bool removed);
    void handleMemberUpdate(const QJsonObject &d);
    // read state, mute and voice users aren't in channel objects, carry them over
    static void keepLocalState(Channel &fresh, const Channel &old);
    void applyGuildSettings(const QJsonObject &entry);
    // the user's settings protobuf, base64. partial updates only carry what changed
    void applySettingsProto(const QString &base64, bool partial);
    void orderGuilds();
    // our permissions in a channel, from roles and overwrites
    quint64 permissions(const Guild &g, const Channel &c) const;
    // sidebar order for a guild's channels, hiding what we can't see
    void layoutGuild(Snowflake guildId);
    void fetchHistory(Snowflake channelId);
    // a page from the messages endpoint, oldest first. notes who's in it for member requests
    QList<Message> readPage(const QJsonArray &arr, QList<Snowflake> &people);
    // asks the gateway for member entries we don't have yet, each user once per session
    void requestMissingMembers(Snowflake guildId, const QList<Snowflake> &userIds);
    void handleMembersChunk(const QJsonObject &d);
    void handleMemberListUpdate(const QJsonObject &d);
    void handlePresenceUpdate(const QJsonObject &d);
    // presences, voice states and the members they mention, sent right after READY
    void handleReadySupplemental(const QJsonObject &d);
    void handleVoiceState(Snowflake guildId, const QJsonObject &vs, bool announce);
    void storePresence(Snowflake userId, const QJsonObject &presence);
    // the member sidebar for the channel on screen, if it's in a server
    void subscribeMembers(Snowflake channelId);
    void handleMessageCreate(const QJsonObject &d);
    // our own message came back: the greyed out copy with this nonce gives way to it
    void dropPending(Snowflake channelId, const QString &nonce);
    // the message itself, attachments (a json array) already uploaded if there are any
    void postMessage(Snowflake channelId, Snowflake localId, const QString &nonce, const QString &text, Snowflake replyTo,
                     bool mentionReplied, const QByteArray &attachments, int flags = 0);
    // files up to discord's storage first, then the message that points at them
    void uploadAndSend(Snowflake channelId, Snowflake localId, const QString &nonce, const QString &text, Snowflake replyTo,
                       bool mentionReplied, const QList<OutgoingFile> &files);
    // our message in flight didn't make it, it stays with the reason
    void failSend(Snowflake channelId, Snowflake localId, const QString &error);
    // slowmode: no posting in a channel until then (kept when we already wait longer)
    void startSlowmode(Snowflake channelId, const QDateTime &until);
    QHash<Snowflake, QList<OutgoingFile>> outgoingFiles; // by local id, kept until sent so a failed one can go again
    void handleMessageUpdate(const QJsonObject &d);
    // one person's reaction more (delta 1) or less (-1). false if that changed nothing, like
    // our own coming back over the gateway after we already showed it
    bool applyReaction(Message &m, const Reaction &emoji, int delta, bool mine, bool burst);
    // ours on or off: shown at once, sent, put back if discord says no
    void setReaction(Snowflake channelId, Snowflake messageId, const Reaction &emoji, bool add);
    void readGuildEmojis(Guild &guild, const QJsonArray &emojis);
    void handleReaction(const QString &type, const QJsonObject &d);
    // fromDiscord: deleted there, so the log may keep it. else it was only ever here (a failed send)
    void handleMessageDelete(Snowflake channelId, Snowflake messageId, bool fromDiscord = false);
    // whether we keep this channel's messages in memory
    bool tracksMessages(Snowflake channelId) const;
    void sendAck(Snowflake channelId);
    void handleAck(const QJsonObject &d);
    void handleTypingStart(const QJsonObject &d);
    // drops typing entries that ran out
    void pruneTyping();
    void stopTyping(Snowflake channelId, Snowflake userId);

    Store *store;
    Http *http;
    Rest rest;
    Gateway gateway;
    quint64 attempt = 0; // a logout or new login drops the pending start of an older one
    QSet<Snowflake> loading;
    QSet<Snowflake> loadingOlder;
    // bumped by every READY. a history page asked for before one describes a store that's gone
    quint64 session = 0;
    // per channel, bumped by each history request: a jump makes an older one's answer stale
    QHash<Snowflake, quint64> historyToken;
    QString myStatus = QStringLiteral("online");
    QHash<Snowflake, qint64> muteUntil; // timed mutes we set: server or channel id -> msecs since epoch
    bool idle = false;
    // the presence this session shows: the chosen status, or idle on top of online
    void sendPresence();
    Snowflake active = 0; // the channel on screen
    bool windowActive = true;
    QHash<Snowflake, qint64> lastAck; // msecs since epoch, per channel
    QSet<Snowflake> ackQueued;
    QList<std::pair<Snowflake, Snowflake>> bulkAcks; // channel, message, waiting for their batch
    bool bulkAckInFlight = false;
    void sendBulkAcks();
    quint32 nonceSeq = 0;
    QHash<Snowflake, qint64> lastTypingSent; // msecs since epoch, per channel
    QTimer typingTimer;                      // runs while anyone is shown typing
    QHash<Snowflake, QSet<Snowflake>> requestedMembers; // per guild
    QHash<Snowflake, Snowflake> subscribedChannel;      // per guild, whose member list we follow
    QHash<Snowflake, QList<std::pair<int, int>>> subscribedRows; // per guild, the chunks of it
    QHash<Snowflake, QString> memberListIds;            // per guild, the list those updates are for
};

} // namespace tc
