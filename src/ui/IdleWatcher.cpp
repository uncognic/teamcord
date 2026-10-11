#include "ui/IdleWatcher.h"

#include "model/Prefs.h"
#include "net/Client.h"

#include <QApplication>
#include <QDateTime>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace tc {

IdleWatcher::IdleWatcher(Client *client, QObject *parent)
    : QObject(parent), client(client), lastInput(QDateTime::currentMSecsSinceEpoch())
{
    qApp->installEventFilter(this);
    timer.setInterval(15000);
    connect(&timer, &QTimer::timeout, this, &IdleWatcher::check);
    timer.start();
}

bool IdleWatcher::eventFilter(QObject *watched, QEvent *e)
{
    switch (e->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::Wheel: {
        const bool wasIdle = idleSeconds() >= 60;
        lastInput = QDateTime::currentMSecsSinceEpoch();
        // back straight away, not on the next check
        if (wasIdle)
            check();
        break;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, e);
}

qint64 IdleWatcher::idleSeconds() const
{
#ifdef Q_OS_WIN
    LASTINPUTINFO info { sizeof(LASTINPUTINFO), 0 };
    if (GetLastInputInfo(&info))
        return qint64(GetTickCount() - info.dwTime) / 1000;
#endif
    return (QDateTime::currentMSecsSinceEpoch() - lastInput) / 1000;
}

void IdleWatcher::check()
{
    const qint64 limit = qint64(qMax(1, prefInt(Prefs::IdleMinutes))) * 60;
    client->setIdle(pref(Prefs::IdleDetection) && idleSeconds() >= limit);
}

} // namespace tc
