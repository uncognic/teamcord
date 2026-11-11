#include "ui/ChatLog.h"

#include "model/Prefs.h"
#include "model/Store.h"
#include "ui/Markdown.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QStandardPaths>

namespace tc::chatlog {

namespace {

// a name that works as a file or folder on any system
QString safe(QString name)
{
    static const QRegularExpression bad(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    name.replace(bad, QStringLiteral("_"));
    name = name.trimmed();
    while (name.endsWith(QLatin1Char('.')))
        name.chop(1);
    return name.isEmpty() ? QStringLiteral("_") : name.left(80);
}

} // namespace

QString folder()
{
    const QString chosen = Prefs::instance().value(Prefs::ChatLogFolder).toString().trimmed();
    if (!chosen.isEmpty())
        return chosen;
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/Teamcord Logs");
}

void append(const Store *store, const Message &m)
{
    if (!pref(Prefs::ChatLogging) || m.pending || !store->selfId)
        return;
    const Channel *c = store->channel(m.channelId);
    if (!c)
        return;
    // a thread goes in a file of its own beside its channel
    const Channel *parent = c->kind == ChannelKind::Thread ? store->channel(c->parentId) : nullptr;
    QString dir = folder() + QLatin1Char('/') + safe(store->users.value(store->selfId).name);
    QString file;
    if (c->isDm()) {
        dir += QStringLiteral("/Direct Messages");
        file = safe(store->channelTitle(c->id));
    } else {
        dir += QLatin1Char('/') + safe(store->guilds.value(c->guildId).name);
        file = parent ? safe(QStringLiteral("#%1 - %2").arg(parent->name, c->name)) : safe(QLatin1Char('#') + c->name);
    }
    QDir().mkpath(dir);
    QFile out(dir + QLatin1Char('/') + file + QStringLiteral(".log"));
    if (!out.open(QIODevice::Append | QIODevice::Text))
        return;

    QString text = markdown::plainText(m.content, markdown::names(store, c->guildId));
    if (m.replyTo)
        text.prepend(QStringLiteral("(replying to %1) ").arg(m.replyAuthorId ? store->nameIn(c->guildId, m.replyAuthorId) : QStringLiteral("a message")));
    for (const Attachment &a : m.attachments)
        text += QStringLiteral(" [%1: %2]").arg(a.filename, a.url);
    for (const Sticker &s : m.stickers)
        text += QStringLiteral(" [sticker: %1]").arg(s.name);
    for (const Embed &e : m.embeds)
        if (!e.title.isEmpty())
            text += QStringLiteral(" [embed: %1]").arg(e.title);
    if (m.poll)
        text += QStringLiteral(" [poll: %1]").arg(m.poll->question);
    // one line each, continuation lines indented
    text.replace(QLatin1Char('\n'), QStringLiteral("\n    "));
    const QString line = QStringLiteral("[%1] <%2> %3\n")
                             .arg(m.timestamp.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                                  store->nameIn(c->guildId, m.authorId), text);
    out.write(line.toUtf8());
}

} // namespace tc::chatlog
