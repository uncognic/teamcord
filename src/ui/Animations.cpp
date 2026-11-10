#include "ui/Animations.h"

#include "model/Prefs.h"
#include "ui/Avatars.h"
#include "net/ImageCache.h"

#include <QBuffer>
#include <QGuiApplication>
#include <QImageReader>

namespace tc {

namespace {

constexpr int TickMs = 40;       // 25 fps is plenty for emoji
constexpr int RecentMs = 500;    // drawn this lately counts as on screen
constexpr int MaxFrames = 200;
constexpr int CacheKiB = 8 * 1024;

} // namespace

Animations &Animations::instance()
{
    static Animations a;
    return a;
}

Animations::Animations()
    : anims(CacheKiB)
{
    clock.start();
    timer.setInterval(TickMs);
    connect(&timer, &QTimer::timeout, this, &Animations::onTimer);
    // coming back to the window: what was still should move again, and the other way round
    connect(qApp, &QGuiApplication::applicationStateChanged, this, &Animations::tick);
}

bool Animations::enabled()
{
    switch (prefInt(Prefs::AnimateEmoji)) {
    case 0: return false;
    case 1: return QGuiApplication::applicationState() == Qt::ApplicationActive;
    default: return true;
    }
}

int Animations::frameAt(const Anim &a, qint64 now) const
{
    if (a.frames.size() < 2 || a.ends.last() <= 0)
        return 0;
    const int t = int(now % a.ends.last());
    for (int i = 0; i < a.ends.size(); ++i)
        if (t < a.ends.at(i))
            return i;
    return 0;
}

QPixmap Animations::frame(const QString &url, int size, qreal dpr)
{
    const QString key = QStringLiteral("%1|%2|%3").arg(url).arg(size).arg(dpr);
    const qint64 now = clock.elapsed();
    if (Anim *a = anims.object(key)) {
        if (a->frames.isEmpty())
            return {};
        a->lastAsked = now;
        a->lastShown = frameAt(*a, now);
        if (a->frames.size() > 1 && !timer.isActive())
            timer.start();
        return a->frames.at(a->lastShown);
    }

    ImageCache *images = avatars::imageCache();
    if (!images)
        return {};
    // not here yet: loaded() redraws whoever asked, and then it is
    QByteArray data = images->data(url);
    if (data.isEmpty())
        return {};
    QBuffer buf(&data);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    auto *a = new Anim;
    const int px = qRound(size * dpr);
    int at = 0;
    qint64 bytes = 0;
    while (a->frames.size() < MaxFrames) {
        QImage img = reader.read();
        if (img.isNull())
            break;
        // browsers treat a tiny or missing delay as 100ms, gifs made for them expect it
        int delay = reader.nextImageDelay();
        if (delay <= 10)
            delay = 100;
        QPixmap pm = QPixmap::fromImage(img.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        pm.setDevicePixelRatio(dpr);
        bytes += qint64(pm.width()) * pm.height() * 4;
        a->frames << pm;
        at += delay;
        a->ends << at;
        if (!reader.supportsAnimation())
            break;
    }
    a->lastAsked = now;
    a->lastShown = frameAt(*a, now);
    const QPixmap out = a->frames.isEmpty() ? QPixmap() : a->frames.at(a->lastShown);
    const bool moving = a->frames.size() > 1;
    // an emoji that couldn't be read stays an empty entry, so it isn't decoded over and over
    anims.insert(key, a, int(qMax<qint64>(1, bytes / 1024)));
    if (moving && !timer.isActive())
        timer.start();
    return out;
}

void Animations::onTimer()
{
    const qint64 now = clock.elapsed();
    bool active = false;
    bool changed = false;
    for (const QString &key : anims.keys()) {
        Anim *a = anims.object(key);
        if (!a || a->frames.size() < 2 || now - a->lastAsked > RecentMs)
            continue;
        active = true;
        if (frameAt(*a, now) != a->lastShown)
            changed = true;
    }
    if (!active)
        timer.stop();
    else if (changed)
        emit tick();
}

} // namespace tc
