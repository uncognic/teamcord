#include "net/TokenStore.h"

#include <qtkeychain/keychain.h>

namespace tc::tokens {

namespace {

const QString Service = QStringLiteral("teamcord");
const QString Key = QStringLiteral("token");

} // namespace

void load(QObject *context, std::function<void(const QString &)> done)
{
    // jobs delete themselves once finished
    auto *job = new QKeychain::ReadPasswordJob(Service);
    job->setKey(Key);
    QObject::connect(job, &QKeychain::Job::finished, context, [done = std::move(done)](QKeychain::Job *j) {
        // not found and unreadable both mean logged out
        const auto *read = static_cast<QKeychain::ReadPasswordJob *>(j);
        done(read->error() == QKeychain::NoError ? read->textData() : QString());
    });
    job->start();
}

void save(const QString &token, QObject *context, std::function<void(const QString &)> done)
{
    auto *job = new QKeychain::WritePasswordJob(Service);
    job->setKey(Key);
    job->setTextData(token);
    QObject::connect(job, &QKeychain::Job::finished, context, [done = std::move(done)](QKeychain::Job *j) {
        if (done)
            done(j->error() == QKeychain::NoError ? QString() : j->errorString());
    });
    job->start();
}

void clear()
{
    auto *job = new QKeychain::DeletePasswordJob(Service);
    job->setKey(Key);
    job->start();
}

} // namespace tc::tokens
