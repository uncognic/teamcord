#pragma once

#include <QString>

namespace tc::tokens {

// the saved login token, encrypted with dpapi so only this windows user can read it back
QString load();
// returns false if encryption failed, nothing is written then
bool save(const QString &token);
void clear();

} // namespace tc::tokens
