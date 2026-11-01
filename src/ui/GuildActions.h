#pragma once

#include "model/Types.h"

class QMenu;
class QWidget;

namespace tc {

class Client;
class Store;

// menu items shared by the menu bar and the channel list's right click menu
namespace guildactions {

// mute (timed or not) or unmute, notification level, leave
void addServerItems(QMenu *menu, const Store *store, Client *client, QWidget *parent, Snowflake guildId);
// a dialog with an invite link to this channel, made as it opens
void showInvite(const Store *store, Client *client, QWidget *parent, Snowflake channelId);
// mute or unmute a channel or a dm
void addChannelItems(QMenu *menu, const Store *store, Client *client, Snowflake channelId, QWidget *parent = nullptr);

} // namespace guildactions
} // namespace tc
