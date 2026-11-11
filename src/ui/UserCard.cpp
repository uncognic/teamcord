#include "ui/UserCard.h"

#include "model/Prefs.h"
#include "net/Client.h"
#include "net/Json.h"
#include "ui/Avatars.h"
#include "ui/Theme.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>

namespace tc {

namespace {

QString presenceText(Presence p)
{
    switch (p) {
    case Presence::Online: return QObject::tr("Online");
    case Presence::Idle: return QObject::tr("Idle");
    case Presence::Dnd: return QObject::tr("Do Not Disturb");
    case Presence::Offline: break;
    }
    return QObject::tr("Offline");
}

} // namespace

UserCard::UserCard(const Store *store, Client *client, Snowflake userId, Snowflake guildId, QWidget *parent)
    : QFrame(parent, Qt::Popup), cardStore(store), user(userId)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const auto &c = theme::colors();
    setObjectName(QStringLiteral("userCard"));
    setStyleSheet(QStringLiteral("#userCard { background: %1; border: 1px solid %2; }").arg(c.window.name(), c.border.name()));
    setFixedWidth(280);
    const User *u = store->user(userId);
    const QString shown = store->nameIn(guildId, userId);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(4);

    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    auto *avatar = new QLabel(this);
    avatar->setPixmap(avatars::user(*store, userId, 56, devicePixelRatioF()));
    avatar->setFixedSize(56, 56);
    top->addWidget(avatar, 0, Qt::AlignTop);
    auto *names = new QVBoxLayout;
    names->setSpacing(1);
    auto *name = new QLabel(shown.toHtmlEscaped() + (u && u->bot ? QStringLiteral(" <span style=\"background:%1;color:white;font-size:8pt\">&nbsp;BOT&nbsp;</span>").arg(c.link.name()) : QString()), this);
    QFont big = theme::uiFont();
    big.setPointSizeF(big.pointSizeF() + 2);
    big.setBold(true);
    name->setFont(big);
    const QColor nc = guildId && pref(Prefs::RoleColors) ? store->colorIn(guildId, userId) : QColor();
    name->setStyleSheet(QStringLiteral("color: %1;").arg((nc.isValid() ? nc : c.textBright).name()));
    names->addWidget(name);
    if (u && u->name != shown) {
        auto *username = new QLabel(u->name, this);
        username->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
        names->addWidget(username);
    }
    QString status = u ? presenceText(u->presence) : presenceText(Presence::Offline);
    if (u && !u->activity.isEmpty())
        status += QStringLiteral(" - ") + u->activity;
    auto *statusLabel = new QLabel(status, this);
    statusLabel->setFont(theme::smallFont());
    statusLabel->setStyleSheet(QStringLiteral("color: %1;").arg(c.textMuted.name()));
    statusLabel->setWordWrap(true);
    names->addWidget(statusLabel);
    names->addStretch(1);
    top->addLayout(names, 1);
    root->addLayout(top);

    // their roles here, highest first, each in its color
    if (guildId) {
        const auto members = store->members.value(guildId);
        const Member m = members.value(userId);
        QList<const Role *> roles;
        for (Snowflake rid : m.roles)
            if (const Role *r = store->role(guildId, rid))
                roles << r;
        std::sort(roles.begin(), roles.end(), [](const Role *a, const Role *b) { return a->position > b->position; });
        if (!roles.isEmpty()) {
            QStringList chips;
            for (const Role *r : std::as_const(roles))
                chips << QStringLiteral("<span style=\"color:%1\">&#9632;</span>&nbsp;%2")
                             .arg((r->color.isValid() ? r->color : c.textDim).name(), r->name.toHtmlEscaped());
            auto *rolesLabel = new QLabel(chips.join(QStringLiteral("&nbsp;&nbsp; ")), this);
            rolesLabel->setWordWrap(true);
            rolesLabel->setFont(theme::smallFont());
            root->addWidget(rolesLabel);
        }
    }

    bio = new QLabel(this);
    bio->setWordWrap(true);
    bio->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bio->hide();
    root->addWidget(bio);
    // what we have in common, once the profile says
    mutual = new QLabel(this);
    mutual->setWordWrap(true);
    mutual->setFont(theme::smallFont());
    mutual->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    mutual->hide();
    root->addWidget(mutual);

    auto *since = new QLabel(tr("On Discord since %1").arg(json::snowflakeTime(userId).toLocalTime().date().toString(QStringLiteral("d MMMM yyyy"))), this);
    since->setFont(theme::smallFont());
    since->setStyleSheet(QStringLiteral("color: %1;").arg(c.textMuted.name()));
    root->addWidget(since);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(4);
    if (userId != store->selfId) {
        auto *message = new QPushButton(tr("Message"), this);
        connect(message, &QPushButton::clicked, this, [this, userId] {
            close();
            emit messageWanted(userId);
        });
        buttons->addWidget(message);
        // what we can do depends on what they are to us
        const Relationship rel = store->relationships.value(userId);
        const User *u = store->user(userId);
        QString label;
        switch (rel) {
        case Relationship::None:
            label = u && u->bot ? QString() : tr("Add Friend");
            break;
        case Relationship::Incoming:
            label = tr("Accept Request");
            break;
        case Relationship::Outgoing:
            label = tr("Cancel Request");
            break;
        case Relationship::Blocked:
            label = tr("Unblock");
            break;
        case Relationship::Friend:
            break; // unfriending lives in the friends list, it's not a one click thing
        }
        if (!label.isEmpty()) {
            auto *friendBtn = new QPushButton(label, this);
            connect(friendBtn, &QPushButton::clicked, this, [this, client, userId, rel] {
                if (rel == Relationship::None || rel == Relationship::Incoming)
                    client->addFriend(userId);
                else
                    client->removeRelationship(userId);
                close();
            });
            buttons->addWidget(friendBtn);
        }
    }
    auto *mention = new QPushButton(tr("Mention"), this);
    connect(mention, &QPushButton::clicked, this, [this, userId] {
        close();
        emit mentionWanted(userId);
    });
    buttons->addWidget(mention);
    auto *copy = new QPushButton(tr("Copy ID"), this);
    connect(copy, &QPushButton::clicked, this, [this, userId] {
        QGuiApplication::clipboard()->setText(QString::number(userId));
        close();
    });
    buttons->addWidget(copy);
    root->addLayout(buttons);
    this->buttons = buttons;

    // the bio isn't in what the gateway sends, the profile has it
    QPointer<UserCard> self(this);
    client->fetchProfile(userId, guildId, [self, store, userId, nameLabel = name](const Client::Profile &p) {
        if (!self)
            return;
        if (!p.pronouns.isEmpty() && nameLabel)
            nameLabel->setText(nameLabel->text() + QStringLiteral(" <span style=\"font-size:8pt;font-weight:normal\">%1</span>").arg(p.pronouns.toHtmlEscaped()));
        if (!p.bio.isEmpty()) {
            self->bio->setText(p.bio);
            self->bio->show();
        }
        QStringList lines;
        if (userId != store->selfId) {
            QStringList servers, friends;
            for (Snowflake g : p.mutualGuilds)
                if (store->guilds.contains(g))
                    servers << store->guilds.value(g).name.toHtmlEscaped();
            for (Snowflake f : p.mutualFriends)
                friends << store->nameIn(0, f).toHtmlEscaped();
            const auto list = [](const QStringList &names) {
                return names.size() > 6 ? names.mid(0, 6).join(QStringLiteral(", ")) + QStringLiteral(" +%1").arg(names.size() - 6)
                                        : names.join(QStringLiteral(", "));
            };
            if (!servers.isEmpty())
                lines << tr("<b>Mutual servers (%1):</b> %2").arg(servers.size()).arg(list(servers));
            if (!friends.isEmpty())
                lines << tr("<b>Mutual friends (%1):</b> %2").arg(friends.size()).arg(list(friends));
        }
        if (!lines.isEmpty()) {
            self->mutual->setText(lines.join(QStringLiteral("<br>")));
            self->mutual->show();
        }
        self->adjustSize();
    });
}

void UserCard::addApps(Client *client, Snowflake channelId)
{
    // apps' user commands, used here on this person
    const Channel *c = cardStore->channel(channelId);
    if (!c)
        return;
    const Snowflake scope = c->guildId ? c->guildId : channelId;
    if (!cardStore->commands.contains(scope))
        client->fetchCommands(channelId);
    QList<AppCommand> apps;
    for (const AppCommand &cmd : cardStore->commands.value(scope))
        if (cmd.type == 2)
            apps << cmd;
    if (apps.isEmpty())
        return;
    auto *button = new QPushButton(tr("Apps"), this);
    auto *menu = new QMenu(button);
    for (const AppCommand &cmd : std::as_const(apps))
        menu->addAction(cmd.appName.isEmpty() ? cmd.name : QStringLiteral("%1 (%2)").arg(cmd.name, cmd.appName), this, [this, client, channelId, cmd] {
            client->runAppCommand(channelId, cmd, user);
            close();
        });
    button->setMenu(menu);
    buttons->addWidget(button);
}

void UserCard::popup(const QPoint &globalPos)
{
    adjustSize();
    QPoint pos = globalPos;
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos)) {
        const QRect area = screen->availableGeometry();
        pos.setX(qBound(area.left(), pos.x(), area.right() - width()));
        pos.setY(qBound(area.top(), pos.y(), area.bottom() - height()));
    }
    move(pos);
    show();
}

} // namespace tc
