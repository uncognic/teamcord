#pragma once

#include "model/MessageLog.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QTreeWidget;

namespace tc {

class Client;
class Store;

// the permanent message log, newest first, searchable. new entries come in while it's open
class MessageLogDialog : public QDialog
{
    Q_OBJECT
public:
    MessageLogDialog(const Store *store, Client *client, QWidget *parent = nullptr);

signals:
    // an edited message, to go and look at
    void messageWanted(Snowflake channelId, Snowflake messageId);

private:
    void add(const messagelog::Entry &e, bool atTop);
    void filter();

    const Store *store;
    Client *client;
    QLineEdit *search;
    QTreeWidget *list;
    QLabel *count;
};

} // namespace tc
