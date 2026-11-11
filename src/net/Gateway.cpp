#include "net/Gateway.h"

#include "model/Prefs.h"
#include "net/Identity.h"
#include "net/Json.h"

#include <QJsonDocument>
#include <QNetworkRequest>
#include <QRandomGenerator>

#include <zlib.h>

namespace tc {

namespace {

const char *GatewayUrl = "wss://gateway.discord.gg/?encoding=json&v=9";
// what discord ends each compressed message with
const QByteArrayView ZlibSuffix("\x00\x00\xff\xff", 4);

// what a user client advertises, it changes the READY shape (deduped users, lazy guilds etc)
constexpr int Capabilities = (1 << 0) | (1 << 2) | (1 << 3) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8)
                             | (1 << 9) | (1 << 10) | (1 << 12) | (1 << 13) | (1 << 14) | (1 << 17) | (1 << 19)
                             | (1 << 20);

// READY for a big account is several megabytes
constexpr qint64 MaxMessageSize = 256 * 1024 * 1024;

enum Op {
    Dispatch = 0,
    Heartbeat = 1,
    Identify = 2,
    PresenceUpdate = 3,
    VoiceStateUpdate = 4,
    RequestGuildMembers = 8,
    Resume = 6,
    Reconnect = 7,
    InvalidSession = 9,
    Hello = 10,
    HeartbeatAck = 11,
    StreamCreate = 18,
    StreamDelete = 19,
    StreamWatch = 20,
    StreamSetPaused = 22,
    GuildSubscriptionsBulk = 37,
};

// close codes after which retrying is pointless
bool isFatal(int code)
{
    return code == 4004 || code == 4010 || code == 4011 || code == 4012 || code == 4013 || code == 4014;
}

QString fatalReason(int code)
{
    switch (code) {
    case 4004: return QStringLiteral("Authentication failed. The token is invalid or expired.");
    case 4010: return QStringLiteral("Invalid shard.");
    case 4011: return QStringLiteral("Sharding required.");
    case 4012: return QStringLiteral("Invalid API version.");
    case 4013:
    case 4014: return QStringLiteral("Invalid intents.");
    default: return QStringLiteral("Disconnected (%1).").arg(code);
    }
}

json::Raw presence(const QString &status, bool afk = false, qint64 since = 0, const QString &customText = {},
                   const QString &customEmoji = {})
{
    QList<json::Raw> activities;
    // a custom status is an activity of type 4, what others see under our name
    if (!customText.isEmpty() || !customEmoji.isEmpty()) {
        QList<json::Field> a { { "name", "Custom Status" }, { "type", 4 }, { "state", customText } };
        if (!customEmoji.isEmpty())
            a << json::Field { "emoji", json::object({ { "name", customEmoji } }) };
        activities << json::object(a);
    }
    return json::object({ { "status", status },
                          { "since", since },
                          { "activities", json::array(activities) },
                          { "afk", afk } });
}

} // namespace

struct Gateway::Inflater {
    z_stream z {};
    bool ok = false;
    Inflater() { ok = inflateInit(&z) == Z_OK; }
    ~Inflater()
    {
        if (ok)
            inflateEnd(&z);
    }
};

Gateway::~Gateway() = default;

Gateway::Gateway(QObject *parent)
    : QObject(parent),
      ws(QStringLiteral("https://discord.com"), QWebSocketProtocol::VersionLatest, this)
{
    ws.setMaxAllowedIncomingMessageSize(MaxMessageSize);
    ws.setMaxAllowedIncomingFrameSize(MaxMessageSize);

    connect(&ws, &QWebSocket::textMessageReceived, this, &Gateway::onText);
    connect(&ws, &QWebSocket::binaryMessageReceived, this, &Gateway::onBinary);
    connect(&ws, &QWebSocket::disconnected, this, &Gateway::onClosed);
    connect(&heartbeatTimer, &QTimer::timeout, this, &Gateway::heartbeat);
    reconnectTimer.setSingleShot(true);
    connect(&reconnectTimer, &QTimer::timeout, this, [this] { open(resumeNext); });
}

void Gateway::setState(State s)
{
    if (st == s)
        return;
    st = s;
    emit stateChanged(s);
}

void Gateway::start(const QString &tok)
{
    token = tok;
    stopping = false;
    sessionId.clear();
    resumeUrl.clear();
    seq = -1;
    failures = 0;
    open(false);
}

void Gateway::stop()
{
    stopping = true;
    heartbeatTimer.stop();
    reconnectTimer.stop();
    ws.close(QWebSocketProtocol::CloseCodeNormal);
    // out now, in case there's no event loop left to send it later (the app quitting)
    ws.flush();
    setState(State::Offline);
}

void Gateway::open(bool resume)
{
    heartbeatTimer.stop();
    resumeNext = resume;
    QUrl url(QString::fromLatin1(GatewayUrl));
    // a big READY comes down a fraction of the size. a new stream for every connection
    pending.clear();
    inflater.reset();
    if (pref(Prefs::GatewayCompression)) {
        inflater = std::make_unique<Inflater>();
        if (inflater->ok)
            url.setQuery(url.query() + QStringLiteral("&compress=zlib-stream"));
        else
            inflater.reset();
    }
    if (resume && !resumeUrl.isEmpty()) {
        // resume_gateway_url is a bare host, keep our query
        QUrl r(resumeUrl);
        r.setQuery(url.query());
        url = r;
    }

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, Identity::instance().userAgent());
    req.setRawHeader("Accept-Language", Identity::instance().acceptLanguage().toUtf8());
    setState(State::Connecting);
    ws.open(req);
}

void Gateway::onClosed()
{
    heartbeatTimer.stop();
    if (stopping)
        return;

    const int code = ws.closeCode();
    if (isFatal(code)) {
        setState(State::Offline);
        emit fatal(code, fatalReason(code));
        return;
    }
    // invalid seq or session timed out: start over instead of resuming
    if (code == 4007 || code == 4009) {
        sessionId.clear();
        seq = -1;
    }
    scheduleReconnect();
}

void Gateway::scheduleReconnect()
{
    setState(State::Reconnecting);
    resumeNext = !sessionId.isEmpty();
    // 1s, 2s, 4s ... capped at 30s, with some jitter so clients don't stampede
    const int base = qMin(30000, 1000 << qMin(failures, 5));
    ++failures;
    reconnectTimer.start(base + QRandomGenerator::global()->bounded(500));
}

void Gateway::sendOp(int op, const QByteArray &data)
{
    if (ws.state() != QAbstractSocket::ConnectedState)
        return;
    const QByteArray payload = "{\"op\":" + QByteArray::number(op) + ",\"d\":" + data + "}";
    ws.sendTextMessage(QString::fromUtf8(payload));
}

void Gateway::onBinary(const QByteArray &data)
{
    if (!inflater)
        return;
    pending += data;
    if (!pending.endsWith(ZlibSuffix))
        return;
    z_stream &z = inflater->z;
    z.next_in = reinterpret_cast<Bytef *>(pending.data());
    z.avail_in = uInt(pending.size());
    QByteArray out;
    char chunk[32 * 1024];
    do {
        z.next_out = reinterpret_cast<Bytef *>(chunk);
        z.avail_out = sizeof chunk;
        const int r = inflate(&z, Z_SYNC_FLUSH);
        if (r != Z_OK && r != Z_BUF_ERROR) {
            // the stream is broken, only a new connection fixes that
            qWarning("gateway: couldn't decompress (%d), reconnecting", r);
            pending.clear();
            ws.abort();
            return;
        }
        out.append(chunk, qsizetype(sizeof chunk - z.avail_out));
    } while (z.avail_out == 0);
    pending.clear();
    onMessage(out);
}

void Gateway::onText(const QString &text)
{
    onMessage(text.toUtf8());
}

void Gateway::onMessage(const QByteArray &json)
{
    const QJsonObject msg = QJsonDocument::fromJson(json).object();
    const int op = msg.value(QStringLiteral("op")).toInt(-1);
    const QJsonValue d = msg.value(QStringLiteral("d"));
    const QJsonValue s = msg.value(QStringLiteral("s"));
    if (s.isDouble())
        seq = s.toInteger();

    switch (op) {
    case Hello: {
        const int interval = d.toObject().value(QStringLiteral("heartbeat_interval")).toInt(41250);
        acked = true;
        // the first beat lands at a random point in the interval, as the docs ask
        QTimer::singleShot(int(interval * QRandomGenerator::global()->generateDouble()), this, [this, interval] {
            if (ws.state() != QAbstractSocket::ConnectedState)
                return;
            heartbeat();
            heartbeatTimer.start(interval);
        });
        if (resumeNext && !sessionId.isEmpty())
            resume();
        else
            identify();
        break;
    }
    case HeartbeatAck:
        acked = true;
        if (heartbeatClock.isValid())
            emit latency(int(heartbeatClock.elapsed()));
        break;
    case Heartbeat:
        heartbeat();
        break;
    case Reconnect:
        // server wants us elsewhere, onClosed resumes since we still have a session
        ws.close(QWebSocketProtocol::CloseCode(4000));
        break;
    case InvalidSession: {
        const bool resumable = d.toBool();
        if (!resumable) {
            sessionId.clear();
            seq = -1;
        }
        // the docs ask for a 1-5s pause before trying again
        QTimer::singleShot(1000 + QRandomGenerator::global()->bounded(4000), this, [this, resumable] {
            if (resumable && !sessionId.isEmpty())
                resume();
            else
                identify();
        });
        break;
    }
    case Dispatch: {
        const QString type = msg.value(QStringLiteral("t")).toString();
        const QJsonObject data = d.toObject();
        if (type == QLatin1String("READY")) {
            sessionId = data.value(QStringLiteral("session_id")).toString();
            resumeUrl = data.value(QStringLiteral("resume_gateway_url")).toString();
            failures = 0;
            setState(State::Connected);
        } else if (type == QLatin1String("RESUMED")) {
            failures = 0;
            setState(State::Connected);
        }
        emit dispatch(type, data);
        break;
    }
    default:
        break;
    }
}

void Gateway::heartbeat()
{
    if (!acked) {
        // no ack since the last beat: the connection is dead even if the socket isn't
        ws.abort();
        return;
    }
    acked = false;
    heartbeatClock.start();
    sendOp(Heartbeat, seq < 0 ? QByteArray("null") : QByteArray::number(seq));
}

void Gateway::identify()
{
    setState(State::Identifying);
    const json::Raw d = json::object({
        { "token", token },
        { "capabilities", Capabilities },
        { "properties", Identity::instance().properties(true) },
        { "presence", presence(QStringLiteral("unknown")) },
        { "compress", false },
        { "client_state", json::object({ { "guild_versions", json::object({}) } }) },
    });
    sendOp(Identify, d.text);
}

void Gateway::resume()
{
    setState(State::Resuming);
    sendOp(Resume, json::object({ { "token", token }, { "session_id", sessionId }, { "seq", seq } }).text);
}

void Gateway::updatePresence(const QString &status, bool afk, qint64 since)
{
    sendOp(PresenceUpdate, presence(status, afk, since, customText, customEmoji).text);
}

void Gateway::subscribeChannel(Snowflake guildId, Snowflake channelId, const QList<std::pair<int, int>> &ranges)
{
    QList<json::Raw> chunks;
    for (const auto &[first, last] : ranges)
        chunks << json::array({ first, last });
    const json::Raw firstRows = json::array(chunks);
    const QByteArray cid = json::idString(channelId).toUtf8();
    const json::Raw guild = json::object({ { "typing", true },
                                           { "threads", true },
                                           { "activities", true },
                                           { "channels", json::object({ { cid.constData(), firstRows } }) } });
    const QByteArray gid = json::idString(guildId).toUtf8();
    sendOp(GuildSubscriptionsBulk,
           json::object({ { "subscriptions", json::object({ { gid.constData(), guild } }) } }).text);
}

void Gateway::updateVoiceState(Snowflake guildId, Snowflake channelId, bool mute, bool deaf, bool video)
{
    const auto idOrNull = [](Snowflake id) { return id ? json::Raw(json::idString(id)) : json::Raw(QJsonValue(QJsonValue::Null)); };
    sendOp(VoiceStateUpdate, json::object({ { "guild_id", idOrNull(guildId) },
                                            { "channel_id", idOrNull(channelId) },
                                            { "self_mute", mute },
                                            { "self_deaf", deaf },
                                            { "self_video", video } })
                                 .text);
}

void Gateway::watchStream(const QString &streamKey)
{
    sendOp(StreamWatch, json::object({ { "stream_key", streamKey } }).text);
}

void Gateway::createStream(Snowflake guildId, Snowflake channelId)
{
    const auto idOrNull = [](Snowflake id) { return id ? json::Raw(json::idString(id)) : json::Raw(QJsonValue(QJsonValue::Null)); };
    sendOp(StreamCreate, json::object({ { "type", guildId ? "guild" : "call" },
                                        { "guild_id", idOrNull(guildId) },
                                        { "channel_id", json::idString(channelId) },
                                        { "preferred_region", nullptr } })
                             .text);
}

void Gateway::setStreamPaused(const QString &streamKey, bool paused)
{
    sendOp(StreamSetPaused, json::object({ { "stream_key", streamKey }, { "paused", paused } }).text);
}

void Gateway::deleteStream(const QString &streamKey)
{
    sendOp(StreamDelete, json::object({ { "stream_key", streamKey } }).text);
}

void Gateway::requestMembers(Snowflake guildId, const QList<Snowflake> &userIds)
{
    // at most 100 ids per request
    for (qsizetype start = 0; start < userIds.size(); start += 100) {
        QList<json::Raw> ids;
        for (Snowflake id : userIds.mid(start, 100))
            ids << json::Raw(json::idString(id));
        sendOp(RequestGuildMembers, json::object({ { "guild_id", json::array({ json::idString(guildId) }) },
                                                   { "user_ids", json::array(ids) },
                                                   { "presences", false } })
                                        .text);
    }
}

} // namespace tc
