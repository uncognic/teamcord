#pragma once

#include "model/Store.h"

#include <QFrame>

class QLabel;
class QListWidget;

namespace tc {

// a popup listing messages from wherever: pins, mentions, search results. a click jumps to one
class MessageListPopup : public QFrame
{
    Q_OBJECT
public:
    // showWhere: say which channel each one is in, for lists that span channels
    MessageListPopup(const Store *store, const QString &title, bool showWhere, QWidget *parent = nullptr);

    // the list, or why there isn't one
    void setMessages(const QList<Message> &messages, const QString &emptyText);
    void setError(const QString &error);
    // shows it with its top right corner at pos, kept on screen. deletes itself when closed
    void popup(const QPoint &globalPos);

signals:
    void messageChosen(Snowflake channelId, Snowflake messageId);

private:
    const Store *store;
    QListWidget *list;
    QLabel *status;
    QList<Message> messages;
};

} // namespace tc
