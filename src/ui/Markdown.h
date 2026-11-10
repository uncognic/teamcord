#pragma once

#include "model/Types.h"

#include <QSet>
#include <QString>

#include <functional>

namespace tc::markdown {

using UserResolver = std::function<QString(Snowflake)>;

// discord flavored markdown subset -> qt rich text html. custom emoji become
// <img src="emoji:ID?size=N">, &animated=1 for a gif, for the document's loadResource to fill in
// spoilers are links "spoiler:N" (N counting from 0 in the message) until N is in revealed
QString toHtml(const QString &src, const UserResolver &resolveUser, const QSet<int> &revealed = {});

constexpr int InlineEmoji = 18;
constexpr int JumboEmoji = 32; // a message of nothing but emoji

// the text without markup, for one line previews: mentions as @name, custom emoji as :name:,
// no asterisks or backticks, line breaks as spaces
QString plainText(const QString &src, const UserResolver &resolveUser);

// css for QTextDocument::setDefaultStyleSheet
QString documentCss();

} // namespace tc::markdown
