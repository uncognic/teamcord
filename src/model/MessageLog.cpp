#include "model/MessageLog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

namespace tc::messagelog {

namespace {

QString idText(Snowflake id)
{
    return id ? QString::number(id) : QString();
}

} // namespace

QJsonObject Entry::toJson() const
{
    QJsonObject o {
        { QStringLiteral("when"), when.toUTC().toString(Qt::ISODateWithMs) },
        { QStringLiteral("kind"), deleted ? QStringLiteral("deleted") : QStringLiteral("edited") },
        { QStringLiteral("guild_id"), idText(guildId) },
        { QStringLiteral("channel_id"), idText(channelId) },
        { QStringLiteral("message_id"), idText(messageId) },
        { QStringLiteral("author_id"), idText(authorId) },
        { QStringLiteral("guild"), guild },
        { QStringLiteral("channel"), channel },
        { QStringLiteral("author"), author },
        { QStringLiteral("content"), content },
    };
    if (!deleted)
        o.insert(QStringLiteral("before"), before);
    if (!attachments.isEmpty())
        o.insert(QStringLiteral("attachments"), QJsonArray::fromStringList(attachments));
    return o;
}

Entry Entry::fromJson(const QJsonObject &o)
{
    Entry e;
    e.when = QDateTime::fromString(o.value(QStringLiteral("when")).toString(), Qt::ISODateWithMs);
    e.deleted = o.value(QStringLiteral("kind")).toString() == QLatin1String("deleted");
    e.guildId = o.value(QStringLiteral("guild_id")).toString().toULongLong();
    e.channelId = o.value(QStringLiteral("channel_id")).toString().toULongLong();
    e.messageId = o.value(QStringLiteral("message_id")).toString().toULongLong();
    e.authorId = o.value(QStringLiteral("author_id")).toString().toULongLong();
    e.guild = o.value(QStringLiteral("guild")).toString();
    e.channel = o.value(QStringLiteral("channel")).toString();
    e.author = o.value(QStringLiteral("author")).toString();
    e.content = o.value(QStringLiteral("content")).toString();
    e.before = o.value(QStringLiteral("before")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("attachments")).toArray())
        e.attachments << v.toString();
    return e;
}

QString path(Snowflake accountId)
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/messagelog/%1.jsonl").arg(accountId);
}

void append(Snowflake accountId, const Entry &e)
{
    if (!accountId)
        return;
    const QString p = path(accountId);
    QDir().mkpath(QFileInfo(p).path());
    QFile f(p);
    if (!f.open(QIODevice::Append | QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(e.toJson()).toJson(QJsonDocument::Compact));
    f.write("\n");
}

QList<Entry> readAll(Snowflake accountId)
{
    QList<Entry> out;
    QFile f(path(accountId));
    if (!f.open(QIODevice::ReadOnly))
        return out;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            out << Entry::fromJson(doc.object());
    }
    return out;
}

void clear(Snowflake accountId)
{
    QFile::remove(path(accountId));
}

} // namespace tc::messagelog
