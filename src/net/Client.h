#pragma once

#include "model/Store.h"
#include "net/Gateway.h"
#include "net/Rest.h"

#include <QJsonArray>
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
    // servers or channels were added, removed or reordered
    void structureChanged();

private:
    void onDispatch(const QString &type, const QJsonObject &d);
    void handleReady(const QJsonObject &d);

    void storeUser(const QJsonObject &u);
    void storeMember(Snowflake guildId, const QJsonObject &m);
    void addGuild(const QJsonObject &g, const QJsonArray &selfMember);
    void applyGuildSettings(const QJsonObject &entry);
    // the user's settings protobuf, base64. partial updates only carry what changed
    void applySettingsProto(const QString &base64, bool partial);
    void orderGuilds();
    // our permissions in a channel, from roles and overwrites
    quint64 permissions(const Guild &g, const Channel &c) const;
    // sidebar order for a guild's channels, hiding what we can't see
    void layoutGuild(Snowflake guildId);

    Store *store;
    Http *http;
    Rest rest;
    Gateway gateway;
    quint64 attempt = 0; // a logout or new login drops the pending start of an older one
};

} // namespace tc
