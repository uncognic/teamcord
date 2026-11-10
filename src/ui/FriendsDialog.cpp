#include "ui/FriendsDialog.h"

#include "net/Client.h"
#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Theme.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace tc {

namespace {

constexpr int AvatarSize = 32;
constexpr int IdRole = Qt::UserRole + 1;

QString presenceText(Presence p)
{
    switch (p) {
    case Presence::Online: return FriendsDialog::tr("Online");
    case Presence::Idle: return FriendsDialog::tr("Idle");
    case Presence::Dnd: return FriendsDialog::tr("Do Not Disturb");
    case Presence::Offline: break;
    }
    return FriendsDialog::tr("Offline");
}

QColor presenceColor(Presence p)
{
    const auto &c = theme::colors();
    switch (p) {
    case Presence::Online: return c.online;
    case Presence::Idle: return c.idle;
    case Presence::Dnd: return c.dnd;
    case Presence::Offline: break;
    }
    return c.offline;
}

// the avatar with a status dot in its corner
QIcon avatarIcon(const Store &store, Snowflake userId, bool dot, qreal dpr)
{
    QPixmap pm = avatars::user(store, userId, AvatarSize, dpr);
    if (!dot)
        return QIcon(pm);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const User *u = store.user(userId);
    p.setPen(QPen(theme::colors().sidebar, 2));
    p.setBrush(presenceColor(u ? u->presence : Presence::Offline));
    p.drawEllipse(QRectF(AvatarSize - 11, AvatarSize - 11, 10, 10));
    return QIcon(pm);
}

} // namespace

FriendsDialog::FriendsDialog(const Store *store, Client *client, QWidget *parent)
    : QDialog(parent), store(store), client(client)
{
    setWindowTitle(tr("Friends"));
    resize(420, 520);
    const auto &c = theme::colors();
    auto *root = new QVBoxLayout(this);

    // add someone by their username
    auto *addRow = new QHBoxLayout;
    addBox = new QLineEdit(this);
    addBox->setPlaceholderText(tr("Add a friend by their username"));
    addBtn = new QPushButton(tr("Send Request"), this);
    addBtn->setEnabled(false);
    addRow->addWidget(addBox, 1);
    addRow->addWidget(addBtn);
    root->addLayout(addRow);
    addResult = new QLabel(this);
    addResult->setFont(theme::smallFont());
    addResult->setWordWrap(true);
    addResult->hide();
    root->addWidget(addResult);
    connect(addBox, &QLineEdit::textChanged, this, [this](const QString &text) {
        addBtn->setEnabled(!text.trimmed().isEmpty());
        addResult->hide();
    });
    const auto send = [this] {
        const QString name = addBox->text().trimmed();
        if (name.isEmpty())
            return;
        addBtn->setEnabled(false);
        QPointer<FriendsDialog> self(this);
        this->client->sendFriendRequest(name, [self, name](bool ok, const QString &error) {
            if (!self)
                return;
            const auto &c = theme::colors();
            self->addResult->setStyleSheet(QStringLiteral("color: %1;").arg((ok ? c.online : c.dnd).name()));
            self->addResult->setText(ok ? tr("Sent a friend request to %1.").arg(name) : tr("Couldn't send it: %1").arg(error));
            self->addResult->show();
            if (ok)
                self->addBox->clear();
            else
                self->addBtn->setEnabled(true);
        });
    };
    connect(addBtn, &QPushButton::clicked, this, send);
    connect(addBox, &QLineEdit::returnPressed, this, send);

    tabs = new QTabBar(this);
    tabs->setExpanding(false);
    tabs->setDrawBase(false);
    for (int i = 0; i < 4; ++i)
        tabs->addTab(QString());
    root->addWidget(tabs);

    list = new QListWidget(this);
    list->setIconSize(QSize(AvatarSize, AvatarSize));
    list->setSpacing(1);
    list->setUniformItemSizes(true);
    list->setContextMenuPolicy(Qt::CustomContextMenu);
    list->setStyleSheet(QStringLiteral("QListWidget { background: %1; }").arg(c.sidebar.name()));
    root->addWidget(list, 1);
    // over the list while it has nobody in it
    auto *over = new QVBoxLayout(list->viewport());
    empty = new QLabel(list->viewport());
    over->addWidget(empty);
    empty->setAlignment(Qt::AlignCenter);
    empty->setStyleSheet(QStringLiteral("color: %1;").arg(c.textMuted.name()));
    empty->setWordWrap(true);

    auto *buttons = new QHBoxLayout;
    for (int i = 0; i < 3; ++i) {
        auto *b = new QPushButton(this);
        b->hide();
        buttons->addWidget(b);
        actionBtns << b;
    }
    buttons->addStretch(1);
    auto *close = new QPushButton(tr("Close"), this);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    buttons->addWidget(close);
    root->addLayout(buttons);

    connect(tabs, &QTabBar::currentChanged, this, &FriendsDialog::refill);
    connect(list, &QListWidget::currentItemChanged, this, &FriendsDialog::updateButtons);
    connect(list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        const Snowflake id = item->data(IdRole).toULongLong();
        if (this->store->relationships.value(id) == Relationship::Friend)
            emit messageWanted(id);
    });
    connect(list, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QListWidgetItem *item = list->itemAt(pos);
        if (!item)
            return;
        list->setCurrentItem(item);
        const Snowflake id = item->data(IdRole).toULongLong();
        QMenu menu(this);
        for (const auto &[label, act] : actionsFor(id))
            menu.addAction(label, this, act);
        const Relationship rel = this->store->relationships.value(id);
        if (rel != Relationship::Blocked) {
            menu.addSeparator();
            const QString who = item->data(Qt::UserRole + 2).toString();
            menu.addAction(tr("&Block"), this, [this, id, who] {
                if (confirm(tr("Block %1? They won't be able to message you, and you won't be friends anymore.").arg(who)))
                    this->client->blockUser(id);
            });
        }
        menu.addAction(tr("Copy &ID"), this, [id] { QGuiApplication::clipboard()->setText(QString::number(id)); });
        menu.exec(list->viewport()->mapToGlobal(pos));
    });

    refillTimer = new QTimer(this);
    refillTimer->setSingleShot(true);
    refillTimer->setInterval(100);
    connect(refillTimer, &QTimer::timeout, this, &FriendsDialog::refill);
    connect(client, &Client::relationshipsChanged, this, &FriendsDialog::refill);
    connect(client, &Client::presenceChanged, this, &FriendsDialog::refillSoon);
    connect(client, &Client::ready, this, &FriendsDialog::refill);
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, this, &FriendsDialog::refillSoon);

    tabs->setCurrentIndex(Online);
    refill();
}

void FriendsDialog::showPage(Page page)
{
    tabs->setCurrentIndex(page);
}

void FriendsDialog::refillSoon()
{
    if (!refillTimer->isActive())
        refillTimer->start();
}

Snowflake FriendsDialog::selectedUser() const
{
    const QListWidgetItem *item = list->currentItem();
    return item ? item->data(IdRole).toULongLong() : 0;
}

void FriendsDialog::refill()
{
    int online = 0;
    int all = 0;
    int pending = 0;
    int blocked = 0;
    QList<Snowflake> shown;
    const int page = tabs->currentIndex();
    for (auto it = store->relationships.cbegin(); it != store->relationships.cend(); ++it) {
        const User *u = store->user(it.key());
        const bool on = u && u->presence != Presence::Offline;
        bool show = false;
        switch (it.value()) {
        case Relationship::Friend:
            ++all;
            online += on;
            show = page == All || (page == Online && on);
            break;
        case Relationship::Incoming:
        case Relationship::Outgoing:
            ++pending;
            show = page == Pending;
            break;
        case Relationship::Blocked:
            ++blocked;
            show = page == Blocked;
            break;
        case Relationship::None:
            break;
        }
        if (show)
            shown << it.key();
    }
    const auto count = [](const QString &name, int n) { return n ? QStringLiteral("%1 (%2)").arg(name).arg(n) : name; };
    tabs->setTabText(Online, count(tr("Online"), online));
    tabs->setTabText(All, count(tr("All"), all));
    tabs->setTabText(Pending, count(tr("Pending"), pending));
    tabs->setTabText(Blocked, count(tr("Blocked"), blocked));
    // a request waiting for us gets the tab lit up
    tabs->setTabTextColor(Pending, store->incomingRequests() ? theme::colors().textBright : QColor());

    // requests for us first, then by name
    const auto name = [this](Snowflake id) {
        const User *u = store->user(id);
        return u ? u->shownName() : QString::number(id);
    };
    std::sort(shown.begin(), shown.end(), [&](Snowflake a, Snowflake b) {
        const bool ia = store->relationships.value(a) == Relationship::Incoming;
        const bool ib = store->relationships.value(b) == Relationship::Incoming;
        if (ia != ib)
            return ia;
        return name(a).compare(name(b), Qt::CaseInsensitive) < 0;
    });

    const Snowflake keep = selectedUser();
    const qreal dpr = devicePixelRatioF();
    list->blockSignals(true);
    list->clear();
    for (Snowflake id : std::as_const(shown)) {
        const User *u = store->user(id);
        const Relationship rel = store->relationships.value(id);
        QString second;
        if (rel == Relationship::Incoming)
            second = tr("Wants to be your friend");
        else if (rel == Relationship::Outgoing)
            second = tr("Friend request sent");
        else if (rel == Relationship::Blocked)
            second = tr("Blocked");
        else if (u && !u->activity.isEmpty() && u->presence != Presence::Offline)
            second = u->activity;
        else
            second = presenceText(u ? u->presence : Presence::Offline);
        // the username too when the display name hides it
        QString first = name(id);
        if (u && !u->displayName.isEmpty() && u->displayName.compare(u->name, Qt::CaseInsensitive) != 0)
            first += QStringLiteral("  (%1)").arg(u->name);
        auto *item = new QListWidgetItem(avatarIcon(*store, id, rel == Relationship::Friend, dpr), first + QLatin1Char('\n') + second);
        item->setData(IdRole, QVariant::fromValue<qulonglong>(id));
        item->setData(Qt::UserRole + 2, name(id));
        item->setToolTip(u ? u->name : QString());
        list->addItem(item);
        if (id == keep)
            list->setCurrentItem(item);
    }
    list->blockSignals(false);

    static const char *emptyText[] = {
        QT_TR_NOOP("No friends are online right now."),
        QT_TR_NOOP("No friends yet. Add someone by their username above."),
        QT_TR_NOOP("No friend requests."),
        QT_TR_NOOP("You haven't blocked anyone."),
    };
    empty->setText(tr(emptyText[qBound(0, page, 3)]));
    empty->setVisible(shown.isEmpty());
    updateButtons();
}

QList<std::pair<QString, std::function<void()>>> FriendsDialog::actionsFor(Snowflake id)
{
    QList<std::pair<QString, std::function<void()>>> out;
    const QString who = list->currentItem() ? list->currentItem()->data(Qt::UserRole + 2).toString() : QString();
    switch (store->relationships.value(id)) {
    case Relationship::Friend:
        out.append({ tr("&Message"), [this, id] { emit messageWanted(id); } });
        out.append({ tr("&Remove Friend"), [this, id, who] {
                        if (confirm(tr("Remove %1 from your friends?").arg(who)))
                            client->removeRelationship(id);
                    } });
        break;
    case Relationship::Incoming:
        out.append({ tr("&Accept"), [this, id] { client->addFriend(id); } });
        out.append({ tr("&Ignore"), [this, id] { client->removeRelationship(id); } });
        break;
    case Relationship::Outgoing:
        out.append({ tr("&Cancel Request"), [this, id] { client->removeRelationship(id); } });
        break;
    case Relationship::Blocked:
        out.append({ tr("&Unblock"), [this, id] { client->removeRelationship(id); } });
        break;
    case Relationship::None:
        break;
    }
    return out;
}

void FriendsDialog::updateButtons()
{
    const Snowflake id = selectedUser();
    const auto actions = id ? actionsFor(id) : QList<std::pair<QString, std::function<void()>>> {};
    for (int i = 0; i < actionBtns.size(); ++i) {
        QPushButton *b = actionBtns.at(i);
        b->disconnect();
        if (i < actions.size()) {
            b->setText(actions.at(i).first);
            connect(b, &QPushButton::clicked, this, actions.at(i).second);
            b->show();
        } else {
            b->hide();
        }
    }
}

bool FriendsDialog::confirm(const QString &text)
{
    return QMessageBox::question(this, windowTitle(), text, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
}

} // namespace tc
