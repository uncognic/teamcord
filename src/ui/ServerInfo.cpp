#include "ui/ServerInfo.h"

#include "model/Store.h"
#include "net/Json.h"
#include "ui/Avatars.h"
#include "ui/Theme.h"

#include <QCoreApplication>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QSplitter>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace tc::serverinfo {

namespace {

QString tr(const char *s)
{
    return QCoreApplication::translate("ServerInfo", s);
}

// discord's permission bits, in order
const char *const PermissionNames[] = {
    "Create Invite",        "Kick Members",           "Ban Members",           "Administrator",
    "Manage Channels",      "Manage Server",          "Add Reactions",         "View Audit Log",
    "Priority Speaker",     "Video",                  "View Channels",         "Send Messages",
    "Send TTS Messages",    "Manage Messages",        "Embed Links",           "Attach Files",
    "Read Message History", "Mention Everyone",       "Use External Emoji",    "View Server Insights",
    "Connect",              "Speak",                  "Mute Members",          "Deafen Members",
    "Move Members",         "Use Voice Activity",     "Change Nickname",       "Manage Nicknames",
    "Manage Roles",         "Manage Webhooks",        "Manage Expressions",    "Use Application Commands",
    "Request to Speak",     "Manage Events",          "Manage Threads",        "Create Public Threads",
    "Create Private Threads", "Use External Stickers", "Send Messages in Threads", "Use Activities",
    "Time Out Members",     "View Monetization Analytics", "Use Soundboard",  "Create Expressions",
    "Create Events",        "Use External Sounds",    "Send Voice Messages",   nullptr,
    nullptr,                "Create Polls",           "Use External Apps",
};

QPixmap swatch(const QColor &color)
{
    QPixmap pm(12, 12);
    pm.fill(color.isValid() ? color : theme::colors().textDim);
    return pm;
}

QString kindName(ChannelKind k)
{
    switch (k) {
    case ChannelKind::Text: return tr("Text");
    case ChannelKind::Voice: return tr("Voice");
    case ChannelKind::Category: return tr("Category");
    case ChannelKind::Announcement: return tr("Announcement");
    case ChannelKind::Forum: return tr("Forum");
    case ChannelKind::Stage: return tr("Stage");
    case ChannelKind::Thread: return tr("Thread");
    default: return tr("Other");
    }
}

} // namespace

QStringList permissionNames(quint64 bits)
{
    QStringList out;
    for (int i = 0; i < int(std::size(PermissionNames)); ++i)
        if ((bits >> i) & 1)
            out << (PermissionNames[i] ? tr(PermissionNames[i]) : tr("(bit %1)").arg(i));
    for (int i = int(std::size(PermissionNames)); i < 64; ++i)
        if ((bits >> i) & 1)
            out << tr("(bit %1)").arg(i);
    return out;
}

void show(const Store *store, Snowflake guildId, QWidget *parent)
{
    const auto git = store->guilds.constFind(guildId);
    if (git == store->guilds.constEnd())
        return;
    const Guild &g = *git;
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(tr("%1 - Server Info").arg(g.name));
    d->resize(640, 480);
    auto *layout = new QVBoxLayout(d);
    auto *tabs = new QTabWidget(d);
    layout->addWidget(tabs);
    const qreal dpr = d->devicePixelRatioF();

    // overview
    auto *overview = new QWidget;
    auto *ol = new QHBoxLayout(overview);
    auto *icon = new QLabel(overview);
    icon->setPixmap(avatars::guild(*store, guildId, 64, dpr));
    icon->setAlignment(Qt::AlignTop);
    ol->addWidget(icon);
    auto *form = new QFormLayout;
    auto *name = new QLabel(QStringLiteral("<b>%1</b>").arg(g.name.toHtmlEscaped()), overview);
    name->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("Name"), name);
    auto *id = new QLabel(QString::number(guildId), overview);
    id->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("ID"), id);
    // someone we haven't seen yet goes by their id
    const QString owner = !g.ownerId ? tr("unknown")
                          : store->users.contains(g.ownerId) ? store->nameIn(guildId, g.ownerId).toHtmlEscaped()
                                                             : tr("user %1").arg(g.ownerId);
    form->addRow(tr("Owner"), new QLabel(owner, overview));
    form->addRow(tr("Created"), new QLabel(json::snowflakeTime(guildId).toLocalTime().toString(QStringLiteral("d MMMM yyyy, HH:mm")), overview));
    form->addRow(tr("Members"), new QLabel(QString::number(g.memberCount), overview));
    int text = 0, voice = 0;
    for (Snowflake c : g.channels)
        if (const Channel *ch = store->channel(c))
            (ch->kind == ChannelKind::Voice || ch->kind == ChannelKind::Stage ? voice : text) += ch->kind != ChannelKind::Category;
    form->addRow(tr("Channels"), new QLabel(tr("%1 text, %2 voice").arg(text).arg(voice), overview));
    form->addRow(tr("Roles"), new QLabel(QString::number(g.roles.size()), overview));
    form->addRow(tr("Emoji"), new QLabel(QString::number(g.emojis.size()), overview));
    form->addRow(tr("Notifications"), new QLabel(g.defaultNotify == 0 ? tr("all messages, by default") : tr("only mentions, by default"), overview));
    ol->addLayout(form, 1);
    tabs->addTab(overview, tr("Overview"));

    // roles: highest first, what each may do beside the list
    auto *rolesTab = new QSplitter(Qt::Horizontal);
    auto *roleList = new QTreeWidget(rolesTab);
    roleList->setHeaderLabels({ tr("Role"), tr("Members") });
    roleList->setRootIsDecorated(false);
    auto *rolePerms = new QTextBrowser(rolesTab);
    QList<Role> roles = g.roles;
    std::sort(roles.begin(), roles.end(), [](const Role &a, const Role &b) { return a.position > b.position; });
    const auto members = store->members.value(guildId);
    for (const Role &r : std::as_const(roles)) {
        int count = 0;
        for (const Member &m : members)
            count += m.roles.contains(r.id);
        auto *item = new QTreeWidgetItem(roleList, { r.id == guildId ? QStringLiteral("@everyone") : r.name,
                                                     r.id == guildId ? tr("everyone") : (count ? QString::number(count) : QStringLiteral("-")) });
        item->setIcon(0, swatch(r.color));
        item->setData(0, Qt::UserRole, QVariant::fromValue(r.permissions));
        item->setData(1, Qt::UserRole, r.hoist);
    }
    roleList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    QObject::connect(roleList, &QTreeWidget::currentItemChanged, rolePerms, [rolePerms](QTreeWidgetItem *item) {
        if (!item)
            return;
        const quint64 bits = item->data(0, Qt::UserRole).value<quint64>();
        QString html = QStringLiteral("<b>%1</b>").arg(item->text(0).toHtmlEscaped());
        if (item->data(1, Qt::UserRole).toBool())
            html += tr(" (shown separately in the member list)");
        const QStringList names = permissionNames(bits);
        html += names.isEmpty() ? tr("<p>No permissions of its own.</p>") : QStringLiteral("<ul><li>") + names.join(QStringLiteral("</li><li>")) + QStringLiteral("</li></ul>");
        if (bits & (1ull << 3))
            html += tr("<p>Administrator: every permission, in every channel.</p>");
        rolePerms->setHtml(html);
    });
    rolesTab->setSizes({ 260, 380 });
    tabs->addTab(rolesTab, tr("Roles (%1)").arg(roles.size()));

    // channels: in their order, under their categories, with overrides
    auto *chanTab = new QSplitter(Qt::Horizontal);
    auto *chanTree = new QTreeWidget(chanTab);
    chanTree->setHeaderLabels({ tr("Channel"), tr("Type"), tr("Overrides") });
    auto *chanInfo = new QTextBrowser(chanTab);
    QHash<Snowflake, QTreeWidgetItem *> categories;
    for (Snowflake cid : g.channels) {
        const Channel *ch = store->channel(cid);
        if (!ch || ch->kind == ChannelKind::Thread)
            continue;
        QTreeWidgetItem *under = categories.value(ch->parentId);
        const QStringList cols { (ch->kind == ChannelKind::Category ? ch->name.toUpper() : ch->name), kindName(ch->kind),
                                 ch->overwrites.isEmpty() ? QString() : QString::number(ch->overwrites.size()) };
        auto *item = under ? new QTreeWidgetItem(under, cols) : new QTreeWidgetItem(chanTree, cols);
        item->setData(0, Qt::UserRole, QVariant::fromValue(cid));
        if (ch->kind == ChannelKind::Category)
            categories.insert(cid, item);
    }
    chanTree->expandAll();
    chanTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    QObject::connect(chanTree, &QTreeWidget::currentItemChanged, chanInfo, [store, guildId, chanInfo](QTreeWidgetItem *item) {
        if (!item)
            return;
        const Channel *ch = store->channel(item->data(0, Qt::UserRole).value<Snowflake>());
        if (!ch)
            return;
        QString html = QStringLiteral("<b>%1</b>").arg(ch->name.toHtmlEscaped());
        if (!ch->topic.isEmpty())
            html += QStringLiteral("<p>%1</p>").arg(ch->topic.toHtmlEscaped());
        if (ch->slowmode)
            html += tr("<p>Slowmode: %1 seconds</p>").arg(ch->slowmode);
        if (ch->userLimit)
            html += tr("<p>Room for %1</p>").arg(ch->userLimit);
        if (ch->overwrites.isEmpty())
            html += tr("<p>No overrides: the server's roles decide.</p>");
        for (const Overwrite &o : ch->overwrites) {
            QString who;
            if (o.type == 0) {
                const Role *r = store->role(guildId, o.id);
                who = o.id == guildId ? QStringLiteral("@everyone") : r ? r->name : tr("a role");
            } else {
                who = store->nameIn(guildId, o.id);
            }
            html += QStringLiteral("<p><b>%1</b>").arg(who.toHtmlEscaped());
            const QStringList allow = permissionNames(o.allow), deny = permissionNames(o.deny);
            if (!allow.isEmpty())
                html += QStringLiteral("<br><span style=\"color:%1\">%2: %3</span>").arg(theme::colors().online.name(), tr("allowed"), allow.join(QStringLiteral(", ")));
            if (!deny.isEmpty())
                html += QStringLiteral("<br><span style=\"color:%1\">%2: %3</span>").arg(theme::colors().dnd.name(), tr("denied"), deny.join(QStringLiteral(", ")));
            html += QStringLiteral("</p>");
        }
        chanInfo->setHtml(html);
    });
    chanTab->setSizes({ 300, 340 });
    tabs->addTab(chanTab, tr("Channels"));

    // emoji
    auto *emojiList = new QListWidget;
    emojiList->setViewMode(QListView::IconMode);
    emojiList->setIconSize(QSize(32, 32));
    emojiList->setGridSize(QSize(96, 64));
    emojiList->setResizeMode(QListView::Adjust);
    emojiList->setWordWrap(true);
    for (const GuildEmoji &e : g.emojis) {
        auto *item = new QListWidgetItem(QStringLiteral(":%1:").arg(e.name), emojiList);
        const QPixmap pm = avatars::emoji(e.id, 32, dpr, false);
        if (!pm.isNull())
            item->setIcon(pm);
        item->setToolTip(e.available ? QStringLiteral(":%1:").arg(e.name) : tr(":%1: (not usable, the server lost the boosts for it)").arg(e.name));
    }
    tabs->addTab(emojiList, tr("Emoji (%1)").arg(g.emojis.size()));
    d->show();
}

} // namespace tc::serverinfo
