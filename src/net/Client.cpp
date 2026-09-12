#include "net/Client.h"

#include "net/Identity.h"
#include "net/Json.h"

#include <QJsonObject>
#include <QPointer>

namespace tc {

Client::Client(Store *store, Http *http, QObject *parent)
    : QObject(parent),
      store(store),
      http(http),
      rest(http)
{
    connect(&gateway, &Gateway::dispatch, this, &Client::onDispatch);
    connect(&gateway, &Gateway::stateChanged, this, &Client::stateChanged);
    connect(&gateway, &Gateway::latency, this, &Client::latencyChanged);
    connect(&gateway, &Gateway::fatal, this, [this](int, const QString &reason) { emit loginFailed(reason); });
}

void Client::login(const QString &token)
{
    gateway.stop();
    store->clear();
    rest.setToken(token);
    const quint64 mine = ++attempt;
    // the build number goes in the identify properties, so get it first
    QPointer<Client> self(this);
    Identity::instance().ensureBuildNumber(http, [self, mine, token] {
        if (self && self->attempt == mine)
            self->gateway.start(token);
    });
}

void Client::logout()
{
    ++attempt;
    gateway.stop();
    rest.setToken({});
    store->clear();
}

void Client::onDispatch(const QString &type, const QJsonObject &d)
{
    if (type == QLatin1String("READY"))
        handleReady(d);
}

void Client::handleReady(const QJsonObject &d)
{
    store->clear();
    const User self = json::user(d.value(QStringLiteral("user")).toObject());
    store->selfId = self.id;
    store->users.insert(self.id, self);
    emit ready();
}

} // namespace tc
