#include "ui/MainWindow.h"

#include "net/Client.h"
#include "net/ImageCache.h"
#include "net/TokenStore.h"
#include "ui/Avatars.h"
#include "ui/ChannelPane.h"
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
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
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
    nav->rebuild();

    // tab icons are pixmaps taken once, set them again when an avatar arrives
    if (ImageCache *images = avatars::imageCache()) {
        connect(images, &ImageCache::loaded, this, [this] {
            for (int i = 0; i < tabs->count(); ++i)
                setTab(i, tabs->tabData(i).toULongLong());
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

    pane = new ChannelPane(store, right);
    rl->addWidget(pane, 1);

    split->addWidget(nav);
    split->addWidget(right);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({ 210, 1000 });
    setCentralWidget(split);

    setupMenus();
    setupToolBar();
    setupStatusBar();

    connect(client, &Client::stateChanged, this, &MainWindow::showState);
    connect(client, &Client::latencyChanged, this,
            [this](int ms) { statusRight->setText(tr("%1 ms").arg(ms)); });
    connect(client, &Client::ready, this, [this] {
        if (!unsavedToken.isEmpty()) {
            tokens::save(unsavedToken, this, [this](const QString &error) {
                tokenIsSaved = error.isEmpty();
                if (!error.isEmpty())
                    statusBar()->showMessage(tr("Couldn't save the login: %1").arg(error), 10000);
            });
            unsavedToken.clear();
        }
        nav->rebuild();
        restoreTabs();
        // after a reconnect: servers or channels may be gone, tabs follow
        syncTabs();
        showState(this->client->state());
    });
    connect(client, &Client::structureChanged, this, [this] {
        nav->rebuild();
        syncTabs();
    });
    connect(client, &Client::historyLoaded, this, [this](Snowflake channelId) {
        if (pane->channelId() == channelId)
            pane->reloadMessages();
    });
    connect(client, &Client::olderLoaded, this, [this](Snowflake channelId) {
        if (pane->channelId() == channelId)
            pane->messageView()->olderLoaded();
    });
    connect(pane->messageView(), &MessageView::reactionClicked, this, [this](Snowflake messageId, int index) {
        this->client->toggleReaction(pane->channelId(), messageId, index);
    });
    connect(pane->messageView(), &MessageView::olderWanted, this,
            [this] { this->client->loadOlder(pane->channelId()); });
    connect(client, &Client::messageAdded, this, [this](Snowflake channelId, Snowflake id) {
        if (pane->channelId() == channelId)
            pane->messageView()->messageAdded(id);
    });
    connect(client, &Client::messageChanged, this, [this](Snowflake channelId, Snowflake id) {
        if (pane->channelId() == channelId)
            pane->messageView()->messageChanged(id);
    });
    connect(client, &Client::messageRemoved, this, [this](Snowflake channelId, Snowflake id) {
        if (pane->channelId() == channelId)
            pane->messageView()->messageRemoved(id);
    });
    connect(client, &Client::channelStateChanged, nav, &NavTree::updateChannel);
    connect(pane, &ChannelPane::sendRequested, client, &Client::sendMessage);
    connect(pane, &ChannelPane::editRequested, client, &Client::editMessage);
    connect(pane, &ChannelPane::typingStarted, client, &Client::startedTyping);
    connect(client, &Client::typingChanged, this, [this](Snowflake channelId) {
        if (pane->channelId() == channelId)
            pane->setTyping(this->store->typingNames(channelId));
    });
    connect(pane->messageView(), &MessageView::messageMenuRequested, this, [this](Snowflake id, const QPoint &pos) {
        messagemenu::show(this->client, this->store, pane, id, pos, this);
    });
    connect(client, &Client::requestFailed, this, [this](const QString &message) {
        statusBar()->showMessage(message, 10000);
    });
    // messages arriving while the window is in the background stay unread
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        this->client->setWindowActive(state == Qt::ApplicationActive);
    });
    connect(client, &Client::membersChanged, this, [this](Snowflake guildId) {
        const Channel *c = this->store->channel(pane->channelId());
        if (c && c->guildId == guildId) {
            pane->refreshMessages();
            pane->refreshMembers();
        }
    });
    connect(client, &Client::memberListChanged, this, [this](Snowflake guildId) {
        const Channel *c = this->store->channel(pane->channelId());
        if (c && c->guildId == guildId)
            pane->refreshMembers();
    });
    connect(client, &Client::presenceChanged, this, [this](Snowflake userId) {
        nav->updatePresence(userId);
        pane->refreshMembers();
    });
    connect(client, &Client::voiceChanged, nav, &NavTree::updateVoice);
    connect(client, &Client::loginFailed, this, [this](const QString &reason) {
        if (tokenIsSaved) {
            tokens::clear();
            tokenIsSaved = false;
        }
        // not from inside the gateway's signal, the dialog runs its own event loop
        QTimer::singleShot(0, this, [this, reason] { showLogin(reason); });
    });

    // with "open in new tab" a click makes a tab and a middle click doesn't, the other way round
    connect(nav, &NavTree::channelActivated, this,
            [this](Snowflake id, bool newTab) { openChannel(id, newTab != pref(Prefs::OpenInNewTab)); });
    connect(nav, &NavTree::markReadRequested, client, &Client::markAllRead);
    connect(nav, &NavTree::friendsActivated, this, &MainWindow::showFriends);
    connect(client, &Client::relationshipsChanged, nav, &NavTree::updateFriends);
    connect(client, &Client::relationshipsChanged, this, [this] { pane->refreshMessages(); });
    connect(pane, &ChannelPane::memberRowsWanted, client, &Client::requestMemberRows);
    connect(pane, &ChannelPane::threadOpenRequested, this, &MainWindow::openThread);
    connect(pane, &ChannelPane::backRequested, this, &MainWindow::goBack);
    connect(pane->messageView(), &MessageView::replyClicked, this,
            [this](Snowflake messageId) { openMessage(pane->channelId(), messageId); });
    connect(pane, &ChannelPane::userCardWanted, this, [this](Snowflake userId, const QPoint &pos, bool leftOfPos) {
        const Channel *c = this->store->channel(pane->channelId());
        auto *card = new UserCard(this->store, this->client, userId, c ? c->guildId : 0, this);
        connect(card, &UserCard::mentionWanted, pane, &ChannelPane::insertMention);
        connect(card, &UserCard::messageWanted, this, &MainWindow::messageUser);
        card->adjustSize();
        // from the member list it opens to the left of it, from chat at the click
        card->popup(leftOfPos ? pos - QPoint(card->width() + 4, 0) : pos);
    });
    connect(pane, &ChannelPane::searchWanted, this, [this](Snowflake channelId, const QString &query, const QPoint &pos) {
        auto *list = new MessageListPopup(this->store, tr("Searching for \"%1\"...").arg(query), true, this);
        connect(list, &MessageListPopup::messageChosen, this, &MainWindow::openMessage);
        list->popup(pos);
        QPointer<MessageListPopup> guard(list);
        // pages of 25, the popup asks for the next one
        auto shown = std::make_shared<int>(0);
        auto fetch = std::make_shared<std::function<void()>>();
        *fetch = [this, guard, channelId, query, shown, fetch] {
            this->client->searchMessages(channelId, query, *shown, [guard, query, shown](const Client::SearchResult &r) {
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
    connect(pane, &ChannelPane::pinsWanted, this, [this](Snowflake channelId, const QPoint &pos) {
        auto *list = new MessageListPopup(this->store, tr("Pinned in %1").arg(this->store->channelTitle(channelId)), false, this);
        connect(list, &MessageListPopup::messageChosen, this, &MainWindow::openMessage);
        list->popup(pos);
        QPointer<MessageListPopup> guard(list);
        this->client->fetchPins(channelId, [guard](const QList<Message> &pins, const QString &error) {
            if (!guard)
                return;
            if (!error.isEmpty())
                guard->setError(error);
            else
                guard->setMessages(pins, tr("Nothing is pinned here."));
        });
    });
    connect(pane->messageView(), &MessageView::presentWanted, this, [this] { this->client->jumpToPresent(pane->channelId()); });
    connect(client, &Client::jumped, this, [this](Snowflake channelId, Snowflake messageId) {
        if (pendingJump != std::pair { channelId, messageId } || pane->channelId() != channelId)
            return;
        pendingJump = { 0, 0 };
        pane->messageView()->scrollToMessage(messageId);
    });
    connect(pane, &ChannelPane::forwardRequested, this, &MainWindow::goForward);
    connect(pane, &ChannelPane::joinThreadRequested, client, [this](Snowflake id) { this->client->setThreadJoined(id, true); });
    connect(nav, &NavTree::leaveThreadRequested, client, [this](Snowflake id) { this->client->setThreadJoined(id, false); });
    connect(pane->messageView(), &MessageView::threadClicked, this, &MainWindow::openThread);
    connect(pane->messageView(), &MessageView::markUnreadRequested, this, [this](Snowflake messageId) {
        if (const Snowflake readUpTo = this->client->markUnread(pane->channelId(), messageId))
            pane->messageView()->setUnreadMarker(readUpTo);
    });
    connect(pane->messageView(), &MessageView::linkToChannel, this, [this](Snowflake channelId, Snowflake messageId) {
        if (messageId)
            openMessage(channelId, messageId);
        else if (this->store->channel(channelId))
            openChannel(channelId, false);
        else
            openThread(channelId, false); // a thread we haven't seen yet
    });
    connect(pane->messageView(), &MessageView::imageClicked, this, [this](Snowflake messageId, int index) {
        const Message *m = this->store->message(pane->channelId(), messageId);
        const QList<ViewImage> list = m ? viewImages(*m) : QList<ViewImage>();
        if (index >= 0 && index < list.size())
            new ImageViewer(list, index, this);
    });
    connect(pane, &ChannelPane::threadsWanted, this,
            [this](Snowflake channelId, const QPoint &pos) { browseThreads(channelId, {}, pos); });
    connect(nav, &NavTree::forumActivated, this,
            [this](Snowflake forumId, const QRect &item) { browseThreads(forumId, item, {}); });
    connect(tabs, &QTabBar::currentChanged, this, [this](int i) {
        if (i < 0)
            return;
        const Snowflake id = tabs->tabData(i).toULongLong();
        showInPane(id);
        nav->selectChannel(id);
        const Channel *c = this->store->channel(id);
        const QString where = c && c->guildId ? this->store->guilds.value(c->guildId).name : tr("Direct Messages");
        setWindowTitle(QStringLiteral("%1 - %2 - Teamcord").arg(this->store->channelTitle(id), where));
    });
    connect(pane, &ChannelPane::memberListToggled, this, [this](bool on) {
        if (memberListAct)
            memberListAct->setChecked(on);
    });
    connect(client, &Client::notableMessage, this, [this](const Message &) {
        if (pref(Prefs::FlashTaskbar) && !isActiveWindow())
            QApplication::alert(this);
    });
    tabs->installEventFilter(this);
    tray = new Tray(this, store, client);
    nav->extendMenu = [this](QMenu *menu, int kind, Snowflake id) {
        if (kind == NavTree::Server)
            guildactions::addServerItems(menu, this->store, this->client, this, id);
        else
            guildactions::addChannelItems(menu, this->store, this->client, id, this);
    };
    new IdleWatcher(client, this);
    restoreLayout();
    applyWindowPrefs();
    connect(&Prefs::instance(), &Prefs::changed, this, &MainWindow::applyWindowPrefs);
}

void MainWindow::browseThreads(Snowflake channelId, const QRect &besideGlobal, const QPoint &orAtGlobal)
{
    auto *browser = new ThreadBrowser(store, client, channelId, this);
    connect(browser, &ThreadBrowser::threadChosen, this, &MainWindow::openThread);
    connect(browser, &ThreadBrowser::newThreadWanted, this, &MainWindow::newThread);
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
    if (!store->channel(channelId))
        return;
    openChannel(channelId, false);
    pendingJump = { channelId, messageId };
    client->jumpTo(channelId, messageId);
}

void MainWindow::openThread(Snowflake threadId, bool newTab)
{
    if (store->channel(threadId)) {
        openChannel(threadId, newTab);
        return;
    }
    QPointer<MainWindow> self(this);
    client->fetchThread(threadId, [self, threadId, newTab](bool ok) {
        if (self && ok)
            self->openChannel(threadId, newTab);
    });
}

void MainWindow::messageUser(Snowflake userId)
{
    QPointer<MainWindow> self(this);
    client->openDm(userId, [self](Snowflake dm) {
        if (self && dm)
            self->openChannel(dm, false);
    });
}

void MainWindow::showFriends()
{
    if (!friends) {
        auto *dialog = new FriendsDialog(store, client, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &FriendsDialog::messageWanted, this, &MainWindow::messageUser);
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
    if (!messageLog) {
        auto *dialog = new MessageLogDialog(store, client, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &MessageLogDialog::messageWanted, this, &MainWindow::openMessage);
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
    pane->restoreSplitState(s.value(QStringLiteral("window/paneSplit")).toByteArray());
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
    QStringList open;
    for (int i = 0; i < tabs->count(); ++i)
        open << QString::number(tabs->tabData(i).toULongLong());
    s.setValue(QStringLiteral("session/tabs"), open);
    s.setValue(QStringLiteral("session/current"), QString::number(pane->channelId()));
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    saveLayout();
    if (!quitting && tray && tray->closesToTray()) {
        hide();
        e->ignore();
        return;
    }
    QMainWindow::closeEvent(e);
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
    quitting = true;
    close();
    QApplication::quit();
}

void MainWindow::setupMenus()
{
    QMenuBar *mb = menuBar();

    QMenu *file = mb->addMenu(tr("&File"));
    loginAct = file->addAction(icons::get(QStringLiteral("accounts")), tr("&Log In..."), this,
                               [this] { showLogin({}); });
    logoutAct = file->addAction(tr("Log &Out"), this, &MainWindow::logout);
    logoutAct->setEnabled(false);
    file->addSeparator();
    // through close(), so the layout gets saved the same way as with the window button
    // explicit: the platform's standard keys for these are empty on windows
    file->addAction(tr("&Quit"), QKeySequence(Qt::CTRL | Qt::Key_Q), this, &MainWindow::quit);

    QMenu *view = mb->addMenu(tr("&View"));
    view->addAction(icons::get(QStringLiteral("search")), tr("&Go To..."), QKeySequence(Qt::CTRL | Qt::Key_K), this,
                    &MainWindow::showQuickSwitcher);
    view->addSeparator();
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
    connect(memberListAct, &QAction::toggled, pane, &ChannelPane::setMemberListVisible);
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
            client->markAllRead(nav->guildChannels(c->guildId));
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
    channel->addSeparator();
    // moving through the channel list without the mouse, like discord's alt+arrows
    const auto step = [this](int by, bool unread) {
        if (const Snowflake id = nav->neighbour(pane->channelId(), by, unread))
            openChannel(id, false);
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
    tools->addAction(tr("&Voice Settings... (voice isn't supported yet)"))->setEnabled(false);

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
        const User *me = store->user(store->selfId);
        accountMenu->addAction(me ? tr("Logged in as %1").arg(me->shownName()) : tr("Not logged in"))->setEnabled(false);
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

    // voice isn't in yet, the buttons say so instead of doing nothing
    QAction *mute = tb->addAction(icons::get(QStringLiteral("mic")), tr("Mute microphone (voice isn't supported yet)"));
    mute->setEnabled(false);
    mute->setCheckable(true);
    connect(mute, &QAction::toggled, this, [mute](bool on) {
        mute->setIcon(on ? icons::get(QStringLiteral("mic-off"), theme::colors().dnd) : icons::get(QStringLiteral("mic")));
    });
    QAction *deafen = tb->addAction(icons::get(QStringLiteral("headphones")), tr("Deafen (voice isn't supported yet)"));
    deafen->setEnabled(false);
    deafen->setCheckable(true);
    connect(deafen, &QAction::toggled, this, [deafen](bool on) {
        deafen->setIcon(on ? icons::get(QStringLiteral("headphones-off"), theme::colors().dnd)
                           : icons::get(QStringLiteral("headphones")));
    });
    tb->addSeparator();
    QAction *mentions = tb->addAction(icons::get(QStringLiteral("at")), tr("Recent mentions"));
    connect(mentions, &QAction::triggered, this, [this, tb, mentions] {
        QWidget *button = tb->widgetForAction(mentions);
        auto *list = new MessageListPopup(store, tr("Recent Mentions"), true, this);
        connect(list, &MessageListPopup::messageChosen, this, &MainWindow::openMessage);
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
        connect(box, &QuickSwitcher::chosen, this, &MainWindow::openChannel);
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
    // set here or elsewhere, the box shows it
    connect(client, &Client::statusChanged, status, [status](const QString &s) {
        const int i = status->findData(s);
        if (i >= 0)
            status->setCurrentIndex(i);
    });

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
    statusBar()->addPermanentWidget(statusRight);
    statusBar()->setSizeGripEnabled(false);
}

void MainWindow::showInPane(Snowflake channelId)
{
    // the server menu's invite goes to the channel on screen
    setProperty("currentChannel", QVariant::fromValue<qulonglong>(channelId));
    // where we had read up to, before opening it marks it read
    const Channel *c = store->channel(channelId);
    const Snowflake readUpTo = c && c->hasUnread() ? c->lastReadId : 0;
    const bool same = pane->channelId() == channelId;
    pane->showChannel(channelId);
    if (!same)
        pane->messageView()->setUnreadMarker(readUpTo);
    client->openChannel(channelId);
    if (!navigating && visited.value(visitedAt) != channelId) {
        // a new visit drops whatever was ahead, like in a browser
        visited = visited.mid(0, visitedAt + 1);
        visited << channelId;
        if (visited.size() > 100)
            visited.removeFirst();
        visitedAt = int(visited.size()) - 1;
    }
    updateNavigation();
}

void MainWindow::updateNavigation()
{
    pane->setNavigation(visitedAt > 0, visitedAt + 1 < visited.size());
}

void MainWindow::navigateTo(int index)
{
    // channels that went away meanwhile are skipped over
    while (index >= 0 && index < visited.size() && !store->channel(visited.at(index))) {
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
    openChannel(visited.at(index), false);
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
        const Snowflake id = closedTabs.takeLast();
        if (store->channel(id)) {
            openChannel(id, true);
            return;
        }
    }
}

void MainWindow::showQuickSwitcher()
{
    // where we were, most recent first and each once
    QList<Snowflake> recent;
    for (auto it = visited.crbegin(); it != visited.crend(); ++it)
        if (!recent.contains(*it))
            recent << *it;
    auto *switcher = new QuickSwitcher(store, recent, this);
    connect(switcher, &QuickSwitcher::chosen, this, &MainWindow::openChannel);
    switcher->popup();
}

void MainWindow::nextTab(int step)
{
    if (tabs->count() > 1)
        tabs->setCurrentIndex((tabs->currentIndex() + step + tabs->count()) % tabs->count());
}

void MainWindow::startSession()
{
    // for development: use this token, don't save it
    const QString env = qEnvironmentVariable("TEAMCORD_TOKEN").trimmed();
    if (!env.isEmpty()) {
        client->login(env);
        return;
    }
    tokens::load(this, [this](const QString &token) {
        if (token.isEmpty()) {
            showLogin({});
            return;
        }
        tokenIsSaved = true;
        client->login(token);
    });
}

void MainWindow::showLogin(const QString &error)
{
    LoginDialog dlg(this);
    dlg.setError(error);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (tokenIsSaved) {
        // a different account replaces the remembered one
        tokens::clear();
        tokenIsSaved = false;
    }
    unsavedToken = dlg.remember() ? dlg.token() : QString();
    client->login(dlg.token());
}

void MainWindow::logout()
{
    client->logout();
    tokens::clear();
    tokenIsSaved = false;
    unsavedToken.clear();
    nav->rebuild();
    statusRight->clear();
    showLogin({});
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
    logoutAct->setEnabled(online);
    if (!online)
        statusRight->clear();
}

int MainWindow::tabFor(Snowflake channelId) const
{
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->tabData(i).toULongLong() == channelId)
            return i;
    return -1;
}

void MainWindow::setTab(int index, Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    tabs->setTabData(index, QVariant::fromValue<qulonglong>(channelId));
    tabs->setTabText(index, store->channelTitle(channelId));
    const bool dm = c->kind == ChannelKind::Dm || c->kind == ChannelKind::GroupDm;
    if (dm && c->kind == ChannelKind::Dm && !c->recipients.isEmpty())
        tabs->setTabIcon(index, QIcon(avatars::user(*store, c->recipients.first(), 14, devicePixelRatio())));
    else if (dm)
        tabs->setTabIcon(index, icons::get(QStringLiteral("users"), theme::colors().textDim));
    else
        tabs->setTabIcon(index, QIcon(avatars::guild(*store, c->guildId, 14, devicePixelRatio())));
    tabs->setTabToolTip(index, c->guildId ? store->guilds.value(c->guildId).name : tr("Direct Messages"));
}

void MainWindow::openChannel(Snowflake channelId, bool newTab)
{
    // a forum has no messages of its own, only posts
    if (const Channel *c = store->channel(channelId); c && c->kind == ChannelKind::Forum) {
        const QRect r = pane->rect();
        browseThreads(channelId, {}, pane->mapToGlobal(QPoint(r.center().x() + 160, r.top() + 40)));
        return;
    }
    const int existing = tabFor(channelId);
    if (existing >= 0) {
        tabs->setCurrentIndex(existing);
        return;
    }

    if (newTab || tabs->count() == 0) {
        const int i = addTabFor(channelId);
        tabs->setCurrentIndex(i);
        if (i == 0)
            showInPane(channelId); // currentChanged doesn't fire for the first tab
        return;
    }

    const int cur = tabs->currentIndex();
    setTab(cur, channelId);
    showInPane(channelId);
    nav->selectChannel(channelId);
}

int MainWindow::addTabFor(Snowflake channelId)
{
    const int i = tabs->addTab(QString());
    setTab(i, channelId);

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

void MainWindow::restoreTabs()
{
    if (std::exchange(tabsRestored, true) || tabs->count() || !pref(Prefs::RestoreTabs))
        return;
    QSettings s;
    const QStringList ids = s.value(QStringLiteral("session/tabs")).toStringList();
    const Snowflake current = s.value(QStringLiteral("session/current")).toULongLong();
    // only the one in front loads, the others when they're switched to
    for (const QString &id : ids) {
        const Channel *c = store->channel(id.toULongLong());
        if (c && c->kind != ChannelKind::Forum && c->kind != ChannelKind::Voice && c->kind != ChannelKind::Category
            && tabFor(c->id) < 0)
            addTabFor(c->id);
    }
    if (const int i = tabFor(current); i > 0)
        tabs->setCurrentIndex(i);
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
        const Snowflake id = tabs->tabData(i).toULongLong();
        if (store->channel(id)) {
            setTab(i, id);
        } else if (tabs->count() > 1) {
            closeTab(i);
        } else {
            // the last tab went away with its channel, put something that exists in it
            Snowflake fallback = store->dmOrder.value(0);
            for (Snowflake gid : std::as_const(store->guildOrder)) {
                if (fallback)
                    break;
                for (Snowflake cid : store->guilds.value(gid).channels) {
                    const Channel *c = store->channel(cid);
                    if (c && c->isText() && !c->hidden) {
                        fallback = cid;
                        break;
                    }
                }
            }
            if (fallback) {
                setTab(i, fallback);
                showInPane(fallback);
                nav->selectChannel(fallback);
            }
        }
    }
    if (const Channel *c = store->channel(pane->channelId())) {
        pane->refreshHeader();
        nav->selectChannel(c->id);
    }
}

void MainWindow::closeTab(int index)
{
    if (index < 0 || tabs->count() <= 1)
        return;
    closedTabs << tabs->tabData(index).toULongLong();
    if (closedTabs.size() > 25)
        closedTabs.removeFirst();
    tabs->removeTab(index);
}

} // namespace tc
