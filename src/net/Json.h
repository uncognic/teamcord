#pragma once

#include "model/Types.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <initializer_list>
#include <utility>

namespace tc::json {

// a json value already serialized. lets us build objects whose key order we control,
// which matters for payloads that should look exactly like the official client's
struct Raw {
    QByteArray text;
    Raw(const QJsonValue &v);
    Raw(const char *s) : Raw(QJsonValue(QString::fromUtf8(s))) {}
    Raw(const QString &s) : Raw(QJsonValue(s)) {}
    Raw(bool b) : Raw(QJsonValue(b)) {}
    Raw(int i) : Raw(QJsonValue(i)) {}
    Raw(qint64 i) : Raw(QJsonValue(i)) {}
    Raw(std::nullptr_t) : text("null") {}
    static Raw verbatim(QByteArray json)
    {
        Raw r(nullptr);
        r.text = std::move(json);
        return r;
    }
};

using Field = std::pair<const char *, Raw>;
Raw object(const QList<Field> &fields);
inline Raw object(std::initializer_list<Field> fields) { return object(QList<Field>(fields)); }
Raw array(const QList<Raw> &items);

// ids arrive as strings (or occasionally numbers)
Snowflake id(const QJsonValue &v);
QString idString(Snowflake id);
QDateTime snowflakeTime(Snowflake id);
Snowflake snowflakeFromTime(const QDateTime &t);

Presence presence(const QString &status);
QString activityText(const QJsonArray &activities);
ChannelKind channelKind(int type);

User user(const QJsonObject &o);
Channel channel(const QJsonObject &o, Snowflake guildId);
Role role(const QJsonObject &o);
Member member(const QJsonObject &o);
Poll poll(const QJsonObject &o);
ScheduledEvent scheduledEvent(const QJsonObject &o);
void applyPollResults(Poll &p, const QJsonObject &results);
Message message(const QJsonObject &o, Snowflake selfId);
// the thread a message started or points at, into threadId / threadName / threadCount
void readThread(Message &m, const QJsonObject &o);
// the emoji part of a reaction, from the {id, name} object events and messages carry
Reaction reactionEmoji(const QJsonObject &emoji);
// MESSAGE_UPDATE sends partial objects, only touch what's there
void applyMessageUpdate(Message &m, const QJsonObject &o, Snowflake selfId);

} // namespace tc::json
