#pragma once

#include "model/Store.h"

#include <QListView>
#include <QStyledItemDelegate>

class QTimer;

namespace tc {

class MemberModel;

// one line per member, grouped by hoisted role like the official client but much denser.
// big servers have more people than discord sends at once: rows not sent yet are placeholders,
// and scrolling to them asks for them
class MemberList : public QListView
{
    Q_OBJECT
public:
    enum Roles { HeaderRole = Qt::UserRole + 1, IdRole, ColorRole, PresenceRole, ActivityRole, PlaceholderRole };

    explicit MemberList(const Store *store, QWidget *parent = nullptr);
    void showGuild(Snowflake guildId);
    void showRecipients(Snowflake channelId);

signals:
    // these rows are on screen, discord should send them if it hasn't
    void rowsWanted(int first, int last);
    // a person's row, for their card. pos is the row's left edge
    void userClicked(Snowflake userId, const QPoint &globalPos);

protected:
    void resizeEvent(QResizeEvent *e) override;

private:
    // before discord's list arrives: whoever we know, bucketed the same way
    void showKnownMembers(Snowflake guildId);
    void visibleRowsMoved();

    const Store *store;
    MemberModel *listModel;
    QTimer *rowsTimer;
};

class MemberDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    MemberDelegate(const Store *store, QObject *parent) : QStyledItemDelegate(parent), store(store) {}
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    const Store *store;
};

} // namespace tc
