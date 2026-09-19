#pragma once

#include "model/Types.h"

#include <QPoint>

class QWidget;

namespace tc {

class Client;
class Store;

namespace messagemenu {

// right click on a message: copy it, delete it, or resend one that didn't go through
void show(Client *client, const Store *store, Snowflake channelId, Snowflake messageId, const QPoint &globalPos,
          QWidget *parent);

} // namespace messagemenu
} // namespace tc
