#pragma once

#include "model/Types.h"

class QWidget;

namespace tc {

class Client;
class Store;

namespace eventsdialog {

// a server's scheduled events: what, when, where, who's interested, and saying we are
void show(const Store *store, Client *client, Snowflake guildId, QWidget *parent);

} // namespace eventsdialog
} // namespace tc
