#pragma once

#include <QString>

#include <functional>

class QObject;

namespace tc::tokens {

// the saved login token, kept in the os credential store (credential manager on windows,
// secret service on linux, keychain on macos). the store answers asynchronously, callbacks
// run on context's thread and are dropped if context is destroyed first

// token is empty if none is saved or the store couldn't be read
void load(QObject *context, std::function<void(const QString &token)> done);
// error is empty on success
void save(const QString &token, QObject *context, std::function<void(const QString &error)> done = {});
void clear();

} // namespace tc::tokens
