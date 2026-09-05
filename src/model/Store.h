#pragma once

#include "model/Types.h"

#include <QHash>
#include <QObject>

namespace tc {

// everything the client knows about, filled by the gateway
class Store : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

    Snowflake selfId = 0;
    QHash<Snowflake, User> users;
    QHash<Snowflake, Guild> guilds;
    QList<Snowflake> guildOrder;
    QHash<Snowflake, Channel> channels;
    QList<Snowflake> dmOrder;
    QHash<Snowflake, QList<Message>> messages;           // per channel, oldest first
    QHash<Snowflake, QHash<Snowflake, Member>> members;  // per guild

    const User *user(Snowflake id) const;
    const Channel *channel(Snowflake id) const;
    const Message *message(Snowflake channelId, Snowflake id) const;

    // nick if the guild has one, else display name
    QString nameIn(Snowflake guildId, Snowflake userId) const;
    // color of the highest colored role, invalid if none
    QColor colorIn(Snowflake guildId, Snowflake userId) const;
    // highest hoisted role, nullptr if none
    const Role *hoistedRole(Snowflake guildId, Snowflake userId) const;

    // "#general" or the dm partner names
    QString channelTitle(Snowflake channelId) const;

signals:
    void changed();
};

} // namespace tc
