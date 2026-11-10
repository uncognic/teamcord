#include "ui/Avatars.h"

#include "model/Prefs.h"
#include "net/ImageCache.h"
#include "ui/Animations.h"

#include <QHash>
#include <QPainter>
#include <QPointer>

namespace tc::avatars {

namespace {

const char *Cdn = "https://cdn.discordapp.com";

QPointer<ImageCache> images;

// the cdn serves powers of two, ask for the smallest one that covers the device pixels
int cdnSize(int size, qreal dpr)
{
    const int px = qRound(size * dpr);
    int s = 16;
    while (s < px && s < 1024)
        s *= 2;
    return s;
}

QPixmap fromCdn(const QString &path, int size, qreal dpr)
{
    if (!images)
        return {};
    const QString url = QLatin1String(Cdn) + path + QStringLiteral("?size=") + QString::number(cdnSize(size, dpr));
    return images->get(url, size, dpr);
}

} // namespace

void setImageCache(ImageCache *cache)
{
    images = cache;
}

ImageCache *imageCache()
{
    return images;
}

QPixmap letter(Snowflake id, const QString &name, int size, qreal dpr)
{
    const QString initial = name.isEmpty() ? QStringLiteral("?") : name.left(1).toUpper();
    static QHash<QString, QPixmap> cache;
    const QString key = QStringLiteral("%1/%2/%3/%4").arg(id).arg(size).arg(dpr).arg(initial);
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return it.value();

    static const QColor palette[] = {
        QColor(0x8a, 0x4b, 0x4b), QColor(0x4b, 0x6e, 0x8a), QColor(0x5a, 0x7a, 0x4b), QColor(0x7a, 0x5f, 0x3c),
        QColor(0x6a, 0x4b, 0x8a), QColor(0x3c, 0x7a, 0x74), QColor(0x8a, 0x6a, 0x3c), QColor(0x55, 0x5f, 0x6e),
    };
    // the low bits of an id barely vary, so mix the timestamp part and take the top bits
    const quint64 mixed = (id >> 22) * 0x9E3779B97F4A7C15ull;
    const QColor bg = palette[(mixed >> 61) % (sizeof(palette) / sizeof(palette[0]))];

    QPixmap pm(qRound(size * dpr), qRound(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(bg);

    QPainter p(&pm);
    p.setRenderHint(QPainter::TextAntialiasing);
    QFont f(QStringLiteral("Arial"));
    f.setBold(true);
    f.setPixelSize(qMax(7, size * 11 / 20));
    p.setFont(f);
    p.setPen(QColor(0xf0, 0xf0, 0xf0));
    p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, initial);
    p.end();

    cache.insert(key, pm);
    return pm;
}

QPixmap user(const Store &store, Snowflake userId, int size, qreal dpr)
{
    const User *u = store.user(userId);
    if (!pref(Prefs::LoadAvatars))
        return letter(userId, u ? u->shownName() : QString(), size, dpr);
    // no custom avatar: one of discord's six defaults, picked from the id
    const QString path = u && !u->avatar.isEmpty()
                             ? QStringLiteral("/avatars/%1/%2.png").arg(userId).arg(u->avatar)
                             : QStringLiteral("/embed/avatars/%1.png").arg((userId >> 22) % 6);
    QPixmap pm = fromCdn(path, size, dpr);
    return pm.isNull() ? letter(userId, u ? u->shownName() : QString(), size, dpr) : pm;
}

QPixmap guild(const Store &store, Snowflake guildId, int size, qreal dpr)
{
    const auto it = store.guilds.constFind(guildId);
    if (it == store.guilds.constEnd())
        return letter(guildId, QString(), size, dpr);
    if (!it->icon.isEmpty() && pref(Prefs::LoadAvatars)) {
        QPixmap pm = fromCdn(QStringLiteral("/icons/%1/%2.png").arg(guildId).arg(it->icon), size, dpr);
        if (!pm.isNull())
            return pm;
    }
    return letter(guildId, it->name, size, dpr);
}

QPixmap emoji(Snowflake emojiId, int size, qreal dpr, bool animated)
{
    // animated ones move when they may, else (and while the gif comes) the png is their first frame
    if (animated && images && Animations::enabled()) {
        const QString url = QLatin1String(Cdn) + QStringLiteral("/emojis/%1.gif?size=%2").arg(emojiId).arg(cdnSize(size, dpr));
        const QPixmap pm = Animations::instance().frame(url, size, dpr);
        if (!pm.isNull())
            return pm;
    }
    return fromCdn(QStringLiteral("/emojis/%1.png").arg(emojiId), size, dpr);
}

QPixmap dm(const Store &store, Snowflake channelId, int size, qreal dpr)
{
    const Channel *c = store.channel(channelId);
    if (!c)
        return letter(channelId, QString(), size, dpr);
    if (c->kind == ChannelKind::Dm && !c->recipients.isEmpty())
        return user(store, c->recipients.first(), size, dpr);
    if (!c->icon.isEmpty() && pref(Prefs::LoadAvatars)) {
        QPixmap pm = fromCdn(QStringLiteral("/channel-icons/%1/%2.png").arg(channelId).arg(c->icon), size, dpr);
        if (!pm.isNull())
            return pm;
    }
    return letter(channelId, store.channelTitle(channelId), size, dpr);
}

} // namespace tc::avatars
