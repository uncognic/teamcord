#include "ui/NavTree.h"

#include "net/ImageCache.h"
#include "model/Prefs.h"
#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>

#include <algorithm>
#include <functional>

namespace tc {

namespace {

QColor presenceColor(Presence p)
{
    const auto &c = theme::colors();
    switch (p) {
    case Presence::Online: return c.online;
    case Presence::Idle: return c.idle;
    case Presence::Dnd: return c.dnd;
    case Presence::Offline: break;
    }
    return c.offline;
}

QString channelIcon(ChannelKind k)
{
    switch (k) {
    case ChannelKind::Announcement: return QStringLiteral("announce");
    case ChannelKind::Forum: return QStringLiteral("forum");
    case ChannelKind::Voice: return QStringLiteral("speaker");
    case ChannelKind::Stage: return QStringLiteral("stage");
    case ChannelKind::Thread: return QStringLiteral("thread");
    default: return QStringLiteral("hash");
    }
}

} // namespace

int paintBadge(QPainter *p, const QRect &row, int count, bool mention)
{
    if (count <= 0 || !pref(Prefs::TreeBadges))
        return 0;
    const auto &c = theme::colors();
    QFont f = theme::smallFont();
    f.setBold(true);
    const QFontMetrics fm(f);
    const QString text = count > 99 ? QStringLiteral("99+") : QString::number(count);
    const int w = qMax(fm.horizontalAdvance(text) + 6, 15);
    const int h = fm.height() + 1;
    const QRect box(row.right() - w - 3, row.center().y() - h / 2, w, h);
    p->fillRect(box, mention ? c.badgeMention : c.badgeBg);
    p->setFont(f);
    p->setPen(mention ? c.textBright : c.text);
    p->drawText(box, Qt::AlignCenter, text);
    return w + 6;
}

// ---- tree ----

NavTree::NavTree(const Store *store, QWidget *parent)
    : QTreeWidget(parent), stores({ store })
{
    const QVariantMap saved = QSettings().value(QStringLiteral("nav/open")).toMap();
    for (auto it = saved.cbegin(); it != saved.cend(); ++it)
        openState.insert(it.key(), it.value().toBool());
    connect(this, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) { remember(item, true); });
    connect(this, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *item) { remember(item, false); });
    connect(&Prefs::instance(), &Prefs::changed, this, [this](Prefs::Key k) {
        if (k == Prefs::HideMutedChannels || k == Prefs::ShowVoiceUsers || k == Prefs::ShowThreadsInTree)
            rebuild();
        else if (k == Prefs::TreeBadges || k == Prefs::LoadAvatars)
            viewport()->update();
    });

    setHeaderHidden(true);
    setIndentation(10);
    setRootIsDecorated(true);
    setUniformRowHeights(false);
    setAnimated(false);
    setExpandsOnDoubleClick(true);
    setMouseTracking(true);
    setFrameShape(QFrame::NoFrame);
    setItemDelegate(new NavDelegate(&stores, this));
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, viewport(), qOverload<>(&QWidget::update));
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        const int kind = item->data(0, KindRole).toInt();
        if (kind == TextChannel || kind == Dm)
            activate(item, false);
        else if (kind == Friends)
            emit friendsActivated(accountOf(item));
        else if (kind == Server || kind == Folder || kind == Category || kind == Section || kind == Account)
            item->setExpanded(!item->isExpanded());
    });
    // a voice channel: double click goes in, like ripcord and teamspeak
    connect(this, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        if (item->data(0, KindRole).toInt() == VoiceChannel)
            emit voiceRequested(accountOf(item), item->data(0, IdRole).toULongLong());
        // someone live: watch them
        if (item->data(0, KindRole).toInt() == VoiceUser) {
            const int account = accountOf(item);
            const Store *st = account >= 0 && account < stores.size() ? stores.at(account) : nullptr;
            const Snowflake user = item->data(0, IdRole).toULongLong();
            if (st && user != st->selfId && st->voiceStates.value(user).streaming)
                emit streamRequested(account, user);
        }
    });
}

void NavTree::setStores(const QList<const Store *> &list)
{
    stores = list;
    rebuild();
}

int NavTree::accountOf(const QTreeWidgetItem *item)
{
    return item ? item->data(0, AccountRole).toInt() : 0;
}

const Store *NavTree::storeOf(const QTreeWidgetItem *item) const
{
    return stores.value(accountOf(item));
}

QTreeWidgetItem *NavTree::findChannel(int account, Snowflake channelId, bool voiceToo) const
{
    for (QTreeWidgetItemIterator it(const_cast<NavTree *>(this)); *it; ++it) {
        const int kind = (*it)->data(0, KindRole).toInt();
        if ((kind == TextChannel || kind == Dm || (voiceToo && kind == VoiceChannel)) && accountOf(*it) == account
            && (*it)->data(0, IdRole).toULongLong() == channelId)
            return *it;
    }
    return nullptr;
}

void NavTree::activate(QTreeWidgetItem *item, bool newTab)
{
    const Snowflake id = item->data(0, IdRole).toULongLong();
    if (item->data(0, SubKindRole).toInt() == int(ChannelKind::Forum)) {
        const QRect r = visualItemRect(item);
        emit forumActivated(accountOf(item), id, QRect(viewport()->mapToGlobal(r.topLeft()), r.size()));
        return;
    }
    emit channelActivated(accountOf(item), id, newTab);
}

void NavTree::mousePressEvent(QMouseEvent *e)
{
    // middle click opens in a new tab
    if (e->button() == Qt::MiddleButton) {
        if (QTreeWidgetItem *item = itemAt(e->pos())) {
            const int kind = item->data(0, KindRole).toInt();
            if (kind == TextChannel || kind == Dm) {
                activate(item, true);
                return;
            }
        }
    }
    QTreeWidget::mousePressEvent(e);
}

QList<Snowflake> NavTree::channelsUnder(QTreeWidgetItem *item)
{
    QList<Snowflake> ids;
    const int kind = item->data(0, KindRole).toInt();
    if (kind == TextChannel || kind == Dm)
        ids << item->data(0, IdRole).toULongLong();
    for (int i = 0; i < item->childCount(); ++i)
        ids << channelsUnder(item->child(i));
    return ids;
}

std::pair<int, Snowflake> NavTree::neighbour(int account, Snowflake from, int step, bool unreadOnly) const
{
    QList<QTreeWidgetItem *> order;
    for (QTreeWidgetItemIterator it(const_cast<NavTree *>(this)); *it; ++it) {
        const int kind = (*it)->data(0, KindRole).toInt();
        if ((kind == TextChannel || kind == Dm) && (*it)->data(0, SubKindRole).toInt() != int(ChannelKind::Forum))
            order << *it;
    }
    if (order.isEmpty())
        return { -1, 0 };
    qsizetype at = -1;
    for (qsizetype i = 0; i < order.size(); ++i)
        if (order.at(i)->data(0, IdRole).toULongLong() == from && accountOf(order.at(i)) == account)
            at = i;
    const qsizetype n = order.size();
    for (qsizetype k = 1; k <= n; ++k) {
        const qsizetype i = ((at < 0 ? (step > 0 ? -1 : 0) : at) + step * k % n + n * 2) % n;
        QTreeWidgetItem *item = order.at(i);
        const bool unread = (item->data(0, UnreadRole).toInt() && !item->data(0, MutedRole).toBool())
                            || item->data(0, MentionRole).toInt();
        if (!unreadOnly || unread)
            return { accountOf(item), item->data(0, IdRole).toULongLong() };
    }
    return { -1, 0 };
}

void NavTree::setSpeaking(int account, Snowflake userId, bool on)
{
    if (on)
        speaking[account].insert(userId);
    else
        speaking[account].remove(userId);
    for (QTreeWidgetItemIterator it(this); *it; ++it)
        if ((*it)->data(0, KindRole).toInt() == VoiceUser && accountOf(*it) == account && (*it)->data(0, IdRole).toULongLong() == userId)
            (*it)->setData(0, SpeakingRole, on);
}

void NavTree::setInVoice(int account, Snowflake channelId)
{
    inVoice = { account, channelId };
    if (!channelId)
        speaking.clear();
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        if ((*it)->data(0, KindRole).toInt() == VoiceChannel)
            (*it)->setData(0, SpeakingRole, accountOf(*it) == account && (*it)->data(0, IdRole).toULongLong() == channelId);
        else if ((*it)->data(0, KindRole).toInt() == VoiceUser && !channelId)
            (*it)->setData(0, SpeakingRole, false);
    }
}

void NavTree::updateFriends(int account)
{
    const Store *store = stores.value(account);
    if (!store)
        return;
    for (QTreeWidgetItemIterator it(this); *it; ++it)
        if ((*it)->data(0, KindRole).toInt() == Friends && accountOf(*it) == account) {
            (*it)->setData(0, MentionRole, store->incomingRequests());
            return;
        }
}

QList<Snowflake> NavTree::guildChannels(int account, Snowflake guildId) const
{
    for (QTreeWidgetItemIterator it(const_cast<NavTree *>(this)); *it; ++it)
        if ((*it)->data(0, KindRole).toInt() == Server && (*it)->data(0, IdRole).toULongLong() == guildId && accountOf(*it) == account)
            return channelsUnder(*it);
    return {};
}

void NavTree::contextMenuEvent(QContextMenuEvent *e)
{
    QTreeWidgetItem *item = itemAt(viewport()->mapFromGlobal(e->globalPos()));
    if (!item)
        return;
    const int kind = item->data(0, KindRole).toInt();
    if (kind == VoiceUser) {
        // what the window offers for someone in a call: their volume, for one
        QMenu menu(this);
        if (extendMenu)
            extendMenu(&menu, accountOf(item), kind, item->data(0, IdRole).toULongLong());
        if (!menu.isEmpty())
            menu.exec(e->globalPos());
        return;
    }
    const Snowflake id = item->data(0, IdRole).toULongLong();
    const QList<Snowflake> ids = channelsUnder(item);
    const int account = accountOf(item);
    if (kind == VoiceChannel) {
        QMenu menu(this);
        if (inVoice == std::pair { account, id })
            menu.addAction(tr("&Leave Voice"), this, [this, account] { emit voiceRequested(account, 0); });
        else
            menu.addAction(tr("&Join Voice"), this, [this, account, id] { emit voiceRequested(account, id); });
        if (extendMenu) {
            menu.addSeparator();
            extendMenu(&menu, account, kind, id);
        }
        menu.exec(e->globalPos());
        return;
    }
    const Store *store = storeOf(item);
    if (!store)
        return;

    QMenu menu(this);
    if (item->data(0, SubKindRole).toInt() == int(ChannelKind::Forum)) {
        menu.addAction(tr("&Browse Posts"), this, [this, item] { activate(item, false); });
        menu.addSeparator();
    } else if (kind == TextChannel || kind == Dm) {
        menu.addAction(tr("&Open"), this, [this, account, id] { emit channelActivated(account, id, false); });
        menu.addAction(tr("Open in New &Tab"), this, [this, account, id] { emit channelActivated(account, id, true); });
        menu.addSeparator();
    }
    bool unread = false;
    for (Snowflake cid : ids)
        if (const Channel *c = store->channel(cid); c && (c->hasUnread() || c->mentions))
            unread = true;
    QAction *read = menu.addAction(tr("Mark as &Read"), this, [this, account, ids] { emit markReadRequested(account, ids); });
    read->setEnabled(unread);
    if (item->data(0, SubKindRole).toInt() == int(ChannelKind::Thread)) {
        menu.addSeparator();
        menu.addAction(tr("&Leave Thread"), this, [this, account, id] { emit leaveThreadRequested(account, id); });
    }
    if (extendMenu && (kind == Server || kind == TextChannel || kind == Dm || kind == Account)) {
        menu.addSeparator();
        extendMenu(&menu, account, kind, id);
    }
    if (kind == Server || kind == Category || kind == Folder || kind == Account) {
        menu.addSeparator();
        menu.addAction(item->isExpanded() ? tr("&Collapse") : tr("&Expand"), this,
                       [item] { item->setExpanded(!item->isExpanded()); });
    }
    menu.exec(e->globalPos());
}

QTreeWidgetItem *NavTree::addChannel(const Store *store, QTreeWidgetItem *parent, const Channel &c)
{
    auto *item = new QTreeWidgetItem(parent);
    // a stage is a voice channel with an audience
    const bool voice = c.kind == ChannelKind::Voice || c.kind == ChannelKind::Stage;
    item->setData(0, KindRole, voice ? VoiceChannel : TextChannel);
    item->setData(0, SubKindRole, int(c.kind));
    item->setData(0, IdRole, QVariant::fromValue<qulonglong>(c.id));
    item->setData(0, UnreadRole, c.hasUnread() ? 1 : 0);
    item->setData(0, MentionRole, c.mentions);
    item->setData(0, MutedRole, c.muted);
    item->setText(0, c.name);
    // the voice channel we're in
    if (voice && inVoice.second == c.id && stores.value(inVoice.first) == store)
        item->setData(0, SpeakingRole, true);
    addVoiceUsers(store, item, c);
    return item;
}

void NavTree::addVoiceUsers(const Store *store, QTreeWidgetItem *item, const Channel &c)
{
    if (!pref(Prefs::ShowVoiceUsers))
        return;
    for (Snowflake uid : c.voiceUsers) {
        auto *u = new QTreeWidgetItem(item);
        u->setData(0, KindRole, VoiceUser);
        u->setData(0, IdRole, QVariant::fromValue<qulonglong>(uid));
        u->setText(0, store->nameIn(c.guildId, uid));
        u->setFlags(Qt::ItemIsEnabled);
        for (auto it = speaking.cbegin(); it != speaking.cend(); ++it)
            if (stores.value(it.key()) == store && it.value().contains(uid))
                u->setData(0, SpeakingRole, true);
    }
}

void NavTree::updateVoice(int account, Snowflake channelId)
{
    const Store *store = stores.value(account);
    const Channel *c = store ? store->channel(channelId) : nullptr;
    if (!c)
        return;
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        QTreeWidgetItem *item = *it;
        if (item->data(0, KindRole).toInt() != VoiceChannel || item->data(0, IdRole).toULongLong() != channelId || accountOf(item) != account)
            continue;
        // stays as the user left it, a channel that was empty opens like after a rebuild
        const bool open = item->childCount() ? item->isExpanded() : true;
        qDeleteAll(item->takeChildren());
        addVoiceUsers(store, item, *c);
        for (int i = 0; i < item->childCount(); ++i)
            item->child(i)->setData(0, AccountRole, account);
        item->setExpanded(open);
        return;
    }
}

void NavTree::updatePresence(int account, Snowflake userId)
{
    const Store *store = stores.value(account);
    if (!store)
        return;
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        QTreeWidgetItem *item = *it;
        if (item->data(0, KindRole).toInt() == Account && accountOf(item) == account) {
            const User *self = store->user(store->selfId);
            item->setData(0, PresenceRole, self ? int(self->presence) : -1);
            continue;
        }
        if (item->data(0, KindRole).toInt() != Dm || accountOf(item) != account)
            continue;
        const Channel *c = store->channel(item->data(0, IdRole).toULongLong());
        if (!c || c->kind != ChannelKind::Dm || c->recipients.isEmpty())
            continue;
        const Snowflake other = c->recipients.first();
        if (userId && other != userId)
            continue;
        const User *u = store->user(other);
        item->setData(0, PresenceRole, u ? int(u->presence) : -1);
    }
}

QTreeWidgetItem *NavTree::makeServer(const Store *store, const Guild &g)
{
    auto *gi = new QTreeWidgetItem;
    gi->setData(0, KindRole, Server);
    gi->setData(0, IdRole, QVariant::fromValue<qulonglong>(g.id));
    gi->setText(0, g.name);

    // threads we're in sit under their channel, oldest first
    QHash<Snowflake, QList<const Channel *>> threads;
    for (const Channel &t : store->channels)
        if (pref(Prefs::ShowThreadsInTree) && t.guildId == g.id && t.kind == ChannelKind::Thread && t.joined && !t.archived
            && !t.hidden && !(t.muted && pref(Prefs::HideMutedChannels)))
            threads[t.parentId] << &t;
    for (auto &list : threads)
        std::sort(list.begin(), list.end(), [](const Channel *a, const Channel *b) { return a->id < b->id; });

    int unreadChannels = 0, mentions = 0;
    QHash<Snowflake, QTreeWidgetItem *> cats;
    for (Snowflake cid : g.channels) {
        const Channel *c = store->channel(cid);
        if (!c)
            continue;
        if (c->kind == ChannelKind::Category) {
            auto *ci = new QTreeWidgetItem(gi);
            ci->setData(0, KindRole, Category);
            ci->setData(0, IdRole, QVariant::fromValue<qulonglong>(c->id));
            ci->setText(0, c->name);
            cats.insert(c->id, ci);
            continue;
        }
        // muted ones can be left out, unless something in them mentions us
        if (c->muted && !c->mentions && pref(Prefs::HideMutedChannels))
            continue;
        QTreeWidgetItem *parent = cats.value(c->parentId, gi);
        QTreeWidgetItem *item = addChannel(store, parent, *c);
        if (!c->muted && c->hasUnread())
            ++unreadChannels;
        mentions += c->mentions;
        for (const Channel *t : threads.value(c->id)) {
            addChannel(store, item, *t);
            if (!t->muted && t->hasUnread())
                ++unreadChannels;
            mentions += t->mentions;
        }
    }
    gi->setData(0, UnreadRole, unreadChannels);
    gi->setData(0, MentionRole, mentions);
    return gi;
}

namespace {

QString expandKey(const QTreeWidgetItem *item)
{
    return item->data(0, NavTree::KindRole).toString() + QLatin1Char(':') + item->data(0, NavTree::IdRole).toString();
}

// every row under item belongs to this account
void tagAccount(QTreeWidgetItem *item, int account)
{
    item->setData(0, NavTree::AccountRole, account);
    for (int i = 0; i < item->childCount(); ++i)
        tagAccount(item->child(i), account);
}

} // namespace

void NavTree::remember(QTreeWidgetItem *item, bool open)
{
    if (building)
        return;
    const QString key = expandKey(item);
    if (openState.value(key, !open) == open)
        return;
    openState.insert(key, open);
    QVariantMap saved;
    for (auto it = openState.cbegin(); it != openState.cend(); ++it)
        saved.insert(it.key(), it.value());
    QSettings().setValue(QStringLiteral("nav/open"), saved);
}

void NavTree::rebuild()
{
    // a rebuild shouldn't undo what the user opened and closed
    QHash<QString, bool> expanded;
    for (QTreeWidgetItemIterator it(this); *it; ++it)
        if ((*it)->childCount())
            expanded.insert(expandKey(*it), (*it)->isExpanded());

    building = true;
    clear();
    for (int a = 0; a < stores.size(); ++a) {
        if (!stores.at(a))
            continue;
        if (stores.size() == 1) {
            buildAccount(a, nullptr);
            for (int i = 0; i < topLevelItemCount(); ++i)
                tagAccount(topLevelItem(i), a);
            continue;
        }
        // a row for the account, its name and status, totals of what's under it
        const Store *store = stores.at(a);
        auto *head = new QTreeWidgetItem(this);
        head->setData(0, KindRole, Account);
        head->setData(0, IdRole, QVariant::fromValue<qulonglong>(store->selfId));
        const User *self = store->user(store->selfId);
        head->setText(0, self ? self->shownName() : tr("Not logged in"));
        head->setData(0, PresenceRole, self && store->selfId ? int(self->presence) : -1);
        buildAccount(a, head);
        tagAccount(head, a);
        int mentions = 0;
        for (int i = 0; i < head->childCount(); ++i)
            mentions += head->child(i)->data(0, MentionRole).toInt();
        head->setData(0, MentionRole, mentions);
    }

    // as it was, else as the user last left it (also in an earlier run), else open, except
    // folders, whose point is to tuck servers away
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        if (!(*it)->childCount())
            continue;
        const QString key = expandKey(*it);
        const bool folder = (*it)->data(0, KindRole).toInt() == Folder;
        (*it)->setExpanded(expanded.value(key, openState.value(key, !folder)));
    }
    building = false;
}

void NavTree::buildAccount(int account, QTreeWidgetItem *under)
{
    const Store *store = stores.at(account);
    const auto add = [this, under](QTreeWidgetItem *item) {
        if (under)
            under->addChild(item);
        else
            addTopLevelItem(item);
    };
    // direct messages
    auto *dms = new QTreeWidgetItem;
    add(dms);
    dms->setData(0, KindRole, Section);
    dms->setText(0, QStringLiteral("Direct Messages"));
    auto *friends = new QTreeWidgetItem(dms);
    friends->setData(0, KindRole, Friends);
    friends->setText(0, tr("Friends"));
    friends->setData(0, MentionRole, store->incomingRequests());
    int dmUnread = 0;
    for (Snowflake id : store->dmOrder) {
        const Channel *c = store->channel(id);
        if (!c)
            continue;
        auto *item = new QTreeWidgetItem(dms);
        item->setData(0, KindRole, Dm);
        item->setData(0, IdRole, QVariant::fromValue<qulonglong>(c->id));
        item->setData(0, UnreadRole, c->hasUnread() ? 1 : 0);
        item->setData(0, MentionRole, c->mentions);
        const User *u = c->kind == ChannelKind::Dm && !c->recipients.isEmpty() ? store->user(c->recipients.first()) : nullptr;
        item->setData(0, PresenceRole, u ? int(u->presence) : -1);
        item->setText(0, store->channelTitle(c->id));
        dmUnread += c->mentions;
    }
    dms->setData(0, MentionRole, dmUnread);

    // servers the folders don't mention (just joined) first, as Client orders them
    QSet<Snowflake> inFolders;
    for (const GuildFolder &f : store->guildFolders)
        for (Snowflake id : f.guildIds)
            inFolders.insert(id);
    for (Snowflake gid : store->guildOrder)
        if (!inFolders.contains(gid))
            add(makeServer(store, store->guilds.value(gid)));

    for (const GuildFolder &f : store->guildFolders) {
        QList<QTreeWidgetItem *> servers;
        QStringList names;
        for (Snowflake id : f.guildIds) {
            const auto g = store->guilds.constFind(id);
            if (g == store->guilds.constEnd())
                continue;
            servers << makeServer(store, *g);
            names << g->name;
        }
        if (servers.isEmpty())
            continue;
        // a lone server is only "in a folder" as far as the settings format goes
        if (f.id == 0 && servers.size() == 1) {
            add(servers.first());
            continue;
        }
        auto *fi = new QTreeWidgetItem;
        fi->setData(0, KindRole, Folder);
        fi->setData(0, IdRole, QVariant::fromValue<qulonglong>(quint64(f.id)));
        fi->setData(0, ColorRole, f.color);
        fi->setText(0, f.name.isEmpty() ? names.join(QStringLiteral(", ")) : f.name);
        fi->setToolTip(0, names.join(QLatin1Char('\n')));
        int unread = 0, mentions = 0;
        for (QTreeWidgetItem *s : std::as_const(servers)) {
            unread += s->data(0, UnreadRole).toInt();
            mentions += s->data(0, MentionRole).toInt();
        }
        fi->setData(0, UnreadRole, unread);
        fi->setData(0, MentionRole, mentions);
        fi->addChildren(servers);
        add(fi);
    }
}

void NavTree::updateTotals(QTreeWidgetItem *item)
{
    for (; item; item = item->parent()) {
        const int kind = item->data(0, KindRole).toInt();
        int unread = 0, mentions = 0;
        if (kind == Server) {
            // channels sit directly under the server or one category down
            // threads hang one more level down, under their channel
            const std::function<void(QTreeWidgetItem *)> count = [&](QTreeWidgetItem *ch) {
                const int k = ch->data(0, KindRole).toInt();
                if (k != TextChannel && k != VoiceChannel)
                    return;
                if (ch->data(0, UnreadRole).toInt() && !ch->data(0, MutedRole).toBool())
                    ++unread;
                mentions += ch->data(0, MentionRole).toInt();
                if (k == TextChannel)
                    for (int t = 0; t < ch->childCount(); ++t)
                        count(ch->child(t));
            };
            for (int i = 0; i < item->childCount(); ++i) {
                QTreeWidgetItem *child = item->child(i);
                if (child->data(0, KindRole).toInt() == Category)
                    for (int j = 0; j < child->childCount(); ++j)
                        count(child->child(j));
                else
                    count(child);
            }
        } else if (kind == Folder || kind == Section || kind == Account) {
            for (int i = 0; i < item->childCount(); ++i) {
                if (kind == Folder)
                    unread += item->child(i)->data(0, UnreadRole).toInt();
                mentions += item->child(i)->data(0, MentionRole).toInt();
            }
        } else {
            continue;
        }
        item->setData(0, UnreadRole, unread);
        item->setData(0, MentionRole, mentions);
    }
}

void NavTree::updateChannel(int account, Snowflake channelId)
{
    const Store *store = stores.value(account);
    const Channel *c = store ? store->channel(channelId) : nullptr;
    if (!c)
        return;
    if (QTreeWidgetItem *item = findChannel(account, channelId, true)) {
        const int kind = item->data(0, KindRole).toInt();
        item->setData(0, UnreadRole, c->hasUnread() ? 1 : 0);
        item->setData(0, MentionRole, c->mentions);
        item->setData(0, MutedRole, c->muted);

        // dms are listed most recent first
        QTreeWidgetItem *parent = item->parent();
        if (kind == Dm && parent && parent->indexOfChild(item) != 0 && store->dmOrder.value(0) == channelId) {
            const bool wasCurrent = currentItem() == item;
            parent->insertChild(0, parent->takeChild(parent->indexOfChild(item)));
            if (wasCurrent)
                setCurrentItem(item);
        }
        updateTotals(parent);
    }
}

void NavTree::selectChannel(int account, Snowflake channelId)
{
    if (QTreeWidgetItem *item = findChannel(account, channelId, false)) {
        setCurrentItem(item);
        // before the first show the viewport is tiny and this would scroll everything away
        if (isVisible())
            scrollToItem(item);
    }
}

void NavTree::drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    // section and server rows get a full width bar, branch area included
    const int kind = index.data(KindRole).toInt();
    if (kind == Section || kind == Server || kind == Folder || kind == Account) {
        const auto &c = theme::colors();
        painter->fillRect(option.rect, kind == Section ? c.sectionBg : kind == Account ? c.window : c.headerBg);
        painter->setPen(c.border);
        painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
    }
    QTreeWidget::drawRow(painter, option, index);
}

// ---- delegate ----

NavDelegate::NavDelegate(const QList<const Store *> *stores, QObject *parent)
    : QStyledItemDelegate(parent), stores(stores)
{
}

QSize NavDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const
{
    const int kind = index.data(NavTree::KindRole).toInt();
    const int base = QFontMetrics(theme::uiFont()).height();
    if (kind == NavTree::Account)
        return QSize(100, base + 11);
    if (kind == NavTree::Section || kind == NavTree::Server || kind == NavTree::Folder)
        return QSize(100, base + 7);
    if (kind == NavTree::Category)
        return QSize(100, base + 6);
    return QSize(100, base + 4);
}

void NavDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const auto &c = theme::colors();
    const int kind = index.data(NavTree::KindRole).toInt();
    const bool selected = option.state & QStyle::State_Selected;
    const bool hover = option.state & QStyle::State_MouseOver;
    const int unread = index.data(NavTree::UnreadRole).toInt();
    const int mentions = index.data(NavTree::MentionRole).toInt();
    const bool muted = index.data(NavTree::MutedRole).toBool();
    const QString text = index.data(Qt::DisplayRole).toString();
    const Snowflake id = index.data(NavTree::IdRole).toULongLong();
    const Store *store = stores->value(index.data(NavTree::AccountRole).toInt());
    if (!store)
        return;

    QRect r = option.rect;
    p->save();
    p->setClipRect(r);

    if (selected && kind != NavTree::Section && kind != NavTree::Server && kind != NavTree::Folder)
        p->fillRect(r, c.highlight);
    else if (hover && (kind == NavTree::TextChannel || kind == NavTree::Dm || kind == NavTree::VoiceChannel || kind == NavTree::Friends))
        p->fillRect(r, QColor(0x38, 0x38, 0x38));

    QFont font = theme::uiFont();
    QFont bold = font;
    bold.setBold(true);
    const QFontMetrics fm(font);
    int x = r.left() + 2;
    const int cy = r.center().y();

    auto textColor = [&](const QColor &normal) { return selected ? c.highlightText : normal; };
    int badgeW = 0;

    switch (kind) {
    case NavTree::Account: {
        // the account's avatar with its status dot, its name, and its mentions
        const int s = 18;
        p->drawPixmap(QRect(x, cy - s / 2, s, s), avatars::user(*store, id, s, p->device()->devicePixelRatio()));
        const int presence = index.data(NavTree::PresenceRole).toInt();
        if (presence >= 0) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(c.window, 1.5));
            p->setBrush(presenceColor(Presence(presence)));
            p->drawEllipse(QRectF(x + s - 6.5, cy + s / 2 - 6.5, 7, 7));
            p->setRenderHint(QPainter::Antialiasing, false);
        }
        x += s + 6;
        badgeW = paintBadge(p, r, mentions, true);
        p->setFont(bold);
        p->setPen(c.textBright);
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(bold).elidedText(text, Qt::ElideRight, r.right() - x - badgeW));
        break;
    }
    case NavTree::Section: {
        p->drawPixmap(x, cy - 7, icons::pixmap(QStringLiteral("chat"), 14, c.text));
        x += 18;
        p->setFont(bold);
        p->setPen(c.text);
        badgeW = paintBadge(p, r, mentions, true);
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter, text);
        break;
    }
    case NavTree::Server: {
        p->drawPixmap(QRect(x, cy - 8, 16, 16), avatars::guild(*store, id, 16, p->device()->devicePixelRatio()));
        x += 21;
        badgeW = mentions > 0 ? paintBadge(p, r, mentions, true) : paintBadge(p, r, unread, false);
        p->setFont(bold);
        p->setPen(c.textBright);
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(bold).elidedText(text, Qt::ElideRight, r.right() - x - badgeW));
        break;
    }
    case NavTree::Folder: {
        // folders without a color of their own get discord's default
        const QColor fc = index.data(NavTree::ColorRole).value<QColor>();
        p->drawPixmap(x, cy - 8, icons::pixmap(QStringLiteral("folder"), 16, fc.isValid() ? fc : QColor(0x58, 0x65, 0xf2)));
        x += 21;
        badgeW = mentions > 0 ? paintBadge(p, r, mentions, true) : paintBadge(p, r, unread, false);
        p->setFont(bold);
        p->setPen(c.textBright);
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(bold).elidedText(text, Qt::ElideRight, r.right() - x - badgeW));
        break;
    }
    case NavTree::Category: {
        QFont f = theme::smallFont();
        f.setBold(true);
        p->setFont(f);
        p->setPen(c.textDim);
        p->drawText(r.adjusted(3, 2, -2, 0), Qt::AlignLeft | Qt::AlignVCenter, text.toUpper());
        break;
    }
    case NavTree::TextChannel:
    case NavTree::VoiceChannel: {
        const auto sub = ChannelKind(index.data(NavTree::SubKindRole).toInt());
        const bool isUnread = unread > 0 && !muted;
        const bool joined = kind == NavTree::VoiceChannel && index.data(NavTree::SpeakingRole).toBool();
        const QColor col = joined ? c.online : muted ? c.textMuted : isUnread ? c.textBright : QColor(0xb4, 0xb4, 0xb4);
        p->drawPixmap(x, cy - 6, icons::pixmap(channelIcon(sub), 12, selected ? c.highlightText : muted ? c.textMuted : c.textDim));
        x += 16;
        badgeW = paintBadge(p, r, mentions, true);
        // a voice channel with room for only so many: how full it is
        if (kind == NavTree::VoiceChannel)
            if (const Channel *vc = store->channel(id); vc && vc->userLimit > 0) {
                const QString fill = QStringLiteral("%1/%2").arg(vc->voiceUsers.size()).arg(vc->userLimit);
                QFont small = theme::smallFont();
                p->setFont(small);
                const int w = QFontMetrics(small).horizontalAdvance(fill) + 6;
                p->setPen(selected ? c.highlightText : vc->voiceUsers.size() >= vc->userLimit ? c.dnd : c.textDim);
                p->drawText(QRect(r.right() - badgeW - w, r.top(), w, r.height()), Qt::AlignRight | Qt::AlignVCenter, fill);
                badgeW += w;
            }
        p->setFont(isUnread || joined ? bold : font);
        p->setPen(textColor(col));
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(text, Qt::ElideRight, r.right() - x - badgeW));
        break;
    }
    case NavTree::VoiceUser: {
        p->drawPixmap(QRect(x, cy - 7, 14, 14), avatars::user(*store, id, 14, p->device()->devicePixelRatio()));
        // talking: a green ring, as everywhere else
        if (index.data(NavTree::SpeakingRole).toBool()) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(c.online, 2));
            p->setBrush(Qt::NoBrush);
            p->drawRect(QRectF(x - 1, cy - 8, 16, 16));
            p->setRenderHint(QPainter::Antialiasing, false);
        }
        x += 18;
        // from the right: deafened or muted (red when a moderator did it), then live
        int right = r.right() - 3;
        const VoiceState vs = store->voiceStates.value(id);
        const QColor iconColor = selected ? c.highlightText : c.textDim;
        if (vs.deaf || vs.selfDeaf) {
            p->drawPixmap(right - 12, cy - 6, icons::pixmap(QStringLiteral("headphones-off"), 12, vs.deaf ? c.dnd : iconColor));
            right -= 15;
        }
        if (vs.mute || vs.selfMute) {
            p->drawPixmap(right - 12, cy - 6, icons::pixmap(QStringLiteral("mic-off"), 12, vs.mute ? c.dnd : iconColor));
            right -= 15;
        }
        if (vs.streaming) {
            QFont tag = theme::smallFont();
            tag.setBold(true);
            tag.setPixelSize(9);
            const QString live = QStringLiteral("LIVE");
            const int w = QFontMetrics(tag).horizontalAdvance(live) + 6;
            const QRect box(right - w, cy - 6, w, 12);
            p->fillRect(box, c.dnd);
            p->setFont(tag);
            p->setPen(Qt::white);
            p->drawText(box, Qt::AlignCenter, live);
            right -= w + 3;
        }
        // on a stage: a hand up asks to speak, the audience is quieter than the speakers
        if (vs.handRaised && vs.suppress) {
            QFont hand = theme::smallFont();
            hand.setBold(true);
            p->setFont(hand);
            p->setPen(selected ? c.highlightText : c.idle);
            const QString label = QStringLiteral("hand up");
            const int w = QFontMetrics(hand).horizontalAdvance(label) + 4;
            p->drawText(QRect(right - w, r.top(), w, r.height()), Qt::AlignRight | Qt::AlignVCenter, label);
            right -= w + 3;
        }
        p->setFont(font);
        p->setPen(vs.suppress && !selected ? c.textMuted : c.text);
        p->drawText(QRect(x, r.top(), right - x, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(text, Qt::ElideRight, right - x));
        break;
    }
    case NavTree::Friends: {
        p->drawPixmap(x, cy - 7, icons::pixmap(QStringLiteral("users"), 14, selected ? c.highlightText : c.textDim));
        x += 20;
        badgeW = paintBadge(p, r, mentions, true);
        p->setFont(mentions > 0 ? bold : font);
        p->setPen(textColor(mentions > 0 ? c.textBright : QColor(0xb4, 0xb4, 0xb4)));
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter, text);
        break;
    }
    case NavTree::Dm: {
        const int presence = index.data(NavTree::PresenceRole).toInt();
        p->drawPixmap(QRect(x, cy - 7, 14, 14), avatars::dm(*store, id, 14, p->device()->devicePixelRatio()));
        if (presence >= 0) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(selected ? c.highlight : c.sidebar, 1.5));
            p->setBrush(presenceColor(Presence(presence)));
            p->drawEllipse(QRectF(x + 9.5, cy + 2.5, 6, 6));
            p->setRenderHint(QPainter::Antialiasing, false);
        }
        x += 20;
        badgeW = paintBadge(p, r, mentions, true);
        p->setFont(unread > 0 ? bold : font);
        p->setPen(textColor(unread > 0 ? c.textBright : QColor(0xb4, 0xb4, 0xb4)));
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(text, Qt::ElideRight, r.right() - x - badgeW));
        break;
    }
    }

    p->restore();
}

} // namespace tc
