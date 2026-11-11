#pragma once

#include "model/Types.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QNetworkProxy>
#include <QWebSocket>

#include <memory>

namespace tc {

// the realtime websocket connection: heartbeats, identify/resume, reconnects
class Gateway : public QObject
{
    Q_OBJECT
public:
    enum class State { Offline, Connecting, Identifying, Resuming, Connected, Reconnecting };
    Q_ENUM(State)

    explicit Gateway(QObject *parent = nullptr);
    ~Gateway() override;

    void start(const QString &token);
    void stop();
    State state() const { return st; }
    // the socket's gone, everything sent before stop() with it
    bool closed() const { return ws.state() == QAbstractSocket::UnconnectedState; }
    // this connection's session, as READY said
    QString session() const { return sessionId; }

    // this session's status. afk with since (msecs) when it went idle on its own
    void updatePresence(const QString &status, bool afk = false, qint64 since = 0);
    // our custom status, sent with the next presence update
    void setCustomStatus(const QString &text, const QString &emoji)
    {
        customText = text;
        customEmoji = emoji;
    }
    // answers come back as GUILD_MEMBERS_CHUNK dispatches
    void requestMembers(Snowflake guildId, const QList<Snowflake> &userIds);
    // join a voice channel (or a dm call, guild 0), change mute and deafen, or leave with channel 0.
    // discord answers with VOICE_STATE_UPDATE and VOICE_SERVER_UPDATE
    void updateVoiceState(Snowflake guildId, Snowflake channelId, bool mute, bool deaf, bool video = false);
    // someone's go live stream in the call we're in: STREAM_CREATE and STREAM_SERVER_UPDATE
    // follow, or STREAM_DELETE. deleting one that isn't ours stops watching it
    void watchStream(const QString &streamKey);
    // go live in the call we're in: the same events come back, for our own key
    void createStream(Snowflake guildId, Snowflake channelId);
    void deleteStream(const QString &streamKey);
    // a stream starts out paused: nobody watching gets anything until it's unpaused
    void setStreamPaused(const QString &streamKey, bool paused);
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
    // compressed: pieces of the stream, a message is complete when it ends in 00 00 ff ff
    void onBinary(const QByteArray &data);
    void onMessage(const QByteArray &json);
    void onClosed();
    void sendOp(int op, const QByteArray &data);
    void heartbeat();
    void identify();
    void resume();
    void setState(State s);
    void scheduleReconnect();

    QWebSocket ws;
    // one zlib stream for the whole connection, so every message builds on the ones before
    struct Inflater;
    std::unique_ptr<Inflater> inflater;
    QByteArray pending; // compressed bytes of a message not complete yet
    QTimer heartbeatTimer;
    QTimer reconnectTimer;
    QElapsedTimer heartbeatClock;
    QString token;
    QString customText;
    QString customEmoji;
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
