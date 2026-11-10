#pragma once

#include "model/Store.h"

#include <QStyledItemDelegate>
#include <QTreeWidget>

#include <functional>

class QMenu;

namespace tc {

// left side tree: dms, then servers > categories > channels (voice users nested teamspeak style)
class NavTree : public QTreeWidget
{
    Q_OBJECT
public:
    enum Kind { Section, Server, Category, TextChannel, VoiceChannel, VoiceUser, Dm, Folder, Friends };
    enum Roles {
        KindRole = Qt::UserRole + 1,
        IdRole,
        UnreadRole,
        MentionRole,
        MutedRole,
        SubKindRole, // ChannelKind for channels
        PresenceRole,
        ColorRole, // folders
    };

    explicit NavTree(const Store *store, QWidget *parent = nullptr);

    void rebuild();
    void selectChannel(Snowflake channelId);
    // unread, mentions or dm position changed, update in place
    void updateChannel(Snowflake channelId);
    // the people under a voice channel
    void updateVoice(Snowflake channelId);
    // the status dot of dms with this user, or of every dm for 0
    void updatePresence(Snowflake userId);
    // the count of friend requests on the friends row
    void updateFriends();
    // lets the window add its own items to the right click menu: (menu, kind, id)
    std::function<void(QMenu *, int, Snowflake)> extendMenu;
    // the text channel or dm step places from this one in tree order, wrapping around. with
    // unreadOnly only ones with something unread count. 0 if there's none
    Snowflake neighbour(Snowflake from, int step, bool unreadOnly) const;
    // the text channels the tree shows for a server, so the ones we can see
    QList<Snowflake> guildChannels(Snowflake guildId) const;

signals:
    void channelActivated(Snowflake channelId, bool newTab);
    void markReadRequested(const QList<Snowflake> &channelIds);
    void leaveThreadRequested(Snowflake threadId);
    // a forum has posts, not messages: browse them, beside this rect of the tree
    void forumActivated(Snowflake forumId, const QRect &globalItemRect);
    void friendsActivated();

protected:
    void drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void mousePressEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    QTreeWidgetItem *addChannel(QTreeWidgetItem *parent, const Channel &c);
    void addVoiceUsers(QTreeWidgetItem *item, const Channel &c);
    QTreeWidgetItem *makeServer(const Guild &g);
    // a channel item opening: forums show their posts, the rest open as tabs
    void activate(QTreeWidgetItem *item, bool newTab);
    // text channels and dms at or under item
    static QList<Snowflake> channelsUnder(QTreeWidgetItem *item);
    // server, folder and section totals from what's under them
    void updateTotals(QTreeWidgetItem *item);
    // opened or closed by the user, kept for next time
    void remember(QTreeWidgetItem *item, bool open);

    const Store *store;
    QHash<QString, bool> openState; // "kind:id" -> open, what the user last chose, from the settings
    bool building = false;
};

class NavDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    NavDelegate(const Store *store, QObject *parent);
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    const Store *store;
};

// draws "3" in a small square box, red for mentions. returns its width
int paintBadge(QPainter *p, const QRect &row, int count, bool mention);

} // namespace tc
