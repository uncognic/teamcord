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
    Tray(MainWindow *window, Store *store, Client *client);

    // closing the window only hides it to the tray
    bool closesToTray() const;
    // the window minimized: hide it to the tray instead, if that's on. true when it did
    bool minimizeToTray();

private:
    void applyPrefs();
    void notify(const Message &m);
    // the icon, with a red dot while something mentions us
    void updateIcon();
    void showWindow();

    MainWindow *window;
    Store *store;
    Client *client;
    QSystemTrayIcon *icon;
    QMenu *menu;
    Snowflake lastNotified = 0; // the channel a click on the popup opens
    bool dotShown = false;
};

} // namespace tc
