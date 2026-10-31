#include "ui/MemberList.h"

#include "net/ImageCache.h"
#include "model/Prefs.h"
#include "ui/Avatars.h"
#include "ui/Theme.h"

#include <QAbstractListModel>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>

#include <algorithm>

namespace tc {

// the rows only say who goes where. names, colors and presence come from the store when a
// row is drawn, so a status change is a repaint and not a rebuild
class MemberModel : public QAbstractListModel
{
public:
    struct Entry {
        bool header = false;
        QString title;        // headers
        int count = 0;
        Snowflake userId = 0; // 0 and not a header: discord hasn't sent this row yet
    };

    MemberModel(const Store *store, QObject *parent) : QAbstractListModel(parent), store(store) {}

    void set(Snowflake guildId, QList<Entry> rows)
    {
        // same length: the view keeps its place and hover, only what's drawn changes
        if (rows.size() == entries.size() && guildId == guild) {
            entries = std::move(rows);
            if (!entries.isEmpty())
                emit dataChanged(index(0), index(int(entries.size()) - 1));
            return;
        }
        beginResetModel();
        guild = guildId;
        entries = std::move(rows);
        endResetModel();
    }

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(entries.size()); }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() >= entries.size())
            return {};
        const Entry &e = entries.at(index.row());
        if (e.header) {
            if (role == Qt::DisplayRole)
                return QStringLiteral("%1 \u2014 %2").arg(e.title).arg(e.count);
            return role == MemberList::HeaderRole ? QVariant(true) : QVariant();
        }
        if (!e.userId)
            return role == MemberList::PlaceholderRole ? QVariant(true) : QVariant();
        const User *u = store->user(e.userId);
        switch (role) {
        case Qt::DisplayRole: return store->nameIn(guild, e.userId);
        case MemberList::IdRole: return QVariant::fromValue<qulonglong>(e.userId);
        case MemberList::ColorRole: return guild && pref(Prefs::RoleColors) ? store->colorIn(guild, e.userId) : QColor();
        case MemberList::PresenceRole: return u ? int(u->presence) : int(Presence::Offline);
        case MemberList::ActivityRole: return u && pref(Prefs::ShowActivities) ? u->activity : QString();
        default: return {};
        }
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        const bool member = index.isValid() && index.row() < entries.size() && entries.at(index.row()).userId;
        return member ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::ItemIsEnabled;
    }

private:
    const Store *store;
    Snowflake guild = 0;
    QList<Entry> entries;
};

MemberList::MemberList(const Store *store, QWidget *parent)
    : QListView(parent), store(store), listModel(new MemberModel(store, this))
{
    setModel(listModel);
    setItemDelegate(new MemberDelegate(store, this));
    // every row the same height, so thousands of them lay out at once
    setUniformItemSizes(true);
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, viewport(), qOverload<>(&QWidget::update));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMouseTracking(true);
    setSelectionMode(QAbstractItemView::SingleSelection);

    // scrolling fires constantly, ask once it settles
    rowsTimer = new QTimer(this);
    rowsTimer->setSingleShot(true);
    rowsTimer->setInterval(200);
    connect(rowsTimer, &QTimer::timeout, this, [this] {
        const int count = listModel->rowCount();
        if (count == 0)
            return;
        const QModelIndex top = indexAt(QPoint(0, 0));
        const QModelIndex bottom = indexAt(QPoint(0, viewport()->height() - 1));
        emit rowsWanted(top.isValid() ? top.row() : 0, bottom.isValid() ? bottom.row() : count - 1);
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &MemberList::visibleRowsMoved);
    connect(this, &QListView::clicked, this, [this](const QModelIndex &index) {
        const Snowflake id = index.data(IdRole).toULongLong();
        if (id)
            emit userClicked(id, viewport()->mapToGlobal(visualRect(index).topLeft()));
    });
    // colors and activities are read when drawn
    connect(&Prefs::instance(), &Prefs::changed, viewport(), qOverload<>(&QWidget::update));
}

void MemberList::visibleRowsMoved()
{
    rowsTimer->start();
}

void MemberList::resizeEvent(QResizeEvent *e)
{
    QListView::resizeEvent(e);
    visibleRowsMoved();
}

void MemberList::showGuild(Snowflake guildId)
{
    auto it = store->memberLists.constFind(guildId);
    if (it == store->memberLists.constEnd() || it->isEmpty()) {
        showKnownMembers(guildId);
        return;
    }
    // discord's own list, in its order
    QList<MemberModel::Entry> rows;
    rows.reserve(it->size());
    for (const MemberListRow &row : *it) {
        MemberModel::Entry e;
        if (row.group) {
            e.header = true;
            e.count = row.count;
            if (row.groupId == QLatin1String("online"))
                e.title = tr("Online");
            else if (row.groupId == QLatin1String("offline"))
                e.title = tr("Offline");
            else if (const Role *r = store->role(guildId, row.groupId.toULongLong()))
                e.title = r->name;
            else
                e.title = tr("Members");
        } else {
            e.userId = row.userId;
        }
        rows << e;
    }
    listModel->set(guildId, std::move(rows));
}

void MemberList::showKnownMembers(Snowflake guildId)
{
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

    QList<MemberModel::Entry> rows;
    auto add = [&rows](const QString &title, const QList<Snowflake> &list) {
        if (list.isEmpty())
            return;
        rows << MemberModel::Entry { true, title, int(list.size()), 0 };
        for (Snowflake id : list)
            rows << MemberModel::Entry { false, {}, 0, id };
    };
    for (const Role &r : hoisted)
        add(r.name, byRole.value(r.id));
    add(tr("Online"), online);
    add(tr("Offline"), offline);
    listModel->set(guildId, std::move(rows));
}

void MemberList::showRecipients(Snowflake channelId)
{
    QList<MemberModel::Entry> rows;
    if (const Channel *c = store->channel(channelId)) {
        rows << MemberModel::Entry { true, tr("Members"), int(c->recipients.size()) + 1, 0 };
        rows << MemberModel::Entry { false, {}, 0, store->selfId };
        for (Snowflake id : c->recipients)
            rows << MemberModel::Entry { false, {}, 0, id };
    }
    listModel->set(0, std::move(rows));
}

// ---- delegate ----

QSize MemberDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const
{
    // one height for all, headers included, so the view can skip measuring rows
    return QSize(100, QFontMetrics(theme::uiFont()).height() + 5);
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

    // not sent yet: dim blocks where the avatar and name will be
    if (index.data(MemberList::PlaceholderRole).toBool()) {
        const QColor block(0x34, 0x34, 0x34);
        p->fillRect(QRect(r.left() + 5, r.center().y() - 7, 14, 14), block);
        p->fillRect(QRect(r.left() + 25, r.center().y() - 4, qMin(90, r.width() - 35), 8), block);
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
