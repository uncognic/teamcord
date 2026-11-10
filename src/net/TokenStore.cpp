#include "net/TokenStore.h"

#include <QRandomGenerator>
#include <QSettings>

#include <qtkeychain/keychain.h>

namespace tc::tokens {

namespace {

const QString Service = QStringLiteral("teamcord");
const QString Main = QStringLiteral("main");

// the first account keeps the entry it always had
QString keyFor(const QString &account)
{
    return account.isEmpty() || account == Main ? QStringLiteral("token") : QStringLiteral("token/") + account;
}

} // namespace

void load(const QString &account, QObject *context, std::function<void(const QString &)> done)
{
    // jobs delete themselves once finished
    auto *job = new QKeychain::ReadPasswordJob(Service);
    job->setKey(keyFor(account));
    QObject::connect(job, &QKeychain::Job::finished, context, [done = std::move(done)](QKeychain::Job *j) {
        // not found and unreadable both mean logged out
        const auto *read = static_cast<QKeychain::ReadPasswordJob *>(j);
        done(read->error() == QKeychain::NoError ? read->textData() : QString());
    });
    job->start();
}

void save(const QString &account, const QString &token, QObject *context, std::function<void(const QString &)> done)
{
    auto *job = new QKeychain::WritePasswordJob(Service);
    job->setKey(keyFor(account));
    job->setTextData(token);
    QObject::connect(job, &QKeychain::Job::finished, context, [done = std::move(done)](QKeychain::Job *j) {
        if (done)
            done(j->error() == QKeychain::NoError ? QString() : j->errorString());
    });
    job->start();
}

void clear(const QString &account)
{
    auto *job = new QKeychain::DeletePasswordJob(Service);
    job->setKey(keyFor(account));
    job->start();
}

QStringList accounts()
{
    QStringList keys = QSettings().value(QStringLiteral("accounts/keys")).toStringList();
    keys.removeAll(QString());
    keys.removeDuplicates();
    if (keys.isEmpty())
        keys << Main;
    return keys;
}

void setAccounts(const QStringList &keys)
{
    QSettings().setValue(QStringLiteral("accounts/keys"), keys);
}

QString newAccountKey()
{
    const QStringList taken = accounts();
    QString key;
    do
        key = QString::number(QRandomGenerator::global()->generate(), 16);
    while (taken.contains(key) || key == Main);
    return key;
}

} // namespace tc::tokens
