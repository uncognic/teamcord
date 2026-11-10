#pragma once

#include "model/Store.h"
#include "net/Gateway.h"

#include <QDialog>
#include <QMainWindow>
#include <QPointer>

class QAction;
class QLabel;
class QComboBox;
class QSplitter;
class QToolBar;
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
    // asks for a name (and for a forum the first message), then makes it and opens it
    void newThread(Snowflake channelId);
    // a message somewhere: its channel, scrolled to it
    void openMessage(Snowflake channelId, Snowflake messageId);
    // a thread, fetched first if we don't know it yet
    void openThread(Snowflake threadId, bool newTab);
    void showPreferences();
    void showShortcuts();
    // friends, requests and blocks in one window
    void showFriends();
    // what others deleted and edited, from the file
    void showMessageLog();
    // the dm with someone, opened (and made if it has to be)
    void messageUser(Snowflake userId);
    // really quit, also when closing only hides to the tray
    void quit();
    // through the channels looked at, like a browser's back and forward
    void goBack();
    void goForward();
    // the last closed tab comes back
    void reopenClosedTab();
    void nextTab(int step);
    // ctrl+k, jump to any channel by name
    void showQuickSwitcher();
    // the thread or post list of a channel, as a popup
    void browseThreads(Snowflake channelId, const QRect &besideGlobal, const QPoint &orAtGlobal);
    ChannelPane *channelPane() const { return pane; }

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    // size, position, pane widths and which lists show, as they were last time
    void restoreLayout();
    void saveLayout() const;
    void setupMenus();
    void setupToolBar();
    void setupStatusBar();
    int tabFor(Snowflake channelId) const;
    // a new tab for the channel, not switched to
    int addTabFor(Snowflake channelId);
    // close buttons, highlight, bars: what the preferences say
    void applyWindowPrefs();
    // the tabs open last time, once the channels are known
    void restoreTabs();
    bool tabsRestored = false;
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
    QToolBar *toolBar = nullptr;
    class Tray *tray = nullptr;
    QComboBox *statusBox = nullptr;
    bool quitting = false;
    std::pair<Snowflake, Snowflake> pendingJump { 0, 0 }; // channel, message, waiting to be scrolled to
    QList<Snowflake> visited; // channels in the order they were shown
    int visitedAt = -1;
    bool navigating = false;  // going back or forward, not a new visit
    QList<Snowflake> closedTabs;
    void navigateTo(int index);
    void updateNavigation();
    QPointer<QDialog> preferences;
    QPointer<QDialog> friends;
    QPointer<QDialog> messageLog;
    QAction *channelListAct = nullptr;
    QAction *memberListAct = nullptr;
    QAction *loginAct = nullptr;
    QAction *serverReadAct = nullptr;
    QAction *logoutAct = nullptr;
    QLabel *statusLeft = nullptr;
    QLabel *statusRight = nullptr;
};

} // namespace tc
