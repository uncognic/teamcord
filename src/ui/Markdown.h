#pragma once

#include "model/Types.h"

#include <QString>

#include <functional>

namespace tc::markdown {

using UserResolver = std::function<QString(Snowflake)>;

// discord flavored markdown subset -> qt rich text html
QString toHtml(const QString &src, const UserResolver &resolveUser);

// css for QTextDocument::setDefaultStyleSheet
QString documentCss();

} // namespace tc::markdown
