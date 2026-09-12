#include "ui/NavTree.h"

#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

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
    default: return QStringLiteral("hash");
    }
}

} // namespace

int paintBadge(QPainter *p, const QRect &row, int count, bool mention)
{
    if (count <= 0)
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
    : QTreeWidget(parent), store(store)
{
    setHeaderHidden(true);
    setIndentation(10);
    setRootIsDecorated(true);
    setUniformRowHeights(false);
    setAnimated(false);
    setExpandsOnDoubleClick(true);
    setMouseTracking(true);
    setFrameShape(QFrame::NoFrame);
    setItemDelegate(new NavDelegate(store, this));
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, viewport(), qOverload<>(&QWidget::update));
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        const int kind = item->data(0, KindRole).toInt();
        if (kind == TextChannel || kind == Dm)
            emit channelActivated(item->data(0, IdRole).toULongLong(), false);
        else if (kind == Server || kind == Category || kind == Section)
            item->setExpanded(!item->isExpanded());
    });
}

void NavTree::mousePressEvent(QMouseEvent *e)
{
    // middle click opens in a new tab
    if (e->button() == Qt::MiddleButton) {
        if (QTreeWidgetItem *item = itemAt(e->pos())) {
            const int kind = item->data(0, KindRole).toInt();
            if (kind == TextChannel || kind == Dm) {
                emit channelActivated(item->data(0, IdRole).toULongLong(), true);
                return;
            }
        }
    }
    QTreeWidget::mousePressEvent(e);
}

QTreeWidgetItem *NavTree::addChannel(QTreeWidgetItem *parent, const Channel &c)
{
    auto *item = new QTreeWidgetItem(parent);
    const bool voice = c.kind == ChannelKind::Voice;
    item->setData(0, KindRole, voice ? VoiceChannel : TextChannel);
    item->setData(0, SubKindRole, int(c.kind));
    item->setData(0, IdRole, QVariant::fromValue<qulonglong>(c.id));
    item->setData(0, UnreadRole, c.unread);
    item->setData(0, MentionRole, c.mentions);
    item->setData(0, MutedRole, c.muted);
    item->setText(0, c.name);

    for (Snowflake uid : c.voiceUsers) {
        auto *u = new QTreeWidgetItem(item);
        u->setData(0, KindRole, VoiceUser);
        u->setData(0, IdRole, QVariant::fromValue<qulonglong>(uid));
        u->setText(0, store->nameIn(c.guildId, uid));
        u->setFlags(Qt::ItemIsEnabled);
    }
    if (voice)
        item->setExpanded(true);
    return item;
}

void NavTree::rebuild()
{
    clear();

    // direct messages
    auto *dms = new QTreeWidgetItem(this);
    dms->setData(0, KindRole, Section);
    dms->setText(0, QStringLiteral("Direct Messages"));
    int dmUnread = 0;
    for (Snowflake id : store->dmOrder) {
        const Channel *c = store->channel(id);
        if (!c)
            continue;
        auto *item = new QTreeWidgetItem(dms);
        item->setData(0, KindRole, Dm);
        item->setData(0, IdRole, QVariant::fromValue<qulonglong>(c->id));
        item->setData(0, UnreadRole, c->unread);
        item->setData(0, MentionRole, c->mentions);
        const User *u = c->kind == ChannelKind::Dm && !c->recipients.isEmpty() ? store->user(c->recipients.first()) : nullptr;
        item->setData(0, PresenceRole, u ? int(u->presence) : -1);
        item->setText(0, store->channelTitle(c->id));
        dmUnread += c->mentions;
    }
    dms->setData(0, MentionRole, dmUnread);
    dms->setExpanded(true);

    for (Snowflake gid : store->guildOrder) {
        const Guild &g = store->guilds.value(gid);
        auto *gi = new QTreeWidgetItem(this);
        gi->setData(0, KindRole, Server);
        gi->setData(0, IdRole, QVariant::fromValue<qulonglong>(g.id));
        gi->setText(0, g.name);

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
                ci->setExpanded(true);
                cats.insert(c->id, ci);
                continue;
            }
            QTreeWidgetItem *parent = cats.value(c->parentId, gi);
            addChannel(parent, *c);
            if (!c->muted && c->unread > 0)
                ++unreadChannels;
            mentions += c->mentions;
        }
        gi->setData(0, UnreadRole, unreadChannels);
        gi->setData(0, MentionRole, mentions);
        gi->setExpanded(true);
    }
}

void NavTree::selectChannel(Snowflake channelId)
{
    QTreeWidgetItemIterator it(this);
    while (*it) {
        const int kind = (*it)->data(0, KindRole).toInt();
        if ((kind == TextChannel || kind == Dm) && (*it)->data(0, IdRole).toULongLong() == channelId) {
            setCurrentItem(*it);
            // before the first show the viewport is tiny and this would scroll everything away
            if (isVisible())
                scrollToItem(*it);
            return;
        }
        ++it;
    }
}

void NavTree::drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    // section and server rows get a full width bar, branch area included
    const int kind = index.data(KindRole).toInt();
    if (kind == Section || kind == Server) {
        const auto &c = theme::colors();
        painter->fillRect(option.rect, kind == Section ? c.sectionBg : c.headerBg);
        painter->setPen(c.border);
        painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
    }
    QTreeWidget::drawRow(painter, option, index);
}

// ---- delegate ----

NavDelegate::NavDelegate(const Store *store, QObject *parent)
    : QStyledItemDelegate(parent), store(store)
{
}

QSize NavDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const
{
    const int kind = index.data(NavTree::KindRole).toInt();
    const int base = QFontMetrics(theme::uiFont()).height();
    if (kind == NavTree::Section || kind == NavTree::Server)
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

    QRect r = option.rect;
    p->save();
    p->setClipRect(r);

    if (selected && kind != NavTree::Section && kind != NavTree::Server)
        p->fillRect(r, c.highlight);
    else if (hover && (kind == NavTree::TextChannel || kind == NavTree::Dm || kind == NavTree::VoiceChannel))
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
        const QColor col = muted ? c.textMuted : isUnread ? c.textBright : QColor(0xb4, 0xb4, 0xb4);
        p->drawPixmap(x, cy - 6, icons::pixmap(channelIcon(sub), 12, selected ? c.highlightText : muted ? c.textMuted : c.textDim));
        x += 16;
        badgeW = paintBadge(p, r, mentions, true);
        p->setFont(isUnread ? bold : font);
        p->setPen(textColor(col));
        p->drawText(QRect(x, r.top(), r.right() - x - badgeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(text, Qt::ElideRight, r.right() - x - badgeW));
        break;
    }
    case NavTree::VoiceUser: {
        p->drawPixmap(QRect(x, cy - 7, 14, 14), avatars::user(*store, id, 14, p->device()->devicePixelRatio()));
        x += 18;
        p->setFont(font);
        p->setPen(c.text);
        p->drawText(QRect(x, r.top(), r.right() - x, r.height()), Qt::AlignLeft | Qt::AlignVCenter, text);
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
