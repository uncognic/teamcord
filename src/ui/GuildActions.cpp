#include "ui/GuildActions.h"

#include "ui/EventsDialog.h"
#include "ui/NotifySound.h"
#include "ui/ServerInfo.h"

#include "model/Store.h"
#include "net/Client.h"

#include <QActionGroup>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>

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

void showInvite(const Store *store, Client *client, QWidget *parent, Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return;
    auto *dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Invite People to %1").arg(store->guilds.value(c->guildId).name));
    auto *form = new QFormLayout(dialog);
    auto *link = new QLineEdit(dialog);
    link->setReadOnly(true);
    link->setMinimumWidth(300);
    auto *copy = new QPushButton(tr("Copy"), dialog);
    auto *row = new QHBoxLayout;
    row->addWidget(link, 1);
    row->addWidget(copy);
    form->addRow(tr("Link"), row);
    auto *expires = new QComboBox(dialog);
    const std::pair<const char *, int> spans[] = {
        { QT_TRANSLATE_NOOP("GuildActions", "30 minutes"), 1800 }, { QT_TRANSLATE_NOOP("GuildActions", "1 hour"), 3600 },
        { QT_TRANSLATE_NOOP("GuildActions", "1 day"), 86400 },     { QT_TRANSLATE_NOOP("GuildActions", "7 days"), 604800 },
        { QT_TRANSLATE_NOOP("GuildActions", "Never"), 0 },
    };
    for (const auto &[text, seconds] : spans)
        expires->addItem(tr(text), seconds);
    expires->setCurrentIndex(3);
    form->addRow(tr("Expires after"), expires);
    auto *note = new QLabel(tr("Invites to #%1").arg(c->name), dialog);
    form->addRow(note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);

    // a fresh link whenever the expiry changes
    const auto make = [=] {
        link->setText(tr("Making a link..."));
        copy->setEnabled(false);
        QPointer<QDialog> guard(dialog);
        client->createInvite(channelId, expires->currentData().toInt(), [guard, link, copy](const QString &code, const QString &error) {
            if (!guard)
                return;
            if (code.isEmpty()) {
                link->setText(tr("Couldn't make one: %1").arg(error));
                return;
            }
            link->setText(QStringLiteral("https://discord.gg/") + code);
            copy->setEnabled(true);
            link->selectAll();
        });
    };
    QObject::connect(expires, &QComboBox::currentIndexChanged, dialog, make);
    QObject::connect(copy, &QPushButton::clicked, dialog, [link, copy] {
        QGuiApplication::clipboard()->setText(link->text());
        copy->setText(tr("Copied"));
    });
    make();
    dialog->show();
}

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
    notify->addSeparator();
    const bool everyone = g->suppressEveryone;
    const bool roles = g->suppressRoles;
    QAction *se = notify->addAction(tr("Suppress @everyone and @here"), client, [=] { client->setSuppress(guildId, !everyone, roles); });
    se->setCheckable(true);
    se->setChecked(everyone);
    QAction *sr = notify->addAction(tr("Suppress All Role @mentions"), client, [=] { client->setSuppress(guildId, everyone, !roles); });
    sr->setCheckable(true);
    sr->setChecked(roles);

    menu->addSeparator();
    // to the channel on screen if it's in this server, else the first one we can see
    menu->addAction(tr("&Invite People..."), client, [=, owner = QPointer<QWidget>(parent)] {
        Snowflake target = 0;
        for (Snowflake id : store->guilds.value(guildId).channels)
            if (const Channel *c = store->channel(id); c && c->isText() && !c->hidden) {
                target = id;
                break;
            }
        if (owner)
            if (const QVariant open = owner->property("currentChannel"); open.isValid())
                if (const Channel *c = store->channel(open.toULongLong()); c && c->guildId == guildId)
                    target = c->id;
        if (target && owner)
            showInvite(store, client, owner, target);
    });
    const qsizetype planned = store->events.value(guildId).size();
    menu->addAction(planned ? tr("&Events (%1)...").arg(planned) : tr("&Events..."), menu, [store, client, guildId, owner = QPointer<QWidget>(parent)] {
        if (owner)
            eventsdialog::show(store, client, guildId, owner);
    });
    notifysound::addMenu(menu, guildId, parent);
    menu->addAction(tr("Server &Info..."), menu, [store, guildId, owner = QPointer<QWidget>(parent)] {
        if (owner)
            serverinfo::show(store, guildId, owner);
    });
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

void addChannelItems(QMenu *menu, const Store *store, Client *client, Snowflake channelId, QWidget *parent)
{
    const Channel *c = store->channel(channelId);
    if (!c || c->kind == ChannelKind::Thread || c->kind == ChannelKind::Category)
        return;
    notifysound::addMenu(menu, channelId, parent);
    if (c->isDm()) {
        addMute(menu, client, tr("Un&mute Conversation"), tr("&Mute Conversation"), c->muted, 0, channelId);
        menu->addSeparator();
        if (c->kind == ChannelKind::Dm) {
            menu->addAction(tr("&Close Conversation"), client, [=] { client->closeDm(channelId); });
        } else {
            const QString title = store->channelTitle(channelId);
            menu->addAction(tr("&Leave Group..."), client, [=, owner = QPointer<QWidget>(parent)] {
                if (QMessageBox::question(owner, tr("Leave Group"), tr("Leave %1? Someone in it would have to add you back.").arg(title))
                    == QMessageBox::Yes)
                    client->closeDm(channelId);
            });
        }
    } else
        addMute(menu, client, tr("Un&mute Channel"), tr("&Mute Channel"), c->muted, c->guildId, channelId);
}

} // namespace tc::guildactions
