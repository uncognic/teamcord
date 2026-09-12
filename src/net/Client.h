#pragma once

#include "model/Store.h"
#include "net/Gateway.h"
#include "net/Rest.h"

#include <QObject>

namespace tc {

class Http;

// one logged in account: talks to discord and keeps the Store up to date
class Client : public QObject
{
    Q_OBJECT
public:
    Client(Store *store, Http *http, QObject *parent = nullptr);

    void login(const QString &token);
    // disconnects and forgets the session here. the token itself stays valid on discord's side
    void logout();
    Gateway::State state() const { return gateway.state(); }

signals:
    void stateChanged(Gateway::State state);
    void latencyChanged(int ms);
    // the token was rejected or the session can't go on, nothing will retry
    void loginFailed(const QString &reason);
    // READY arrived and the store was refilled
    void ready();

private:
    void onDispatch(const QString &type, const QJsonObject &d);
    void handleReady(const QJsonObject &d);

    Store *store;
    Http *http;
    Rest rest;
    Gateway gateway;
    quint64 attempt = 0; // a logout or new login drops the pending start of an older one
};

} // namespace tc
