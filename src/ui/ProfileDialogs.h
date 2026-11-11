#pragma once

class QWidget;

namespace tc {

class Client;
class Store;

namespace profiledialogs {

// the text (and emoji) under our name, and when it clears itself
void customStatus(Client *client, QWidget *parent);
// display name, pronouns, about me, picture
void editProfile(Client *client, const Store *store, QWidget *parent);

} // namespace profiledialogs
} // namespace tc
