#pragma once

#include "model/Store.h"
#include "net/Gateway.h"

#include <QDialog>
#include <QMainWindow>
#include <QPointer>

#include <memory>
#include <vector>

class QAction;
class QVideoFrame;
class QLabel;
class QComboBox;
class QSplitter;
class QStackedWidget;
class QToolBar;
class QTabBar;

namespace tc {

class ChannelPane;
class Client;
class Http;
class NavTree;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    // the first account's store and client come from outside, more accounts are made here
    MainWindow(Store *store, Client *client, QWidget *parent = nullptr);
    ~MainWindow() override;

    // log every saved account in (the first with TEAMCORD_TOKEN if set), or ask for a login
    void startSession();

    // these act on the account on screen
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
    // log in one more account
    void addAccount();
    ChannelPane *channelPane() const { return pane; }
    int accountCount() const { return int(accounts.size()); }

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    // one logged in discord account: its own connection, data and chat pane
    struct Account {
        QString key; // which saved login, see tokens::accounts()
        std::unique_ptr<Store> ownStore;
        std::unique_ptr<Http> ownHttp;
        std::unique_ptr<Client> ownClient;
        Store *store = nullptr;
        Client *client = nullptr;
        ChannelPane *pane = nullptr;
        class QSplitter *area = nullptr;       // pane and splits side by side
        QList<QPointer<ChannelPane>> splits;   // more channels beside the main one
        QString unsavedToken;    // saved to the keychain once READY proves it works
        bool tokenSaved = false; // so a rejected saved token gets forgotten
        bool listed = false;     // in the saved list of accounts
        bool tabsRestored = false;
        class VoiceConnection *voice = nullptr; // the call this account is in
        QSet<Snowflake> callPeople;  // who else is in it, to hear them come and go
        bool connectedOnce = false;  // the joined sound went, the left one goes too
        int joinAttempt = 0;         // so an old join's time limit leaves a newer one alone
        // streams being watched, by key: their connections and windows
        QHash<QString, class VoiceConnection *> streams;
        QHash<QString, QPointer<class StreamWindow>> streamWindows;
        Snowflake watchOnceIn = 0; // someone to watch as soon as we're in their call
        class VideoSource *sharing = nullptr; // our own go live
        class VideoSource *camera = nullptr;  // our camera in the call
        class SystemAudio *sharingSound = nullptr;
        QList<Snowflake> sharingViewers;
        QPointer<class StreamWindow> sharingPreview; // what we're sending, for ourselves
        QString sharingKey;
    };

    Account *makeAccount(const QString &key);
    // every signal of its client and pane, to this window
    void wireAccount(Account *a);
    // a pane's signals to its account: the main pane's, and each split's
    void wirePane(Account *a, ChannelPane *pn);
    // another channel beside the one in the tab (ripcord's split view), and closing one
    void openSplit(Account *a, Snowflake channelId, bool bringForward = true);
    void closeSplit(Account *a, ChannelPane *split);
    // the account on screen: store, client and pane point at it
    void setCurrent(Account *a);
    int indexOf(const Account *a) const;
    Account *accountAt(int index) const;
    Account *accountOf(const Client *c) const;
    // logged out and forgotten, its tabs closed
    void removeAccount(Account *a);
    void refreshTree();
    // into a voice channel (out of any other call first), or out with channel 0
    void joinVoice(Account *a, Snowflake channelId);
    // the call's line in the status bar and the buttons that go with it
    void updateVoiceStatus();
    Account *inCall() const;
    // someone's calling: a small window with join and decline, gone when it stops ringing
    void showIncomingCall(Account *a, Snowflake channelId, bool ringing);
    // the ring plays while any incoming call is showing
    void updateRinging();
    // still not connected after a while: out again, with a message
    void giveUpJoining(Account *a, Snowflake channelId);
    // someone's go live: joins their call first if need be, then opens it in a window
    void watchStream(Account *a, Snowflake ownerId);
    // the voice channel (or dm call) someone is in, 0 if none we know of
    Snowflake voiceChannelOf(const Account *a, Snowflake userId) const;
    void endStream(Account *a, const QString &key, const QString &why);
    // the share button: pick a screen or window and go live, or stop
    void toggleScreenShare();
    // the camera button: on or off in the call
    void toggleCamera();
    // our camera's frames to the call's connection (again, when the connection's new)
    void wireCamera(Account *a);
    // someone's camera picture, into the call video window (opening it the first time, if wanted)
    void showCallVideo(Account *a, Snowflake userId, const QVideoFrame &frame);
    void openCallVideo();
    // the sounds there are, in a menu under the button, for the call we're in
    void showSoundboard();
    // a bot's form: its text fields in a dialog, sent back on submit
    void showModal(Client *client, Snowflake channelId, const QJsonObject &modal);
    // our own stream as it goes out
    void openStreamPreview(Account *a);
    // who's in our call besides us, and a sound when that changes (if announce)
    QSet<Snowflake> callPeopleNow(const Account *a) const;
    void noteCallPeople(Account *a);
    QHash<std::pair<Account *, Snowflake>, QPointer<QDialog>> incomingCalls;

    void openChannel(Account *a, Snowflake channelId, bool newTab);
    void openMessage(Account *a, Snowflake channelId, Snowflake messageId);
    void openThread(Account *a, Snowflake threadId, bool newTab);
    void messageUser(Account *a, Snowflake userId);

    // size, position, pane widths and which lists show, as they were last time
    void restoreLayout();
    void saveLayout() const;
    void setupMenus();
    void setupToolBar();
    void setupStatusBar();
    int tabFor(const Account *a, Snowflake channelId) const;
    Snowflake tabChannel(int index) const;
    Account *tabAccount(int index) const;
    // a new tab for the channel, not switched to
    int addTabFor(Account *a, Snowflake channelId);
    // close buttons, highlight, bars: what the preferences say
    void applyWindowPrefs();
    // the tabs this account had open last time, once its channels are known
    void restoreTabs(Account *a);
    void setTab(int index, Account *a, Snowflake channelId);
    void closeTab(int index);
    // after servers or channels changed: retitle tabs, drop ones whose channel is gone
    void syncTabs();
    // a login for this account, or for a new one with a null account
    void showLogin(Account *a, const QString &error);
    // put a channel in its account's pane and have the client load it
    void showInPane(Account *a, Snowflake channelId);
    void logout(Account *a);
    void showState(Gateway::State state);

    std::vector<std::unique_ptr<Account>> accounts;
    Account *current = nullptr;
    // the current account's, for everything that acts on what's on screen
    Store *store;
    Client *client;
    ChannelPane *pane = nullptr;

    NavTree *nav;
    QTabBar *tabs;
    QStackedWidget *panes;
    QSplitter *split;
    QToolBar *toolBar = nullptr;
    class Tray *tray = nullptr;
    QComboBox *statusBox = nullptr;
    bool quitting = false;
    std::pair<Snowflake, Snowflake> pendingJump { 0, 0 }; // channel, message, waiting to be scrolled to
    // channels in the order they were shown, with whose
    QList<std::pair<Account *, Snowflake>> visited;
    int visitedAt = -1;
    bool navigating = false;  // going back or forward, not a new visit
    QList<std::pair<Account *, Snowflake>> closedTabs;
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
    QLabel *voiceLabel = nullptr;
    QAction *muteAct = nullptr;
    QAction *deafenAct = nullptr;
    QAction *hangupAct = nullptr;
    QAction *shareAct = nullptr;
    QAction *cameraAct = nullptr;
    QAction *soundboardAct = nullptr;
    QPointer<class CallVideoWindow> callVideo;
    QByteArray paneSplit; // the chat and member list widths, the same for every account's pane
};

} // namespace tc
