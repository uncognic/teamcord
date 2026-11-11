#pragma once

#include "model/Types.h"

namespace tc {

class Store;

namespace chatlog {

// every message as it arrives, a line each in a plain text file per channel, like an irc client's
// logs: <folder>/<account>/<server>/<channel>.log. only while the preference is on
void append(const Store *store, const Message &m);

// where they go: the preference, or Documents/Teamcord Logs
QString folder();

} // namespace chatlog
} // namespace tc
