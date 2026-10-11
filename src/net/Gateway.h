#pragma once

#include "model/Types.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QNetworkProxy>
#include <QWebSocket>

namespace tc {

// the realtime websocket connection: heartbeats, identify/resume, reconnects
class Gateway : public QObject
{
    Q_OBJECT
public:
    enum class State { Offline, Connecting, Identifying, Resuming, Connected, Reconnecting };
    Q_ENUM(State)

    explicit Gateway(QObject *parent = nullptr);

    void start(const QString &token);
    void stop();
    State state() const { return st; }

    // this session's status. afk with since (msecs) when it went idle on its own
    void updatePresence(const QString &status, bool afk = false, qint64 since = 0);
    // answers come back as GUILD_MEMBERS_CHUNK dispatches
    void requestMembers(Snowflake guildId, const QList<Snowflake> &userIds);
    // follow a channel's member sidebar (first 100 rows), typing and activities in its guild.
    // replaces what we followed in that guild before. answers come as GUILD_MEMBER_LIST_UPDATE
    // used from the next connection on
    void setProxy(const QNetworkProxy &proxy) { ws.setProxy(proxy); }
    // follow the member list for this channel, rows in [first, last] chunks
    void subscribeChannel(Snowflake guildId, Snowflake channelId, const QList<std::pair<int, int>> &ranges = { { 0, 99 } });

signals:
    void dispatch(const QString &type, const QJsonObject &data);
    void stateChanged(State state);
    void latency(int ms);
    // the token was rejected or the session can't continue, don't retry
    void fatal(int code, const QString &reason);

private:
    void open(bool resume);
    void onText(const QString &text);
    void onClosed();
    void sendOp(int op, const QByteArray &data);
    void heartbeat();
    void identify();
    void resume();
    void setState(State s);
    void scheduleReconnect();

    QWebSocket ws;
    QTimer heartbeatTimer;
    QTimer reconnectTimer;
    QElapsedTimer heartbeatClock;
    QString token;
    QString sessionId;
    QString resumeUrl;
    qint64 seq = -1;
    bool acked = true;
    bool stopping = false;
    bool resumeNext = false;
    int failures = 0;
    State st = State::Offline;
};

} // namespace tc
