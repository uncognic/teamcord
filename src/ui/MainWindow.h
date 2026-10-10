#pragma once

#include "model/Store.h"
#include "net/Gateway.h"

#include <QDialog>
#include <QMainWindow>
#include <QPointer>

class QAction;
class QLabel;
class QSplitter;
class QTabBar;

namespace tc {

class ChannelPane;
class Client;
class NavTree;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    MainWindow(Store *store, Client *client, QWidget *parent = nullptr);

    // log in with the saved token (or TEAMCORD_TOKEN), or ask for one
    void startSession();

    void openChannel(Snowflake channelId, bool newTab);
    // a thread, fetched first if we don't know it yet
    void openThread(Snowflake threadId, bool newTab);
    void showPreferences();
    // the thread or post list of a channel, as a popup
    void browseThreads(Snowflake channelId, const QRect &besideGlobal, const QPoint &orAtGlobal);
    ChannelPane *channelPane() const { return pane; }

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    // size, position, pane widths and which lists show, as they were last time
    void restoreLayout();
    void saveLayout() const;
    void setupMenus();
    void setupToolBar();
    void setupStatusBar();
    int tabFor(Snowflake channelId) const;
    void setTab(int index, Snowflake channelId);
    void closeTab(int index);
    // after servers or channels changed: retitle tabs, drop ones whose channel is gone
    void syncTabs();
    void showLogin(const QString &error);
    // put a channel in the pane and have the client load it
    void showInPane(Snowflake channelId);
    void logout();
    void showState(Gateway::State state);

    Store *store;
    Client *client;
    QString unsavedToken;      // saved to the keychain once READY proves it works
    bool tokenIsSaved = false; // so a rejected saved token gets forgotten
    NavTree *nav;
    QTabBar *tabs;
    ChannelPane *pane;
    QSplitter *split;
    QPointer<QDialog> preferences;
    QAction *channelListAct = nullptr;
    QAction *memberListAct = nullptr;
    QAction *loginAct = nullptr;
    QAction *serverReadAct = nullptr;
    QAction *logoutAct = nullptr;
    QLabel *statusLeft = nullptr;
    QLabel *statusRight = nullptr;
};

} // namespace tc
