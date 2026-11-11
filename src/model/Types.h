#pragma once

#include <QColor>
#include <QDateTime>
#include <QJsonObject>

#include <optional>
#include <QList>
#include <QString>
#include <QtGlobal>

namespace tc {

using Snowflake = quint64;

enum class Presence { Online, Idle, Dnd, Offline };

struct User {
    Snowflake id = 0;
    QString name;        // username
    QString displayName; // global display name, may be empty
    QString avatar;      // cdn hash, empty for the default avatar
    bool bot = false;
    Presence presence = Presence::Offline;
    QString activity;    // custom status or game

    QString shownName() const { return displayName.isEmpty() ? name : displayName; }
};

// what someone is to us, numbered as discord does
enum class Relationship { None = 0, Friend = 1, Blocked = 2, Incoming = 3, Outgoing = 4 };

struct Overwrite {
    Snowflake id = 0;
    int type = 0; // 0 role, 1 member
    quint64 allow = 0;
    quint64 deny = 0;
};

enum class ChannelKind { Text, Voice, Category, Announcement, Forum, Dm, GroupDm, Stage, Thread, Other };

// a label a forum's posts can carry
struct ForumTag {
    Snowflake id = 0;
    QString name;
    QString emoji;          // a unicode one, or empty
    Snowflake emojiId = 0;  // a custom one
    bool moderated = false; // only those who can manage threads may put it on
};

struct Channel {
    Snowflake id = 0;
    Snowflake guildId = 0;  // 0 for dms
    Snowflake parentId = 0; // category, or for a thread the channel it's in
    ChannelKind kind = ChannelKind::Text;
    QString name;
    QString topic;
    QString icon;           // group dm icon hash
    int position = 0;
    Snowflake lastMessageId = 0;
    Snowflake lastReadId = 0;
    int unread = 0;          // messages seen arriving since last read, 0 when only the ids say unread
    int mentions = 0;
    bool muted = false;
    bool hidden = false;     // no view permission
    int slowmode = 0;
    int userLimit = 0; // voice: how many fit, 0 for any number
    QList<Snowflake> recipients; // dms
    QList<Snowflake> voiceUsers; // users sitting in a voice channel
    QList<Overwrite> overwrites;
    // threads
    Snowflake ownerId = 0;
    bool joined = false;   // we're a member, so it shows in the tree
    bool archived = false;
    bool locked = false;
    QList<Snowflake> appliedTags; // a forum post's tags
    // forums
    QList<ForumTag> tags;
    bool tagRequired = false; // a new post needs at least one

    bool isDm() const { return kind == ChannelKind::Dm || kind == ChannelKind::GroupDm; }
    bool isText() const
    {
        return kind == ChannelKind::Text || kind == ChannelKind::Announcement || kind == ChannelKind::Dm
               || kind == ChannelKind::GroupDm || kind == ChannelKind::Thread;
    }
    bool hasUnread() const { return lastMessageId > lastReadId; }
};

struct Role {
    Snowflake id = 0;
    QString name;
    QColor color;
    int position = 0;
    bool hoist = false;
    quint64 permissions = 0;
};

struct GuildEmoji {
    Snowflake id = 0;
    QString name;
    bool animated = false;
    bool available = true; // false when the server lost the boost level that allowed it
};

struct Guild {
    Snowflake id = 0;
    QString name;
    QString icon;
    Snowflake ownerId = 0;
    QList<Snowflake> channels; // display order, categories included
    QList<Role> roles;
    QList<GuildEmoji> emojis;
    int memberCount = 0;
    bool muted = false;
    bool suppressEveryone = false; // @everyone and @here don't count as mentioning us
    bool suppressRoles = false;    // nor do our roles
    int notify = 3;        // our setting: 0 all messages, 1 only mentions, 2 nothing, 3 the server's default
    int defaultNotify = 1; // the server's default for everyone
    int notifyLevel() const { return notify >= 0 && notify <= 2 ? notify : defaultNotify; }
};

struct Member {
    Snowflake userId = 0;
    QString nick;
    QList<Snowflake> roles;
};

struct Reaction {
    QString emoji;    // what's shown: the unicode emoji, or :name: for a custom one
    QString name;     // as discord names it, the unicode emoji itself or the custom name
    Snowflake emojiId = 0;
    bool animated = false;
    int count = 0;    // everyone's, super reactions included
    bool me = false;  // we added a normal one
    int burst = 0;    // how many of count are super reactions
    bool meBurst = false;
    QColor burstColor; // what discord draws them with
    bool sameEmoji(const Reaction &o) const { return emojiId || o.emojiId ? emojiId == o.emojiId : name == o.name; }
};

// a picture or video in a link preview
struct EmbedMedia {
    QString url;
    QString proxyUrl; // discord's copy, resizes on request
    int width = 0;
    int height = 0;
    bool isNull() const { return url.isEmpty() && proxyUrl.isEmpty(); }
};

struct EmbedField {
    QString name;
    QString value;
    bool inlined = false; // sits beside other inline ones, three to a row
};

struct Embed {
    QString type; // rich, image, video, gifv, article, link
    QString provider;
    QString title;
    QString url;
    QString description;
    QColor color;
    EmbedMedia image;
    EmbedMedia thumbnail;
    EmbedMedia video;
    QList<EmbedField> fields;
    QString footer;
    QDateTime timestamp;
    // what goes in its text block under the title
    bool hasText() const { return !description.isEmpty() || !fields.isEmpty() || !footer.isEmpty() || timestamp.isValid(); }
    // only a picture (a pasted image link, a gif): drawn bare, like an attachment
    bool mediaOnly() const { return title.isEmpty() && !hasText() && (!image.isNull() || !thumbnail.isNull()); }
};

struct Attachment {
    Snowflake id = 0;
    QString filename;
    QString url;
    QString proxyUrl;   // media.discordapp.net, resizes images on request
    QString contentType;
    qint64 size = 0;
    int width = 0;
    int height = 0;
    double durationSecs = 0; // sound: how long
    QByteArray waveform;     // a voice message's loudness, a byte per step
};

// where to connect for the call we're joining, from VOICE_SERVER_UPDATE and our VOICE_STATE_UPDATE
struct VoiceServer {
    Snowflake guildId = 0;   // 0 for a dm call
    Snowflake channelId = 0;
    Snowflake userId = 0;    // us
    QString endpoint;        // host:port, no scheme
    QString token;
    QString sessionId;
    // watching someone's stream: its key, and the server it's on (channelId is then the stream's
    // rtc channel). empty for the call itself
    QString streamKey;
    Snowflake rtcServerId = 0;
    Snowflake streamOwner = 0;
};

// how someone sits in a voice channel
struct VoiceState {
    bool selfMute = false;
    bool selfDeaf = false;
    bool mute = false;   // by a moderator
    bool deaf = false;
    bool streaming = false;
    bool video = false;
    // on a stage: in the audience (not a speaker), and whether their hand is up
    bool suppress = false;
    bool handRaised = false;
    bool operator==(const VoiceState &) const = default;
};

// a file going up with a message we send
struct OutgoingFile {
    QString filename;
    QString path;     // read when it's sent, or
    QByteArray data;  // a pasted image, already in memory
    QString mimeType;
    qint64 size = 0;
    // a voice message: how long, and its loudness for the waveform (a byte per step)
    double durationSecs = 0;
    QByteArray waveform;
};

struct Sticker {
    Snowflake id = 0;
    QString name;
    int format = 1; // 1 png, 2 apng, 3 lottie, 4 gif
};

// something planned in a server: on a stage, in a voice channel, or somewhere else
struct ScheduledEvent {
    Snowflake id = 0;
    Snowflake guildId = 0;
    Snowflake channelId = 0; // the stage or voice channel, 0 for elsewhere
    Snowflake creatorId = 0;
    QString name;
    QString description;
    QString location;        // elsewhere: where
    QDateTime start;
    QDateTime end;
    int status = 1;          // 1 scheduled, 2 happening now, 3 over, 4 cancelled
    int userCount = 0;       // interested
    bool interested = false; // we are
};

// a soundboard sound: discord's own (guild 0) or a server's
struct SoundboardSound {
    Snowflake id = 0;
    Snowflake guildId = 0;
    QString name;
    QString emoji;
    double volume = 1.0;
};

// a bot's slash command, as discord describes it (the whole object goes back when it's used)
struct AppCommand {
    Snowflake id = 0;
    Snowflake applicationId = 0;
    QString name;
    QString description;
    QString appName;
    int type = 1; // 1 typed after a slash, 2 on a user's menu, 3 on a message's
    QJsonObject raw;
};

// a bot's button or select menu under a message
struct Component {
    int type = 2;        // 2 button, 3 string select, 5 user, 6 role, 7 mentionable, 8 channel select
    int style = 2;       // buttons: 1 primary, 2 secondary, 3 success, 4 danger, 5 link
    QString label;       // or a select's placeholder
    QString emoji;
    QString customId;    // what the bot gets back
    QString url;         // a link button's
    bool disabled = false;
    struct Option {
        QString label;
        QString value;
        QString description;
    };
    QList<Option> options; // a string select's
    int minValues = 1;
    int maxValues = 1;
};

// a poll in a message: the question, the answers with their votes so far
struct Poll {
    struct Answer {
        int id = 0;
        QString text;
        QString emoji; // unicode, or :name: for a custom one
        int count = 0;
        bool me = false; // we voted for it
    };
    QString question;
    QList<Answer> answers;
    QDateTime expiry;
    bool multi = false;     // more than one answer allowed
    bool finalized = false; // closed, the counts are final
    int total() const
    {
        int n = 0;
        for (const Answer &a : answers)
            n += a.count;
        return n;
    }
    bool open() const { return !finalized && (!expiry.isValid() || expiry > QDateTime::currentDateTimeUtc()); }
};

struct Message {
    Snowflake id = 0;
    Snowflake channelId = 0;
    Snowflake authorId = 0;
    int type = 0;
    QDateTime timestamp;
    QString content;
    bool edited = false;
    bool pending = false;         // sent by us, not confirmed yet
    QString sendError;            // why discord refused it, the message stays to show that
    QString nonce;
    bool mentionsMe = false;      // what counts in the end, see Client::mentionsUs
    bool mentionsDirect = false;  // <@us>
    bool mentionsEveryone = false;
    QList<Snowflake> mentionRoles;
    Snowflake replyTo = 0;
    bool replyPing = true;        // our own replies: whether the author we reply to gets mentioned
    Snowflake replyAuthorId = 0;  // from referenced_message, so replies render without the original loaded
    QString replyContent;
    QList<Embed> embeds;
    QList<Attachment> attachments;
    QList<Reaction> reactions;
    QList<Sticker> stickers; // the ones we can draw, lottie ones are in the text as their name
    // the message log, this run only: deleted on discord but kept here, and what it said before edits
    bool deleted = false;
    QList<std::pair<QDateTime, QString>> previous; // oldest first, with when it was replaced
    // a thread started from this message, or the one a "started a thread" message points at
    Snowflake threadId = 0;
    QString threadName;
    int threadCount = 0; // messages in it, when discord said
    std::optional<Poll> poll;
    bool forwarded = false; // content and attachments are another message's, sent on
    QList<QList<Component>> components; // rows of buttons and selects
    Snowflake applicationId = 0;        // the bot behind them, for clicking
    int flags = 0;
};

} // namespace tc
