#include "ui/Icons.h"

#include "ui/Theme.h"

#include <QApplication>
#include <QHash>
#include <QPainter>
#include <QSvgRenderer>

namespace tc::icons {

namespace {

// 16x16 grid, stroked
const QHash<QString, QString> &shapes()
{
    static const QHash<QString, QString> s {
        { "hash", "<path d='M6.5 2 5 14M11 2 9.5 14M2.5 5.5h11M2 10.5h11'/>" },
        { "speaker", "<path d='M2.5 6h2.5l3.5-3v10l-3.5-3H2.5z'/><path d='M11 5.5c1 .8 1 4.2 0 5M12.8 3.8c2 1.8 2 6.6 0 8.4'/>" },
        { "announce", "<path d='M2.5 6v4h2l6 3.5v-11l-6 3.5z'/><path d='M4.5 10l1 4h2l-1-4M13 6.5v3'/>" },
        { "forum", "<path d='M1.5 2.5h9v6.5h-5l-2.5 2v-2h-1.5z'/><path d='M12.5 5.5h2v6.5H13v2l-2.5-2H6.5v-1'/>" },
        { "mic", "<path d='M6 1.5h4v8H6z'/><path d='M3.5 7.5c0 2.5 2 4.5 4.5 4.5s4.5-2 4.5-4.5M8 12v2.5M5.5 14.5h5'/>" },
        { "speaker-off", "<path d='M2.5 6h2.5l3.5-3v10l-3.5-3H2.5z'/><path d='M11 6l4 4M15 6l-4 4'/>" },
        { "mic-off", "<path d='M6 1.5h4v8H6z'/><path d='M3.5 7.5c0 2.5 2 4.5 4.5 4.5s4.5-2 4.5-4.5M8 12v2.5M5.5 14.5h5'/><path d='M2 2l12 12' stroke-width='1.6'/>" },
        { "headphones", "<path d='M2.5 11V8.5a5.5 5.5 0 0 1 11 0V11'/><path d='M2 10h3v4.5H2zM11 10h3v4.5h-3z'/>" },
        { "headphones-off", "<path d='M2.5 11V8.5a5.5 5.5 0 0 1 11 0V11'/><path d='M2 10h3v4.5H2zM11 10h3v4.5h-3z'/><path d='M2 2l12 12' stroke-width='1.6'/>" },
        { "gear", "<circle cx='8' cy='8' r='2'/><path d='M6.9 1.5h2.2l.4 1.9 1.2.5 1.6-1.1 1.6 1.6-1.1 1.6.5 1.2 1.9.4v2.2l-1.9.4-.5 1.2 1.1 1.6-1.6 1.6-1.6-1.1-1.2.5-.4 1.9H6.9l-.4-1.9-1.2-.5-1.6 1.1-1.6-1.6 1.1-1.6-.5-1.2-1.9-.4V6.9l1.9-.4.5-1.2-1.1-1.6 1.6-1.6 1.6 1.1 1.2-.5z'/>" },
        { "users", "<circle cx='6' cy='5.5' r='2.5'/><path d='M1.5 14c0-2.8 2-4.5 4.5-4.5s4.5 1.7 4.5 4.5'/><path d='M10.5 3.2a2.4 2.4 0 0 1 0 4.6M12 9.8c1.6.5 2.5 2 2.5 4.2'/>" },
        { "user", "<circle cx='8' cy='5.5' r='3'/><path d='M2.5 14.5c0-3 2.5-5 5.5-5s5.5 2 5.5 5'/>" },
        { "pin", "<path d='M5.5 1.5h5M6.5 1.5v4.5L4 9h8L9.5 6V1.5M8 9v5.5'/>" },
        { "search", "<circle cx='6.8' cy='6.8' r='4.3'/><path d='m10 10 4.5 4.5'/>" },
        { "at", "<circle cx='8' cy='8' r='2.5'/><path d='M10.5 6v3c0 1.5 2.5 1.5 3-.5A6 6 0 1 0 11 13.3'/>" },
        { "left", "<path d='M10 3 5 8l5 5'/>" },
        { "right", "<path d='m6 3 5 5-5 5'/>" },
        { "plus", "<path d='M8 2.5v11M2.5 8h11'/>" },
        { "bell", "<path d='M4 11.5V7a4 4 0 0 1 8 0v4.5l1.5 1.5h-11zM6.5 14.5h3'/>" },
        { "thread", "<path d='M2.5 2v8.5h4M2.5 5.5h4'/><path d='M7.5 3.5h7M7.5 7.5h7M7.5 11.5h5'/>" },
        { "chat", "<path d='M2 2.5h12v8.5H7l-3 3v-3H2z'/>" },
        { "camera", "<path d='M1.5 4.5h9v7h-9z'/><path d='m10.5 7 4-2.5v7l-4-2.5'/>" },
        { "soundboard", "<path d='M2.5 2.5h11v11h-11z'/><circle cx='5.5' cy='5.5' r='1'/><circle cx='10.5' cy='5.5' r='1'/><circle cx='5.5' cy='10.5' r='1'/><circle cx='10.5' cy='10.5' r='1'/>" },
        { "stage", "<circle cx='8' cy='8' r='1.5'/><path d='M5.2 5.2a4 4 0 0 0 0 5.6M10.8 5.2a4 4 0 0 1 0 5.6M3 3a7 7 0 0 0 0 10M13 3a7 7 0 0 1 0 10'/>" },
        { "screen", "<path d='M1.5 2.5h13v8.5h-13z'/><path d='M5.5 14h5M8 11v3'/>" },
        { "folder", "<path d='M1.5 3h5l1.5 1.5h6.5v8.5h-13z'/>" },
        { "info", "<circle cx='8' cy='8' r='6.3'/><path d='M8 7v4.5M8 4.5v1'/>" },
        { "clip", "<path d='M10.5 4.5 5 10a1.8 1.8 0 0 0 2.5 2.5l6-6a3 3 0 0 0-4.2-4.2l-6 6a4.2 4.2 0 0 0 6 6L13 10'/>" },
        { "smile", "<circle cx='8' cy='8' r='6.3'/><path d='M5.3 9.5c1.2 1.6 4.2 1.6 5.4 0M6 6v.8M10 6v.8'/>" },
        { "phone", "<path d='M3 2h3l1.2 3-1.7 1.2a7 7 0 0 0 4.3 4.3L11 8.8l3 1.2v3c0 .6-.5 1-1 1C7.5 14 2 8.5 2 3c0-.5.4-1 1-1z'/>" },
        { "hangup", "<path d='M1.5 9.5c3.5-3.5 9.5-3.5 13 0l-1.8 2-2.4-1.2v-1.8c-1.6-.5-3-.5-4.6 0v1.8l-2.4 1.2z'/>" },
        { "accounts", "<path d='M1.5 3.5h13v9h-13z'/><circle cx='5.5' cy='7' r='1.5'/><path d='M3 11c.3-1.3 1.3-2 2.5-2s2.2.7 2.5 2M9.5 6.5h3.5M9.5 9h3.5'/>" },
        { "inbox", "<path d='M1.5 9 3.5 3h9l2 6v4.5h-13z'/><path d='M1.5 9h4l1 1.5h3l1-1.5h4'/>" },
        { "close", "<path d='m4 4 8 8M12 4l-8 8'/>" },
        { "window", "<path d='M1.5 2.5h13v11h-13zM1.5 5.5h13'/>" },
    };
    return s;
}

QPixmap render(const QString &name, int px, const QColor &color)
{
    const QString svg = QStringLiteral(
                            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' stroke='%1' "
                            "stroke-width='1.25' stroke-linecap='square' stroke-linejoin='miter'>%2</svg>")
                            .arg(color.name(), shapes().value(name));
    QSvgRenderer r(svg.toUtf8());
    QPixmap pm(px, px);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    r.render(&p);
    return pm;
}

} // namespace

QIcon get(const QString &name, const QColor &color)
{
    const QColor col = color.isValid() ? color : theme::colors().text;
    static QHash<QString, QIcon> cache;
    const QString key = name + col.name();
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return it.value();

    QIcon icon;
    for (int s : { 16, 20, 24, 32, 48 })
        icon.addPixmap(render(name, s, col));
    // the disabled look qt generates is too bright on dark grays
    for (int s : { 16, 20, 24, 32, 48 })
        icon.addPixmap(render(name, s, theme::colors().textMuted), QIcon::Disabled);
    cache.insert(key, icon);
    return icon;
}

QPixmap pixmap(const QString &name, int size, const QColor &color)
{
    const QColor col = color.isValid() ? color : theme::colors().text;
    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
    QPixmap pm = render(name, qRound(size * dpr), col);
    pm.setDevicePixelRatio(dpr);
    return pm;
}

} // namespace tc::icons
