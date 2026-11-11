#pragma once

#include "model/Store.h"

#include <QStyledItemDelegate>
#include <QTreeWidget>

#include <functional>

class QMenu;

namespace tc {

// left side tree: dms, then servers > categories > channels (voice users nested teamspeak style).
// with more than one account each gets a row of its own with its dms and servers under it.
// everything that names a channel or user also says whose: the account's index in the list
class NavTree : public QTreeWidget
{
    Q_OBJECT
public:
    enum Kind { Section, Server, Category, TextChannel, VoiceChannel, VoiceUser, Dm, Folder, Friends, Account };
    enum Roles {
        KindRole = Qt::UserRole + 1,
        IdRole,
        UnreadRole,
        MentionRole,
        MutedRole,
        SubKindRole, // ChannelKind for channels
        PresenceRole,
        ColorRole, // folders
        AccountRole, // which account, an index into the stores
        SpeakingRole, // voice users talking right now
    };

    explicit NavTree(const Store *store, QWidget *parent = nullptr);
    // the accounts, in the order they're shown
    void setStores(const QList<const Store *> &stores);
    const QList<const Store *> &accountStores() const { return stores; }

    void rebuild();
    void selectChannel(int account, Snowflake channelId);
    // unread, mentions or dm position changed, update in place
    void updateChannel(int account, Snowflake channelId);
    // the people under a voice channel
    void updateVoice(int account, Snowflake channelId);
    // the status dot of dms with this user, or of every dm for 0
    void updatePresence(int account, Snowflake userId);
    // the count of friend requests on the friends row
    void updateFriends(int account);
    // someone in a call we're in started or stopped talking
    void setSpeaking(int account, Snowflake userId, bool speaking);
    // the voice channel we're in, marked in the tree. 0 for none
    void setInVoice(int account, Snowflake channelId);
    // lets the window add its own items to the right click menu: (menu, account, kind, id)
    std::function<void(QMenu *, int, int, Snowflake)> extendMenu;
    // the text channel or dm step places from this one in tree order, wrapping around and across
    // accounts. with unreadOnly only ones with something unread count. account -1 if there's none
    std::pair<int, Snowflake> neighbour(int account, Snowflake from, int step, bool unreadOnly) const;
    // the text channels the tree shows for a server, so the ones we can see
    QList<Snowflake> guildChannels(int account, Snowflake guildId) const;

signals:
    void channelActivated(int account, Snowflake channelId, bool newTab);
    void markReadRequested(int account, const QList<Snowflake> &channelIds);
    void leaveThreadRequested(int account, Snowflake threadId);
    // a forum has posts, not messages: browse them, beside this rect of the tree
    void forumActivated(int account, Snowflake forumId, const QRect &globalItemRect);
    void friendsActivated(int account);
    // join this voice channel, or leave (channel 0)
    void voiceRequested(int account, Snowflake channelId);
    // a double click on someone who's live
    void streamRequested(int account, Snowflake userId);

protected:
    void drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void mousePressEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    // one account's dms and servers, under its own row or (alone) at the top
    void buildAccount(int account, QTreeWidgetItem *under);
    QTreeWidgetItem *addChannel(const Store *store, QTreeWidgetItem *parent, const Channel &c);
    void addVoiceUsers(const Store *store, QTreeWidgetItem *item, const Channel &c);
    QTreeWidgetItem *makeServer(const Store *store, const Guild &g);
    const Store *storeOf(const QTreeWidgetItem *item) const;
    static int accountOf(const QTreeWidgetItem *item);
    // the item for a channel of an account, null if the tree doesn't show it
    QTreeWidgetItem *findChannel(int account, Snowflake channelId, bool voiceToo) const;
    // a channel item opening: forums show their posts, the rest open as tabs
    void activate(QTreeWidgetItem *item, bool newTab);
    // text channels and dms at or under item
    static QList<Snowflake> channelsUnder(QTreeWidgetItem *item);
    // server, folder and section totals from what's under them
    void updateTotals(QTreeWidgetItem *item);
    // opened or closed by the user, kept for next time
    void remember(QTreeWidgetItem *item, bool open);

    QList<const Store *> stores;
    QHash<int, QSet<Snowflake>> speaking;
    std::pair<int, Snowflake> inVoice { -1, 0 };
    QHash<QString, bool> openState; // "kind:id" -> open, what the user last chose, from the settings
    bool building = false;
};

class NavDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    NavDelegate(const QList<const Store *> *stores, QObject *parent);
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    const QList<const Store *> *stores;
};

// draws "3" in a small square box, red for mentions. returns its width
int paintBadge(QPainter *p, const QRect &row, int count, bool mention);

} // namespace tc
