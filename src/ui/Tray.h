#pragma once

#include "model/Store.h"

#include <QObject>

class QSystemTrayIcon;
class QMenu;

namespace tc {

class Client;
class MainWindow;

// the system tray icon, desktop notifications for mentions and dms, and keeping the app
// running when the window is closed or minimized, all as the preferences say
class Tray : public QObject
{
    Q_OBJECT
public:
    explicit Tray(MainWindow *window);
    // notifications and the mention dot cover every account added
    void addAccount(Store *store, Client *client);
    void removeAccount(Client *client);

    // closing the window only hides it to the tray
    bool closesToTray() const;
    // the window minimized: hide it to the tray instead, if that's on. true when it did
    bool minimizeToTray();

signals:
    // a notification was clicked: that account's channel
    void notificationClicked(Client *client, Snowflake channelId);

private:
    void applyPrefs();
    void notify(Store *store, Client *client, const Message &m);
    // the icon, with a red dot while something mentions us
    void updateIcon();
    void showWindow();

    MainWindow *window;
    QList<std::pair<Store *, Client *>> accounts;
    QSystemTrayIcon *icon;
    QMenu *menu;
    Client *lastNotifiedBy = nullptr; // whose channel a click on the popup opens
    Snowflake lastNotified = 0;
    bool dotShown = false;
};

} // namespace tc
