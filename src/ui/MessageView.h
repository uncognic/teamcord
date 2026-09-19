#pragma once

#include "model/Store.h"

#include <QAbstractListModel>
#include <QListView>
#include <QStyledItemDelegate>

class QTextDocument;

namespace tc {

class MessageModel : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit MessageModel(const Store *store, QObject *parent = nullptr);

    void setChannel(Snowflake channelId);
    Snowflake channelId() const { return channel; }
    void reload();

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;

    const Message &at(int row) const { return msgs.at(row); }
    // first message of a run from the same author
    bool startsGroup(int row) const;
    // first message of a new calendar day
    bool startsDay(int row) const;
    const Store *store() const { return st; }

private:
    const Store *st;
    Snowflake channel = 0;
    QList<Message> msgs;
};

class MessageDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    MessageDelegate(MessageModel *model, QAbstractItemView *view);
    ~MessageDelegate() override;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

    void clearCache();

private:
    struct EmbedLayout {
        QRect rect;
        QTextDocument *desc = nullptr;
    };
    struct Layout {
        int height = 0;
        bool group = false;
        bool day = false;
        QRect dayRect;
        QRect replyRect;
        QRect avatarRect;
        QRect headerRect;
        QRect bodyRect;
        QTextDocument *body = nullptr;
        QList<EmbedLayout> embeds;
        QList<QRect> reactions;
    };

    Layout layoutFor(int row, int width) const;
    QTextDocument *bodyDoc(const Message &m, Snowflake guildId, int width) const;
    QTextDocument *embedDoc(Snowflake msgId, int idx, const Embed &e, int width) const;
    int viewWidth() const;

    MessageModel *model;
    QAbstractItemView *view;
    mutable QHash<Snowflake, QTextDocument *> docs;
    mutable QHash<QString, QTextDocument *> embedDocs;
};

class MessageView : public QListView
{
    Q_OBJECT
public:
    explicit MessageView(const Store *store, QWidget *parent = nullptr);

    void setChannel(Snowflake channelId);
    void reload();
    // names or colors changed: lay the same messages out again, keeping the scroll position
    void refresh();
    MessageModel *messageModel() const { return model; }

protected:
    void resizeEvent(QResizeEvent *e) override;

private:
    MessageModel *model;
    MessageDelegate *delegate;
};

} // namespace tc
