#pragma once

#include "model/Types.h"

#include <QString>

#include <functional>

namespace tc::markdown {

using UserResolver = std::function<QString(Snowflake)>;

// discord flavored markdown subset -> qt rich text html. custom emoji become
// <img src="emoji:ID?size=N">, for the document's loadResource to fill in
QString toHtml(const QString &src, const UserResolver &resolveUser);

constexpr int InlineEmoji = 18;
constexpr int JumboEmoji = 32; // a message of nothing but emoji

// css for QTextDocument::setDefaultStyleSheet
QString documentCss();

} // namespace tc::markdown
