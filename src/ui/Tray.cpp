#include "ui/Tray.h"

#include "model/Prefs.h"
#include "net/Client.h"
#include "ui/Icons.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QSystemTrayIcon>

namespace tc {

namespace {

// the app's icon, drawn: a speech bubble, with a red dot for unread mentions
QIcon appIcon(bool dot)
{
    QIcon icon;
    for (int size : { 16, 20, 24, 32, 48 }) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.drawPixmap(0, 0, icons::pixmap(QStringLiteral("chat"), size, theme::colors().link));
        if (dot) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(theme::colors().dnd);
            const qreal d = size * 0.45;
            p.drawEllipse(QRectF(size - d, size - d, d, d));
        }
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

// message text for a popup: mentions as names, custom emoji as :name:, one line
QString plain(const Store &store, Snowflake guildId, QString text)
{
    static const QRegularExpression mention(QStringLiteral("<@!?(\\d+)>"));
    QString out;
    qsizetype last = 0;
    auto it = mention.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        out += text.mid(last, m.capturedStart() - last) + QLatin1Char('@') + store.nameIn(guildId, m.captured(1).toULongLong());
        last = m.capturedEnd();
    }
    out += text.mid(last);
    static const QRegularExpression emoji(QStringLiteral("<a?:(\\w+):\\d+>"));
    out.replace(emoji, QStringLiteral(":\\1:"));
    out.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return out.size() > 200 ? out.left(200) + QStringLiteral("...") : out;
}

} // namespace

Tray::Tray(MainWindow *window, Store *store, Client *client)
    : QObject(window), window(window), store(store), client(client)
{
    window->setWindowIcon(appIcon(false));
    icon = new QSystemTrayIcon(appIcon(false), this);
    icon->setToolTip(QStringLiteral("Teamcord"));
    menu = new QMenu(window);
    menu->addAction(tr("&Show Teamcord"), this, &Tray::showWindow);
    menu->addSeparator();
    menu->addAction(tr("&Quit"), window, &MainWindow::quit);
    icon->setContextMenu(menu);

    connect(icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason why) {
        if (why != QSystemTrayIcon::Trigger && why != QSystemTrayIcon::DoubleClick)
            return;
        // a click shows it, or tucks it away when it's already in front
        if (this->window->isVisible() && this->window->isActiveWindow() && !this->window->isMinimized())
            this->window->hide();
        else
            showWindow();
    });
    connect(icon, &QSystemTrayIcon::messageClicked, this, [this] {
        showWindow();
        if (lastNotified)
            this->window->openChannel(lastNotified, false);
    });
    connect(client, &Client::notableMessage, this, &Tray::notify);
    connect(client, &Client::channelStateChanged, this, &Tray::updateIcon);
    connect(client, &Client::structureChanged, this, &Tray::updateIcon);
    connect(&Prefs::instance(), &Prefs::changed, this, &Tray::applyPrefs);
    icon->setVisible(pref(Prefs::ShowTrayIcon) && QSystemTrayIcon::isSystemTrayAvailable());
}

void Tray::applyPrefs()
{
    icon->setVisible(pref(Prefs::ShowTrayIcon) && QSystemTrayIcon::isSystemTrayAvailable());
    // hidden in the tray when the tray icon goes away: nothing would bring it back
    if (!icon->isVisible() && window->isHidden())
        showWindow();
}

bool Tray::closesToTray() const
{
    return icon->isVisible() && pref(Prefs::CloseToTray);
}

bool Tray::minimizeToTray()
{
    if (!icon->isVisible() || !pref(Prefs::MinimizeToTray))
        return false;
    window->hide();
    return true;
}

void Tray::showWindow()
{
    if (window->isMinimized())
        window->showNormal();
    else
        window->show();
    window->raise();
    window->activateWindow();
}

void Tray::updateIcon()
{
    int mentions = 0;
    for (const Channel &c : std::as_const(store->channels))
        mentions += c.mentions;
    const bool dot = mentions > 0;
    icon->setToolTip(mentions == 1 ? tr("Teamcord - 1 mention")
                     : dot         ? tr("Teamcord - %1 mentions").arg(mentions)
                                   : QStringLiteral("Teamcord"));
    if (dot == std::exchange(dotShown, dot))
        return;
    icon->setIcon(appIcon(dot));
}

void Tray::notify(const Message &m)
{
    const bool background = !window->isActiveWindow() || !window->isVisible() || window->isMinimized();
    const int when = prefInt(Prefs::DesktopNotifications);
    if (pref(Prefs::BeepOnNotify) && background)
        QApplication::beep();
    // 0 never, 1 only while the window is in the background, 2 always
    if (when == 0 || (when == 1 && !background) || !icon->isVisible() || !QSystemTrayIcon::supportsMessages())
        return;
    const Channel *c = store->channel(m.channelId);
    if (!c)
        return;
    const QString who = store->nameIn(c->guildId, m.authorId);
    QString title;
    if (c->kind == ChannelKind::Dm)
        title = who;
    else if (c->isDm())
        title = tr("%1 in %2").arg(who, store->channelTitle(c->id));
    else
        title = tr("%1 in %2 (%3)").arg(who, store->channelTitle(c->id), store->guilds.value(c->guildId).name);
    QString body = pref(Prefs::NotificationText) ? plain(*store, c->guildId, m.content) : QString();
    if (body.isEmpty())
        body = c->isDm() ? tr("New message") : tr("Mentioned you");
    lastNotified = c->id;
    icon->showMessage(title, body, QSystemTrayIcon::Information, 6000);
}

} // namespace tc
