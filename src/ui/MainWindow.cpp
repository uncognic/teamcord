#include "ui/MainWindow.h"

#include "net/Client.h"
#include "net/Http.h"
#include "net/ImageCache.h"
#include "net/TokenStore.h"
#include "ui/Avatars.h"
#include "ui/CallBar.h"
#include "ui/ChannelPane.h"
#include "ui/ChatLog.h"
#include "ui/GlobalHotkeys.h"
#include "ui/ProfileDialogs.h"
#include "ui/Icons.h"
#include "ui/LoginDialog.h"
#include "ui/MessageMenu.h"
#include "ui/MessageView.h"
#include "ui/NavTree.h"
#include "model/Prefs.h"
#include "ui/PreferencesDialog.h"
#include "ui/QuickSwitcher.h"
#include "ui/GuildActions.h"
#include "ui/IdleWatcher.h"
#include "ui/MessageListPopup.h"
#include "ui/FriendsDialog.h"
#include "ui/ImageViewer.h"
#include "ui/Licenses.h"
#include "ui/MessageLogDialog.h"
#include "ui/Tray.h"
#include "ui/UserCard.h"
#include "ui/ThreadBrowser.h"
#include "ui/Theme.h"

#ifdef TEAMCORD_VOICE
#include "voice/VideoSource.h"
#include "voice/SharePicker.h"
#include "voice/CallVideoWindow.h"
#include "voice/Sounds.h"
#include "voice/SystemAudio.h"
#include "voice/StreamWindow.h"
#include "voice/VideoDecoder.h"
#include <QCameraDevice>
#include <QMediaDevices>
#include <QVideoSink>
#include "voice/VideoEncoder.h"
#include "voice/VoiceConnection.h"
#endif

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QListWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QWidgetAction>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QDesktopServices>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace tc {

namespace {

QIcon dotIcon(const QColor &color)
{
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QRectF(2, 2, 8, 8));
    return QIcon(pm);
}

} // namespace

MainWindow::MainWindow(Store *store, Client *client, QWidget *parent)
    : QMainWindow(parent), store(store), client(client)
{
    setWindowTitle(QStringLiteral("Teamcord"));

    split = new QSplitter(Qt::Horizontal, this);
    split->setHandleWidth(1);
    split->setChildrenCollapsible(false);

    nav = new NavTree(store, split);
    nav->setMinimumWidth(140);

    // tab icons are pixmaps taken once, set them again when an avatar arrives
    if (ImageCache *images = avatars::imageCache()) {
        connect(images, &ImageCache::loaded, this, [this] {
            for (int i = 0; i < tabs->count(); ++i)
                if (Account *a = tabAccount(i))
                    setTab(i, a, tabChannel(i));
        });
    }

    auto *right = new QWidget(split);
    auto *rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->setSpacing(0);

    tabs = new QTabBar(right);
    tabs->setDocumentMode(true);
    tabs->setExpanding(false);
    tabs->setMovable(true);
    tabs->setUsesScrollButtons(true);
    tabs->setDrawBase(false);
    tabs->setElideMode(Qt::ElideRight);
    tabs->setIconSize(QSize(14, 14));
    auto *tabStrip = new QWidget(right);
    tabStrip->setObjectName(QStringLiteral("tabStrip"));
    tabStrip->setStyleSheet(QStringLiteral("#tabStrip { background: %1; border-bottom: 1px solid %2; }")
                                .arg(theme::colors().window.name(), theme::colors().border.name()));
    auto *tl = new QHBoxLayout(tabStrip);
    tl->setContentsMargins(0, 2, 0, 0);
    tl->setSpacing(0);
    tl->addWidget(tabs, 1);
    tabStrip->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    // an empty QTabBar reports 0 height, so size the strip from the font
    const int tabH = QFontMetrics(theme::uiFont()).height() + 9;
    tabs->setFixedHeight(tabH);
    tabStrip->setFixedHeight(tabH + 2);
    rl->addWidget(tabStrip);

    // a chat pane per account, the one of the tab in front shows
    panes = new QStackedWidget(right);
    rl->addWidget(panes, 1);

    split->addWidget(nav);
    split->addWidget(right);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({ 210, 1000 });
    setCentralWidget(split);

    tray = new Tray(this);
    // quitting some other way (windows logging off): no time to wait, but the leave goes out at least
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (!quitting)
            for (const auto &a : accounts)
                a->client->shutdown();
    });
    connect(tray, &Tray::notificationClicked, this, [this](Client *c, Snowflake channelId) {
        if (Account *a = accountOf(c))
            openChannel(a, channelId, false);
    });

    // the first account, with what main made
    auto *first = new Account;
    first->key = tokens::accounts().value(0);
    first->store = store;
    first->client = client;
    first->listed = true;
    accounts.emplace_back(first);
    wireAccount(first);
    setCurrent(first);
    refreshTree();

    setupMenus();
    setupToolBar();
    setupStatusBar();

    // messages arriving while the window is in the background stay unread, and so does what
    // another account would have on screen
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        for (const auto &a : accounts)
            a->client->setWindowActive(state == Qt::ApplicationActive && a.get() == current);
    });

    // with "open in new tab" a click makes a tab and a middle click doesn't, the other way round
    connect(nav, &NavTree::channelActivated, this, [this](int account, Snowflake id, bool newTab) {
        if (Account *a = accountAt(account))
            openChannel(a, id, newTab != pref(Prefs::OpenInNewTab));
    });
    connect(nav, &NavTree::markReadRequested, this, [this](int account, const QList<Snowflake> &ids) {
        if (Account *a = accountAt(account))
            a->client->markAllRead(ids);
    });
    connect(nav, &NavTree::friendsActivated, this, [this](int account) {
        if (Account *a = accountAt(account)) {
            setCurrent(a);
            showFriends();
        }
    });
    connect(nav, &NavTree::voiceRequested, this, [this](int account, Snowflake channelId) {
        if (Account *a = accountAt(account))
            joinVoice(a, channelId);
    });
    connect(nav, &NavTree::streamRequested, this, [this](int account, Snowflake userId) {
        if (Account *a = accountAt(account))
            watchStream(a, userId);
    });
    connect(nav, &NavTree::leaveThreadRequested, this, [this](int account, Snowflake id) {
        if (Account *a = accountAt(account))
            a->client->setThreadJoined(id, false);
    });
    connect(nav, &NavTree::forumActivated, this, [this](int account, Snowflake forumId, const QRect &item) {
        if (Account *a = accountAt(account)) {
            setCurrent(a);
            browseThreads(forumId, item, {});
        }
    });
    connect(tabs, &QTabBar::currentChanged, this, [this](int i) {
        if (i < 0)
            return;
        Account *a = tabAccount(i);
        if (!a)
            return;
        const Snowflake id = tabChannel(i);
        showInPane(a, id);
        nav->selectChannel(indexOf(a), id);
        const Channel *c = a->store->channel(id);
        const QString where = c && c->guildId ? a->store->guilds.value(c->guildId).name : tr("Direct Messages");
        setWindowTitle(QStringLiteral("%1 - %2 - Teamcord").arg(a->store->channelTitle(id), where));
    });
    tabs->installEventFilter(this);
    nav->extendMenu = [this](QMenu *menu, int account, int kind, Snowflake id) {
        Account *a = accountAt(account);
        if (!a)
            return;
        if (kind == NavTree::VoiceUser) {
#ifdef TEAMCORD_VOICE
            // on a stage: speaking or listening, ours to ask, a moderator's to decide
            const Snowflake where = voiceChannelOf(a, id);
            const Channel *ch = a->store->channel(where);
            if (ch && ch->kind == ChannelKind::Stage) {
                const VoiceState vs = a->store->voiceStates.value(id);
                if (id == a->store->selfId) {
                    if (vs.suppress)
                        menu->addAction(vs.handRaised ? tr("Lower Your &Hand") : tr("Request to &Speak"), this, [a, where, raise = !vs.handRaised] {
                            if (raise)
                                a->client->setStageSpeaker(where, a->store->selfId, true);
                            else
                                a->client->setStageSpeaker(where, a->store->selfId, false);
                        });
                    else
                        menu->addAction(tr("Become a &Listener"), this, [a, where] { a->client->setStageSpeaker(where, a->store->selfId, false); });
                } else if (a->client->canModerateStage(where)) {
                    if (vs.suppress)
                        menu->addAction(tr("&Invite to Speak"), this, [a, where, id] { a->client->setStageSpeaker(where, id, true); });
                    else
                        menu->addAction(tr("Move to &Audience"), this, [a, where, id] { a->client->setStageSpeaker(where, id, false); });
                }
                menu->addSeparator();
            }
            // a moderator's: server mute and deafen, and moving people about
            if (ch && ch->guildId && id != a->store->selfId) {
                const VoiceState vs = a->store->voiceStates.value(id);
                const Snowflake guild = ch->guildId;
                bool any = false;
                if (a->client->hasPermission(where, 1ull << 22)) {
                    QAction *m = menu->addAction(tr("Server &Mute"));
                    m->setCheckable(true);
                    m->setChecked(vs.mute);
                    connect(m, &QAction::toggled, this, [a, guild, id](bool on) { a->client->moderateVoice(guild, id, QStringLiteral("mute"), on); });
                    any = true;
                }
                if (a->client->hasPermission(where, 1ull << 23)) {
                    QAction *dm = menu->addAction(tr("Server &Deafen"));
                    dm->setCheckable(true);
                    dm->setChecked(vs.deaf);
                    connect(dm, &QAction::toggled, this, [a, guild, id](bool on) { a->client->moderateVoice(guild, id, QStringLiteral("deaf"), on); });
                    any = true;
                }
                if (a->client->hasPermission(where, 1ull << 24)) {
                    QMenu *move = menu->addMenu(tr("Move &To"));
                    for (Snowflake cid : a->store->guilds.value(guild).channels) {
                        const Channel *other = a->store->channel(cid);
                        if (!other || cid == where || (other->kind != ChannelKind::Voice && other->kind != ChannelKind::Stage))
                            continue;
                        move->addAction(other->name, this, [a, guild, id, cid] {
                            a->client->moderateVoice(guild, id, QStringLiteral("channel_id"), QString::number(cid));
                        });
                    }
                    move->setEnabled(!move->isEmpty());
                    menu->addAction(tr("Dis&connect"), this, [a, guild, id] { a->client->moderateVoice(guild, id, QStringLiteral("channel_id"), QJsonValue()); });
                    any = true;
                }
                if (any)
                    menu->addSeparator();
            }
            if (id == a->store->selfId)
                return;
            if (a->store->voiceStates.value(id).streaming) {
                QAction *watch = menu->addAction(icons::get(QStringLiteral("screen")), tr("&Watch Stream"));
                connect(watch, &QAction::triggered, this, [this, a, id] { watchStream(a, id); });
                // its sound, apart from their microphone
                QAction *quiet = menu->addAction(tr("M&ute Stream"));
                quiet->setCheckable(true);
                quiet->setChecked(VoiceConnection::streamMuted(id));
                connect(quiet, &QAction::toggled, this, [a, id](bool on) {
                    VoiceConnection::setStreamMuted(id, on);
                    for (StreamWindow *w : std::as_const(a->streamWindows))
                        if (w)
                            w->refreshSound();
                });
                menu->addSeparator();
            }
            // a slider for how loud they are, for us only, and muting them just for us
            auto *row = new QWidget(menu);
            auto *rl = new QHBoxLayout(row);
            rl->setContentsMargins(8, 4, 8, 4);
            rl->addWidget(new QLabel(tr("Volume"), row));
            auto *slider = new QSlider(Qt::Horizontal, row);
            slider->setRange(0, 200);
            slider->setFixedWidth(140);
            slider->setValue(qRound(VoiceConnection::userVolume(id) * 100));
            auto *value = new QLabel(QStringLiteral("%1%").arg(slider->value()), row);
            value->setMinimumWidth(QFontMetrics(value->font()).horizontalAdvance(QStringLiteral("200%")));
            rl->addWidget(slider);
            rl->addWidget(value);
            connect(slider, &QSlider::valueChanged, menu, [id, value](int v) {
                value->setText(QStringLiteral("%1%").arg(v));
                VoiceConnection::setUserVolume(id, v / 100.0);
            });
            auto *slide = new QWidgetAction(menu);
            slide->setDefaultWidget(row);
            menu->addAction(slide);
            QAction *quiet = menu->addAction(tr("&Mute for Me"));
            quiet->setCheckable(true);
            quiet->setChecked(VoiceConnection::userVolume(id) == 0);
            connect(quiet, &QAction::toggled, menu, [id, slider](bool on) {
                VoiceConnection::setUserVolume(id, on ? 0.0 : 1.0);
                slider->setValue(on ? 0 : 100);
            });
#endif
            return;
        }
        if (kind == NavTree::Account) {
            menu->addAction(tr("Log &Out"), this, [this, a] { logout(a); });
            if (accounts.size() > 1)
                menu->addAction(tr("&Remove Account"), this, [this, a] {
                    if (QMessageBox::question(this, tr("Remove Account"), tr("Log this account out and forget it?"),
                                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                        == QMessageBox::Yes)
                        removeAccount(a);
                });
            menu->addAction(tr("&Add Account..."), this, &MainWindow::addAccount);
        } else if (kind == NavTree::Server) {
            guildactions::addServerItems(menu, a->store, a->client, this, id);
        } else {
            if (kind == NavTree::TextChannel || kind == NavTree::Dm) {
                menu->addAction(tr("Open in Split &View"), this, [this, a, id] { openSplit(a, id); });
                menu->addSeparator();
            }
            guildactions::addChannelItems(menu, a->store, a->client, id, this);
        }
    };
    restoreLayout();
    applyWindowPrefs();
    connect(&Prefs::instance(), &Prefs::changed, this, &MainWindow::applyWindowPrefs);
    // the call's ping moves, the status line follows
    auto *voiceTick = new QTimer(this);
    connect(voiceTick, &QTimer::timeout, this, [this] {
        if (inCall())
            updateVoiceStatus();
    });
    voiceTick->start(2000);
}

MainWindow::~MainWindow()
{
    // the panes and tray look at the stores, so they go before the accounts do
    delete tray;
    tray = nullptr;
    for (const auto &a : accounts) {
        delete a->area;
        a->area = nullptr;
        a->pane = nullptr;
    }
    accounts.clear();
}

MainWindow::Account *MainWindow::makeAccount(const QString &key)
{
    auto *a = new Account;
    a->key = key;
    a->ownStore = std::make_unique<Store>();
    a->ownHttp = std::make_unique<Http>();
    a->ownClient = std::make_unique<Client>(a->ownStore.get(), a->ownHttp.get());
    a->store = a->ownStore.get();
    a->client = a->ownClient.get();
    accounts.emplace_back(a);
    wireAccount(a);
    a->pane->restoreSplitState(paneSplit);
    a->pane->setMemberListVisible(!memberListAct || memberListAct->isChecked());
    refreshTree();
    return a;
}

int MainWindow::indexOf(const Account *a) const
{
    for (size_t i = 0; i < accounts.size(); ++i)
        if (accounts[i].get() == a)
            return int(i);
    return -1;
}

MainWindow::Account *MainWindow::accountAt(int index) const
{
    return index >= 0 && size_t(index) < accounts.size() ? accounts[size_t(index)].get() : nullptr;
}

MainWindow::Account *MainWindow::accountOf(const Client *c) const
{
    for (const auto &a : accounts)
        if (a->client == c)
            return a.get();
    return nullptr;
}

void MainWindow::refreshTree()
{
    QList<const Store *> stores;
    for (const auto &a : accounts)
        stores << a->store;
    nav->setStores(stores);
    if (current && pane)
        nav->selectChannel(indexOf(current), pane->channelId());
}

void MainWindow::setCurrent(Account *a)
{
    if (!a || a == current)
        return;
    Account *before = std::exchange(current, a);
    store = a->store;
    client = a->client;
    pane = a->pane;
    panes->setCurrentWidget(a->area);
    // only the account on screen reads what's in front of it
    const bool appActive = QGuiApplication::applicationState() == Qt::ApplicationActive;
    if (before && before != a)
        before->client->setWindowActive(false);
    a->client->setWindowActive(appActive);
    if (statusBox) {
        const int i = statusBox->findData(a->client->status());
        if (i >= 0)
            statusBox->setCurrentIndex(i);
    }
    if (statusLeft)
        showState(a->client->state());
    if (memberListAct)
        memberListAct->setChecked(a->pane->memberListVisible());
}

void MainWindow::wireAccount(Account *a)
{
    // the account's chat area: its pane, and any split beside it
    a->area = new QSplitter(Qt::Horizontal, panes);
    a->area->setChildrenCollapsible(false);
    a->pane = new ChannelPane(a->store, a->area);
    a->area->addWidget(a->pane);
    panes->addWidget(a->area);
    Store *const st = a->store;
    Client *const cl = a->client;
    const auto isCurrent = [this, a] { return current == a; };
    wirePane(a, a->pane);

    connect(cl, &Client::stateChanged, this, [this, isCurrent](Gateway::State s) {
        if (isCurrent())
            showState(s);
    });
    connect(cl, &Client::latencyChanged, this, [this, isCurrent](int ms) {
        if (isCurrent())
            statusRight->setText(tr("%1 ms").arg(ms));
    });
    connect(cl, &Client::ready, this, [this, a] {
        // the same person logged in twice is one account too many
        for (const auto &other : accounts)
            if (other.get() != a && other->store->selfId && other->store->selfId == a->store->selfId) {
                QTimer::singleShot(0, this, [this, a] {
                    QMessageBox::information(this, tr("Add Account"), tr("That account is already logged in."));
                    a->unsavedToken.clear();
                    removeAccount(a);
                });
                return;
            }
        if (!a->unsavedToken.isEmpty()) {
            tokens::save(a->key, a->unsavedToken, this, [this, a](const QString &error) {
                a->tokenSaved = error.isEmpty();
                if (!error.isEmpty())
                    statusBar()->showMessage(tr("Couldn't save the login: %1").arg(error), 10000);
            });
            a->unsavedToken.clear();
        }
        if (!a->listed) {
            QStringList keys = tokens::accounts();
            if (!keys.contains(a->key))
                keys << a->key;
            tokens::setAccounts(keys);
            a->listed = true;
        }
        nav->rebuild();
        restoreTabs(a);
        // after a reconnect: servers or channels may be gone, tabs follow
        syncTabs();
        if (current == a)
            showState(a->client->state());
    });
    connect(cl, &Client::structureChanged, this, [this] {
        nav->rebuild();
        syncTabs();
    });
    connect(cl, &Client::channelStateChanged, this, [this, a](Snowflake id) { nav->updateChannel(indexOf(a), id); });
    connect(cl, &Client::requestFailed, this, [this](const QString &message) { statusBar()->showMessage(message, 10000); });
    connect(cl, &Client::presenceChanged, this, [this, a](Snowflake userId) { nav->updatePresence(indexOf(a), userId); });
    connect(cl, &Client::voiceChanged, this, [this, a](Snowflake id) {
        nav->updateVoice(indexOf(a), id);
        if (id && id == a->client->voiceChannel())
            noteCallPeople(a);
    });
    connect(cl, &Client::loginFailed, this, [this, a](const QString &reason) {
        if (a->tokenSaved) {
            tokens::clear(a->key);
            a->tokenSaved = false;
        }
        // not from inside the gateway's signal, the dialog runs its own event loop
        QTimer::singleShot(0, this, [this, a, reason] { showLogin(a, reason); });
    });
    connect(cl, &Client::relationshipsChanged, this, [this, a] { nav->updateFriends(indexOf(a)); });
    connect(cl, &Client::statusChanged, this, [this, isCurrent](const QString &s) {
        if (!isCurrent() || !statusBox)
            return;
        const int i = statusBox->findData(s);
        if (i >= 0)
            statusBox->setCurrentIndex(i);
    });
    connect(cl, &Client::notableMessage, this, [this](const Message &) {
        if (pref(Prefs::FlashTaskbar) && !isActiveWindow())
            QApplication::alert(this);
    });
    connect(cl, &Client::voiceServerReady, this, [this, a](const VoiceServer &server) {
#ifdef TEAMCORD_VOICE
        // a new server (also when moved): a fresh connection
        delete a->voice;
        a->voice = new VoiceConnection(server, this);
        a->voice->setMuted(muteAct->isChecked());
        a->voice->setDeafened(deafenAct->isChecked());
        connect(a->voice, &VoiceConnection::stateChanged, this, &MainWindow::updateVoiceStatus);
        // cameras
        connect(a->voice, &VoiceConnection::videoFrame, this, [this, a](Snowflake user, const QVideoFrame &f) { showCallVideo(a, user, f); });
        connect(a->voice, &VoiceConnection::videoStopped, this, [this](Snowflake user) {
            if (callVideo)
                callVideo->removeUser(user);
        });
        if (a->camera)
            wireCamera(a);
        connect(a->voice, &VoiceConnection::stateChanged, this, [this, a](VoiceConnection::State s) {
            if (s == VoiceConnection::State::Connected && !a->connectedOnce) {
                a->connectedOnce = true;
                sounds::play(sounds::Cue::Joined);
            }
            // asked to watch someone before we were in their call
            if (s == VoiceConnection::State::Connected && a->watchOnceIn)
                QTimer::singleShot(0, this, [this, a] {
                    if (const Snowflake owner = std::exchange(a->watchOnceIn, 0))
                        watchStream(a, owner);
                });
        });
        // given up on: out of the channel too, rather than sitting in it for everyone to see while
        // hearing nothing. moved or kicked is the gateway's to say
        QPointer<VoiceConnection> vc = a->voice;
        connect(a->voice, &VoiceConnection::stateChanged, this, [this, a, vc](VoiceConnection::State s) {
            if (s != VoiceConnection::State::Failed || vc->endedByDiscord())
                return;
            statusBar()->showMessage(vc->statusText(), 15000);
            QTimer::singleShot(0, a->client, [a, vc] {
                if (vc && a->voice == vc)
                    a->client->leaveVoice();
            });
        });
        connect(a->voice, &VoiceConnection::speakingChanged, this,
                [this, a](Snowflake user, bool on) {
                    nav->setSpeaking(indexOf(a), user, on);
                    if (callVideo)
                        callVideo->setSpeaking(user, on);
                    a->pane->callStrip()->setSpeaking(user, on);
                });
        nav->setInVoice(indexOf(a), server.channelId);
        updateVoiceStatus();
#else
        Q_UNUSED(server);
        Q_UNUSED(a);
#endif
    });
    connect(cl, &Client::callChanged, this, [this, a](Snowflake channelId, bool ringingUs) {
        showIncomingCall(a, channelId, ringingUs);
        if (channelId && channelId == a->client->voiceChannel())
            noteCallPeople(a);
    });
#ifdef TEAMCORD_VOICE
    connect(cl, &Client::streamServerReady, this, [this, a](const VoiceServer &server) {
        delete a->streams.take(server.streamKey);
        auto *vc = new VoiceConnection(server, this);
        vc->setDeafened(deafenAct->isChecked());
        a->streams.insert(server.streamKey, vc);
        const QString key = server.streamKey;
        if (key == a->sharingKey && a->sharing) {
            const VideoSource::Settings s = a->sharing->settings();
            vc->setOutgoingVideo(s.size, s.fps, s.kbps);
            connect(a->sharing, &VideoSource::frameEncoded, vc, &VoiceConnection::sendVideoFrame);
            if (a->sharingSound)
                connect(a->sharingSound, &SystemAudio::pcm, vc, &VoiceConnection::sendSound);
            connect(vc, &VoiceConnection::keyframeWanted, a->sharing, &VideoSource::requestKeyframe);
            connect(vc, &VoiceConnection::stateChanged, this, [this, vc](VoiceConnection::State s) {
                if (s == VoiceConnection::State::Failed)
                    statusBar()->showMessage(tr("Your stream stopped: %1").arg(vc->statusText()), 15000);
            });
            return;
        }
        connect(vc, &VoiceConnection::videoFrame, this, [a, key](Snowflake, const QVideoFrame &frame) {
            if (StreamWindow *w = a->streamWindows.value(key))
                w->showFrame(frame);
        });
        connect(vc, &VoiceConnection::stateChanged, this, [a, key, vc](VoiceConnection::State s) {
            StreamWindow *w = a->streamWindows.value(key);
            if (!w)
                return;
            if (s == VoiceConnection::State::Connected) {
                const QString codec = vc->streamCodec();
                w->setStatus(!codec.isEmpty() && codec.compare(QLatin1String("H264"), Qt::CaseInsensitive) != 0
                                 ? tr("The stream is in %1, Teamcord can only show H264.").arg(codec)
                                 : tr("Waiting for the picture..."));
            } else {
                w->setStatus(vc->statusText());
            }
        });
    });
    connect(cl, &Client::streamEnded, this, [this, a](const QString &key, const QString &reason) {
        QString why;
        if (reason == QLatin1String("stream_full"))
            why = tr("The stream is full.");
        else if (reason == QLatin1String("unauthorized"))
            why = tr("You can't watch this stream.");
        else if (reason != QLatin1String("user_requested"))
            why = tr("The stream ended.");
        endStream(a, key, why);
    });
    connect(cl, &Client::streamViewers, this, [this, a](const QString &key, const QList<Snowflake> &viewers) {
        if (key != a->sharingKey)
            return;
        // someone new: a sound like someone joining, and the count in the status bar
        for (Snowflake v : viewers)
            if (!a->sharingViewers.contains(v) && v != a->store->selfId)
                sounds::play(sounds::Cue::SomeoneJoined);
        a->sharingViewers = viewers;
        a->sharingViewers.removeAll(a->store->selfId);
        updateVoiceStatus();
    });
    connect(cl, &Client::streamPaused, this, [a](const QString &key, bool paused) {
        if (StreamWindow *w = a->streamWindows.value(key))
            w->setStatus(paused ? tr("Paused") : QString());
    });
#endif
    connect(cl, &Client::messageCreated, this, [st](const Message &m) { chatlog::append(st, m); });
#ifdef TEAMCORD_VOICE
    connect(cl, &Client::soundboardPlayed, this, [this](Snowflake, Snowflake soundId, double volume) {
        if (pref(Prefs::SoundboardSounds) && !deafenAct->isChecked())
            sounds::playUrl(QStringLiteral("https://cdn.discordapp.com/soundboard-sounds/%1").arg(soundId),
                            volume * prefInt(Prefs::SoundVolume) / 100.0 * 2);
    });
#endif
    connect(cl, &Client::voiceTakenOver, this,
            [this] { statusBar()->showMessage(tr("The call moved to your other device."), 15000); });
    connect(cl, &Client::voiceEnded, this, [this, a] {
#ifdef TEAMCORD_VOICE
        delete a->voice;
        a->voice = nullptr;
        delete a->camera;
        a->camera = nullptr;
        if (callVideo)
            callVideo->clear();
        if (a->connectedOnce)
            sounds::play(sounds::Cue::Left);
#endif
        a->connectedOnce = false;
        a->callPeople.clear();
        nav->setInVoice(indexOf(a), 0);
        updateVoiceStatus();
    });
    tray->addAccount(st, cl);
    // idle goes for every account, it's the same person away from the keyboard
    new IdleWatcher(cl, cl);
}

void MainWindow::wirePane(Account *a, ChannelPane *pn)
{
    Store *const st = a->store;
    Client *const cl = a->client;
    const auto isCurrent = [this, a] { return current == a; };
    connect(cl, &Client::presenceChanged, pn, [pn] { pn->refreshMembers(); });
    connect(cl, &Client::relationshipsChanged, pn, [pn] { pn->refreshMessages(); });
    connect(cl, &Client::callChanged, pn, [pn](Snowflake channelId) {
        if (pn->channelId() == channelId)
            pn->refreshHeader();
    });
    connect(cl, &Client::historyLoaded, this, [pn](Snowflake channelId) {
        if (pn->channelId() == channelId)
            pn->reloadMessages();
    });
    connect(cl, &Client::olderLoaded, this, [pn](Snowflake channelId) {
        if (pn->channelId() == channelId)
            pn->messageView()->olderLoaded();
    });
    connect(pn->messageView(), &MessageView::pollAnswerClicked, this, [cl, pn, st](Snowflake messageId, int index) {
        const Message *m = st->message(pn->channelId(), messageId);
        if (!m || !m->poll || !m->poll->open() || index >= m->poll->answers.size())
            return;
        // one answer: that one, or none if it was already ours. several: that one in or out
        const Poll::Answer &clicked = m->poll->answers.at(index);
        QList<int> ids;
        if (m->poll->multi) {
            for (const Poll::Answer &a : m->poll->answers)
                if (a.me != (a.id == clicked.id))
                    ids << a.id;
        } else if (!clicked.me) {
            ids << clicked.id;
        }
        cl->votePoll(pn->channelId(), messageId, ids);
    });
    connect(pn, &ChannelPane::commandsWanted, cl, &Client::fetchCommands);
    // only the main pane opens a bot's form, once, for the channel on screen
    if (pn == a->pane)
        connect(cl, &Client::modalWanted, this, [this, cl, pn](const QJsonObject &modal) { showModal(cl, pn->channelId(), modal); });
    connect(cl, &Client::commandsLoaded, pn, [pn] { pn->refreshCompletions(); });
    connect(pn, &ChannelPane::commandRequested, this, [this, cl](Snowflake channelId, const QString &text) {
        const QString problem = cl->runCommand(channelId, text);
        if (!problem.isEmpty())
            statusBar()->showMessage(problem, 10000);
    });
    connect(pn->messageView(), &MessageView::componentClicked, this,
            [this, cl, pn, st](Snowflake messageId, int row, int index, const QPoint &pos) {
                const Message *m = st->message(pn->channelId(), messageId);
                if (!m || row >= m->components.size() || index >= m->components.at(row).size())
                    return;
                const Component &comp = m->components.at(row).at(index);
                if (comp.disabled)
                    return;
                if (comp.type == 2 && comp.style == 5) {
                    QDesktopServices::openUrl(QUrl(comp.url));
                    return;
                }
                if (comp.type == 2) {
                    cl->useComponent(pn->channelId(), messageId, row, index);
                    return;
                }
                // a select: its options in a menu (several when it takes several)
                if (comp.type != 3) {
                    statusBar()->showMessage(tr("Teamcord can't pick users, roles or channels for a bot's menu yet."), 8000);
                    return;
                }
                QMenu menu(this);
                QList<QAction *> picks;
                for (const Component::Option &o : comp.options) {
                    QAction *a = menu.addAction(o.label);
                    a->setToolTip(o.description);
                    a->setData(o.value);
                    a->setCheckable(comp.maxValues > 1);
                    picks << a;
                }
                if (comp.maxValues > 1) {
                    menu.addSeparator();
                    menu.addAction(tr("Send"))->setData(QStringLiteral("\x01send"));
                    // stay open while ticking
                    for (QAction *a : picks)
                        connect(a, &QAction::triggered, &menu, [&menu] { menu.show(); });
                }
                const QAction *chosen = menu.exec(pos);
                if (!chosen)
                    return;
                QStringList values;
                if (comp.maxValues > 1) {
                    if (chosen->data().toString() != QLatin1String("\x01send"))
                        return;
                    for (const QAction *a : std::as_const(picks))
                        if (a->isChecked())
                            values << a->data().toString();
                } else {
                    values << chosen->data().toString();
                }
                if (!values.isEmpty())
                    cl->useComponent(pn->channelId(), messageId, row, index, values);
            });
    connect(pn->messageView(), &MessageView::reactionClicked, this, [cl, pn](Snowflake messageId, int index) {
        cl->toggleReaction(pn->channelId(), messageId, index);
    });
    connect(pn->messageView(), &MessageView::olderWanted, this, [cl, pn] { cl->loadOlder(pn->channelId()); });
    connect(cl, &Client::messageAdded, this, [pn](Snowflake channelId, Snowflake id) {
        if (pn->channelId() == channelId)
            pn->messageView()->messageAdded(id);
    });
    connect(cl, &Client::messageChanged, this, [pn](Snowflake channelId, Snowflake id) {
        if (pn->channelId() == channelId)
            pn->messageView()->messageChanged(id);
    });
    connect(cl, &Client::messageRemoved, this, [pn](Snowflake channelId, Snowflake id) {
        if (pn->channelId() == channelId)
            pn->messageView()->messageRemoved(id);
    });
    connect(pn, &ChannelPane::sendRequested, cl, &Client::sendMessage);
    pn->slowmodeExempt = [cl](Snowflake channelId) { return cl->slowmodeExempt(channelId); };
    connect(cl, &Client::slowmodeStarted, pn, [pn](Snowflake channelId) {
        if (pn->channelId() == channelId)
            pn->refreshSlowmode();
    });
    connect(pn, &ChannelPane::editRequested, cl, &Client::editMessage);
    connect(pn, &ChannelPane::typingStarted, cl, &Client::startedTyping);
    connect(cl, &Client::typingChanged, this, [st, pn](Snowflake channelId) {
        if (pn->channelId() == channelId)
            pn->setTyping(st->typingNames(channelId));
    });
    connect(pn->messageView(), &MessageView::messageMenuRequested, this, [this, st, cl, pn](Snowflake id, const QPoint &pos) {
        messagemenu::show(cl, st, pn, id, pos, this);
    });
    connect(cl, &Client::membersChanged, this, [st, pn](Snowflake guildId) {
        const Channel *c = st->channel(pn->channelId());
        if (c && c->guildId == guildId) {
            pn->refreshMessages();
            pn->refreshMembers();
        }
    });
    connect(cl, &Client::memberListChanged, this, [st, pn](Snowflake guildId) {
        const Channel *c = st->channel(pn->channelId());
        if (c && c->guildId == guildId)
            pn->refreshMembers();
    });
    connect(pn, &ChannelPane::memberRowsWanted, cl, &Client::requestMemberRows);
    connect(pn, &ChannelPane::threadOpenRequested, this, [this, a](Snowflake id, bool newTab) { openThread(a, id, newTab); });
    connect(pn, &ChannelPane::backRequested, this, &MainWindow::goBack);
    connect(pn->messageView(), &MessageView::replyClicked, this,
            [this, a, pn](Snowflake messageId) { openMessage(a, pn->channelId(), messageId); });
    connect(pn, &ChannelPane::userCardWanted, this, [this, a, st, cl, pn](Snowflake userId, const QPoint &pos, bool leftOfPos) {
        const Channel *c = st->channel(pn->channelId());
        auto *card = new UserCard(st, cl, userId, c ? c->guildId : 0, this);
        card->addApps(cl, pn->channelId());
        connect(card, &UserCard::mentionWanted, pn, &ChannelPane::insertMention);
        connect(card, &UserCard::messageWanted, this, [this, a](Snowflake id) { messageUser(a, id); });
        card->adjustSize();
        // from the member list it opens to the left of it, from chat at the click
        card->popup(leftOfPos ? pos - QPoint(card->width() + 4, 0) : pos);
    });
    connect(pn, &ChannelPane::searchWanted, this, [this, a, st, cl](Snowflake channelId, const QString &query, const QPoint &pos) {
        auto *list = new MessageListPopup(st, tr("Searching for \"%1\"...").arg(query), true, this);
        connect(list, &MessageListPopup::messageChosen, this, [this, a](Snowflake c, Snowflake m) { openMessage(a, c, m); });
        list->popup(pos);
        QPointer<MessageListPopup> guard(list);
        // pages of 25, the popup asks for the next one
        auto shown = std::make_shared<int>(0);
        auto fetch = std::make_shared<std::function<void()>>();
        *fetch = [cl, guard, channelId, query, shown, fetch] {
            cl->searchMessages(channelId, query, *shown, [guard, query, shown](const Client::SearchResult &r) {
                if (!guard)
                    return;
                if (!r.error.isEmpty()) {
                    guard->setError(r.error);
                    return;
                }
                if (*shown == 0)
                    guard->setMessages(r.messages, tr("Nothing found."));
                else
                    guard->appendMessages(r.messages);
                *shown += 25;
                guard->setTitle(r.total == 1 ? tr("1 result for \"%1\"").arg(query) : tr("%1 results for \"%2\"").arg(r.total).arg(query));
                guard->setHasMore(*shown < r.total && !r.messages.isEmpty());
            });
        };
        connect(list, &MessageListPopup::moreWanted, this, [fetch] { (*fetch)(); });
        // the lambda holds itself through the popup's connection, gone with the popup
        connect(list, &QObject::destroyed, this, [fetch] { *fetch = nullptr; });
        (*fetch)();
    });
    connect(pn, &ChannelPane::pinsWanted, this, [this, a, st, cl](Snowflake channelId, const QPoint &pos) {
        auto *list = new MessageListPopup(st, tr("Pinned in %1").arg(st->channelTitle(channelId)), false, this);
        connect(list, &MessageListPopup::messageChosen, this, [this, a](Snowflake c, Snowflake m) { openMessage(a, c, m); });
        list->popup(pos);
        QPointer<MessageListPopup> guard(list);
        cl->fetchPins(channelId, [guard](const QList<Message> &pins, const QString &error) {
            if (!guard)
                return;
            if (!error.isEmpty())
                guard->setError(error);
            else
                guard->setMessages(pins, tr("Nothing is pinned here."));
        });
    });
    connect(pn->messageView(), &MessageView::presentWanted, this, [cl, pn] { cl->jumpToPresent(pn->channelId()); });
    connect(cl, &Client::jumped, this, [this, pn, isCurrent](Snowflake channelId, Snowflake messageId) {
        if (!isCurrent() || pendingJump != std::pair { channelId, messageId } || pn->channelId() != channelId)
            return;
        pendingJump = { 0, 0 };
        pn->messageView()->scrollToMessage(messageId);
    });
    connect(pn, &ChannelPane::forwardRequested, this, &MainWindow::goForward);
    connect(pn, &ChannelPane::joinThreadRequested, cl, [cl](Snowflake id) { cl->setThreadJoined(id, true); });
    connect(pn->messageView(), &MessageView::threadClicked, this, [this, a](Snowflake id, bool newTab) { openThread(a, id, newTab); });
    connect(pn->messageView(), &MessageView::markUnreadRequested, this, [cl, pn](Snowflake messageId) {
        if (const Snowflake readUpTo = cl->markUnread(pn->channelId(), messageId))
            pn->messageView()->setUnreadMarker(readUpTo);
    });
    connect(pn->messageView(), &MessageView::linkToChannel, this, [this, a](Snowflake channelId, Snowflake messageId) {
        if (messageId)
            openMessage(a, channelId, messageId);
        else if (a->store->channel(channelId))
            openChannel(a, channelId, false);
        else
            openThread(a, channelId, false); // a thread we haven't seen yet
    });
    connect(pn->messageView(), &MessageView::imageClicked, this, [this, st, pn](Snowflake messageId, int index) {
        const Message *m = st->message(pn->channelId(), messageId);
        const QList<ViewImage> list = m ? viewImages(*m) : QList<ViewImage>();
        if (index >= 0 && index < list.size())
            new ImageViewer(list, index, this);
    });
    connect(pn, &ChannelPane::threadsWanted, this, [this](Snowflake channelId, const QPoint &pos) { browseThreads(channelId, {}, pos); });
    connect(pn, &ChannelPane::memberListToggled, this, [this, isCurrent, a, pn](bool on) {
        if (memberListAct && isCurrent() && pn == a->pane)
            memberListAct->setChecked(on);
    });
    connect(pn->callStrip(), &CallBar::leaveWanted, this, [this, a] { joinVoice(a, 0); });
    connect(pn->callStrip(), &CallBar::streamWanted, this, [this, a](Snowflake userId) { watchStream(a, userId); });
    connect(pn, &ChannelPane::callWanted, this, [this, a](Snowflake channelId) {
#ifdef TEAMCORD_VOICE
        for (const auto &other : accounts)
            if (other.get() != a && other->client->voiceChannel())
                other->client->leaveVoice();
        a->client->setVoiceMuted(muteAct->isChecked(), deafenAct->isChecked());
        a->client->startCall(channelId);
        a->callPeople = callPeopleNow(a);
        giveUpJoining(a, channelId);
        nav->setInVoice(indexOf(a), channelId);
        updateVoiceStatus();
#else
        Q_UNUSED(channelId);
        Q_UNUSED(a);
        statusBar()->showMessage(tr("This build of Teamcord has no voice support (TEAMCORD_VOICE is off)."), 8000);
#endif
    });
}

void MainWindow::openSplit(Account *a, Snowflake channelId, bool bringForward)
{
    const Channel *c = a->store->channel(channelId);
    if (!c || c->kind == ChannelKind::Category)
        return;
    if (bringForward && current != a)
        setCurrent(a);
    // already beside: there it is
    for (const QPointer<ChannelPane> &s : std::as_const(a->splits))
        if (s && s->channelId() == channelId) {
            s->messageView()->setFocus();
            return;
        }
    auto *split = new ChannelPane(a->store, a->area);
    a->area->addWidget(split);
    wirePane(a, split);
    split->setClosable(true);
    // narrow beside the main one: no member list unless asked
    split->setMemberListVisible(false);
    connect(split, &ChannelPane::closeRequested, this, [this, a, split] { closeSplit(a, split); });
    a->splits << split;
    a->client->viewChannel(channelId);
    split->showChannel(channelId);
    // the same room each
    QList<int> sizes;
    for (int i = 0; i < a->area->count(); ++i)
        sizes << 1000;
    a->area->setSizes(sizes);
}

void MainWindow::closeSplit(Account *a, ChannelPane *split)
{
    a->splits.removeAll(split);
    a->splits.removeAll(nullptr);
    a->client->unviewChannel(split->channelId());
    split->hide();
    split->deleteLater();
}

void MainWindow::showIncomingCall(Account *a, Snowflake channelId, bool ringing)
{
    const auto key = std::pair { a, channelId };
    QPointer<QDialog> &box = incomingCalls[key];
    if (!ringing) {
        if (box)
            box->close();
        incomingCalls.remove(key);
        updateRinging();
        return;
    }
    if (box)
        return;
    const Channel *c = a->store->channel(channelId);
    if (!c)
        return;
    auto *dialog = new QDialog(this, Qt::Dialog | Qt::WindowStaysOnTopHint);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Incoming Call"));
    auto *layout = new QVBoxLayout(dialog);
    auto *row = new QHBoxLayout;
    auto *pic = new QLabel(dialog);
    const Snowflake caller = c->kind == ChannelKind::Dm && !c->recipients.isEmpty() ? c->recipients.first() : 0;
    pic->setPixmap(caller ? avatars::user(*a->store, caller, 48, devicePixelRatioF()) : avatars::dm(*a->store, channelId, 48, devicePixelRatioF()));
    row->addWidget(pic);
    auto *text = new QLabel(c->kind == ChannelKind::Dm ? tr("<b>%1</b> is calling you").arg(a->store->channelTitle(channelId).toHtmlEscaped())
                                                       : tr("A call in <b>%1</b>").arg(a->store->channelTitle(channelId).toHtmlEscaped()),
                            dialog);
    row->addWidget(text, 1);
    layout->addLayout(row);
    auto *buttons = new QDialogButtonBox(dialog);
    QPushButton *join = buttons->addButton(tr("Join"), QDialogButtonBox::AcceptRole);
    join->setIcon(icons::get(QStringLiteral("phone"), theme::colors().online));
    QPushButton *decline = buttons->addButton(tr("Decline"), QDialogButtonBox::RejectRole);
    decline->setIcon(icons::get(QStringLiteral("hangup"), theme::colors().dnd));
    layout->addWidget(buttons);
    connect(join, &QPushButton::clicked, dialog, [this, a, channelId, dialog] {
        dialog->close();
        openChannel(a, channelId, false);
        emit a->pane->callWanted(channelId);
    });
    connect(decline, &QPushButton::clicked, dialog, [a, channelId, dialog] {
        dialog->close();
        a->client->declineCall(channelId);
    });
    box = dialog;
    dialog->adjustSize();
    dialog->show();
    dialog->raise();
    QApplication::alert(this);
    // answered, declined, or given up on: the ring stops with the last one
    connect(dialog, &QObject::destroyed, this, [this] { QTimer::singleShot(0, this, &MainWindow::updateRinging); });
    updateRinging();
}

Snowflake MainWindow::voiceChannelOf(const Account *a, Snowflake userId) const
{
    // the call we're in first, it's the likely one
    if (const Channel *ours = a->store->channel(a->client->voiceChannel()))
        if ((ours->isDm() ? a->store->callMembers.value(ours->id) : ours->voiceUsers).contains(userId))
            return ours->id;
    for (auto it = a->store->channels.cbegin(); it != a->store->channels.cend(); ++it)
        if (it->voiceUsers.contains(userId))
            return it.key();
    for (auto it = a->store->callMembers.cbegin(); it != a->store->callMembers.cend(); ++it)
        if (it->contains(userId))
            return it.key();
    return 0;
}

void MainWindow::watchStream(Account *a, Snowflake ownerId)
{
#ifdef TEAMCORD_VOICE
    if (!VideoDecoder::available()) {
        statusBar()->showMessage(tr("This build can't show video (it was built without ffmpeg's libavcodec)."), 10000);
        return;
    }
    const Snowflake where = voiceChannelOf(a, ownerId);
    if (!where) {
        statusBar()->showMessage(tr("They aren't in a call Teamcord knows about."), 8000);
        return;
    }
    // streams are watched from inside the call: in first, then this again
    if (a->client->voiceChannel() != where || !a->voice || a->voice->state() != VoiceConnection::State::Connected) {
        a->watchOnceIn = ownerId;
        if (a->client->voiceChannel() != where) {
            const Channel *c = a->store->channel(where);
            if (c && c->isDm()) {
                a->client->setVoiceMuted(muteAct->isChecked(), deafenAct->isChecked());
                a->client->startCall(where);
                giveUpJoining(a, where);
            } else {
                joinVoice(a, where);
            }
        }
        return;
    }
    const QString key = a->client->watchStream(ownerId);
    if (key.isEmpty())
        return;
    QPointer<StreamWindow> &w = a->streamWindows[key];
    if (!w) {
        w = new StreamWindow(key, tr("%1's stream").arg(a->store->nameIn(a->store->channel(where) ? a->store->channel(where)->guildId : 0, ownerId)),
                             ownerId);
        connect(w, &StreamWindow::closed, this, [a](const QString &k) { a->client->stopWatching(k); });
    }
    w->show();
    w->raise();
    w->activateWindow();
#else
    Q_UNUSED(a);
    Q_UNUSED(ownerId);
#endif
}

void MainWindow::openStreamPreview(Account *a)
{
#ifdef TEAMCORD_VOICE
    if (!a->sharing)
        return;
    if (!a->sharingPreview) {
        // closing it doesn't end the stream, only the preview
        a->sharingPreview = new StreamWindow(QString(), tr("Your stream (preview)"));
        a->sharingPreview->resize(480, 290);
        a->sharingPreview->setStatus(tr("What everyone watching sees"));
        connect(a->sharing->preview(), &QVideoSink::videoFrameChanged, a->sharingPreview, [w = a->sharingPreview](const QVideoFrame &f) {
            if (w && f.isValid())
                w->showFrame(f);
        });
    }
    a->sharingPreview->show();
    a->sharingPreview->raise();
#else
    Q_UNUSED(a);
#endif
}

void MainWindow::showModal(Client *client, Snowflake channelId, const QJsonObject &modal)
{
    auto *d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(modal.value(QStringLiteral("title")).toString());
    auto *form = new QFormLayout(d);
    // text inputs (type 4), in their rows or inside labels (the newer kind)
    struct Field {
        QString id;
        bool required;
        QLineEdit *line = nullptr;
        QPlainTextEdit *box = nullptr;
        QString text() const { return line ? line->text() : box->toPlainText(); }
    };
    auto fields = std::make_shared<QList<Field>>();
    const std::function<void(const QJsonArray &, const QString &)> walk = [&](const QJsonArray &list, const QString &outerLabel) {
        for (const QJsonValue &v : list) {
            const QJsonObject o = v.toObject();
            const int type = o.value(QStringLiteral("type")).toInt();
            if (type == 1)
                walk(o.value(QStringLiteral("components")).toArray(), outerLabel);
            else if (type == 18) // a label around one input
                walk(QJsonArray { o.value(QStringLiteral("component")).toObject() }, o.value(QStringLiteral("label")).toString());
            else if (type == 10)
                form->addRow(new QLabel(o.value(QStringLiteral("content")).toString(), d));
            else if (type == 4) {
                Field f;
                f.id = o.value(QStringLiteral("custom_id")).toString();
                f.required = o.value(QStringLiteral("required")).toBool(true);
                const QString label = outerLabel.isEmpty() ? o.value(QStringLiteral("label")).toString() : outerLabel;
                const int maxLen = o.value(QStringLiteral("max_length")).toInt(4000);
                QWidget *w;
                if (o.value(QStringLiteral("style")).toInt(1) == 2) {
                    f.box = new QPlainTextEdit(o.value(QStringLiteral("value")).toString(), d);
                    f.box->setPlaceholderText(o.value(QStringLiteral("placeholder")).toString());
                    f.box->setMinimumSize(360, 90);
                    w = f.box;
                } else {
                    f.line = new QLineEdit(o.value(QStringLiteral("value")).toString(), d);
                    f.line->setPlaceholderText(o.value(QStringLiteral("placeholder")).toString());
                    f.line->setMaxLength(maxLen);
                    f.line->setMinimumWidth(360);
                    w = f.line;
                }
                form->addRow(f.required ? label + QStringLiteral(" *") : label, w);
                *fields << f;
            }
        }
    };
    walk(modal.value(QStringLiteral("components")).toArray(), QString());
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, d);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Submit"));
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, d, [d, client, channelId, modal, fields] {
        QList<std::pair<QString, QString>> values;
        for (const Field &f : std::as_const(*fields)) {
            if (f.required && f.text().trimmed().isEmpty()) {
                QMessageBox::warning(d, d->windowTitle(), tr("Fill in everything marked *."));
                return;
            }
            values.append({ f.id, f.text() });
        }
        client->submitModal(modal, channelId, values);
        d->accept();
    });
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::showSoundboard()
{
#ifdef TEAMCORD_VOICE
    Account *a = inCall();
    if (!a)
        return;
    const Channel *vc = a->store->channel(a->client->voiceChannel());
    const Snowflake guildId = vc ? vc->guildId : 0;
    a->client->fetchSoundboard(guildId);
    QMenu menu(this);
    const auto addSounds = [&](QMenu *into, const QList<SoundboardSound> &sounds) {
        for (const SoundboardSound &s : sounds) {
            QAction *act = into->addAction((s.emoji.isEmpty() ? QString() : s.emoji + QStringLiteral("  ")) + s.name);
            connect(act, &QAction::triggered, this, [a, s] { a->client->playSoundboard(s); });
        }
    };
    // this server's first, then everyone's
    const QList<SoundboardSound> own = guildId ? a->store->soundboard.value(guildId) : QList<SoundboardSound>();
    const QList<SoundboardSound> defaults = a->store->soundboard.value(0);
    if (!own.isEmpty()) {
        menu.addSection(a->store->guilds.value(guildId).name);
        addSounds(&menu, own);
    }
    if (!defaults.isEmpty()) {
        menu.addSection(tr("Default"));
        addSounds(&menu, defaults);
    }
    // other servers' sounds, for those with Nitro
    for (auto it = a->store->soundboard.cbegin(); it != a->store->soundboard.cend(); ++it)
        if (it.key() && it.key() != guildId && !it->isEmpty())
            addSounds(menu.addMenu(a->store->guilds.value(it.key()).name), *it);
    if (menu.isEmpty()) {
        statusBar()->showMessage(tr("Fetching the sounds, try again in a moment."), 4000);
        return;
    }
    QWidget *button = toolBar ? toolBar->widgetForAction(soundboardAct) : nullptr;
    menu.exec(button ? button->mapToGlobal(QPoint(0, button->height())) : QCursor::pos());
#endif
}

void MainWindow::openCallVideo()
{
#ifdef TEAMCORD_VOICE
    if (!callVideo)
        callVideo = new CallVideoWindow(this);
    callVideo->show();
    callVideo->raise();
#endif
}

void MainWindow::showCallVideo(Account *a, Snowflake userId, const QVideoFrame &frame)
{
#ifdef TEAMCORD_VOICE
    const bool fresh = !callVideo;
    if (fresh)
        callVideo = new CallVideoWindow(this);
    const Channel *c = a->store->channel(a->client->voiceChannel());
    const bool wasEmpty = callVideo->isEmpty();
    callVideo->showFrame(userId, a->store->nameIn(c ? c->guildId : 0, userId), frame);
    // the first camera in the call opens it, if wanted. closed by hand, it stays closed until then
    if ((fresh || wasEmpty) && !callVideo->isVisible() && (userId == a->store->selfId || pref(Prefs::AutoOpenVideo)))
        callVideo->show();
#else
    Q_UNUSED(a);
    Q_UNUSED(userId);
    Q_UNUSED(frame);
#endif
}

void MainWindow::wireCamera(Account *a)
{
#ifdef TEAMCORD_VOICE
    if (!a->camera || !a->voice)
        return;
    const VideoSource::Settings s = a->camera->settings();
    a->voice->setOutgoingVideo(s.size, s.fps, s.kbps);
    connect(a->camera, &VideoSource::frameEncoded, a->voice, &VoiceConnection::sendVideoFrame, Qt::UniqueConnection);
    connect(a->voice, &VoiceConnection::keyframeWanted, a->camera, &VideoSource::requestKeyframe, Qt::UniqueConnection);
    a->voice->setCamera(true);
#else
    Q_UNUSED(a);
#endif
}

void MainWindow::toggleCamera()
{
#ifdef TEAMCORD_VOICE
    Account *a = inCall();
    if (!a) {
        updateVoiceStatus();
        return;
    }
    if (a->camera) {
        delete a->camera;
        a->camera = nullptr;
        if (a->voice)
            a->voice->setCamera(false);
        a->client->setVoiceVideo(false);
        if (callVideo)
            callVideo->removeUser(a->store->selfId);
        updateVoiceStatus();
        return;
    }
    const QList<QCameraDevice> cams = QMediaDevices::videoInputs();
    if (cams.isEmpty() || !VideoEncoder::available()) {
        statusBar()->showMessage(cams.isEmpty() ? tr("No camera found.") : tr("This build can't send video (it was built without ffmpeg's libavcodec)."), 8000);
        updateVoiceStatus();
        return;
    }
    const QString want = Prefs::instance().value(Prefs::VoiceCamera).toString();
    QCameraDevice device = QMediaDevices::defaultVideoInput();
    for (const QCameraDevice &d : cams)
        if (!want.isEmpty() && QString::fromUtf8(d.id()) == want)
            device = d;
    a->camera = new VideoSource(device, VideoSource::Settings { QSize(1280, 720), 30, 1500 }, this);
    // ourselves, as the others see us
    connect(a->camera->preview(), &QVideoSink::videoFrameChanged, this, [this, a](const QVideoFrame &f) {
        if (f.isValid())
            showCallVideo(a, a->store->selfId, f);
    });
    connect(a->camera, &VideoSource::failed, this, [this](const QString &why) {
        statusBar()->showMessage(tr("The camera stopped: %1").arg(why), 15000);
        QTimer::singleShot(0, this, [this] {
            if (Account *in = inCall(); in && in->camera)
                toggleCamera();
        });
    });
    wireCamera(a);
    a->client->setVoiceVideo(true);
    updateVoiceStatus();
#endif
}

void MainWindow::toggleScreenShare()
{
#ifdef TEAMCORD_VOICE
    Account *a = inCall();
    if (!a) {
        updateVoiceStatus();
        return;
    }
    if (a->sharing) {
        a->client->stopWatching(a->sharingKey);
        updateVoiceStatus();
        return;
    }
    if (!VideoEncoder::available()) {
        statusBar()->showMessage(tr("This build can't share (it was built without ffmpeg's libavcodec)."), 10000);
        updateVoiceStatus();
        return;
    }
    SharePicker picker(this);
    if (picker.exec() != QDialog::Accepted || (!picker.screen() && !picker.window().isValid())) {
        updateVoiceStatus();
        return;
    }
    a->sharingKey = a->client->startStream();
    if (a->sharingKey.isEmpty()) {
        updateVoiceStatus();
        return;
    }
    a->sharing = picker.screen() ? new VideoSource(picker.screen(), picker.settings(), this)
                                 : new VideoSource(picker.window(), picker.settings(), this);
    if (picker.withSound()) {
        a->sharingSound = new SystemAudio(this);
        if (!a->sharingSound->ok()) {
            statusBar()->showMessage(tr("Going live without sound: %1").arg(a->sharingSound->error()), 15000);
            delete a->sharingSound;
            a->sharingSound = nullptr;
        }
    }
    a->sharingViewers.clear();
    openStreamPreview(a);
    connect(a->sharing, &VideoSource::failed, this, [this, a](const QString &why) {
        statusBar()->showMessage(tr("Couldn't capture: %1").arg(why), 15000);
        // not from inside the capture's own signal: ending the stream deletes it
        QTimer::singleShot(0, this, [a] {
            if (a->sharing)
                a->client->stopWatching(a->sharingKey);
        });
    });
    updateVoiceStatus();
#endif
}

void MainWindow::endStream(Account *a, const QString &key, const QString &why)
{
#ifdef TEAMCORD_VOICE
    delete a->streams.take(key);
    if (key == a->sharingKey) {
        delete a->sharing;
        a->sharing = nullptr;
        delete a->sharingSound;
        a->sharingSound = nullptr;
        if (a->sharingPreview)
            a->sharingPreview->close();
        a->sharingViewers.clear();
        a->sharingKey.clear();
        if (!why.isEmpty())
            statusBar()->showMessage(tr("Your stream ended: %1").arg(why), 15000);
        updateVoiceStatus();
    }
    // the window stays to say why, unless it was closed
    if (StreamWindow *w = a->streamWindows.value(key)) {
        if (why.isEmpty())
            w->close();
        else
            w->setStatus(why);
    }
    a->streamWindows.remove(key);
#else
    Q_UNUSED(a);
    Q_UNUSED(key);
    Q_UNUSED(why);
#endif
}

void MainWindow::giveUpJoining(Account *a, Snowflake channelId)
{
    // discord says nothing when it won't have us (a permission we didn't know about, a region
    // down): rather than "joining..." for ever
    const int attempt = ++a->joinAttempt;
    QTimer::singleShot(15000, this, [this, a, channelId, attempt] {
        if (indexOf(a) < 0 || a->joinAttempt != attempt || a->client->voiceChannel() != channelId || a->voice)
            return;
        a->client->leaveVoice();
        statusBar()->showMessage(tr("Couldn't join the call: Discord didn't answer."), 15000);
    });
}

void MainWindow::updateRinging()
{
    bool any = false;
    for (const QPointer<QDialog> &d : std::as_const(incomingCalls))
        any = any || !d.isNull();
#ifdef TEAMCORD_VOICE
    if (any)
        sounds::startRinging();
    else
        sounds::stopRinging();
#else
    if (any)
        QApplication::beep();
#endif
}

QSet<Snowflake> MainWindow::callPeopleNow(const Account *a) const
{
    const Channel *c = a->store->channel(a->client->voiceChannel());
    if (!c)
        return {};
    const QList<Snowflake> in = c->isDm() ? a->store->callMembers.value(c->id) : c->voiceUsers;
    QSet<Snowflake> out(in.cbegin(), in.cend());
    out.remove(a->store->selfId);
    return out;
}

void MainWindow::noteCallPeople(Account *a)
{
    const QSet<Snowflake> now = callPeopleNow(a);
    // only once we're properly in: everyone already there isn't news
#ifdef TEAMCORD_VOICE
    if (a->connectedOnce) {
        if (!(now - a->callPeople).isEmpty())
            sounds::play(sounds::Cue::SomeoneJoined);
        else if (!(a->callPeople - now).isEmpty())
            sounds::play(sounds::Cue::SomeoneLeft);
    }
#endif
    a->callPeople = now;
}

MainWindow::Account *MainWindow::inCall() const
{
    for (const auto &a : accounts)
        if (a->client->voiceChannel())
            return a.get();
    return nullptr;
}

void MainWindow::joinVoice(Account *a, Snowflake channelId)
{
#ifdef TEAMCORD_VOICE
    // one call at a time, whichever account it's on
    for (const auto &other : accounts)
        if (other.get() != a && other->client->voiceChannel())
            other->client->leaveVoice();
    if (!channelId) {
        a->client->leaveVoice();
        return;
    }
    if (a->client->voiceChannel() == channelId)
        return;
    const QString cant = a->client->cantJoinVoice(channelId);
    if (!cant.isEmpty()) {
        statusBar()->showMessage(cant, 8000);
        return;
    }
    a->client->setVoiceMuted(muteAct->isChecked(), deafenAct->isChecked());
    a->client->joinVoice(channelId);
    a->callPeople = callPeopleNow(a);
    giveUpJoining(a, channelId);
    nav->setInVoice(indexOf(a), channelId);
    updateVoiceStatus();
#else
    Q_UNUSED(a);
    if (channelId)
        statusBar()->showMessage(tr("This build of Teamcord has no voice support (TEAMCORD_VOICE is off)."), 8000);
#endif
}

void MainWindow::updateVoiceStatus()
{
    if (!hangupAct || !voiceLabel)
        return;
    Account *a = inCall();
    hangupAct->setVisible(a != nullptr);
    if (shareAct) {
#ifdef TEAMCORD_VOICE
        shareAct->setVisible(a != nullptr);
        shareAct->setChecked(a && a->sharing);
        shareAct->setIcon(a && a->sharing ? icons::get(QStringLiteral("screen"), theme::colors().dnd) : icons::get(QStringLiteral("screen")));
        shareAct->setToolTip(a && a->sharing ? tr("Stop sharing your screen") : tr("Share your screen"));
        cameraAct->setVisible(a != nullptr);
        soundboardAct->setVisible(a != nullptr);
        cameraAct->setChecked(a && a->camera);
        cameraAct->setIcon(a && a->camera ? icons::get(QStringLiteral("camera"), theme::colors().online) : icons::get(QStringLiteral("camera")));
        cameraAct->setToolTip(a && a->camera ? tr("Turn your camera off") : tr("Turn your camera on"));
#endif
    }
    for (const auto &each : accounts)
        each->pane->callStrip()->setOurCall(each->client->voiceChannel());
    if (!a) {
        voiceLabel->hide();
        return;
    }
    const Channel *c = a->store->channel(a->client->voiceChannel());
    const QString where = c ? (c->isDm() ? a->store->channelTitle(c->id) : c->name) : QString();
    QString text = tr("Joining %1...").arg(where);
#ifdef TEAMCORD_VOICE
    if (a->voice) {
        text = a->voice->statusText();
        if (a->voice->state() == VoiceConnection::State::Connected) {
            text = (a->voice->encrypted() ? tr("Voice: %1, encrypted") : tr("Voice: %1")).arg(where);
            if (a->voice->ping() >= 0)
                text += tr(", %1 ms").arg(a->voice->ping());
        }
    }
    // live: how many are watching, and who
    if (a->sharing) {
        text += tr(", live (%n watching)", nullptr, int(a->sharingViewers.size()));
        QStringList names;
        const Channel *vc = a->store->channel(a->client->voiceChannel());
        for (Snowflake v : std::as_const(a->sharingViewers))
            names << a->store->nameIn(vc ? vc->guildId : 0, v);
        voiceLabel->setToolTip(names.isEmpty() ? tr("Nobody's watching yet") : tr("Watching: %1").arg(names.join(QStringLiteral(", "))));
    } else {
        voiceLabel->setToolTip(QString());
    }
#endif
    voiceLabel->setText(text);
    voiceLabel->show();
}

void MainWindow::removeAccount(Account *a)
{
    const int at = indexOf(a);
    if (at < 0)
        return;
    // its call ends with it
    if (a->client->voiceChannel())
        a->client->leaveVoice();
#ifdef TEAMCORD_VOICE
    delete a->voice;
    a->voice = nullptr;
#endif
    // windows that belong to it go with it
    for (QDialog *d : { friends.data(), messageLog.data() })
        if (d && d->property("account").value<quintptr>() == quintptr(a))
            d->close();
    // its tabs go, the window keeps at least one of someone else's
    for (int i = tabs->count() - 1; i >= 0; --i)
        if (tabAccount(i) == a)
            tabs->removeTab(i);
    visited.removeIf([a](const auto &v) { return v.first == a; });
    visitedAt = int(visited.size()) - 1;
    closedTabs.removeIf([a](const auto &v) { return v.first == a; });
    a->client->logout();
    tokens::clear(a->key);
    QStringList keys = tokens::accounts();
    keys.removeAll(a->key);
    tokens::setAccounts(keys.isEmpty() ? QStringList { QStringLiteral("main") } : keys);
    tray->removeAccount(a->client);

    std::unique_ptr<Account> gone = std::move(accounts[size_t(at)]);
    accounts.erase(accounts.begin() + at);
    if (accounts.empty()) {
        // never none: the last one stays, logged out
        accounts.push_back(std::move(gone));
        current = nullptr;
        setCurrent(accounts.front().get());
        refreshTree();
        return;
    }
    if (current == a) {
        current = nullptr;
        setCurrent(accounts.front().get());
    }
    refreshTree();
    delete gone->area;
    gone->area = nullptr;
    gone->pane = nullptr;
    // its client may be in the middle of emitting, let it finish first
    Account *raw = gone.release();
    QTimer::singleShot(0, this, [raw] { delete raw; });
    if (tabs->count() == 0) {
        const Snowflake first = store->dmOrder.value(0);
        if (first)
            openChannel(current, first, false);
    }
}

void MainWindow::addAccount()
{
    showLogin(nullptr, {});
}

void MainWindow::browseThreads(Snowflake channelId, const QRect &besideGlobal, const QPoint &orAtGlobal)
{
    auto *browser = new ThreadBrowser(store, client, channelId, this);
    connect(browser, &ThreadBrowser::threadChosen, this, [this, a = current](Snowflake id, bool newTab) { openThread(a, id, newTab); });
    connect(browser, &ThreadBrowser::newThreadWanted, this, [this](Snowflake id) { newThread(id); });
    if (besideGlobal.isValid())
        browser->popupBeside(besideGlobal);
    else
        browser->popup(orAtGlobal);
}

void MainWindow::newThread(Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    const bool forum = c->kind == ChannelKind::Forum;
    QDialog dialog(this);
    dialog.setWindowTitle(forum ? tr("New Post in #%1").arg(c->name) : tr("New Thread in #%1").arg(c->name));
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(&dialog);
    name->setMaxLength(100); // discord's limit for a thread name
    name->setMinimumWidth(320);
    form->addRow(forum ? tr("Title") : tr("Name"), name);
    QPlainTextEdit *first = nullptr;
    QListWidget *tagList = nullptr;
    if (forum) {
        first = new QPlainTextEdit(&dialog);
        first->setFixedHeight(QFontMetrics(theme::chatFont()).lineSpacing() * 6 + 8);
        form->addRow(tr("Message"), first);
    }
    if (forum && !c->tags.isEmpty()) {
        // tags side by side, wrapping. moderated ones only for those allowed to use them
        tagList = new QListWidget(&dialog);
        tagList->setFlow(QListView::LeftToRight);
        tagList->setWrapping(true);
        tagList->setResizeMode(QListView::Adjust);
        tagList->setSpacing(2);
        tagList->setSelectionMode(QAbstractItemView::NoSelection);
        tagList->setFixedHeight(QFontMetrics(theme::uiFont()).height() * 3 + 20);
        const bool mod = client->canManageThreads(channelId);
        for (const ForumTag &t : c->tags) {
            auto *item = new QListWidgetItem(t.emoji.isEmpty() ? t.name : t.emoji + QLatin1Char(' ') + t.name, tagList);
            item->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(t.id));
            item->setCheckState(Qt::Unchecked);
            Qt::ItemFlags flags = Qt::ItemIsUserCheckable;
            if (!t.moderated || mod)
                flags |= Qt::ItemIsEnabled;
            else
                item->setToolTip(tr("Only moderators can use this tag"));
            item->setFlags(flags);
        }
        form->addRow(c->tagRequired ? tr("Tags (at least one)") : tr("Tags"), tagList);
    }
    const auto pickedTags = [tagList] {
        QList<Snowflake> out;
        for (int i = 0; tagList && i < tagList->count(); ++i)
            if (tagList->item(i)->checkState() == Qt::Checked)
                out << tagList->item(i)->data(Qt::UserRole).toULongLong();
        return out;
    };
    const bool needTag = forum && c->tagRequired && tagList;
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(forum ? tr("Post") : tr("Create"));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    // a name, for a post something to say, and the tags the forum wants (five at most, discord's limit)
    const auto check = [=] {
        const qsizetype tags = pickedTags().size();
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!name->text().trimmed().isEmpty()
                                                          && (!first || !first->toPlainText().trimmed().isEmpty())
                                                          && (!needTag || tags > 0) && tags <= 5);
    };
    connect(name, &QLineEdit::textChanged, &dialog, check);
    if (first)
        connect(first, &QPlainTextEdit::textChanged, &dialog, check);
    if (tagList)
        connect(tagList, &QListWidget::itemChanged, &dialog, check);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QPointer<MainWindow> self(this);
    client->createThread(channelId, 0, name->text(), first ? first->toPlainText().trimmed() : QString(), pickedTags(), [self](Snowflake id) {
        if (self && id)
            self->openThread(id, false);
    });
}

void MainWindow::openMessage(Snowflake channelId, Snowflake messageId)
{
    openMessage(current, channelId, messageId);
}

void MainWindow::openMessage(Account *a, Snowflake channelId, Snowflake messageId)
{
    if (!a || !a->store->channel(channelId))
        return;
    openChannel(a, channelId, false);
    pendingJump = { channelId, messageId };
    a->client->jumpTo(channelId, messageId);
}

void MainWindow::openThread(Snowflake threadId, bool newTab)
{
    openThread(current, threadId, newTab);
}

void MainWindow::openThread(Account *a, Snowflake threadId, bool newTab)
{
    if (!a)
        return;
    if (a->store->channel(threadId)) {
        openChannel(a, threadId, newTab);
        return;
    }
    QPointer<MainWindow> self(this);
    a->client->fetchThread(threadId, [self, a, threadId, newTab](bool ok) {
        if (self && ok && self->indexOf(a) >= 0)
            self->openChannel(a, threadId, newTab);
    });
}

void MainWindow::messageUser(Snowflake userId)
{
    messageUser(current, userId);
}

void MainWindow::messageUser(Account *a, Snowflake userId)
{
    if (!a)
        return;
    QPointer<MainWindow> self(this);
    a->client->openDm(userId, [self, a](Snowflake dm) {
        if (self && dm && self->indexOf(a) >= 0)
            self->openChannel(a, dm, false);
    });
}

void MainWindow::showFriends()
{
    // the window belongs to one account, a different one gets a fresh one
    if (friends && friends->property("account").value<quintptr>() != quintptr(current))
        friends->close();
    if (!friends) {
        auto *dialog = new FriendsDialog(store, client, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setProperty("account", QVariant::fromValue<quintptr>(quintptr(current)));
        if (accounts.size() > 1)
            if (const User *self = store->user(store->selfId))
                dialog->setWindowTitle(tr("Friends of %1").arg(self->shownName()));
        connect(dialog, &FriendsDialog::messageWanted, this, [this, a = current](Snowflake id) { messageUser(a, id); });
        friends = dialog;
    }
    // requests waiting: that's what you came for
    if (store->incomingRequests())
        static_cast<FriendsDialog *>(friends.data())->showPage(FriendsDialog::Pending);
    friends->show();
    friends->raise();
    friends->activateWindow();
}

void MainWindow::showMessageLog()
{
    if (messageLog && messageLog->property("account").value<quintptr>() != quintptr(current))
        messageLog->close();
    if (!messageLog) {
        auto *dialog = new MessageLogDialog(store, client, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setProperty("account", QVariant::fromValue<quintptr>(quintptr(current)));
        connect(dialog, &MessageLogDialog::messageWanted, this, [this, a = current](Snowflake c, Snowflake m) { openMessage(a, c, m); });
        messageLog = dialog;
    }
    messageLog->show();
    messageLog->raise();
    messageLog->activateWindow();
}

void MainWindow::showShortcuts()
{
    // straight from the menus and the toolbar, so it can't fall out of date
    QStringList rows;
    const std::function<void(const QList<QAction *> &, const QString &)> collect = [&](const QList<QAction *> &actions, const QString &where) {
        for (QAction *a : actions) {
            if (a->menu()) {
                collect(a->menu()->actions(), QString(a->text()).remove(QLatin1Char('&')));
                continue;
            }
            for (const QKeySequence &key : a->shortcuts())
                rows << QStringLiteral("<tr><td><b>%1</b></td><td>&nbsp;&nbsp;%2</td><td style=\"color:%3\">&nbsp;&nbsp;%4</td></tr>")
                            .arg(key.toString(QKeySequence::NativeText).toHtmlEscaped(),
                                 QString(a->text()).remove(QLatin1Char('&')).toHtmlEscaped(), theme::colors().textMuted.name(),
                                 where.toHtmlEscaped());
        }
    };
    collect(menuBar()->actions(), {});
    if (toolBar)
        collect(toolBar->actions(), tr("Toolbar"));
    rows << QStringLiteral("<tr><td><b>Esc</b></td><td>&nbsp;&nbsp;%1</td></tr>").arg(tr("Cancel a reply or edit, close suggestions"))
         << QStringLiteral("<tr><td><b>Up</b></td><td>&nbsp;&nbsp;%1</td></tr>").arg(tr("Edit your last message (in an empty box)"))
         << QStringLiteral("<tr><td><b>Tab</b></td><td>&nbsp;&nbsp;%1</td></tr>").arg(tr("Pick a suggestion while typing @, # or :"))
         << QStringLiteral("<tr><td><b>Shift+Enter</b></td><td>&nbsp;&nbsp;%1</td></tr>").arg(tr("New line (or send, with Ctrl+Enter sending)"));
    QMessageBox box(this);
    box.setWindowTitle(tr("Keyboard Shortcuts"));
    box.setTextFormat(Qt::RichText);
    box.setText(QStringLiteral("<table>%1</table>").arg(rows.join(QString())));
    box.exec();
}

void MainWindow::showPreferences()
{
    // one at a time, it isn't modal so chat stays usable while it's open
    if (preferences) {
        preferences->raise();
        preferences->activateWindow();
        return;
    }
    preferences = new PreferencesDialog(this);
    preferences->show();
}

void MainWindow::restoreLayout()
{
    QSettings s;
    if (!restoreGeometry(s.value(QStringLiteral("window/geometry")).toByteArray()))
        resize(1100, 700); // first run
    restoreState(s.value(QStringLiteral("window/state")).toByteArray());
    split->restoreState(s.value(QStringLiteral("window/split")).toByteArray());
    paneSplit = s.value(QStringLiteral("window/paneSplit")).toByteArray();
    for (const auto &a : accounts)
        a->pane->restoreSplitState(paneSplit);
    channelListAct->setChecked(s.value(QStringLiteral("view/channelList"), true).toBool());
    memberListAct->setChecked(s.value(QStringLiteral("view/memberList"), true).toBool());
}

void MainWindow::saveLayout() const
{
    QSettings s;
    s.setValue(QStringLiteral("window/geometry"), saveGeometry());
    s.setValue(QStringLiteral("window/state"), saveState());
    s.setValue(QStringLiteral("window/split"), split->saveState());
    s.setValue(QStringLiteral("window/paneSplit"), pane->splitState());
    s.setValue(QStringLiteral("view/channelList"), channelListAct->isChecked());
    s.setValue(QStringLiteral("view/memberList"), memberListAct->isChecked());
    // "account:channel", so each account gets its own back
    QStringList open;
    for (int i = 0; i < tabs->count(); ++i)
        if (const Account *a = tabAccount(i))
            open << a->key + QLatin1Char(':') + QString::number(tabChannel(i));
    s.setValue(QStringLiteral("session/tabs"), open);
    // the splits beside them, the same way
    QStringList split;
    for (const auto &acc : accounts)
        for (const QPointer<ChannelPane> &p : acc->splits)
            if (p && p->channelId())
                split << acc->key + QLatin1Char(':') + QString::number(p->channelId());
    s.setValue(QStringLiteral("session/splits"), split);
    if (current)
        s.setValue(QStringLiteral("session/current"), current->key + QLatin1Char(':') + QString::number(pane->channelId()));
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (quitting) {
        QMainWindow::closeEvent(e);
        return;
    }
    saveLayout();
    if (tray && tray->closesToTray()) {
        hide();
        e->ignore();
        return;
    }
    // the way out goes through quit(), which leaves calls first
    e->ignore();
    quit();
}

void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    // hiding from inside the state change upsets some window managers, so just after
    if (e->type() == QEvent::WindowStateChange && isMinimized() && tray)
        QTimer::singleShot(0, this, [this] {
            if (isMinimized())
                tray->minimizeToTray();
        });
}

void MainWindow::quit()
{
    if (quitting)
        return;
    quitting = true;
    saveLayout();
    hide();
    // out of the call and offline now: without this discord keeps us in the voice channel, and
    // online, until it notices the connection's gone, which can take a minute or more
    for (const auto &a : accounts)
        a->client->shutdown();
    // the goodbyes need the event loop to get out. not forever if the network's gone
    auto *wait = new QTimer(this);
    QElapsedTimer waited;
    waited.start();
    connect(wait, &QTimer::timeout, this, [this, waited] {
        bool done = true;
        for (const auto &a : accounts)
            done = done && a->client->finished();
        if (done || waited.elapsed() > 1500)
            QApplication::quit();
    });
    wait->start(25);
}

void MainWindow::setupMenus()
{
    QMenuBar *mb = menuBar();

    QMenu *file = mb->addMenu(tr("&File"));
    loginAct = file->addAction(icons::get(QStringLiteral("accounts")), tr("&Add Account..."), this, &MainWindow::addAccount);
    logoutAct = file->addAction(tr("Log &Out"), this, [this] { logout(current); });
    logoutAct->setEnabled(false);
    file->addSeparator();
    file->addAction(tr("Set Custom &Status..."), this, [this] {
        if (current && current->store->selfId)
            profiledialogs::customStatus(current->client, this);
    });
    file->addAction(tr("Edit &Profile..."), this, [this] {
        if (current && current->store->selfId)
            profiledialogs::editProfile(current->client, current->store, this);
    });
    file->addSeparator();
    // through close(), so the layout gets saved the same way as with the window button
    // explicit: the platform's standard keys for these are empty on windows
    file->addAction(tr("&Quit"), QKeySequence(Qt::CTRL | Qt::Key_Q), this, &MainWindow::quit);

    QMenu *view = mb->addMenu(tr("&View"));
    view->addAction(icons::get(QStringLiteral("search")), tr("&Go To..."), QKeySequence(Qt::CTRL | Qt::Key_K), this,
                    &MainWindow::showQuickSwitcher);
    view->addSeparator();
#ifdef TEAMCORD_VOICE
    view->addAction(icons::get(QStringLiteral("camera")), tr("Call &Video"), this, &MainWindow::openCallVideo);
#endif
    QAction *reopen = view->addAction(tr("&Reopen Closed Tab"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), this,
                                      &MainWindow::reopenClosedTab);
    connect(view, &QMenu::aboutToShow, reopen, [this, reopen] { reopen->setEnabled(!closedTabs.isEmpty()); });
    QAction *prev = view->addAction(tr("&Previous Tab"), this, [this] { nextTab(-1); });
    prev->setShortcuts({ QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageUp) });
    QAction *next = view->addAction(tr("&Next Tab"), this, [this] { nextTab(1); });
    next->setShortcuts({ QKeySequence(Qt::CTRL | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageDown) });
    view->addSeparator();
    QAction *back = view->addAction(icons::get(QStringLiteral("left")), tr("Go &Back"), QKeySequence(Qt::ALT | Qt::Key_Left), this,
                                    &MainWindow::goBack);
    QAction *forward = view->addAction(icons::get(QStringLiteral("right")), tr("Go &Forward"), QKeySequence(Qt::ALT | Qt::Key_Right),
                                       this, &MainWindow::goForward);
    connect(view, &QMenu::aboutToShow, back, [this, back, forward] {
        back->setEnabled(visitedAt > 0);
        forward->setEnabled(visitedAt + 1 < visited.size());
    });
    view->addSeparator();
    channelListAct = view->addAction(tr("&Channel List"));
    channelListAct->setCheckable(true);
    channelListAct->setChecked(true);
    channelListAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(channelListAct, &QAction::toggled, nav, &QWidget::setVisible);
    memberListAct = view->addAction(tr("&Member List"));
    memberListAct->setCheckable(true);
    memberListAct->setChecked(true);
    memberListAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_U));
    // every account's pane, so switching doesn't bring it back
    connect(memberListAct, &QAction::toggled, this, [this](bool on) {
        for (const auto &a : accounts)
            a->pane->setMemberListVisible(on);
    });
    // these two are preferences too, the menu and the dialog stay in step
    auto prefToggle = [this, view](const QString &text, Prefs::Key key) {
        QAction *a = view->addAction(text);
        a->setCheckable(true);
        a->setChecked(pref(key));
        connect(a, &QAction::toggled, this, [key](bool on) { Prefs::instance().set(key, on); });
        connect(&Prefs::instance(), &Prefs::changed, a, [a, key](Prefs::Key k) {
            if (k == key)
                a->setChecked(pref(key));
        });
    };
    prefToggle(tr("&Toolbar"), Prefs::ShowToolBar);
    prefToggle(tr("&Status Bar"), Prefs::ShowStatusBar);
    view->addSeparator();
    // zoom is the chat font size, the same one the preferences set
    const auto zoom = [](int step) {
        const int size = step ? qBound(6, prefInt(Prefs::ChatFontSize) + step, 24)
                              : Prefs::defaultValue(Prefs::ChatFontSize).toInt();
        Prefs::instance().set(Prefs::ChatFontSize, size);
    };
    view->addAction(tr("Zoom &In"), QKeySequence::ZoomIn, this, [zoom] { zoom(1); });
    view->addAction(tr("Zoom &Out"), QKeySequence::ZoomOut, this, [zoom] { zoom(-1); });
    view->addAction(tr("&Reset Zoom"), QKeySequence(Qt::CTRL | Qt::Key_0), this, [zoom] { zoom(0); });

    QMenu *server = mb->addMenu(tr("&Server"));
    serverReadAct = server->addAction(tr("Mark as &Read"), QKeySequence(Qt::SHIFT | Qt::Key_Escape), this, [this] {
        const Channel *c = store->channel(pane->channelId());
        if (c && c->guildId)
            client->markAllRead(nav->guildChannels(indexOf(current), c->guildId));
    });
    // only means something with a server channel open
    connect(server, &QMenu::aboutToShow, this, [this] {
        const Channel *c = store->channel(pane->channelId());
        serverReadAct->setEnabled(c && c->guildId);
    });
    // the rest is about the server on screen, built when the menu opens
    QAction *serverTail = server->addSeparator();
    connect(server, &QMenu::aboutToShow, this, [this, server, serverTail] {
        const QList<QAction *> all = server->actions();
        for (qsizetype i = all.indexOf(serverTail) + 1; i < all.size(); ++i) {
            server->removeAction(all.at(i));
            all.at(i)->deleteLater();
        }
        const Channel *c = store->channel(pane->channelId());
        if (c && c->guildId)
            guildactions::addServerItems(server, store, client, this, c->guildId);
        else
            server->addAction(tr("(no server open)"))->setEnabled(false);
    });

    QMenu *channel = mb->addMenu(tr("&Channel"));
    channel->addAction(tr("Mark as &Read"), QKeySequence(Qt::Key_Escape), this, [this] {
        if (pane->channelId())
            client->markRead(pane->channelId());
    });
    channel->addAction(icons::get(QStringLiteral("pin")), tr("&Pinned Messages"), this, [this] { pane->showPins(); });
    channel->addAction(icons::get(QStringLiteral("thread")), tr("&Threads"), this, [this] { pane->browseThreads(); });
    channel->addSeparator();
    channel->addAction(tr("&Close Tab"), QKeySequence(Qt::CTRL | Qt::Key_W), this, [this] { closeTab(tabs->currentIndex()); });
    channel->addAction(tr("Close All &Splits"), this, [this] {
        if (current)
            for (const QPointer<ChannelPane> &s : QList<QPointer<ChannelPane>>(current->splits))
                if (s)
                    closeSplit(current, s);
    });
    channel->addSeparator();
    // moving through the channel list without the mouse, like discord's alt+arrows
    const auto step = [this](int by, bool unread) {
        const auto [account, id] = nav->neighbour(indexOf(current), pane->channelId(), by, unread);
        if (Account *a = accountAt(account))
            openChannel(a, id, false);
    };
    channel->addAction(tr("Pre&vious Channel"), QKeySequence(Qt::ALT | Qt::Key_Up), this, [step] { step(-1, false); });
    channel->addAction(tr("Ne&xt Channel"), QKeySequence(Qt::ALT | Qt::Key_Down), this, [step] { step(1, false); });
    channel->addAction(tr("Previous &Unread Channel"), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Up), this, [step] { step(-1, true); });
    channel->addAction(tr("Next U&nread Channel"), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Down), this, [step] { step(1, true); });
    channel->addSeparator();
    channel->addAction(icons::get(QStringLiteral("search")), tr("&Search..."), QKeySequence::Find, this, [this] { pane->focusSearch(); });
    channel->addAction(icons::get(QStringLiteral("smile")), tr("&Emoji..."), QKeySequence(Qt::CTRL | Qt::Key_E), this,
                       [this] { pane->showEmojiPicker(); });

    QMenu *tools = mb->addMenu(tr("&Tools"));
    tools->addAction(icons::get(QStringLiteral("gear")), tr("&Preferences..."), QKeySequence(Qt::CTRL | Qt::Key_Comma), this,
                     &MainWindow::showPreferences);
    tools->addAction(icons::get(QStringLiteral("users")), tr("&Friends..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), this,
                     &MainWindow::showFriends);
    tools->addAction(tr("&Message Log..."), this, &MainWindow::showMessageLog);
    tools->addAction(icons::get(QStringLiteral("headphones")), tr("&Voice Settings..."), this, &MainWindow::showPreferences);

    QMenu *help = mb->addMenu(tr("&Help"));
    help->addAction(tr("&About Teamcord"), this, [this] {
        QMessageBox::about(this, tr("About Teamcord"),
                           tr("<b>Teamcord</b> 0.1<br>A small desktop chat client.<br>Licensed under the GPL v3."));
    });
    help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
    help->addAction(tr("Third-Party &Licenses..."), this, [this] { licenses::show(this); });
    help->insertAction(help->actions().value(0), new QAction(tr("&Keyboard Shortcuts"), help));
    connect(help->actions().value(0), &QAction::triggered, this, &MainWindow::showShortcuts);
    help->insertSeparator(help->actions().value(1));
}

void MainWindow::setupToolBar()
{
    const auto &c = theme::colors();
    QToolBar *tb = addToolBar(tr("Main"));
    toolBar = tb;
    tb->setObjectName(QStringLiteral("mainToolBar")); // saveState() goes by name
    tb->setMovable(false);
    tb->setIconSize(QSize(16, 16));
    tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

    // who we're logged in as, and the way out or in
    auto *accountMenu = new QMenu(this);
    connect(accountMenu, &QMenu::aboutToShow, this, [this, accountMenu] {
        accountMenu->clear();
        // each account, the one on screen ticked: picking one goes to its last tab or its dms
        auto *group = new QActionGroup(accountMenu);
        for (const auto &acct : accounts) {
            Account *a = acct.get();
            const User *me = a->store->user(a->store->selfId);
            QAction *pick = accountMenu->addAction(me ? me->shownName() : tr("Not logged in"), this, [this, a] {
                for (int i = tabs->count() - 1; i >= 0; --i)
                    if (tabAccount(i) == a) {
                        tabs->setCurrentIndex(i);
                        return;
                    }
                if (const Snowflake dm = a->store->dmOrder.value(0))
                    openChannel(a, dm, true);
                else
                    setCurrent(a);
            });
            pick->setCheckable(true);
            pick->setChecked(a == current);
            group->addAction(pick);
        }
        accountMenu->addSeparator();
        accountMenu->addAction(loginAct);
        accountMenu->addAction(logoutAct);
    });
    QAction *accounts = tb->addAction(icons::get(QStringLiteral("accounts")), tr("Account"));
    accounts->setMenu(accountMenu);
    if (auto *button = qobject_cast<QToolButton *>(tb->widgetForAction(accounts)))
        button->setPopupMode(QToolButton::InstantPopup);
    tb->addAction(icons::get(QStringLiteral("gear")), tr("Preferences"), this, &MainWindow::showPreferences);
    tb->addSeparator();

    // mute and deafen hold between calls, like discord. a build without voice says so
    QAction *mute = muteAct = tb->addAction(icons::get(QStringLiteral("mic")), tr("Mute microphone"));
    mute->setCheckable(true);
    QAction *deafen = deafenAct = tb->addAction(icons::get(QStringLiteral("headphones")), tr("Deafen"));
    deafen->setCheckable(true);
    const auto paintButtons = [mute, deafen] {
        mute->setIcon(mute->isChecked() ? icons::get(QStringLiteral("mic-off"), theme::colors().dnd) : icons::get(QStringLiteral("mic")));
        deafen->setIcon(deafen->isChecked() ? icons::get(QStringLiteral("headphones-off"), theme::colors().dnd)
                                            : icons::get(QStringLiteral("headphones")));
    };
#ifdef TEAMCORD_VOICE
    mute->setChecked(pref(Prefs::VoiceMuted));
    deafen->setChecked(pref(Prefs::VoiceDeafened));
    const auto apply = [this, mute, deafen, paintButtons] {
        Prefs::instance().set(Prefs::VoiceMuted, mute->isChecked());
        Prefs::instance().set(Prefs::VoiceDeafened, deafen->isChecked());
        paintButtons();
        if (Account *a = inCall()) {
            a->client->setVoiceMuted(mute->isChecked(), deafen->isChecked());
            if (a->voice) {
                a->voice->setMuted(mute->isChecked());
                a->voice->setDeafened(deafen->isChecked());
            }
            for (VoiceConnection *stream : std::as_const(a->streams))
                stream->setDeafened(deafen->isChecked());
        }
    };
    connect(mute, &QAction::triggered, this, [apply, mute, deafen] {
        // unmuting while deafened undeafens too, as in discord
        if (!mute->isChecked() && deafen->isChecked())
            deafen->setChecked(false);
        apply();
        sounds::play(mute->isChecked() ? sounds::Cue::Muted : sounds::Cue::Unmuted);
    });
    connect(deafen, &QAction::triggered, this, [apply, deafen] {
        apply();
        sounds::play(deafen->isChecked() ? sounds::Cue::Deafened : sounds::Cue::Undeafened);
    });
#else
    for (QAction *a : { mute, deafen }) {
        a->setEnabled(false);
        a->setToolTip(a->text() + tr(" (this build has no voice support)"));
    }
#endif
    paintButtons();
#ifdef TEAMCORD_VOICE
    // the same two from anywhere, a game in front included
    auto *hotkeys = new GlobalHotkeys(this);
    connect(hotkeys, &GlobalHotkeys::activated, this, [mute, deafen](int id) { (id == 1 ? mute : deafen)->trigger(); });
    const auto setHotkeys = [hotkeys] {
        hotkeys->set(1, QKeySequence(Prefs::instance().value(Prefs::MuteHotkey).toString(), QKeySequence::PortableText));
        hotkeys->set(2, QKeySequence(Prefs::instance().value(Prefs::DeafenHotkey).toString(), QKeySequence::PortableText));
    };
    setHotkeys();
    connect(&Prefs::instance(), &Prefs::changed, hotkeys, [setHotkeys](Prefs::Key k) {
        if (k == Prefs::MuteHotkey || k == Prefs::DeafenHotkey)
            setHotkeys();
    });
#endif
    soundboardAct = tb->addAction(icons::get(QStringLiteral("soundboard")), tr("Soundboard"));
    soundboardAct->setVisible(false);
    connect(soundboardAct, &QAction::triggered, this, &MainWindow::showSoundboard);
    cameraAct = tb->addAction(icons::get(QStringLiteral("camera")), tr("Turn your camera on"));
    cameraAct->setCheckable(true);
    cameraAct->setVisible(false);
    connect(cameraAct, &QAction::triggered, this, &MainWindow::toggleCamera);
    shareAct = tb->addAction(icons::get(QStringLiteral("screen")), tr("Share your screen"));
    shareAct->setCheckable(true);
    shareAct->setVisible(false);
    connect(shareAct, &QAction::triggered, this, &MainWindow::toggleScreenShare);
    hangupAct = tb->addAction(icons::get(QStringLiteral("hangup"), theme::colors().dnd), tr("Disconnect from voice"));
    hangupAct->setVisible(false);
    connect(hangupAct, &QAction::triggered, this, [this] {
        if (Account *a = inCall())
            joinVoice(a, 0);
    });
    tb->addSeparator();
    QAction *mentions = tb->addAction(icons::get(QStringLiteral("at")), tr("Recent mentions"));
    connect(mentions, &QAction::triggered, this, [this, tb, mentions] {
        QWidget *button = tb->widgetForAction(mentions);
        auto *list = new MessageListPopup(store, tr("Recent Mentions"), true, this);
        connect(list, &MessageListPopup::messageChosen, this, [this, a = current](Snowflake c, Snowflake m) { openMessage(a, c, m); });
        list->popup(button->mapToGlobal(QPoint(list->sizeHint().width(), button->height())));
        QPointer<MessageListPopup> guard(list);
        client->fetchMentions([guard](const QList<Message> &found, const QString &error) {
            if (!guard)
                return;
            if (!error.isEmpty())
                guard->setError(error);
            else
                guard->setMessages(found, tr("Nothing has mentioned you lately."));
        });
    });
    QAction *inbox = tb->addAction(icons::get(QStringLiteral("inbox")), tr("Unread channels"));
    inbox->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));
    inbox->setToolTip(tr("Unread channels (Ctrl+I)"));
    connect(inbox, &QAction::triggered, this, [this] {
        auto *box = QuickSwitcher::inbox(store, this);
        connect(box, &QuickSwitcher::chosen, this, [this, a = current](Snowflake id, bool newTab) { openChannel(a, id, newTab); });
        connect(box, &QuickSwitcher::markAllRead, client, &Client::markAllRead);
        box->popup();
    });
    tb->addSeparator();

    auto *status = statusBox = new QComboBox(tb);
    status->addItem(dotIcon(c.online), tr("Online"), QStringLiteral("online"));
    status->addItem(dotIcon(c.idle), tr("Idle"), QStringLiteral("idle"));
    status->addItem(dotIcon(c.dnd), tr("Do Not Disturb"), QStringLiteral("dnd"));
    status->addItem(dotIcon(c.offline), tr("Invisible"), QStringLiteral("invisible"));
    status->setToolTip(tr("Your status, on every device"));
    tb->addWidget(status);
    connect(status, &QComboBox::activated, this, [this, status](int i) { client->setStatus(status->itemData(i).toString()); });
    if (const int i = status->findData(client->status()); i >= 0)
        status->setCurrentIndex(i);

    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
}

void MainWindow::setupStatusBar()
{
    statusLeft = new QLabel(this);
    statusRight = new QLabel(this);
    statusLeft->setText(tr("Not connected"));
    statusBar()->addWidget(statusLeft, 1);
    voiceLabel = new QLabel(this);
    voiceLabel->hide();
    statusBar()->addPermanentWidget(voiceLabel);
    statusBar()->addPermanentWidget(statusRight);
    statusBar()->setSizeGripEnabled(false);
}

void MainWindow::showInPane(Account *a, Snowflake channelId)
{
    setCurrent(a);
    // the server menu's invite goes to the channel on screen
    setProperty("currentChannel", QVariant::fromValue<qulonglong>(channelId));
    // where we had read up to, before opening it marks it read
    const Channel *c = a->store->channel(channelId);
    const Snowflake readUpTo = c && c->hasUnread() ? c->lastReadId : 0;
    const bool same = a->pane->channelId() == channelId;
    a->pane->showChannel(channelId);
    if (!same)
        a->pane->messageView()->setUnreadMarker(readUpTo);
    a->client->openChannel(channelId);
    const std::pair<Account *, Snowflake> here { a, channelId };
    if (!navigating && visited.value(visitedAt) != here) {
        // a new visit drops whatever was ahead, like in a browser
        visited = visited.mid(0, visitedAt + 1);
        visited << here;
        if (visited.size() > 100)
            visited.removeFirst();
        visitedAt = int(visited.size()) - 1;
    }
    updateNavigation();
}

void MainWindow::updateNavigation()
{
    if (pane)
        pane->setNavigation(visitedAt > 0, visitedAt + 1 < visited.size());
}

void MainWindow::navigateTo(int index)
{
    // channels that went away meanwhile are skipped over
    while (index >= 0 && index < visited.size()
           && (indexOf(visited.at(index).first) < 0 || !visited.at(index).first->store->channel(visited.at(index).second))) {
        visited.removeAt(index);
        if (index <= visitedAt)
            --visitedAt;
        if (index >= visited.size())
            --index;
    }
    if (index < 0 || index >= visited.size())
        return updateNavigation();
    visitedAt = index;
    navigating = true;
    openChannel(visited.at(index).first, visited.at(index).second, false);
    navigating = false;
    updateNavigation();
}

void MainWindow::goBack()
{
    if (visitedAt > 0)
        navigateTo(visitedAt - 1);
}

void MainWindow::goForward()
{
    if (visitedAt + 1 < visited.size())
        navigateTo(visitedAt + 1);
}

void MainWindow::reopenClosedTab()
{
    while (!closedTabs.isEmpty()) {
        const auto [a, id] = closedTabs.takeLast();
        if (indexOf(a) >= 0 && a->store->channel(id)) {
            openChannel(a, id, true);
            return;
        }
    }
}

void MainWindow::showQuickSwitcher()
{
    // where we were on this account, most recent first and each once
    QList<Snowflake> recent;
    for (auto it = visited.crbegin(); it != visited.crend(); ++it)
        if (it->first == current && !recent.contains(it->second))
            recent << it->second;
    auto *switcher = new QuickSwitcher(store, recent, this);
    connect(switcher, &QuickSwitcher::chosen, this, [this, a = current](Snowflake id, bool newTab) { openChannel(a, id, newTab); });
    switcher->popup();
}

void MainWindow::nextTab(int step)
{
    if (tabs->count() > 1)
        tabs->setCurrentIndex((tabs->currentIndex() + step + tabs->count()) % tabs->count());
}

void MainWindow::startSession()
{
    // every saved account logs in, the first one made with the window
    const QStringList keys = tokens::accounts();
    for (qsizetype i = 1; i < keys.size(); ++i) {
        Account *a = makeAccount(keys.at(i));
        a->listed = true;
    }
    for (const auto &acct : accounts) {
        Account *a = acct.get();
        // for development: the first account uses this token, unsaved
        const QString env = qEnvironmentVariable("TEAMCORD_TOKEN").trimmed();
        if (a == accounts.front().get() && !env.isEmpty()) {
            a->client->login(env);
            continue;
        }
        tokens::load(a->key, this, [this, a](const QString &token) {
            if (indexOf(a) < 0)
                return;
            if (token.isEmpty()) {
                // a second account whose login is gone isn't worth asking about at startup
                if (accounts.size() > 1 && a != accounts.front().get())
                    removeAccount(a);
                else
                    showLogin(a, {});
                return;
            }
            a->tokenSaved = true;
            a->client->login(token);
        });
    }
}

void MainWindow::showLogin(Account *a, const QString &error)
{
    LoginDialog dlg(this);
    dlg.setError(error);
    if (a && accounts.size() > 1)
        dlg.setWindowTitle(tr("Log In Again"));
    else if (!a)
        dlg.setWindowTitle(tr("Add Account"));
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (!a) {
        // its own connection and pane, kept once READY shows the token works
        a = makeAccount(tokens::newAccountKey());
    } else if (a->tokenSaved) {
        // a different login replaces the remembered one
        tokens::clear(a->key);
        a->tokenSaved = false;
    }
    a->unsavedToken = dlg.remember() ? dlg.token() : QString();
    a->client->login(dlg.token());
}

void MainWindow::logout(Account *a)
{
    if (!a)
        return;
    if (accounts.size() > 1) {
        removeAccount(a);
        return;
    }
    a->client->logout();
    tokens::clear(a->key);
    a->tokenSaved = false;
    a->unsavedToken.clear();
    nav->rebuild();
    statusRight->clear();
    showLogin(a, {});
}

void MainWindow::showState(Gateway::State state)
{
    QString text;
    switch (state) {
    case Gateway::State::Offline: text = tr("Not connected"); break;
    case Gateway::State::Connecting: text = tr("Connecting..."); break;
    case Gateway::State::Identifying: text = tr("Logging in..."); break;
    case Gateway::State::Resuming: text = tr("Resuming..."); break;
    case Gateway::State::Reconnecting: text = tr("Connection lost, reconnecting..."); break;
    case Gateway::State::Connected: {
        const User *self = store->user(store->selfId);
        text = self ? tr("Connected as %1").arg(self->shownName()) : tr("Connected");
        break;
    }
    }
    statusLeft->setText(text);
    const bool online = state != Gateway::State::Offline;
    logoutAct->setEnabled(online || accounts.size() > 1);
    if (!online)
        statusRight->clear();
}

Snowflake MainWindow::tabChannel(int index) const
{
    return tabs->tabData(index).toList().value(1).toULongLong();
}

MainWindow::Account *MainWindow::tabAccount(int index) const
{
    const quintptr p = tabs->tabData(index).toList().value(0).value<quintptr>();
    for (const auto &a : accounts)
        if (quintptr(a.get()) == p)
            return a.get();
    return nullptr;
}

int MainWindow::tabFor(const Account *a, Snowflake channelId) const
{
    for (int i = 0; i < tabs->count(); ++i)
        if (tabChannel(i) == channelId && tabAccount(i) == a)
            return i;
    return -1;
}

void MainWindow::setTab(int index, Account *a, Snowflake channelId)
{
    const Store *st = a->store;
    const Channel *c = st->channel(channelId);
    if (!c)
        return;
    tabs->setTabData(index, QVariantList { QVariant::fromValue<quintptr>(quintptr(a)), QVariant::fromValue<qulonglong>(channelId) });
    tabs->setTabText(index, st->channelTitle(channelId));
    const bool dm = c->kind == ChannelKind::Dm || c->kind == ChannelKind::GroupDm;
    if (dm && c->kind == ChannelKind::Dm && !c->recipients.isEmpty())
        tabs->setTabIcon(index, QIcon(avatars::user(*st, c->recipients.first(), 14, devicePixelRatio())));
    else if (dm)
        tabs->setTabIcon(index, icons::get(QStringLiteral("users"), theme::colors().textDim));
    else
        tabs->setTabIcon(index, QIcon(avatars::guild(*st, c->guildId, 14, devicePixelRatio())));
    QString where = c->guildId ? st->guilds.value(c->guildId).name : tr("Direct Messages");
    // with several accounts, whose tab it is
    if (accounts.size() > 1)
        if (const User *self = st->user(st->selfId))
            where += QStringLiteral("\n") + tr("as %1").arg(self->shownName());
    tabs->setTabToolTip(index, where);
}

void MainWindow::openChannel(Snowflake channelId, bool newTab)
{
    openChannel(current, channelId, newTab);
}

void MainWindow::openChannel(Account *a, Snowflake channelId, bool newTab)
{
    if (!a)
        return;
    // a forum has no messages of its own, only posts
    if (const Channel *c = a->store->channel(channelId); c && c->kind == ChannelKind::Forum) {
        setCurrent(a);
        const QRect r = pane->rect();
        browseThreads(channelId, {}, pane->mapToGlobal(QPoint(r.center().x() + 160, r.top() + 40)));
        return;
    }
    const int existing = tabFor(a, channelId);
    if (existing >= 0) {
        tabs->setCurrentIndex(existing);
        return;
    }

    if (newTab || tabs->count() == 0) {
        const int i = addTabFor(a, channelId);
        tabs->setCurrentIndex(i);
        if (i == 0)
            showInPane(a, channelId); // currentChanged doesn't fire for the first tab
        return;
    }

    const int cur = tabs->currentIndex();
    setTab(cur, a, channelId);
    showInPane(a, channelId);
    nav->selectChannel(indexOf(a), channelId);
}

int MainWindow::addTabFor(Account *a, Snowflake channelId)
{
    const int i = tabs->addTab(QString());
    setTab(i, a, channelId);

    auto *close = new QToolButton(tabs);
    close->setIcon(icons::get(QStringLiteral("close"), theme::colors().textDim));
    close->setIconSize(QSize(10, 10));
    close->setAutoRaise(true);
    close->setFixedSize(16, 16);
    close->setToolTip(tr("Close tab"));
    close->setVisible(pref(Prefs::TabCloseButtons));
    tabs->setTabButton(i, QTabBar::RightSide, close);
    connect(close, &QToolButton::clicked, this, [this, close] {
        for (int t = 0; t < tabs->count(); ++t)
            if (tabs->tabButton(t, QTabBar::RightSide) == close) {
                closeTab(t);
                return;
            }
    });
    return i;
}

void MainWindow::restoreTabs(Account *a)
{
    if (std::exchange(a->tabsRestored, true) || !pref(Prefs::RestoreTabs))
        return;
    QSettings s;
    // "account:channel", or a bare channel from before there were several accounts
    const QStringList ids = s.value(QStringLiteral("session/tabs")).toStringList();
    const QString front = s.value(QStringLiteral("session/current")).toString();
    const auto mine = [a](const QString &entry) -> Snowflake {
        const qsizetype colon = entry.indexOf(QLatin1Char(':'));
        const QString key = colon < 0 ? QStringLiteral("main") : entry.left(colon);
        return key == a->key ? entry.mid(colon + 1).toULongLong() : 0;
    };
    // only the one in front loads, the others when they're switched to
    for (const QString &entry : ids) {
        const Channel *c = a->store->channel(mine(entry));
        if (c && c->kind != ChannelKind::Forum && c->kind != ChannelKind::Voice && c->kind != ChannelKind::Category
            && tabFor(a, c->id) < 0)
            addTabFor(a, c->id);
    }
    if (const int i = tabFor(a, mine(front)); i >= 0 && i != tabs->currentIndex())
        tabs->setCurrentIndex(i);
    for (const QString &entry : s.value(QStringLiteral("session/splits")).toStringList())
        if (const Channel *c = a->store->channel(mine(entry)); c && c->kind != ChannelKind::Voice && c->kind != ChannelKind::Category)
            openSplit(a, c->id, false);
}

void MainWindow::applyWindowPrefs()
{
    for (int i = 0; i < tabs->count(); ++i)
        if (QWidget *b = tabs->tabButton(i, QTabBar::RightSide))
            b->setVisible(pref(Prefs::TabCloseButtons));
    tabs->setStyleSheet(pref(Prefs::HighlightActiveTab)
                            ? QStringLiteral("QTabBar::tab:selected { border-top: 2px solid %1; font-weight: bold; }")
                                  .arg(theme::colors().link.name())
                            : QString());
    statusBar()->setVisible(pref(Prefs::ShowStatusBar));
    if (toolBar)
        toolBar->setVisible(pref(Prefs::ShowToolBar));
}

bool MainWindow::eventFilter(QObject *watched, QEvent *e)
{
    // middle click on a tab closes it, like in a browser
    if (watched == tabs && e->type() == QEvent::MouseButtonRelease && pref(Prefs::MiddleClickClosesTab)) {
        auto *me = static_cast<QMouseEvent *>(e);
        if (me->button() == Qt::MiddleButton) {
            closeTab(tabs->tabAt(me->position().toPoint()));
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, e);
}

void MainWindow::syncTabs()
{
    for (int i = tabs->count() - 1; i >= 0; --i) {
        Account *a = tabAccount(i);
        const Snowflake id = tabChannel(i);
        if (a && a->store->channel(id)) {
            setTab(i, a, id);
        } else if (tabs->count() > 1) {
            closeTab(i);
        } else if (a) {
            // the last tab went away with its channel, put something that exists in it
            const Store *st = a->store;
            Snowflake fallback = st->dmOrder.value(0);
            for (Snowflake gid : std::as_const(st->guildOrder)) {
                if (fallback)
                    break;
                for (Snowflake cid : st->guilds.value(gid).channels) {
                    const Channel *c = st->channel(cid);
                    if (c && c->isText() && !c->hidden) {
                        fallback = cid;
                        break;
                    }
                }
            }
            if (fallback) {
                setTab(i, a, fallback);
                showInPane(a, fallback);
                nav->selectChannel(indexOf(a), fallback);
            }
        }
    }
    if (const Channel *c = store->channel(pane->channelId())) {
        pane->refreshHeader();
        nav->selectChannel(indexOf(current), c->id);
    }
}

void MainWindow::closeTab(int index)
{
    if (index < 0 || tabs->count() <= 1)
        return;
    closedTabs << std::pair { tabAccount(index), tabChannel(index) };
    if (closedTabs.size() > 25)
        closedTabs.removeFirst();
    tabs->removeTab(index);
}

} // namespace tc
