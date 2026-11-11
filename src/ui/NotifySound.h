#pragma once

#include "model/Types.h"

#include <functional>

class QMenu;
class QWidget;

namespace tc::notifysound {

// what plays when something notifies: a file's path, empty for the built-in tone. the real player
// needs qt multimedia and is set at startup; without it the system beep stands in
void setPlayer(std::function<void(const QString &file)> player);

// for a message here: the channel's choice, else its server's, else the preferences'
void play(Snowflake guildId, Snowflake channelId);

// a channel's or server's own: empty to go by what's above it, "none" for silence, or a file
QString own(Snowflake id);
void setOwn(Snowflake id, const QString &choice);

// "Notification Sound" with the choices, for a channel's or a server's menu
void addMenu(QMenu *menu, Snowflake id, QWidget *parent);

} // namespace tc::notifysound
