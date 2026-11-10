#pragma once

#include "model/Types.h"

#include <QJsonObject>
#include <QList>
#include <QString>

namespace tc {

// the permanent message log: what others deleted or edited, one json object per line in a file
// per account, appended as it happens. read back only when the log window opens
namespace messagelog {

struct Entry {
    QDateTime when;    // when it happened
    bool deleted = false; // else edited
    Snowflake guildId = 0;
    Snowflake channelId = 0;
    Snowflake messageId = 0;
    Snowflake authorId = 0;
    QString guild;     // names as they were, the log outlives them
    QString channel;
    QString author;
    QString content;   // what it said when deleted, or after the edit
    QString before;    // edits: what it said before
    QStringList attachments;

    QJsonObject toJson() const;
    static Entry fromJson(const QJsonObject &o);
};

QString path(Snowflake accountId);
void append(Snowflake accountId, const Entry &e);
// newest last
QList<Entry> readAll(Snowflake accountId);
void clear(Snowflake accountId);

} // namespace messagelog

} // namespace tc
