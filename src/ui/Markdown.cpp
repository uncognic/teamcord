#include "ui/Markdown.h"

#include "model/Prefs.h"
#include "model/Store.h"
#include "ui/Theme.h"

#include <QLocale>
#include <QRegularExpression>
#include <QStringList>
#include <QTimeZone>

namespace tc::markdown {

namespace {

// stash already-rendered html so later passes can't touch it
struct Stash {
    QStringList items;
    QString put(const QString &html)
    {
        items << html;
        return QStringLiteral("\x01%1\x02").arg(items.size() - 1);
    }
    QString restore(QString s) const
    {
        static const QRegularExpression re(QStringLiteral("\x01(\\d+)\x02"));
        // nested stashes can happen (bold around a link), loop until stable
        for (int guard = 0; guard < 4 && s.contains(QChar(1)); ++guard) {
            QString out;
            qsizetype last = 0;
            auto it = re.globalMatch(s);
            while (it.hasNext()) {
                auto m = it.next();
                out += s.mid(last, m.capturedStart() - last);
                out += items.value(m.captured(1).toInt());
                last = m.capturedEnd();
            }
            out += s.mid(last);
            s = out;
        }
        return s;
    }
};

QString replaceAll(const QString &s, const QRegularExpression &re, const std::function<QString(const QRegularExpressionMatch &)> &fn)
{
    QString out;
    qsizetype last = 0;
    auto it = re.globalMatch(s);
    while (it.hasNext()) {
        auto m = it.next();
        out += s.mid(last, m.capturedStart() - last);
        out += fn(m);
        last = m.capturedEnd();
    }
    out += s.mid(last);
    return out;
}

QString plural(qint64 n, const char *one, const char *many)
{
    return n == 1 ? QString::fromLatin1(one) : QString::fromLatin1(many).arg(n);
}

// the lines that start with markdown: headings, subtext, quotes and lists
QString blockLines(const QString &s)
{
    const auto &c = theme::colors();
    const int base = prefInt(Prefs::ChatFontSize);
    QStringList lines = s.split(QLatin1Char('\n'));
    bool quoteRest = false;
    static const QRegularExpression heading(QStringLiteral("^(#{1,3}) +(.+)$"));
    static const QRegularExpression list(QStringLiteral("^( *)[-*] +(.+)$"));
    const QString bar = QStringLiteral("<span style=\"color:%1\">\u2502</span> ").arg(c.textMuted.name());
    for (QString &line : lines) {
        // >>> quotes everything after it
        if (!quoteRest && line.startsWith(QLatin1String("&gt;&gt;&gt; "))) {
            quoteRest = true;
            line = line.mid(13);
        }
        bool quoted = quoteRest;
        if (!quoted && (line.startsWith(QLatin1String("&gt; ")) || line == QLatin1String("&gt;"))) {
            quoted = true;
            line = line.mid(5);
        }
        if (const auto m = heading.match(line); m.hasMatch()) {
            const int level = int(m.captured(1).size());
            line = QStringLiteral("<span style=\"font-size:%1pt;font-weight:bold\">%2</span>").arg(base + 8 - level * 2).arg(m.captured(2));
        } else if (line.startsWith(QLatin1String("-# "))) {
            line = QStringLiteral("<span style=\"font-size:%1pt;color:%2\">%3</span>").arg(qMax(6, base - 2)).arg(c.textMuted.name(), line.mid(3));
        } else if (const auto m = list.match(line); m.hasMatch()) {
            line = QString(m.captured(1).size() * 2, QChar::Nbsp) + QStringLiteral("\u2022 ") + m.captured(2);
        }
        if (quoted)
            line = bar + line;
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

QString timestampText(const QDateTime &when, QChar style)
{
    const QDateTime t = when.toLocalTime();
    const bool h24 = pref(Prefs::Clock24h);
    const QString hm = h24 ? QStringLiteral("HH:mm") : QStringLiteral("h:mm AP");
    const QString hms = h24 ? QStringLiteral("HH:mm:ss") : QStringLiteral("h:mm:ss AP");
    const QLocale loc;
    switch (style.toLatin1()) {
    case 't': return loc.toString(t, hm);
    case 'T': return loc.toString(t, hms);
    case 'd': return loc.toString(t.date(), QLocale::ShortFormat);
    case 'D': return loc.toString(t, QStringLiteral("d MMMM yyyy"));
    case 'F': return loc.toString(t, QStringLiteral("dddd, d MMMM yyyy ") + hm);
    case 'R': {
        const qint64 secs = QDateTime::currentDateTimeUtc().secsTo(when.toUTC());
        const qint64 a = qAbs(secs);
        QString n;
        if (a < 60)
            n = plural(a, "a second", "%1 seconds");
        else if (a < 3600)
            n = plural(a / 60, "a minute", "%1 minutes");
        else if (a < 86400)
            n = plural(a / 3600, "an hour", "%1 hours");
        else if (a < 30 * 86400)
            n = plural(a / 86400, "a day", "%1 days");
        else if (a < 365 * 86400)
            n = plural(a / (30 * 86400), "a month", "%1 months");
        else
            n = plural(a / (365 * 86400), "a year", "%1 years");
        return secs >= 0 ? QStringLiteral("in %1").arg(n) : QStringLiteral("%1 ago").arg(n);
    }
    default: return loc.toString(t, QStringLiteral("d MMMM yyyy ") + hm);
    }
}

QString toHtml(const QString &src, const Resolver &names, const QSet<int> &revealed)
{
    const auto &c = theme::colors();
    const UserResolver &resolveUser = names.user;
    Stash stash;
    QString s = src;

    // eat the newlines around a block too, <pre> already breaks the line
    static const QRegularExpression codeBlock(QStringLiteral("\\n?```(?:[a-zA-Z0-9_+-]*\\n)?([\\s\\S]*?)```\\n?"));
    s = replaceAll(s, codeBlock, [&](const auto &m) {
        QString code = m.captured(1);
        if (code.endsWith(QLatin1Char('\n')))
            code.chop(1);
        return stash.put(QStringLiteral("<pre class='block'>%1</pre>").arg(code.toHtmlEscaped()));
    });

    static const QRegularExpression inlineCode(QStringLiteral("`([^`\\n]+)`"));
    s = replaceAll(s, inlineCode, [&](const auto &m) {
        return stash.put(QStringLiteral("<code>%1</code>").arg(m.captured(1).toHtmlEscaped()));
    });

    s = s.toHtmlEscaped();

    // [text](link), before bare links so the link isn't made one twice. <> around it hides the preview
    static const QRegularExpression masked(QStringLiteral("\\[([^\\]\\n]+)\\]\\((?:&lt;)?(https?://[^\\s)]+?)(?:&gt;)?\\)"));
    s = replaceAll(s, masked, [&](const auto &m) {
        return stash.put(QStringLiteral("<a href=\"%1\">%2</a>").arg(m.captured(2), m.captured(1)));
    });

    // <link> is a link without a preview
    static const QRegularExpression bracketed(QStringLiteral("&lt;(https?://[^\\s]+?)&gt;"));
    s = replaceAll(s, bracketed, [&](const auto &m) {
        return stash.put(QStringLiteral("<a href=\"%1\">%1</a>").arg(m.captured(1)));
    });

    static const QRegularExpression url(QStringLiteral("(https?://[^\\s<]+[^\\s<.,:;\"')\\]])"));
    s = replaceAll(s, url, [&](const auto &m) {
        const QString u = m.captured(1);
        return stash.put(QStringLiteral("<a href=\"%1\">%1</a>").arg(u));
    });

    static const QRegularExpression onlyEmoji(QStringLiteral("^\\s*(?:<a?:\\w+:\\d+>\\s*){1,30}$"));
    const int emojiSize = pref(Prefs::JumboEmoji) && onlyEmoji.match(src).hasMatch() ? JumboEmoji : InlineEmoji;
    static const QRegularExpression customEmoji(QStringLiteral("&lt;(a?):(\\w+):(\\d+)&gt;"));
    const bool images = pref(Prefs::CustomEmojiImages);
    s = replaceAll(s, customEmoji, [&](const auto &m) {
        if (!images)
            return stash.put(QLatin1Char(':') + m.captured(2) + QLatin1Char(':'));
        return stash.put(QStringLiteral("<img src=\"emoji:%1?size=%2%4\" width=\"%2\" height=\"%2\" align=\"middle\" title=\":%3:\">")
                             .arg(m.captured(3))
                             .arg(emojiSize)
                             .arg(m.captured(2), m.captured(1).isEmpty() ? QString() : QStringLiteral("&amp;animated=1")));
    });

    const auto pill = [&](const QString &text, const QColor &fg, const QColor &bg) {
        return QStringLiteral("<span style=\"color:%1;background-color:%2\">%3</span>").arg(fg.name(), bg.name(), text.toHtmlEscaped());
    };
    static const QRegularExpression roleMention(QStringLiteral("&lt;@&amp;(\\d+)&gt;"));
    s = replaceAll(s, roleMention, [&](const auto &m) {
        const auto [name, color] = names.role ? names.role(m.captured(1).toULongLong()) : std::pair<QString, QColor> {};
        if (!color.isValid())
            return stash.put(pill(QLatin1Char('@') + (name.isEmpty() ? QStringLiteral("unknown role") : name), c.mentionText, c.mentionBg));
        QColor bg = color;
        bg.setAlpha(60);
        // a translucent wash of the role's color over the chat, worked out since qt draws it opaque
        const QColor chat = c.chatBg;
        const QColor mixed((bg.red() * 60 + chat.red() * 195) / 255, (bg.green() * 60 + chat.green() * 195) / 255,
                           (bg.blue() * 60 + chat.blue() * 195) / 255);
        return stash.put(pill(QLatin1Char('@') + name, color.lighter(130), mixed));
    });
    static const QRegularExpression everyone(QStringLiteral("(^|[^\\w@])@(everyone|here)\\b"));
    s = replaceAll(s, everyone, [&](const auto &m) {
        return m.captured(1) + stash.put(pill(QLatin1Char('@') + m.captured(2), c.mentionText, c.mentionBg));
    });
    static const QRegularExpression channelMention(QStringLiteral("&lt;#(\\d+)&gt;"));
    s = replaceAll(s, channelMention, [&](const auto &m) {
        const QString name = names.channel ? names.channel(m.captured(1).toULongLong()) : QString();
        if (name.isEmpty())
            return stash.put(pill(QStringLiteral("#unknown"), c.mentionText, c.mentionBg));
        return stash.put(QStringLiteral("<a href=\"channel:%1\" style=\"color:%2;background-color:%3\">#%4</a>")
                             .arg(m.captured(1), c.mentionText.name(), c.mentionBg.name(), name.toHtmlEscaped()));
    });
    static const QRegularExpression command(QStringLiteral("&lt;/([\\w -]+):\\d+&gt;"));
    s = replaceAll(s, command, [&](const auto &m) { return stash.put(pill(QLatin1Char('/') + m.captured(1), c.mentionText, c.mentionBg)); });
    static const QRegularExpression stamp(QStringLiteral("&lt;t:(-?\\d{1,13})(?::([tTdDfFR]))?&gt;"));
    s = replaceAll(s, stamp, [&](const auto &m) {
        const QDateTime when = QDateTime::fromSecsSinceEpoch(m.captured(1).toLongLong(), QTimeZone::UTC);
        const QChar style = m.captured(2).isEmpty() ? QLatin1Char('f') : m.captured(2).at(0);
        return stash.put(QStringLiteral("<span style=\"background-color:%1\">%2</span>").arg(c.codeBg.name(), timestampText(when, style).toHtmlEscaped()));
    });

    static const QRegularExpression mention(QStringLiteral("&lt;@!?(\\d+)&gt;"));
    s = replaceAll(s, mention, [&](const auto &m) {
        const QString name = resolveUser ? resolveUser(m.captured(1).toULongLong()) : m.captured(1);
        return stash.put(QStringLiteral("<span style=\"color:%1;background-color:%2\">@%3</span>")
                             .arg(c.mentionText.name(), c.mentionBg.name(), name.toHtmlEscaped()));
    });

    struct Rule { const char *pattern; const char *open; const char *close; };
    static const Rule rules[] = {
        { "\\*\\*(.+?)\\*\\*", "<b>", "</b>" },
        { "__(.+?)__", "<u>", "</u>" },
        { "\\*([^*\\s][^*]*?)\\*", "<i>", "</i>" },
        { "~~(.+?)~~", "<s>", "</s>" },
    };
    for (const Rule &r : rules) {
        const QRegularExpression re(QString::fromLatin1(r.pattern));
        s = replaceAll(s, re, [&](const auto &m) {
            return QString::fromLatin1(r.open) + m.captured(1) + QString::fromLatin1(r.close);
        });
    }

    static const QRegularExpression spoiler(QStringLiteral("\\|\\|(.+?)\\|\\|"));
    int spoilerIndex = 0;
    s = replaceAll(s, spoiler, [&](const auto &m) {
        const int n = spoilerIndex++;
        if (revealed.contains(n))
            return QStringLiteral("<span style=\"background-color:%1\">%2</span>").arg(c.codeBg.name(), m.captured(1));
        // hidden: a dark bar that's a link, clicking it shows what's under
        return QStringLiteral("<a href=\"spoiler:%1\" style=\"background-color:#111;color:#111;text-decoration:none\">%2</a>")
            .arg(n)
            .arg(m.captured(1));
    });

    s = blockLines(s);
    s.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    return stash.restore(s);
}

QString plainText(const QString &src, const Resolver &names)
{
    const UserResolver &resolveUser = names.user;
    static const QRegularExpression role(QStringLiteral("<@&(\\d+)>"));
    QString out = replaceAll(src, role, [&](const QRegularExpressionMatch &m) {
        const QString name = names.role ? names.role(m.captured(1).toULongLong()).first : QString();
        return QLatin1Char('@') + (name.isEmpty() ? QStringLiteral("role") : name);
    });
    static const QRegularExpression channel(QStringLiteral("<#(\\d+)>"));
    out = replaceAll(out, channel, [&](const QRegularExpressionMatch &m) {
        const QString name = names.channel ? names.channel(m.captured(1).toULongLong()) : QString();
        return QLatin1Char('#') + (name.isEmpty() ? QStringLiteral("unknown") : name);
    });
    static const QRegularExpression command(QStringLiteral("</([\\w -]+):\\d+>"));
    out.replace(command, QStringLiteral("/\\1"));
    static const QRegularExpression stamp(QStringLiteral("<t:(-?\\d{1,13})(?::([tTdDfFR]))?>"));
    out = replaceAll(out, stamp, [&](const QRegularExpressionMatch &m) {
        return timestampText(QDateTime::fromSecsSinceEpoch(m.captured(1).toLongLong(), QTimeZone::UTC),
                             m.captured(2).isEmpty() ? QLatin1Char('f') : m.captured(2).at(0));
    });
    static const QRegularExpression masked(QStringLiteral("\\[([^\\]\\n]+)\\]\\(<?https?://[^\\s)]+?>?\\)"));
    out.replace(masked, QStringLiteral("\\1"));
    static const QRegularExpression bracketed(QStringLiteral("<(https?://[^\\s>]+)>"));
    out.replace(bracketed, QStringLiteral("\\1"));
    // line markers: headings, subtext, quotes, list bullets
    static const QRegularExpression lineMarks(QStringLiteral("(?m)^\\s*(?:#{1,3}|-#|>{1,3}|[-*])\\s+"));
    out.remove(lineMarks);
    static const QRegularExpression mention(QStringLiteral("<@!?(\\d+)>"));
    out = replaceAll(out, mention, [&](const QRegularExpressionMatch &m) {
        return QLatin1Char('@') + (resolveUser ? resolveUser(m.captured(1).toULongLong()) : m.captured(1));
    });
    static const QRegularExpression emoji(QStringLiteral("<a?:(\\w+):\\d+>"));
    out.replace(emoji, QStringLiteral(":\\1:"));
    static const QRegularExpression marks(QStringLiteral("\\*\\*|__|~~|\\|\\||`+"));
    out.remove(marks);
    static const QRegularExpression space(QStringLiteral("\\s+"));
    out.replace(space, QStringLiteral(" "));
    return out.trimmed();
}

Resolver names(const Store *store, Snowflake guildId)
{
    Resolver r;
    r.user = [store, guildId](Snowflake id) { return store->nameIn(guildId, id); };
    r.channel = [store](Snowflake id) {
        const Channel *c = store->channel(id);
        return c ? (c->isDm() ? store->channelTitle(id) : c->name) : QString();
    };
    r.role = [store, guildId](Snowflake id) {
        const auto g = store->guilds.constFind(guildId);
        if (g != store->guilds.constEnd())
            for (const Role &role : g->roles)
                if (role.id == id)
                    return std::pair<QString, QColor> { role.name, role.color };
        return std::pair<QString, QColor> {};
    };
    return r;
}

QString documentCss()
{
    const auto &c = theme::colors();
    return QStringLiteral("a { color: %1; text-decoration: none; }"
                          "code { font-family: Consolas; background-color: %2; }"
                          "pre.block { font-family: Consolas; background-color: %2; margin-top: 2px; margin-bottom: 2px; }")
        .arg(c.link.name(), c.codeBg.name());
}

} // namespace tc::markdown
