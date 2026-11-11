#include "ui/NotifySound.h"

#include "model/Prefs.h"

#include <QActionGroup>
#include <QApplication>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QPointer>
#include <QSettings>

namespace tc::notifysound {

namespace {

std::function<void(const QString &)> &player()
{
    static std::function<void(const QString &)> p;
    return p;
}

QString key(Snowflake id)
{
    return QStringLiteral("notifySounds/%1").arg(id);
}

QString tr(const char *s)
{
    return QCoreApplication::translate("NotifySound", s);
}

} // namespace

void setPlayer(std::function<void(const QString &)> p)
{
    player() = std::move(p);
}

QString own(Snowflake id)
{
    return id ? QSettings().value(key(id)).toString() : QString();
}

void setOwn(Snowflake id, const QString &choice)
{
    if (choice.isEmpty())
        QSettings().remove(key(id));
    else
        QSettings().setValue(key(id), choice);
}

void play(Snowflake guildId, Snowflake channelId)
{
    // the nearest one that says something
    QString choice = own(channelId);
    if (choice.isEmpty())
        choice = own(guildId);
    if (choice.isEmpty())
        choice = Prefs::instance().value(Prefs::NotifySound).toString().trimmed();
    if (choice == QLatin1String("none"))
        return;
    if (player())
        player()(choice);
    else
        QApplication::beep();
}

void addMenu(QMenu *menu, Snowflake id, QWidget *parent)
{
    QMenu *sub = menu->addMenu(tr("Notification &Sound"));
    const QString now = own(id);
    auto *group = new QActionGroup(sub);
    const auto option = [&](const QString &label, const QString &value, bool checked) {
        QAction *a = sub->addAction(label);
        a->setCheckable(true);
        a->setChecked(checked);
        group->addAction(a);
        QObject::connect(a, &QAction::triggered, sub, [id, value] { setOwn(id, value); });
    };
    option(tr("As Above (server or preferences)"), QString(), now.isEmpty());
    option(tr("Built-in Tone"), QStringLiteral("tone"), now == QLatin1String("tone"));
    option(tr("None"), QStringLiteral("none"), now == QLatin1String("none"));
    if (!now.isEmpty() && now != QLatin1String("tone") && now != QLatin1String("none"))
        option(QFileInfo(now).fileName(), now, true);
    sub->addSeparator();
    sub->addAction(tr("Choose a File..."), sub, [id, owner = QPointer<QWidget>(parent)] {
        const QString file = QFileDialog::getOpenFileName(owner, tr("Notification Sound"), QString(), tr("Sounds (*.wav)"));
        if (!file.isEmpty())
            setOwn(id, file);
    });
    sub->addAction(tr("Play It"), sub, [id] { play(0, id); });
}

} // namespace tc::notifysound
