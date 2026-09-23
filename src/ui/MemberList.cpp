#include "ui/MemberList.h"

#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Theme.h"

#include <QPainter>

#include <algorithm>

namespace tc {

MemberList::MemberList(const Store *store, QWidget *parent)
    : QListWidget(parent), store(store)
{
    setItemDelegate(new MemberDelegate(store, this));
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, viewport(), qOverload<>(&QWidget::update));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMouseTracking(true);
    setSelectionMode(QAbstractItemView::SingleSelection);
}

void MemberList::addHeader(const QString &title, int count)
{
    auto *item = new QListWidgetItem(QStringLiteral("%1 — %2").arg(title).arg(count), this);
    item->setData(HeaderRole, true);
    item->setFlags(Qt::ItemIsEnabled);
}

void MemberList::addMember(Snowflake guildId, Snowflake userId)
{
    const User *u = store->user(userId);
    auto *item = new QListWidgetItem(store->nameIn(guildId, userId), this);
    item->setData(IdRole, QVariant::fromValue<qulonglong>(userId));
    item->setData(ColorRole, guildId ? store->colorIn(guildId, userId) : QColor());
    item->setData(PresenceRole, u ? int(u->presence) : int(Presence::Offline));
    item->setData(ActivityRole, u ? u->activity : QString());
}

void MemberList::showGuild(Snowflake guildId)
{
    const QList<MemberListRow> rows = store->memberLists.value(guildId);
    if (rows.isEmpty()) {
        showKnownMembers(guildId);
        return;
    }
    // discord's own list, in its order
    clear();
    for (const MemberListRow &row : rows) {
        if (row.group) {
            QString title;
            if (row.groupId == QLatin1String("online"))
                title = tr("Online");
            else if (row.groupId == QLatin1String("offline"))
                title = tr("Offline");
            else if (const Role *r = store->role(guildId, row.groupId.toULongLong()))
                title = r->name;
            else
                title = tr("Members");
            addHeader(title, row.count);
        } else if (row.userId) {
            addMember(guildId, row.userId);
        }
    }
}

void MemberList::showKnownMembers(Snowflake guildId)
{
    clear();
    const Guild &g = store->guilds.value(guildId);
    const auto gm = store->members.value(guildId);

    // bucket by hoisted role, everyone offline goes last
    QList<Snowflake> ids = gm.keys();
    std::sort(ids.begin(), ids.end(), [&](Snowflake a, Snowflake b) {
        return store->nameIn(guildId, a).compare(store->nameIn(guildId, b), Qt::CaseInsensitive) < 0;
    });

    QList<Role> hoisted;
    for (const Role &r : g.roles)
        if (r.hoist)
            hoisted << r;
    std::sort(hoisted.begin(), hoisted.end(), [](const Role &a, const Role &b) { return a.position > b.position; });

    QHash<Snowflake, QList<Snowflake>> byRole;
    QList<Snowflake> online, offline;
    for (Snowflake id : ids) {
        const User *u = store->user(id);
        if (!u || u->presence == Presence::Offline) {
            offline << id;
            continue;
        }
        if (const Role *r = store->hoistedRole(guildId, id))
            byRole[r->id] << id;
        else
            online << id;
    }

    for (const Role &r : hoisted) {
        const auto list = byRole.value(r.id);
        if (list.isEmpty())
            continue;
        addHeader(r.name, int(list.size()));
        for (Snowflake id : list)
            addMember(guildId, id);
    }
    if (!online.isEmpty()) {
        addHeader(QStringLiteral("Online"), int(online.size()));
        for (Snowflake id : online)
            addMember(guildId, id);
    }
    if (!offline.isEmpty()) {
        addHeader(QStringLiteral("Offline"), int(offline.size()));
        for (Snowflake id : offline)
            addMember(guildId, id);
    }
}

void MemberList::showRecipients(Snowflake channelId)
{
    clear();
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    addHeader(QStringLiteral("Members"), int(c->recipients.size()) + 1);
    addMember(0, store->selfId);
    for (Snowflake id : c->recipients)
        addMember(0, id);
}

// ---- delegate ----

QSize MemberDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const
{
    const int h = QFontMetrics(theme::uiFont()).height();
    return QSize(100, index.data(MemberList::HeaderRole).toBool() ? h + 6 : h + 4);
}

void MemberDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const auto &c = theme::colors();
    const QRect r = option.rect;
    p->save();
    p->setClipRect(r);

    if (index.data(MemberList::HeaderRole).toBool()) {
        QFont f = theme::smallFont();
        f.setBold(true);
        p->setFont(f);
        p->setPen(c.textDim);
        p->drawText(r.adjusted(5, 2, -3, 0), Qt::AlignLeft | Qt::AlignVCenter, index.data().toString().toUpper());
        p->restore();
        return;
    }

    const bool selected = option.state & QStyle::State_Selected;
    if (selected)
        p->fillRect(r, c.highlight);
    else if (option.state & QStyle::State_MouseOver)
        p->fillRect(r, QColor(0x38, 0x38, 0x38));

    const auto presence = Presence(index.data(MemberList::PresenceRole).toInt());
    const bool offline = presence == Presence::Offline;
    const Snowflake id = index.data(MemberList::IdRole).toULongLong();
    const QString name = index.data().toString();
    const int cy = r.center().y();
    int x = r.left() + 5;

    QPixmap av = avatars::user(*store, id, 14, p->device()->devicePixelRatio());
    if (offline) {
        p->setOpacity(0.45);
    }
    p->drawPixmap(QRect(x, cy - 7, 14, 14), av);
    p->setOpacity(1.0);

    // presence dot over the avatar corner
    QColor dot;
    switch (presence) {
    case Presence::Online: dot = c.online; break;
    case Presence::Idle: dot = c.idle; break;
    case Presence::Dnd: dot = c.dnd; break;
    case Presence::Offline: break;
    }
    if (dot.isValid()) {
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(selected ? c.highlight : c.sidebar, 1.5));
        p->setBrush(dot);
        p->drawEllipse(QRectF(x + 9.5, cy + 2.5, 6, 6));
        p->setRenderHint(QPainter::Antialiasing, false);
    }
    x += 20;

    QColor nc = index.data(MemberList::ColorRole).value<QColor>();
    if (!nc.isValid())
        nc = QColor(0xc8, 0xc8, 0xc8);
    if (offline)
        nc = c.textMuted;
    if (selected)
        nc = c.highlightText;

    const QFont font = theme::uiFont();
    const QFontMetrics fm(font);
    p->setFont(font);
    p->setPen(nc);
    const int avail = r.right() - x - 3;
    const QString shown = fm.elidedText(name, Qt::ElideRight, avail);
    p->drawText(QRect(x, r.top(), avail, r.height()), Qt::AlignLeft | Qt::AlignVCenter, shown);

    const QString activity = index.data(MemberList::ActivityRole).toString();
    const int used = fm.horizontalAdvance(shown) + 6;
    if (!activity.isEmpty() && !offline && used < avail - 20) {
        const QFontMetrics sfm(theme::smallFont());
        p->setFont(theme::smallFont());
        p->setPen(selected ? c.highlightText : c.textMuted);
        p->drawText(QRect(x + used, r.top(), avail - used, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    sfm.elidedText(activity, Qt::ElideRight, avail - used));
    }

    p->restore();
}

} // namespace tc
