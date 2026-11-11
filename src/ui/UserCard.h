#pragma once

#include "model/Store.h"

#include <QFrame>

class QHBoxLayout;
class QLabel;

namespace tc {

class Client;

// someone's card: avatar, names, status, their roles here, bio, and what you can do with them
class UserCard : public QFrame
{
    Q_OBJECT
public:
    // guildId 0 outside a server (no roles then)
    UserCard(const Store *store, Client *client, Snowflake userId, Snowflake guildId, QWidget *parent = nullptr);

    // with its top left near pos, kept on screen. deletes itself when closed
    void popup(const QPoint &globalPos);
    // an Apps button with the user commands bots offer, for use in this channel
    void addApps(Client *client, Snowflake channelId);

signals:
    void messageWanted(Snowflake userId);
    void mentionWanted(Snowflake userId);

private:
    QLabel *bio;
    QLabel *mutual;
    QHBoxLayout *buttons = nullptr;
    const Store *cardStore;
    Snowflake user;
};

} // namespace tc
