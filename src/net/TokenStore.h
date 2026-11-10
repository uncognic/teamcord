#pragma once

#include <QString>
#include <QStringList>

#include <functional>

class QObject;

namespace tc::tokens {

// saved login tokens, kept in the os credential store (credential manager on windows, secret
// service on linux, keychain on macos), one per account. the store answers asynchronously,
// callbacks run on context's thread and are dropped if context is destroyed first.
// account is a key from accounts(): "main" is the one from before there could be several

// token is empty if none is saved or the store couldn't be read
void load(const QString &account, QObject *context, std::function<void(const QString &token)> done);
// error is empty on success
void save(const QString &account, const QString &token, QObject *context, std::function<void(const QString &error)> done = {});
void clear(const QString &account);

// the accounts in the order they were added, at least "main"
QStringList accounts();
void setAccounts(const QStringList &keys);
// a key for one more
QString newAccountKey();

} // namespace tc::tokens
