#pragma once

#include <QColor>
#include <QDateTime>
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
    Presence presence = Presence::Offline;
    QString activity;    // custom status or game

    QString shownName() const { return displayName.isEmpty() ? name : displayName; }
};

enum class ChannelKind { Text, Voice, Category, Announcement, Forum, Dm, GroupDm };

struct Channel {
    Snowflake id = 0;
    Snowflake guildId = 0;  // 0 for dms
    Snowflake parentId = 0; // category
    ChannelKind kind = ChannelKind::Text;
    QString name;
    QString topic;
    int position = 0;
    int unread = 0;
    int mentions = 0;
    bool muted = false;
    int slowmode = 0;
    QList<Snowflake> recipients; // dms
    QList<Snowflake> voiceUsers; // users sitting in a voice channel
};

struct Role {
    Snowflake id = 0;
    QString name;
    QColor color;
    int position = 0;
    bool hoist = false;
};

struct Guild {
    Snowflake id = 0;
    QString name;
    QList<Snowflake> channels; // display order, categories included
    QList<Role> roles;
    int memberCount = 0;
};

struct Member {
    Snowflake userId = 0;
    QString nick;
    QList<Snowflake> roles;
};

struct Reaction {
    QString emoji;
    int count = 0;
    bool me = false;
};

struct Embed {
    QString provider;
    QString title;
    QString url;
    QString description;
    QColor color;
};

struct Message {
    Snowflake id = 0;
    Snowflake channelId = 0;
    Snowflake authorId = 0;
    QDateTime timestamp;
    QString content;
    bool edited = false;
    Snowflake replyTo = 0;
    QList<Embed> embeds;
    QList<Reaction> reactions;
};

} // namespace tc
