#include "ui/GuildActions.h"

#include "model/Store.h"
#include "net/Client.h"

#include <QActionGroup>
#include <QCoreApplication>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>

namespace tc::guildactions {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("GuildActions", text);
}

// "Mute X" with how long, or "Unmute X"
void addMute(QMenu *menu, Client *client, const QString &unmuteText, const QString &muteText, bool muted, Snowflake guildId,
             Snowflake channelId)
{
    if (muted) {
        menu->addAction(unmuteText, client, [=] { client->setMuted(guildId, channelId, 0); });
        return;
    }
    QMenu *sub = menu->addMenu(muteText);
    const std::pair<const char *, int> spans[] = {
        { QT_TRANSLATE_NOOP("GuildActions", "For 15 Minutes"), 15 * 60 },
        { QT_TRANSLATE_NOOP("GuildActions", "For 1 Hour"), 60 * 60 },
        { QT_TRANSLATE_NOOP("GuildActions", "For 8 Hours"), 8 * 60 * 60 },
        { QT_TRANSLATE_NOOP("GuildActions", "For 24 Hours"), 24 * 60 * 60 },
        { QT_TRANSLATE_NOOP("GuildActions", "Until I Turn It Back On"), -1 },
    };
    for (const auto &[text, seconds] : spans)
        sub->addAction(tr(text), client, [=] { client->setMuted(guildId, channelId, seconds); });
}

} // namespace

void addServerItems(QMenu *menu, const Store *store, Client *client, QWidget *parent, Snowflake guildId)
{
    const auto g = store->guilds.constFind(guildId);
    if (g == store->guilds.constEnd())
        return;
    addMute(menu, client, tr("Un&mute Server"), tr("&Mute Server"), g->muted, guildId, 0);

    QMenu *notify = menu->addMenu(tr("&Notifications"));
    auto *levels = new QActionGroup(notify);
    const std::pair<const char *, int> options[] = {
        { QT_TRANSLATE_NOOP("GuildActions", "All Messages"), 0 },
        { QT_TRANSLATE_NOOP("GuildActions", "Only @mentions"), 1 },
        { QT_TRANSLATE_NOOP("GuildActions", "Nothing"), 2 },
    };
    for (const auto &[text, level] : options) {
        QAction *a = notify->addAction(tr(text), client, [=] { client->setNotifyLevel(guildId, level); });
        a->setCheckable(true);
        a->setChecked(g->notifyLevel() == level);
        levels->addAction(a);
    }

    menu->addSeparator();
    const QString name = g->name;
    QAction *leave = menu->addAction(tr("&Leave Server..."), client, [=, owner = QPointer<QWidget>(parent)] {
        const auto answer = QMessageBox::question(owner, tr("Leave Server"),
                                                  tr("Leave %1? You can only come back with a new invite.").arg(name));
        if (answer == QMessageBox::Yes)
            client->leaveGuild(guildId);
    });
    // the owner would have to hand it over or delete it first
    leave->setEnabled(g->ownerId != store->selfId);
}

void addChannelItems(QMenu *menu, const Store *store, Client *client, Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c || c->kind == ChannelKind::Thread || c->kind == ChannelKind::Category)
        return;
    if (c->isDm())
        addMute(menu, client, tr("Un&mute Conversation"), tr("&Mute Conversation"), c->muted, 0, channelId);
    else
        addMute(menu, client, tr("Un&mute Channel"), tr("&Mute Channel"), c->muted, c->guildId, channelId);
}

} // namespace tc::guildactions
