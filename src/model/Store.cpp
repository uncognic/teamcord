#include "model/Store.h"

namespace tc {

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
    if (c->kind == ChannelKind::Voice)
        return c->name;
    return QLatin1Char('#') + c->name;
}

} // namespace tc
