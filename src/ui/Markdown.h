#pragma once

#include "model/Types.h"

#include <QColor>
#include <QDateTime>
#include <QSet>
#include <QString>

#include <functional>
#include <type_traits>

namespace tc {
class Store;
}

namespace tc::markdown {

using UserResolver = std::function<QString(Snowflake)>;

// names for what a message mentions. a plain function is the user one, the others are optional
struct Resolver {
    UserResolver user;
    std::function<QString(Snowflake)> channel;               // without the #, empty if we don't know it
    std::function<std::pair<QString, QColor>(Snowflake)> role; // name and color, empty name if unknown
    Resolver() = default;
    template <typename F>
        requires std::is_invocable_r_v<QString, F, Snowflake>
    Resolver(F f) : user(std::move(f)) {}
};

// discord flavored markdown subset -> qt rich text html. custom emoji become
// <img src="emoji:ID?size=N">, &animated=1 for a gif, for the document's loadResource to fill in
// spoilers are links "spoiler:N" (N counting from 0 in the message) until N is in revealed.
// channel mentions are links "channel:ID"
QString toHtml(const QString &src, const Resolver &names, const QSet<int> &revealed = {});

constexpr int InlineEmoji = 18;
constexpr int JumboEmoji = 32; // a message of nothing but emoji

// the text without markup, for one line previews: mentions as @name, custom emoji as :name:,
// no asterisks or backticks, line breaks as spaces
QString plainText(const QString &src, const Resolver &names);

// a <t:...> timestamp as discord shows it: style is one of t T d D f F R
QString timestampText(const QDateTime &when, QChar style);

// names as a server shows them: nicknames, its channels and roles
Resolver names(const Store *store, Snowflake guildId);

// css for QTextDocument::setDefaultStyleSheet
QString documentCss();

} // namespace tc::markdown
