#pragma once

#include "model/Types.h"

#include <QPoint>

class QWidget;

namespace tc {

class ChannelPane;
class Client;
class Store;

namespace messagemenu {

// right click on a message in the pane: reply, edit, copy, delete, or resend one that didn't go through
void show(Client *client, const Store *store, ChannelPane *pane, Snowflake messageId, const QPoint &globalPos,
          QWidget *parent);

} // namespace messagemenu
} // namespace tc
