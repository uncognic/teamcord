#include "ui/Markdown.h"

#include "model/Prefs.h"
#include "ui/Theme.h"

#include <QRegularExpression>
#include <QStringList>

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

} // namespace

QString toHtml(const QString &src, const UserResolver &resolveUser, const QSet<int> &revealed)
{
    const auto &c = theme::colors();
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

    s.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    return stash.restore(s);
}

QString plainText(const QString &src, const UserResolver &resolveUser)
{
    static const QRegularExpression mention(QStringLiteral("<@!?(\\d+)>"));
    QString out = replaceAll(src, mention, [&](const QRegularExpressionMatch &m) {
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

QString documentCss()
{
    const auto &c = theme::colors();
    return QStringLiteral("a { color: %1; text-decoration: none; }"
                          "code { font-family: Consolas; background-color: %2; }"
                          "pre.block { font-family: Consolas; background-color: %2; margin-top: 2px; margin-bottom: 2px; }")
        .arg(c.link.name(), c.codeBg.name());
}

} // namespace tc::markdown
