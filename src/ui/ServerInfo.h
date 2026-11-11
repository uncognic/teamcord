#pragma once

#include "model/Types.h"

class QWidget;

namespace tc {

class Store;

namespace serverinfo {

// a server's settings, to look at: overview, roles with what they may do, channels with their
// overrides, emoji. read only, what the gateway told us
void show(const Store *store, Snowflake guildId, QWidget *parent);

// the names of the permissions in a bitfield, discord's order
QStringList permissionNames(quint64 bits);

} // namespace serverinfo
} // namespace tc
