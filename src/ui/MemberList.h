#pragma once

#include "model/Store.h"

#include <QListWidget>
#include <QStyledItemDelegate>

namespace tc {

// one line per member, grouped by hoisted role like the official client but much denser
class MemberList : public QListWidget
{
    Q_OBJECT
public:
    enum Roles { HeaderRole = Qt::UserRole + 1, IdRole, ColorRole, PresenceRole, ActivityRole };

    explicit MemberList(const Store *store, QWidget *parent = nullptr);
    void showGuild(Snowflake guildId);
    void showRecipients(Snowflake channelId);

private:
    void addHeader(const QString &title, int count);
    void addMember(Snowflake guildId, Snowflake userId);
    // before discord's list arrives: whoever we know, bucketed the same way
    void showKnownMembers(Snowflake guildId);

    const Store *store;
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
