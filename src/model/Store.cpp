#include "model/Store.h"

#include <QDateTime>

namespace tc {

void Store::clear()
{
    selfId = 0;
    selfPremium = false;
    users.clear();
    guilds.clear();
    guildOrder.clear();
    guildFolders.clear();
    channels.clear();
    dmOrder.clear();
    messages.clear();
    historyLoaded.clear();
    historyComplete.clear();
    detached.clear();
    members.clear();
    memberLists.clear();
    typing.clear();
    voiceStates.clear();
    events.clear();
    commands.clear();
    slowUntil.clear();
    soundboard.clear();
    relationships.clear();
    calls.clear();
    callMembers.clear();
}

int Store::incomingRequests() const
{
    int n = 0;
    for (const Relationship r : relationships)
        n += r == Relationship::Incoming;
    return n;
}

const User *Store::user(Snowflake id) const
{
    auto it = users.constFind(id);
    return it == users.constEnd() ? nullptr : &it.value();
}

const Channel *Store::channel(Snowflake id) const
{
    auto it = channels.constFind(id);
    return it == channels.constEnd() ? nullptr : &it.value();
}

const Message *Store::message(Snowflake channelId, Snowflake id) const
{
    auto it = messages.constFind(channelId);
    if (it == messages.constEnd())
        return nullptr;
    for (const Message &m : it.value())
        if (m.id == id)
            return &m;
    return nullptr;
}

Message *Store::messageMut(Snowflake channelId, Snowflake id)
{
    auto it = messages.find(channelId);
    if (it == messages.end())
        return nullptr;
    for (Message &m : it.value())
        if (m.id == id)
            return &m;
    return nullptr;
}

QString Store::nameIn(Snowflake guildId, Snowflake userId) const
{
    if (guildId) {
        auto g = members.constFind(guildId);
        if (g != members.constEnd()) {
            auto m = g->constFind(userId);
            if (m != g->constEnd() && !m->nick.isEmpty())
                return m->nick;
        }
    }
    const User *u = user(userId);
    return u ? u->shownName() : QStringLiteral("unknown");
}

const Role *Store::role(Snowflake guildId, Snowflake roleId) const
{
    auto g = guilds.constFind(guildId);
    if (g == guilds.constEnd())
        return nullptr;
    for (const Role &r : g->roles)
        if (r.id == roleId)
            return &r;
    return nullptr;
}

static const Role *findRole(const Guild &g, Snowflake id)
{
    for (const Role &r : g.roles)
        if (r.id == id)
            return &r;
    return nullptr;
}

QColor Store::colorIn(Snowflake guildId, Snowflake userId) const
{
    auto g = guilds.constFind(guildId);
    auto gm = members.constFind(guildId);
    if (g == guilds.constEnd() || gm == members.constEnd())
        return {};
    auto m = gm->constFind(userId);
    if (m == gm->constEnd())
        return {};

    const Role *best = nullptr;
    for (Snowflake rid : m->roles) {
        const Role *r = findRole(*g, rid);
        if (r && r->color.isValid() && (!best || r->position > best->position))
            best = r;
    }
    return best ? best->color : QColor();
}

const Role *Store::hoistedRole(Snowflake guildId, Snowflake userId) const
{
    auto g = guilds.constFind(guildId);
    auto gm = members.constFind(guildId);
    if (g == guilds.constEnd() || gm == members.constEnd())
        return nullptr;
    auto m = gm->constFind(userId);
    if (m == gm->constEnd())
        return nullptr;

    const Role *best = nullptr;
    for (Snowflake rid : m->roles) {
        const Role *r = findRole(*g, rid);
        if (r && r->hoist && (!best || r->position > best->position))
            best = r;
    }
    return best;
}

QString Store::channelTitle(Snowflake channelId) const
{
    const Channel *c = channel(channelId);
    if (!c)
        return {};
    if (c->kind == ChannelKind::Dm || c->kind == ChannelKind::GroupDm) {
        if (!c->name.isEmpty())
            return c->name;
        QStringList names;
        for (Snowflake id : c->recipients)
            if (const User *u = user(id))
                names << u->shownName();
        return names.join(QStringLiteral(", "));
    }
    if (c->kind == ChannelKind::Voice || c->kind == ChannelKind::Thread)
        return c->name;
    return QLatin1Char('#') + c->name;
}

QStringList Store::typingNames(Snowflake channelId) const
{
    QStringList names;
    const Channel *c = channel(channelId);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto t = typing.value(channelId);
    for (auto it = t.constBegin(); it != t.constEnd(); ++it)
        if (it.key() != selfId && it.value() > now)
            names << nameIn(c ? c->guildId : 0, it.key());
    names.sort(Qt::CaseInsensitive);
    return names;
}

} // namespace tc
