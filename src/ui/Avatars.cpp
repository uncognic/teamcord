#include "ui/Avatars.h"

#include <QApplication>
#include <QHash>
#include <QPainter>

namespace tc::avatars {

QPixmap get(Snowflake userId, const QString &name, int size)
{
    static QHash<QString, QPixmap> cache;
    const QString key = QStringLiteral("%1/%2").arg(userId).arg(size);
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return it.value();

    static const QColor palette[] = {
        QColor(0x8a, 0x4b, 0x4b), QColor(0x4b, 0x6e, 0x8a), QColor(0x5a, 0x7a, 0x4b), QColor(0x7a, 0x5f, 0x3c),
        QColor(0x6a, 0x4b, 0x8a), QColor(0x3c, 0x7a, 0x74), QColor(0x8a, 0x6a, 0x3c), QColor(0x55, 0x5f, 0x6e),
    };
    const QColor bg = palette[(userId * 2654435761u >> 7) % (sizeof(palette) / sizeof(palette[0]))];

    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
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
    const QString initial = name.isEmpty() ? QStringLiteral("?") : name.left(1).toUpper();
    p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, initial);
    p.end();

    cache.insert(key, pm);
    return pm;
}

} // namespace tc::avatars
