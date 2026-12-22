#include "voice/VoiceConnection.h"

#include "model/Prefs.h"
#include "net/Identity.h"
#include "voice/Dave.h"
#include "voice/H264Packetizer.h"
#include "voice/VideoDecoder.h"
#include "voice/TransportCipher.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QAudioSource>
#include <QCoreApplication>
#include <QDateTime>
#include <QKeyEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMediaDevices>
#include <QNetworkRequest>
#include <QSet>
#include <QRandomGenerator>
#include <QSettings>
#include <QUuid>
#include <QUdpSocket>
#include <QtEndian>
#include <QtMath>

#include <opus/opus.h>
#include <rnnoise.h>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace tc {

namespace {

constexpr int Rate = 48000;
constexpr int FrameSamples = 960; // 20 ms at 48 kHz
constexpr int MaxPacket = 4000;
const char *Mode = "aead_aes256_gcm_rtpsize";
constexpr int OpusType = 120;
constexpr int H264Type = 101; // what we offer h264 as, discord sends it back with this
constexpr int H264RtxType = 102;

enum Op {
    Identify = 0,
    SelectProtocol = 1,
    Ready = 2,
    Heartbeat = 3,
    SessionDescription = 4,
    Speaking = 5,
    HeartbeatAck = 6,
    Resume = 7,
    Hello = 8,
    Resumed = 9,
    ClientsConnect = 11,
    Video = 12,
    ClientDisconnect = 13,
    MediaSinkWants = 15,
    DavePrepareTransition = 21,
    DaveExecuteTransition = 22,
    DaveTransitionReady = 23,
    DavePrepareEpoch = 24,
    DaveExternalSender = 25,
    DaveKeyPackage = 26,
    DaveProposals = 27,
    DaveCommitWelcome = 28,
    DaveAnnounceCommit = 29,
    DaveWelcome = 30,
    DaveInvalidCommitWelcome = 31,
};

// a sample of any format the device gives as a float in [-1, 1]
float sampleAt(const char *p, QAudioFormat::SampleFormat f)
{
    switch (f) {
    case QAudioFormat::UInt8: return (quint8(*p) - 128) / 128.0f;
    case QAudioFormat::Int16: return qFromUnaligned<qint16>(p) / 32768.0f;
    case QAudioFormat::Int32: return float(qFromUnaligned<qint32>(p) / 2147483648.0);
    case QAudioFormat::Float: return qFromUnaligned<float>(p);
    default: return 0;
    }
}

void putSample(char *p, QAudioFormat::SampleFormat f, float v)
{
    v = std::clamp(v, -1.0f, 1.0f);
    switch (f) {
    case QAudioFormat::UInt8: *p = char(quint8(v * 127 + 128)); break;
    case QAudioFormat::Int16: qToUnaligned<qint16>(qint16(v * 32767), p); break;
    case QAudioFormat::Int32: qToUnaligned<qint32>(qint32(double(v) * 2147483647.0), p); break;
    case QAudioFormat::Float: qToUnaligned<float>(v, p); break;
    default: break;
    }
}

// 48 kHz in the device's own channels and sample format if it'll take it, else what it prefers
QAudioFormat formatFor(const QAudioDevice &dev, int channels)
{
    QAudioFormat f;
    f.setSampleRate(Rate);
    f.setChannelCount(channels);
    f.setSampleFormat(QAudioFormat::Int16);
    return dev.isFormatSupported(f) ? f : dev.preferredFormat();
}

QAudioDevice pickDevice(const QList<QAudioDevice> &all, const QAudioDevice &fallback, const QString &wanted)
{
    for (const QAudioDevice &d : all)
        if (!wanted.isEmpty() && QString::fromUtf8(d.id()) == wanted)
            return d;
    return fallback;
}

} // namespace

VoiceConnection::VoiceConnection(const VoiceServer &s, QObject *parent)
    : QObject(parent), server(s)
{
    clock.start();
    cipher = std::make_unique<TransportCipher>();
    dave = std::make_unique<Dave>(server.userId, daveGroup());
    connect(&ws, &QWebSocket::connected, this, [this] {
        // the server id is the guild, or for a dm call the channel, or for a stream its rtc server
        const QString serverId = QString::number(server.rtcServerId ? server.rtcServerId : server.guildId ? server.guildId : server.channelId);
        if (resuming) {
            // the same session picks up where it was: same udp, same keys, same encryption group
            send(Resume, QJsonObject { { QStringLiteral("server_id"), serverId },
                                       { QStringLiteral("session_id"), server.sessionId },
                                       { QStringLiteral("token"), server.token },
                                       { QStringLiteral("seq_ack"), seqAck } });
            return;
        }
        QJsonObject d {
            { QStringLiteral("server_id"), serverId },
            { QStringLiteral("user_id"), QString::number(server.userId) },
            { QStringLiteral("session_id"), server.sessionId },
            { QStringLiteral("token"), server.token },
            { QStringLiteral("max_dave_protocol_version"), Dave::maxVersion() },
        };
        // video either way: a stream's screen, or in a call the cameras
        if (watching())
            d.insert(QStringLiteral("channel_id"), QString::number(server.channelId));
        d.insert(QStringLiteral("video"), true);
        d.insert(QStringLiteral("streams"), QJsonArray { QJsonObject { { QStringLiteral("type"), watching() ? QStringLiteral("screen") : QStringLiteral("video") },
                                                                      { QStringLiteral("rid"), QStringLiteral("100") },
                                                                      { QStringLiteral("quality"), 100 } } });
        send(Identify, d);
    });
    connect(&ws, &QWebSocket::textMessageReceived, this, &VoiceConnection::onText);
    connect(&ws, &QWebSocket::binaryMessageReceived, this, &VoiceConnection::onBinary);
    connect(&ws, &QWebSocket::disconnected, this, &VoiceConnection::onClosed);
    connect(&heartbeatTimer, &QTimer::timeout, this, &VoiceConnection::heartbeat);
    reconnectTimer.setSingleShot(true);
    connect(&reconnectTimer, &QTimer::timeout, this, &VoiceConnection::connectSocket);
    discoveryTimer.setInterval(1000);
    // a few bytes every 5 s, as discord's own clients do: home routers forget a udp mapping that
    // only ever sees traffic coming in, and then nothing arrives (listening with the microphone off)
    paceTimer.setTimerType(Qt::PreciseTimer);
    paceTimer.setInterval(2);
    connect(&paceTimer, &QTimer::timeout, this, &VoiceConnection::sendPaced);
    // once a second, as webrtc does: viewers line the picture up with the sound by it
    senderReportTimer.setInterval(1000);
    statsTimer.setInterval(5000);
    connect(&statsTimer, &QTimer::timeout, this, &VoiceConnection::logStats);
    statsTimer.start();
    connect(&senderReportTimer, &QTimer::timeout, this, &VoiceConnection::sendSenderReport);
    keepAliveTimer.setInterval(5000);
    connect(&keepAliveTimer, &QTimer::timeout, this, [this] {
        if (!udp || !discovered)
            return;
        char beat[8] = {};
        qToLittleEndian<quint32>(keepAlives++, beat);
        udp->writeDatagram(beat, 8, QHostAddress(udpHost), udpPort);
    });
    connect(&discoveryTimer, &QTimer::timeout, this, &VoiceConnection::discoverIp);
    silenceTimer.setInterval(100);
    connect(&silenceTimer, &QTimer::timeout, this, [this] {
        const qint64 now = clock.elapsed();
        for (auto it = lastHeard.begin(); it != lastHeard.end();) {
            if (now - it.value() > 250) {
                emit speakingChanged(it.key(), false);
                it = lastHeard.erase(it);
            } else {
                ++it;
            }
        }
    });
    silenceTimer.start();
    playoutTimer.setTimerType(Qt::PreciseTimer);
    playoutTimer.setInterval(5);
    connect(&playoutTimer, &QTimer::timeout, this, &VoiceConnection::playout);
    playoutTimer.start();
    qApp->installEventFilter(this);
    // a headset plugged in or out, the default changed in windows, another one picked in the
    // preferences: the call moves over. windows says so a few times in a row, so once it settles
    deviceTimer.setSingleShot(true);
    deviceTimer.setInterval(400);
    connect(&deviceTimer, &QTimer::timeout, this, &VoiceConnection::followDevices);
    auto *devices = new QMediaDevices(this);
    connect(devices, &QMediaDevices::audioInputsChanged, &deviceTimer, qOverload<>(&QTimer::start));
    connect(devices, &QMediaDevices::audioOutputsChanged, &deviceTimer, qOverload<>(&QTimer::start));
    connect(&Prefs::instance(), &Prefs::changed, this, [this](Prefs::Key k) {
        if (k == Prefs::VoiceInputDevice || k == Prefs::VoiceOutputDevice)
            deviceTimer.start();
    });
    int err = 0;
    encoder = opus_encoder_create(Rate, 2, OPUS_APPLICATION_VOIP, &err);
    if (encoder) {
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(64000));
        opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(1));
        opus_encoder_ctl(encoder, OPUS_SET_PACKET_LOSS_PERC(5));
    }
    connectSocket();
}

VoiceConnection::~VoiceConnection()
{
    if (denoiser)
        rnnoise_destroy(denoiser);
    stopAudio();
    ws.abort();
    if (encoder)
        opus_encoder_destroy(encoder);
    for (OpusDecoder *d : std::as_const(decoders))
        opus_decoder_destroy(d);
}

QString VoiceConnection::statusText() const
{
    switch (st) {
    case State::Connecting: return tr("Connecting to voice...");
    case State::Reconnecting: return tr("Voice connection lost, reconnecting...");
    case State::Failed: return reason.isEmpty() ? tr("Voice disconnected") : tr("Voice disconnected: %1").arg(reason);
    case State::Connected: break;
    }
    return encrypted() ? tr("Voice connected, end to end encrypted") : tr("Voice connected");
}

bool VoiceConnection::encrypted() const
{
    return dave && dave->version() > 0;
}

void VoiceConnection::setState(State s, const QString &why)
{
    reason = why;
    if (st == s)
        return;
    st = s;
    emit stateChanged(s);
}

void VoiceConnection::connectSocket()
{
    QString host = server.endpoint;
    if (host.endsWith(QLatin1String(":80")))
        host.chop(3);
    // discord gives a bare host. a full ws:// address is a local test server
    QUrl url(host.startsWith(QLatin1String("ws://")) ? host + QStringLiteral("/?v=8") : QStringLiteral("wss://%1/?v=8").arg(host));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, Identity::instance().userAgent());
    // a resume says how far it got, a new session starts from nothing
    if (!resuming)
        seqAck = -1;
    ws.open(req);
}

void VoiceConnection::send(int op, const QJsonObject &d)
{
    ws.sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject { { QStringLiteral("op"), op }, { QStringLiteral("d"), d } })
                                             .toJson(QJsonDocument::Compact)));
}

void VoiceConnection::sendBinary(int op, const QByteArray &payload)
{
    // ours have no sequence number, only the opcode
    ws.sendBinaryMessage(QByteArray(1, char(op)) + payload);
}

void VoiceConnection::heartbeat()
{
    send(Heartbeat, QJsonObject { { QStringLiteral("t"), clock.elapsed() }, { QStringLiteral("seq_ack"), seqAck } });
}

void VoiceConnection::onText(const QString &text)
{
    const QJsonObject msg = QJsonDocument::fromJson(text.toUtf8()).object();
    const int op = msg.value(QStringLiteral("op")).toInt(-1);
    const QJsonObject d = msg.value(QStringLiteral("d")).toObject();
    if (msg.contains(QStringLiteral("seq")))
        seqAck = msg.value(QStringLiteral("seq")).toInt();

    switch (op) {
    case Hello: {
        const int interval = int(msg.value(QStringLiteral("d")).toObject().value(QStringLiteral("heartbeat_interval")).toDouble(13750));
        heartbeatTimer.start(qMax(1000, interval));
        heartbeat();
        break;
    }
    case Resumed:
        qInfo("voice: resumed");
        resuming = false;
        reconnects = 0;
        setState(State::Connected);
        break;
    case HeartbeatAck:
        lastPing = int(clock.elapsed() - qint64(d.value(QStringLiteral("t")).toDouble()));
        break;
    case Ready: {
        ssrc = quint32(d.value(QStringLiteral("ssrc")).toDouble());
        qInfo("voice: ready, ssrc %u, udp %s:%d", ssrc, qPrintable(d.value(QStringLiteral("ip")).toString()),
              d.value(QStringLiteral("port")).toInt());
        udpHost = d.value(QStringLiteral("ip")).toString();
        udpPort = quint16(d.value(QStringLiteral("port")).toInt());
        // what our video goes out on, when we're the one streaming. a new session's, not the one
        // before a reconnect: the server knows nothing of those
        videoSsrc = 0;
        sentVideo.fill({});
        for (const QJsonValue &v : d.value(QStringLiteral("streams")).toArray()) {
            const QJsonObject st = v.toObject();
            if (!videoSsrc)
                videoSsrc = quint32(st.value(QStringLiteral("ssrc")).toDouble());
        }
        // given none, the official client takes the one after its audio's. its retransmissions
        // always go on the one after the video's, whatever ready said
        if (!videoSsrc && ssrc)
            videoSsrc = ssrc + 1;
        rtxSsrc = videoSsrc ? videoSsrc + 1 : 0;
        // sequence numbers start anywhere, as webrtc's do
        videoSeq = quint16(QRandomGenerator::global()->bounded(1, 0x8000));
        rtxSeq = quint16(QRandomGenerator::global()->bounded(1, 0x8000));
        transportSeq = 1;
        bool modeOk = false;
        for (const QJsonValue &m : d.value(QStringLiteral("modes")).toArray())
            modeOk = modeOk || m.toString() == QLatin1String(Mode);
        if (!modeOk) {
            setState(State::Failed, tr("the voice server doesn't offer the encryption Teamcord uses"));
            ws.close();
            return;
        }
        // a new socket and new keys: nothing sealed for the old ones goes out, and video starts over
        paced.clear();
        pacedBytes = 0;
        needKeyframe = true;
        delete udp;
        udp = new QUdpSocket(this);
        connect(udp, &QUdpSocket::readyRead, this, &VoiceConnection::onUdp);
        udp->bind();
        // a keyframe of a stream arrives as a hundred or more packets at once: room for them while
        // the ui thread is busy, and for ours going out
        udp->setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, 4 << 20);
        udp->setSocketOption(QAbstractSocket::SendBufferSizeSocketOption, 1 << 20);
        discovered = false;
        discoveryTries = 0;
        discoverIp();
        discoveryTimer.start();
        break;
    }
    case SessionDescription: {
        QByteArray key;
        for (const QJsonValue &b : d.value(QStringLiteral("secret_key")).toArray())
            key += char(b.toInt());
        if (!cipher->setKey(key)) {
            setState(State::Failed, tr("couldn't set up the voice encryption"));
            ws.close();
            return;
        }
        const int version = d.value(QStringLiteral("dave_protocol_version")).toInt();
        if (watching()) {
            videoCodec = d.value(QStringLiteral("video_codec")).toString();
            if (!videoCodec.isEmpty() && videoCodec.compare(QLatin1String("H264"), Qt::CaseInsensitive) != 0)
                qWarning("voice: the stream is %s, only h264 can be shown", qPrintable(videoCodec));
        }
        qInfo("voice: session described, mode %s, dave version %d", qPrintable(d.value(QStringLiteral("mode")).toString()), version);
        if (version > 0) {
            const QByteArray kp = dave->start(version);
            if (!kp.isEmpty())
                sendBinary(DaveKeyPackage, kp);
        }
        reconnects = 0;
        if (sendingVideo())
            announceVideo();
        setState(State::Connected);
        startAudio();
        break;
    }
    case Speaking: {
        const Snowflake user = d.value(QStringLiteral("user_id")).toString().toULongLong();
        const quint32 theirs = quint32(d.value(QStringLiteral("ssrc")).toDouble());
        if (user && theirs) {
            ssrcUsers.insert(theirs, user);
            dave->addUser(user);
        }
        break;
    }
    case Video: {
        const Snowflake user = d.value(QStringLiteral("user_id")).toString().toULongLong();
        if (!user)
            break;
        // their camera went off
        if (!quint32(d.value(QStringLiteral("video_ssrc")).toDouble())) {
            forgetVideo(user);
            break;
        }
        const quint32 audio = quint32(d.value(QStringLiteral("audio_ssrc")).toDouble());
        if (audio)
            ssrcUsers.insert(audio, user);
        const quint32 mainVideo = quint32(d.value(QStringLiteral("video_ssrc")).toDouble());
        QList<quint32> mine { mainVideo };
        if (const quint32 rtx = quint32(d.value(QStringLiteral("rtx_ssrc")).toDouble()); rtx && mainVideo)
            rtxMedia.insert(rtx, mainVideo);
        for (const QJsonValue &v : d.value(QStringLiteral("streams")).toArray()) {
            const quint32 media = quint32(v.toObject().value(QStringLiteral("ssrc")).toDouble());
            mine << media;
            if (const quint32 rtx = quint32(v.toObject().value(QStringLiteral("rtx_ssrc")).toDouble()); rtx && media)
                rtxMedia.insert(rtx, media);
        }
        QJsonObject wants { { QStringLiteral("any"), 100 } };
        for (quint32 v : std::as_const(mine))
            if (v) {
                videoUsers.insert(v, user);
                wants.insert(QString::number(v), 100);
            }
        dave->addUser(user);
        // the best there is of it
        send(MediaSinkWants, wants);
        qInfo("voice: video from %llu on %d ssrc(s)", user, int(videoUsers.size()));
        break;
    }
    case ClientsConnect:
        for (const QJsonValue &v : d.value(QStringLiteral("user_ids")).toArray())
            dave->addUser(v.toString().toULongLong());
        break;
    case ClientDisconnect: {
        const Snowflake user = d.value(QStringLiteral("user_id")).toString().toULongLong();
        dave->removeUser(user);
        forgetVideo(user);
        for (auto it = ssrcUsers.begin(); it != ssrcUsers.end();) {
            if (it.value() != user) {
                ++it;
                continue;
            }
            if (OpusDecoder *dec = decoders.take(it.key()))
                opus_decoder_destroy(dec);
            jitter.remove(it.key());
            it = ssrcUsers.erase(it);
        }
        break;
    }
    case DavePrepareTransition: {
        const int id = d.value(QStringLiteral("transition_id")).toInt();
        dave->prepareTransition(id, d.value(QStringLiteral("protocol_version")).toInt());
        if (id != 0)
            send(DaveTransitionReady, QJsonObject { { QStringLiteral("transition_id"), id } });
        break;
    }
    case DaveExecuteTransition: {
        const int id = d.value(QStringLiteral("transition_id")).toInt();
        const bool done = dave->executeTransition(id);
        qInfo("voice: dave transition %d executed%s, version %d", id, done ? "" : " (not the one we had ready)", dave->version());
        break;
    }
    case DavePrepareEpoch:
        // a new group: everyone sends a key package again
        if (d.value(QStringLiteral("epoch")).toInt() == 1) {
            const QByteArray kp = dave->start(d.value(QStringLiteral("protocol_version")).toInt());
            if (!kp.isEmpty())
                sendBinary(DaveKeyPackage, kp);
        }
        break;
    default:
        break;
    }
}

void VoiceConnection::onBinary(const QByteArray &data)
{
    // the server's: a sequence number, the opcode, then what it carries
    if (data.size() < 3)
        return;
    seqAck = qFromBigEndian<quint16>(data.constData());
    const int op = quint8(data.at(2));
    const QByteArray payload = data.mid(3);
    switch (op) {
    case DaveExternalSender:
        dave->setExternalSender(payload);
        break;
    case DaveProposals: {
        const QByteArray commitWelcome = dave->processProposals(payload);
        if (!commitWelcome.isEmpty())
            sendBinary(DaveCommitWelcome, commitWelcome);
        break;
    }
    case DaveAnnounceCommit:
    case DaveWelcome: {
        if (payload.size() < 2)
            return;
        const int id = qFromBigEndian<quint16>(payload.constData());
        const QByteArray rest = payload.mid(2);
        const bool ok = op == DaveAnnounceCommit ? dave->processCommit(rest) : dave->processWelcome(rest);
        qInfo("voice: dave %s for transition %d %s", op == DaveAnnounceCommit ? "commit" : "welcome", id, ok ? "applied" : "failed");
        if (!ok) {
            // the group's broken for us: say so and come back in with a fresh key package
            send(DaveInvalidCommitWelcome, QJsonObject { { QStringLiteral("transition_id"), id } });
            const QByteArray kp = dave->start(dave->version());
            if (!kp.isEmpty())
                sendBinary(DaveKeyPackage, kp);
            return;
        }
        dave->prepareTransition(id, dave->version());
        if (id != 0)
            send(DaveTransitionReady, QJsonObject { { QStringLiteral("transition_id"), id } });
        break;
    }
    default:
        break;
    }
}

void VoiceConnection::onClosed()
{
    heartbeatTimer.stop();
    discoveryTimer.stop();
    if (st == State::Failed) {
        keepAliveTimer.stop();
        return;
    }
    const int code = ws.closeCode();
    lastCloseCode = code;
    qInfo("voice: socket closed, code %d, \"%s\"", code, qPrintable(ws.closeReason()));
    // 4014: disconnected on purpose (kicked, moved, channel gone), 4004/4006/4009: the session is no
    // good any more, 4017: discord wants end to end encryption we couldn't do, 4021/4022: rate
    // limited, the call ended. the rest (a server restarting, the network dropping) is worth a resume
    static const QList<int> final { 4004, 4006, 4009, 4011, 4014, 4016, 4017, 4021, 4022 };
    if (final.contains(code) || reconnects >= 5) {
        keepAliveTimer.stop();
        stopAudio();
        QString why;
        if (code == 4017)
            why = tr("end to end encryption failed");
        else if (code == 4006 || code == 4009)
            why = tr("the session ended");
        else if (code == 4022)
            why = tr("the call ended");
        else if (reconnects >= 5)
            why = tr("couldn't reconnect");
        setState(State::Failed, why);
        return;
    }
    ++reconnects;
    setState(State::Reconnecting);
    // only a session that got going can be resumed, one that didn't starts over
    resuming = discovered && cipher->ready();
    // a resume keeps the udp socket and nothing discovers it again: the keep alives carry on
    if (!resuming) {
        keepAliveTimer.stop();
        stopAudio();
        dave = std::make_unique<Dave>(server.userId, daveGroup());
    }
    reconnectTimer.start(1000 * reconnects);
}

void VoiceConnection::discoverIp()
{
    if (discovered || !udp)
        return;
    if (++discoveryTries > 5) {
        discoveryTimer.stop();
        setState(State::Failed, tr("couldn't reach the voice server"));
        ws.close();
        return;
    }
    // type 1, length 70, our ssrc, then room for the answer
    QByteArray packet(74, '\0');
    qToBigEndian<quint16>(1, packet.data());
    qToBigEndian<quint16>(70, packet.data() + 2);
    qToBigEndian<quint32>(ssrc, packet.data() + 4);
    udp->writeDatagram(packet, QHostAddress(udpHost), udpPort);
}

void VoiceConnection::onUdp()
{
    while (udp && udp->hasPendingDatagrams()) {
        QByteArray packet(qsizetype(udp->pendingDatagramSize()), Qt::Uninitialized);
        udp->readDatagram(packet.data(), packet.size());
        if (!discovered) {
            if (packet.size() < 74 || qFromBigEndian<quint16>(packet.constData()) != 2)
                continue;
            discovered = true;
            discoveryTimer.stop();
            keepAliveTimer.start();
            qInfo("voice: ip discovery answered");
            const QString address = QString::fromLatin1(packet.constData() + 8);
            const quint16 port = qFromBigEndian<quint16>(packet.constData() + 72);
            QJsonObject select {
                { QStringLiteral("protocol"), QStringLiteral("udp") },
                { QStringLiteral("data"), QJsonObject { { QStringLiteral("address"), address },
                                                        { QStringLiteral("port"), port },
                                                        { QStringLiteral("mode"), QLatin1String(Mode) } } },
            };
            // what we can play and send: opus, and h264 for streams and cameras
            select.insert(QStringLiteral("codecs"),
                              QJsonArray { QJsonObject { { QStringLiteral("name"), QStringLiteral("opus") },
                                                         { QStringLiteral("type"), QStringLiteral("audio") },
                                                         { QStringLiteral("priority"), 1000 },
                                                         { QStringLiteral("payload_type"), OpusType } },
                                           QJsonObject { { QStringLiteral("name"), QStringLiteral("H264") },
                                                         { QStringLiteral("type"), QStringLiteral("video") },
                                                         { QStringLiteral("priority"), 1000 },
                                                         { QStringLiteral("payload_type"), H264Type },
                                                         { QStringLiteral("rtx_payload_type"), H264RtxType },
                                                         { QStringLiteral("encode"), true },
                                                         { QStringLiteral("decode"), true } } });
            // names this connection's media session, as the official client does for video
            select.insert(QStringLiteral("rtc_connection_id"), QUuid::createUuid().toString(QUuid::WithoutBraces));
            send(SelectProtocol, select);
            continue;
        }
        receivePacket(packet);
    }
}

void VoiceConnection::receivePacket(const QByteArray &p)
{
    if (p.size() < 12)
        return; // not even an rtp header (anything can arrive on a udp port)
    // rtcp (payload types 200 to 206 where rtp's would be): what the server says about our video
    if (p.size() >= 8 + TransportCipher::TagSize + 4 && quint8(p.at(1)) >= 200 && quint8(p.at(1)) <= 206) {
        if (sendingVideo())
            receiveRtcp(p);
        return;
    }
    // rtp: payload type 120 is opus, 101 h264 on a stream, 102 a resent piece of one
    const int payloadType = quint8(p.at(1)) & 0x7f;
    if (p.size() < 12 + TransportCipher::TagSize + 4 || (payloadType != OpusType && payloadType != H264Type && payloadType != H264RtxType)
        || !cipher->ready())
        return;
    const int csrcs = quint8(p.at(0)) & 0x0f;
    const bool extension = quint8(p.at(0)) & 0x10;
    qsizetype header = 12 + 4 * csrcs;
    int extensionWords = 0;
    if (extension) {
        // the extension's 4 byte preamble is in the clear, its contents are encrypted
        if (p.size() < header + 4)
            return;
        extensionWords = qFromBigEndian<quint16>(p.constData() + header + 2);
        header += 4;
    }
    QByteArray nonce(12, '\0');
    memcpy(nonce.data(), p.constData() + p.size() - 4, 4);
    QByteArray plain;
    if (!cipher->decrypt(nonce, p.left(header), p.constData() + header, p.size() - header - 4, plain))
        return;
    plain.remove(0, qMin<qsizetype>(plain.size(), qsizetype(extensionWords) * 4));
    // padding (bandwidth probes, mostly): its last byte says how much
    if ((quint8(p.at(0)) & 0x20) && !plain.isEmpty())
        plain.chop(qMin<qsizetype>(plain.size(), quint8(plain.back())));
    if (payloadType == H264Type || payloadType == H264RtxType) {
        quint32 media = qFromBigEndian<quint32>(p.constData() + 8);
        quint16 seq = qFromBigEndian<quint16>(p.constData() + 2);
        if (payloadType == H264RtxType) {
            // rfc 4588: the original sequence number, then the original payload
            media = rtxMedia.value(media);
            if (!media || plain.size() < 2)
                return;
            seq = qFromBigEndian<quint16>(plain.constData());
            plain.remove(0, 2);
            ++stats.rtxIn;
        }
        receiveVideo(media, seq, qFromBigEndian<quint32>(p.constData() + 4), quint8(p.at(1)) & 0x80, plain);
        return;
    }
    if (deafened)
        return;

    const quint32 theirs = qFromBigEndian<quint32>(p.constData() + 8);
    const Snowflake user = ssrcUsers.value(theirs);
    if (!user)
        return; // their speaking message says who they are, it comes first
    const QByteArray frame = dave->decrypt(user, plain);
    if (frame.isEmpty())
        return;
    // the silent frames discord sends after someone stops
    if (frame.size() > 3)
        markSpeaking(user);
    if (!speakerIo)
        return; // nothing to play it on

    // into their jitter buffer by sequence number, played out at the speakers' pace
    Jitter &j = jitter[theirs];
    const quint16 seq = qFromBigEndian<quint16>(p.constData() + 2);
    const qint64 at = j.highest < 0 ? qint64(seq) : j.highest + qint16(quint16(seq - j.highestRaw));
    if (at > j.highest) {
        j.highest = at;
        j.highestRaw = seq;
    }
    if (j.begun && at < j.next) {
        // too late, already covered for (or the spurt it belonged to is over): wait a little
        // longer from now on
        j.target = qMin(j.target + 1, 10);
        j.lastLate = clock.elapsed();
        return;
    }
    if (!j.playing && j.packets.isEmpty())
        j.waitingSince = clock.elapsed();
    j.packets.insert(at, frame);
    // someone flooding us, or a clock gone wrong: start over
    if (j.packets.size() > 50) {
        j.packets.clear();
        j.playing = false;
    }
}

int VoiceConnection::nextFrame(quint32 ssrc, Jitter &j, qint16 *pcm)
{
    OpusDecoder *&dec = decoders[ssrc];
    if (!dec) {
        int err = 0;
        dec = opus_decoder_create(Rate, 2, &err);
        if (!dec)
            return 0;
    }
    for (;;) {
        int frames = 0;
        const auto found = j.packets.constFind(j.next);
        if (found != j.packets.constEnd()) {
            frames = opus_decode(dec, reinterpret_cast<const unsigned char *>(found->constData()), opus_int32(found->size()), pcm,
                                 FrameSamples * 6, 0);
            j.packets.erase(found);
            j.concealed = 0;
            j.lastReal = j.next;
        } else if (j.packets.isEmpty()) {
            // nothing more: they stopped talking, or the network's slow. cover a little, then stop.
            // their next words carry on from the last real packet, not from what was made up
            if (++j.concealed > 3) {
                j.playing = false;
                j.next = j.lastReal + 1;
                return 0;
            }
            frames = opus_decode(dec, nullptr, 0, pcm, FrameSamples, 0);
        } else if (j.packets.firstKey() - j.next > 5) {
            // a big hole (they paused, the network hiccuped): carry on from what's there
            j.next = j.packets.firstKey();
            j.lastReal = j.next - 1;
            continue;
        } else {
            // lost: the next packet's forward error correction has it, or opus makes something up
            const auto after = j.packets.constFind(j.next + 1);
            if (after != j.packets.constEnd())
                frames = opus_decode(dec, reinterpret_cast<const unsigned char *>(after->constData()), opus_int32(after->size()), pcm,
                                     FrameSamples, 1);
            else
                frames = opus_decode(dec, nullptr, 0, pcm, FrameSamples, 0);
        }
        ++j.next;
        // anything older than where we are is no use now
        while (!j.packets.isEmpty() && j.packets.firstKey() < j.next)
            j.packets.erase(j.packets.begin());
        return std::max(frames, 0);
    }
}

void VoiceConnection::playout()
{
    if (!speakers || !speakerIo) {
        jitter.clear();
        return;
    }
    const qint64 now = clock.elapsed();
    for (auto it = jitter.begin(); it != jitter.end(); ++it) {
        Jitter &j = it.value();
        // a while without a late packet: a shorter wait again
        if (j.target > 4 && now - j.lastLate > 30000) {
            j.target -= 1;
            j.lastLate = now;
        }
        // enough to start on, or a few that have waited as long as that would take (a short "ok")
        if (!j.playing && !j.packets.isEmpty() && (j.packets.size() >= j.target || now - j.waitingSince >= j.target * 20)) {
            j.playing = true;
            j.begun = true;
            j.next = j.packets.firstKey();
            j.lastReal = j.next - 1;
            j.concealed = 0;
        }
    }

    // keep the device about this far ahead and no further: each frame is decided on (played,
    // rebuilt from the next one's error correction, or made up) as late as that allows, which
    // gives a late packet the most time to turn up. the waiting itself happens in the jitter buffers
    constexpr int LeadMs = 50;
    const int bytesPerFrame = outFormat.bytesPerFrame();
    const double step = double(Rate) / outFormat.sampleRate();
    for (int guard = 0; guard < 10; ++guard) {
        const qint64 queuedUs = outFormat.durationForBytes(qint32(speakers->bufferSize() - speakers->bytesFree()));
        if (queuedUs >= LeadMs * 1000)
            break;
        // one 20 ms block, everyone who's talking mixed in
        float mix[FrameSamples * 2] = {};
        bool any = false;
        for (auto it = jitter.begin(); it != jitter.end(); ++it) {
            Jitter &j = it.value();
            if (!j.playing)
                continue;
            qint16 pcm[FrameSamples * 2 * 6]; // up to 120 ms
            const int frames = std::min(nextFrame(it.key(), j, pcm), FrameSamples);
            if (frames <= 0)
                continue;
            any = true;
            // a stream's sound goes by the stream's own volume, a call's by the person's
            const Snowflake who = ssrcUsers.value(it.key());
            const double level = watching() ? (streamMuted(who) ? 0.0 : streamVolume(who)) : userVolume(who);
            const float volume = float(level) / 32768.0f;
            for (int i = 0; i < frames * 2; ++i)
                mix[i] += pcm[i] * volume;
        }
        if (!any)
            break; // nobody: let the device run dry, it picks up again when someone talks
        // into the device's rate and format
        const int channels = outFormat.channelCount();
        const int bytesPerSample = outFormat.bytesPerSample();
        QByteArray block;
        block.reserve(qsizetype(FrameSamples / step + 2) * bytesPerFrame);
        while (outPos < FrameSamples) {
            const int at = int(outPos);
            const float left = mix[at * 2], right = mix[at * 2 + 1];
            const qsizetype o = block.size();
            block.resize(o + bytesPerFrame);
            for (int c = 0; c < channels; ++c)
                putSample(block.data() + o + c * bytesPerSample, outFormat.sampleFormat(),
                          channels == 1 ? (left + right) / 2 : c % 2 ? right : left);
            outPos += step;
        }
        outPos -= FrameSamples;
        if (speakers->bytesFree() < block.size())
            break;
        speakerIo->write(block);
    }
}

void VoiceConnection::receiveVideo(quint32 theirs, quint16 seq, quint32 ts, bool marker, const QByteArray &payload)
{
    const Snowflake user = videoUsers.value(theirs);
    if (!user)
        return; // op 12 says whose it is, it comes first
    VideoIn &in = video[theirs];
    if (!in.decoder) {
        in.decoder = new VideoDecodeThread(this);
        connect(in.decoder, &VideoDecodeThread::picture, this, [this, user](const QVideoFrame &f) { emit videoFrame(user, f); });
        connect(in.decoder, &VideoDecodeThread::fellBehind, this, [this, theirs] { askForKeyframe(theirs); });
    }
    for (const H264Depacketizer::Frame &f : in.depacketizer.push(seq, ts, marker, payload, clock.elapsed())) {
        const QByteArray clear = dave->decrypt(user, f.data, true);
        if (clear.isEmpty()) {
            // what comes after it was made from it: no use until the next keyframe
            ++stats.undecryptable;
            in.depacketizer.dropUntilKeyframe();
            continue;
        }
        ++stats.framesIn;
        stats.keyframesIn += f.keyframe;
        in.decoder->submit(clear, qint64(f.timestamp) * 100 / 9, f.keyframe);
    }
    // gaps: the server has them kept and sends them again on its retransmission ssrc
    if (const QList<quint16> lost = in.depacketizer.takeMissing(); !lost.isEmpty()) {
        stats.nacked += int(lost.size());
        askForPackets(theirs, lost);
    }
    // lost something: ask the sender for a keyframe rather than wait for the next one, not too often
    if (in.depacketizer.wantsKeyframe() && clock.elapsed() - in.lastKeyframeAsk > 1000) {
        in.lastKeyframeAsk = clock.elapsed();
        askForKeyframe(theirs);
    }
}

void VoiceConnection::announceVideo()
{
    if (!videoSsrc)
        return;
    // what we send and how: the server forwards it to viewers once it knows
    const QJsonObject res { { QStringLiteral("type"), QStringLiteral("fixed") },
                            { QStringLiteral("width"), outSize.width() },
                            { QStringLiteral("height"), outSize.height() } };
    send(Video, QJsonObject {
                    { QStringLiteral("audio_ssrc"), qint64(ssrc) },
                    { QStringLiteral("video_ssrc"), qint64(videoSsrc) },
                    { QStringLiteral("rtx_ssrc"), qint64(rtxSsrc) },
                    { QStringLiteral("streams"),
                      QJsonArray { QJsonObject { { QStringLiteral("type"), QStringLiteral("video") },
                                                 { QStringLiteral("rid"), QStringLiteral("100") },
                                                 { QStringLiteral("ssrc"), qint64(videoSsrc) },
                                                 { QStringLiteral("rtx_ssrc"), qint64(rtxSsrc) },
                                                 { QStringLiteral("active"), true },
                                                 { QStringLiteral("quality"), 100 },
                                                 { QStringLiteral("max_bitrate"), outKbps * 1000 },
                                                 { QStringLiteral("max_framerate"), outFps },
                                                 { QStringLiteral("max_resolution"), res } } } },
                });
    senderReportTimer.start();
    emit keyframeWanted();
}

void VoiceConnection::setCamera(bool on)
{
    if (cameraOn == on || watching())
        return;
    cameraOn = on;
    if (st != State::Connected)
        return; // said once connected
    if (on) {
        announceVideo();
        return;
    }
    // nothing going out any more
    send(Video, QJsonObject { { QStringLiteral("audio_ssrc"), qint64(ssrc) },
                              { QStringLiteral("video_ssrc"), 0 },
                              { QStringLiteral("rtx_ssrc"), 0 },
                              { QStringLiteral("streams"), QJsonArray() } });
    senderReportTimer.stop();
}

void VoiceConnection::forgetVideo(Snowflake user)
{
    bool had = false;
    for (auto it = videoUsers.begin(); it != videoUsers.end();) {
        if (it.value() != user) {
            ++it;
            continue;
        }
        // its decoder's thread with it, and any picture still on its way from there
        if (const auto v = video.find(it.key()); v != video.end()) {
            delete v->second.decoder;
            video.erase(v);
        }
        for (auto r = rtxMedia.begin(); r != rtxMedia.end();)
            r = r.value() == it.key() ? rtxMedia.erase(r) : std::next(r);
        it = videoUsers.erase(it);
        had = true;
    }
    if (had)
        emit videoStopped(user);
}

void VoiceConnection::setOutgoingVideo(QSize size, int fps, int kbps)
{
    outSize = size;
    outFps = fps;
    outKbps = kbps;
}

void VoiceConnection::sendSealed(const QByteArray &header, const QByteArray &payload)
{
    QByteArray nonceBytes(12, '\0');
    qToBigEndian<quint32>(nonce, nonceBytes.data());
    ++nonce;
    QByteArray sealed;
    if (cipher->encrypt(nonceBytes, header, payload.constData(), payload.size(), sealed))
        udp->writeDatagram(header + sealed + nonceBytes.left(4), QHostAddress(udpHost), udpPort);
}

namespace {

// rtp header extension, one byte form (0xbede, one word), and in that word playout delay
// (webrtc's, id 5): show it as soon as it's here, at most 100 ms later. the preamble stays in
// the clear with the header, the word itself is encrypted with the payload
// rtp header extensions on video, as the official client sends them: one byte form (0xbede),
// three words. abs-send-time (id 3, 6.18 fixed point seconds), transmission offset (id 2,
// always 0) and the transport-wide sequence number (id 5). the preamble is in the clear with
// the header, the elements are encrypted with the payload
const QByteArray ExtensionPreamble("\xbe\xde\x00\x03", 4);

QByteArray videoExtensions(qint64 nowUs, quint16 transportSeq)
{
    const quint32 sendTime = quint32(((quint64(nowUs) << 18) + 500000) / 1000000) & 0xffffff;
    QByteArray e(12, '\0');
    e[0] = char((3 << 4) | 2);
    e[1] = char(sendTime >> 16);
    e[2] = char(sendTime >> 8);
    e[3] = char(sendTime);
    e[4] = char((2 << 4) | 2);
    e[8] = char((5 << 4) | 1);
    e[9] = char(transportSeq >> 8);
    e[10] = char(transportSeq);
    return e; // e[11] pads to the word
}

} // namespace

void VoiceConnection::sendVideoFrame(const QByteArray &annexB, bool, quint32 timestamp90k)
{
    if (!sendingVideo() || st != State::Connected || !videoSsrc || !udp || !cipher->ready()) {
        needKeyframe = true;
        return;
    }
    // end to end encryption on but the keys not agreed: nothing goes out, as the official
    // client does (a frame passed through as it is would be no use to anyone)
    if (dave->version() > 0 && !dave->encrypting()) {
        ++stats.awaitingKeys;
        needKeyframe = true;
        return;
    }
    const bool keyframe = h264IsKeyframe(annexB);
    if (needKeyframe && !keyframe) {
        ++stats.heldForKeyframe;
        emit keyframeWanted();
        return;
    }
    // the delimiters come out first: taken out after sealing, the frame wouldn't decrypt
    const QByteArray frame = dave->encrypt(videoSsrc, h264WithoutDelimiters(annexB), true);
    if (frame.isEmpty()) {
        ++stats.unencryptable;
        needKeyframe = true;
        emit keyframeWanted();
        return;
    }
    needKeyframe = false;
    ++stats.framesSent;
    stats.keyframesSent += keyframe;
    const QList<QByteArray> payloads = packetizeH264(frame);
    for (qsizetype k = 0; k < payloads.size(); ++k) {
        QByteArray header(12, '\0');
        header[0] = char(0x90); // v2, extensions
        header[1] = char((k == payloads.size() - 1 ? 0x80 : 0) | H264Type);
        qToBigEndian<quint16>(videoSeq, header.data() + 2);
        qToBigEndian<quint32>(timestamp90k, header.data() + 4);
        qToBigEndian<quint32>(videoSsrc, header.data() + 8);
        const SentPacket packet { videoSeq, header, payloads[k] };
        // kept a moment in case the server asks for it again
        sentVideo[videoSeq % SentKept] = packet;
        ++videoSeq;
        pacedBytes += 28 + payloads[k].size() + 20;
        paced.push_back(packet);
        ++videoPackets;
        videoOctets += quint32(payloads[k].size());
    }
    lastVideoTimestamp = timestamp90k;
    lastVideoMs = clock.elapsed();
    if (!paceTimer.isActive()) {
        lastPaced = clock.elapsed();
        paceBudget = 6000; // a few packets straight away
        paceTimer.start();
    }
    sendPaced();
}

void VoiceConnection::sendPaced()
{
    // the stream's rate three times over, and no less than 8 mbit/s: a keyframe is out in a
    // tenth of a second or two, without a burst no router or server will take
    const double bytesPerMs = qMax(outKbps * 3, 8000) / 8.0;
    const qint64 now = clock.elapsed();
    paceBudget = qMin(paceBudget + double(now - lastPaced) * bytesPerMs, bytesPerMs * 6 + 1500);
    lastPaced = now;
    // more than a second behind (the network can't take it): skip ahead, from a keyframe
    if (pacedBytes > bytesPerMs * 1000) {
        ++stats.backlogDrops;
        paced.clear();
        pacedBytes = 0;
        needKeyframe = true;
        emit keyframeWanted();
    }
    while (!paced.empty() && paceBudget > 0 && udp) {
        const SentPacket p = paced.front();
        paced.pop_front();
        const qsizetype size = 28 + p.payload.size() + 20;
        sendVideoPacket(p);
        paceBudget -= double(size);
        pacedBytes -= size;
    }
    if (paced.empty())
        paceTimer.stop();
}

void VoiceConnection::sendVideoPacket(const SentPacket &packet)
{
    if (!udp || !cipher->ready())
        return;
    const QByteArray clear = packet.header + ExtensionPreamble;
    const QByteArray body = videoExtensions(clock.nsecsElapsed() / 1000, transportSeq++) + packet.payload;
    QByteArray nonceBytes(12, '\0');
    qToBigEndian<quint32>(nonce++, nonceBytes.data());
    QByteArray sealed;
    if (cipher->encrypt(nonceBytes, clear, body.constData(), body.size(), sealed))
        udp->writeDatagram(clear + sealed + nonceBytes.left(4), QHostAddress(udpHost), udpPort);
}

void VoiceConnection::receiveRtcp(const QByteArray &p)
{
    QByteArray nonceBytes(12, '\0');
    memcpy(nonceBytes.data(), p.constData() + p.size() - 4, 4);
    QByteArray body;
    ++stats.rtcpIn;
    if (!cipher->decrypt(nonceBytes, p.left(8), p.constData() + 8, p.size() - 8 - 4, body)) {
        ++stats.rtcpUndecryptable;
        return;
    }
    const QByteArray packet = p.left(8) + body;
    // possibly several, back to back
    for (qsizetype at = 0; at + 8 <= packet.size();) {
        const auto *h = reinterpret_cast<const quint8 *>(packet.constData() + at);
        const int fmt = h[0] & 0x1f;
        const int type = h[1];
        const qsizetype length = (qsizetype(qFromBigEndian<quint16>(h + 2)) + 1) * 4;
        if (at + length > packet.size())
            break;
        // a receiver report with no blocks is just its 8 byte header: often first in a compound
        // packet, with what matters after it
        const quint32 media = length >= 12 ? qFromBigEndian<quint32>(h + 8) : 0;
        // sender or receiver report: blocks on what it has had of each source, ours among them
        if (type == 200 || type == 201) {
            const qsizetype first = type == 200 ? 28 : 8;
            for (int b = 0; b < fmt && first + (b + 1) * 24 <= length; ++b) {
                const quint8 *block = h + first + b * 24;
                if (qFromBigEndian<quint32>(block) != videoSsrc)
                    continue;
                stats.reportedLost = block[4];
                stats.reportedCumulative = (block[5] << 16) | (block[6] << 8) | block[7];
                stats.reportedHighest = qFromBigEndian<quint32>(block + 8);
            }
        } else if (type == 206 && fmt == 15 && length >= 20 && memcmp(h + 12, "REMB", 4) == 0) {
            // receiver estimated max bitrate: 6 bit exponent, 18 bit mantissa
            stats.estimate = qint64((h[17] & 3) << 16 | h[18] << 8 | h[19]) << (h[17] >> 2);
        } else if (type == 204 && length >= 12) {
            stats.apps.insert(QStringLiteral("%1/%2 %3").arg(QString::fromLatin1(reinterpret_cast<const char *>(h + 8), 4)).arg(fmt)
                                  .arg(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(h + 12), qMin<qsizetype>(length - 12, 12)).toHex())));
        }
        // what it was, and whether it was about our video
        ++stats.rtcpKinds[QStringLiteral("%1/%2%3").arg(type).arg(fmt).arg(type >= 205 && media != videoSsrc ? QStringLiteral(" for %1").arg(media) : QString())];
        if (type == 206 && (fmt == 1 || fmt == 4) && (media == videoSsrc || fmt == 4)) {
            // a viewer can't go on without a fresh picture
            ++stats.keyframeAsks;
            emit keyframeWanted();
        } else if (type == 205 && fmt == 1 && media == videoSsrc) {
            // lost packets: each entry is a sequence number and a bitmask of the 16 after it
            for (qsizetype f = 12; f + 4 <= length; f += 4) {
                const quint16 pid = qFromBigEndian<quint16>(h + f);
                const quint16 mask = qFromBigEndian<quint16>(h + f + 2);
                resend(pid);
                for (int b = 0; b < 16; ++b)
                    if (mask & (1 << b))
                        resend(quint16(pid + b + 1));
            }
        }
        at += length;
    }
}

void VoiceConnection::resend(quint16 seq)
{
    const SentPacket &s = sentVideo[seq % SentKept];
    if (s.seq != seq || s.header.isEmpty())
        return;
    // rtx (rfc 4588): its own ssrc and sequence, the original sequence number in front. first in
    // line, ahead of what's waiting
    QByteArray header = s.header;
    header[1] = char((quint8(s.header.at(1)) & 0x80) | H264RtxType);
    qToBigEndian<quint16>(rtxSeq++, header.data() + 2);
    qToBigEndian<quint32>(rtxSsrc, header.data() + 8);
    QByteArray payload(2, '\0');
    qToBigEndian<quint16>(seq, payload.data());
    const SentPacket again { seq, header, payload + s.payload };
    pacedBytes += 28 + again.payload.size() + 20;
    paced.push_front(again);
    if (!paceTimer.isActive()) {
        lastPaced = clock.elapsed();
        paceTimer.start();
    }
    ++stats.resent;
}

void VoiceConnection::sendSenderReport()
{
    if (!sendingVideo() || !udp || !cipher->ready() || !videoSsrc)
        return;
    // rtcp sender report: wall clock and rtp clock side by side, and how much went out
    QByteArray head(8, '\0');
    head[0] = char(0x80);
    head[1] = char(200);
    qToBigEndian<quint16>(6, head.data() + 2);
    qToBigEndian<quint32>(videoSsrc, head.data() + 4);
    QByteArray body(20, '\0');
    const qint64 ms = QDateTime::currentMSecsSinceEpoch();
    qToBigEndian<quint32>(quint32(ms / 1000 + 2208988800ULL), body.data());
    qToBigEndian<quint32>(quint32((ms % 1000) * 4294967ULL), body.data() + 4);
    // the rtp clock now, not at the last frame: on from it at 90 kHz
    qToBigEndian<quint32>(quint32(lastVideoTimestamp + quint32((clock.elapsed() - lastVideoMs) * 90)), body.data() + 8);
    qToBigEndian<quint32>(videoPackets, body.data() + 12);
    qToBigEndian<quint32>(videoOctets, body.data() + 16);
    sendSealed(head, body);
}

void VoiceConnection::logStats()
{
    if (!stats.any())
        return;
    const VideoStats s = std::exchange(stats, {});
    // dave: "e2ee" when our frames are sealed, "clear" while passed through as they are
    const char *e2ee = dave->version() == 0 ? "off" : dave->encrypting() ? "e2ee" : "clear";
    if (s.framesSent || s.heldForKeyframe || s.unencryptable || s.keyframeAsks || s.resent || s.awaitingKeys) {
        if (s.awaitingKeys)
            qInfo("video out (5 s): %d frames held back, the end to end keys aren't agreed yet", s.awaitingKeys);
        QStringList kinds;
        for (auto it = s.rtcpKinds.cbegin(); it != s.rtcpKinds.cend(); ++it)
            kinds << QStringLiteral("%1 x%2").arg(it.key()).arg(it.value());
        qInfo("video out (5 s): %d frames (%d key), %d held for a keyframe, %d not encryptable, %d keyframe asks, %d resent, %d backlog drops, dave %s; "
              "rtcp in %d (%d undecryptable)%s%s",
              s.framesSent, s.keyframesSent, s.heldForKeyframe, s.unencryptable, s.keyframeAsks, s.resent, s.backlogDrops, e2ee, s.rtcpIn,
              s.rtcpUndecryptable, kinds.isEmpty() ? "" : ": ", qPrintable(kinds.join(QStringLiteral(", "))));
        if (s.reportedLost >= 0 || s.estimate >= 0 || !s.apps.isEmpty())
            qInfo("video out, the server's view: %s; estimate %s; app packets: %s",
                  s.reportedLost < 0 ? "no report on our video"
                                     : qPrintable(QStringLiteral("had our video up to seq %1 (we're at %2), lost %3/256 lately, %4 in all")
                                                      .arg(s.reportedHighest & 0xffff).arg(videoSeq).arg(s.reportedLost).arg(s.reportedCumulative)),
                  s.estimate < 0 ? "none" : qPrintable(QStringLiteral("%1 kbit/s").arg(s.estimate / 1000)),
                  s.apps.isEmpty() ? "none" : qPrintable(QStringList(s.apps.cbegin(), s.apps.cend()).join(QStringLiteral(", "))));
    }
    if (s.framesIn || s.undecryptable || s.nacked || s.rtxIn || s.keyframesAsked)
        qInfo("video in (5 s): %d frames (%d key), %d not decryptable, %d packets nacked, %d resent to us, %d keyframes asked for, dave %s",
              s.framesIn, s.keyframesIn, s.undecryptable, s.nacked, s.rtxIn, s.keyframesAsked, e2ee);
}

void VoiceConnection::sendFeedback(int fmt, int type, quint32 mediaSsrc, const QByteArray &fci)
{
    if (!udp || !cipher->ready())
        return;
    // rtcp feedback (rfc 4585): v2 and the format, the type, length in words less one, our ssrc.
    // that header stays clear (authenticated), the media ssrc and what follows are encrypted
    QByteArray head(8, '\0');
    head[0] = char(0x80 | fmt);
    head[1] = char(type);
    qToBigEndian<quint16>(quint16(2 + fci.size() / 4), head.data() + 2);
    qToBigEndian<quint32>(ssrc, head.data() + 4);
    QByteArray body(4, '\0');
    qToBigEndian<quint32>(mediaSsrc, body.data());
    body += fci;
    QByteArray nonceBytes(12, '\0');
    qToBigEndian<quint32>(nonce, nonceBytes.data());
    ++nonce;
    QByteArray sealed;
    if (cipher->encrypt(nonceBytes, head, body.constData(), body.size(), sealed))
        udp->writeDatagram(head + sealed + nonceBytes.left(4), QHostAddress(udpHost), udpPort);
}

void VoiceConnection::askForKeyframe(quint32 mediaSsrc)
{
    ++stats.keyframesAsked;
    // picture loss indication: payload specific feedback, format 1, nothing more
    sendFeedback(1, 206, mediaSsrc, {});
}

void VoiceConnection::askForPackets(quint32 mediaSsrc, const QList<quint16> &seqs)
{
    // generic nack: transport feedback, format 1. each entry a sequence number and a bitmask of
    // which of the 16 after it are missing too
    QByteArray fci;
    for (qsizetype i = 0; i < seqs.size();) {
        const quint16 first = seqs[i++];
        quint16 mask = 0;
        while (i < seqs.size() && quint16(seqs[i] - first) >= 1 && quint16(seqs[i] - first) <= 16)
            mask |= quint16(1u << (quint16(seqs[i++] - first) - 1));
        char entry[4];
        qToBigEndian<quint16>(first, entry);
        qToBigEndian<quint16>(mask, entry + 2);
        fci.append(entry, 4);
    }
    sendFeedback(1, 205, mediaSsrc, fci);
}

void VoiceConnection::markSpeaking(Snowflake userId)
{
    if (!lastHeard.contains(userId))
        emit speakingChanged(userId, true);
    lastHeard.insert(userId, clock.elapsed());
}

QByteArray VoiceConnection::wantedDevices() const
{
    // which devices the preferences come to right now, "off" included
    const QString wantIn = Prefs::instance().value(Prefs::VoiceInputDevice).toString();
    const QString wantOut = Prefs::instance().value(Prefs::VoiceOutputDevice).toString();
    const QByteArray in = wantIn == QLatin1String("off") ? QByteArray("off")
                                                         : pickDevice(QMediaDevices::audioInputs(), QMediaDevices::defaultAudioInput(), wantIn).id();
    const QByteArray out = wantOut == QLatin1String("off") ? QByteArray("off")
                                                           : pickDevice(QMediaDevices::audioOutputs(), QMediaDevices::defaultAudioOutput(), wantOut).id();
    return in + '|' + out;
}

void VoiceConnection::followDevices()
{
    if (!audioOn || wantedDevices() == devicesInUse)
        return;
    qInfo("voice: audio devices changed, switching");
    startAudio();
}

void VoiceConnection::startAudio()
{
    stopAudio();
    audioOn = true;
    devicesInUse = wantedDevices();
    const QString wantIn = Prefs::instance().value(Prefs::VoiceInputDevice).toString();
    const QString wantOut = Prefs::instance().value(Prefs::VoiceOutputDevice).toString();
    const QAudioDevice inDev = pickDevice(QMediaDevices::audioInputs(), QMediaDevices::defaultAudioInput(), wantIn);
    const QAudioDevice outDev = pickDevice(QMediaDevices::audioOutputs(), QMediaDevices::defaultAudioOutput(), wantOut);

    if (wantOut != QLatin1String("off")) {
        outFormat = formatFor(outDev, 2);
        speakers = new QAudioSink(outDev, outFormat, this);
        // room for a bit more than playout() keeps in it
        speakers->setBufferSize(outFormat.bytesForDuration(150000));
        // pushed to: what's written is played next. pulling makes some devices take 85 ms at a time
        speakerIo = speakers->start();
        outPos = 0;
    }

    // "off": listening only
    if (wantIn == QLatin1String("off") || watching())
        return;
    const QAudioFormat inFormat = formatFor(inDev, 1);
    mic = new QAudioSource(inDev, inFormat, this);
    mic->setBufferSize(inFormat.bytesForDuration(40000));
    micIo = mic->start();
    if (micIo)
        connect(micIo, &QIODevice::readyRead, this, &VoiceConnection::onMicrophone);
}

void VoiceConnection::stopAudio()
{
    audioOn = false;
    if (talking)
        setSpeaking(false);
    if (mic) {
        mic->stop();
        delete mic;
        mic = nullptr;
        micIo = nullptr;
    }
    if (speakers) {
        speakers->stop();
        delete speakers;
        speakers = nullptr;
    }
    speakerIo = nullptr;
    jitter.clear();
    micBuffer.clear();
    frameBuffer.clear();
}

void VoiceConnection::onMicrophone()
{
    if (!micIo || !mic)
        return;
    micBuffer += micIo->readAll();
    const QAudioFormat f = mic->format();
    const int bytesPerFrame = f.bytesPerFrame();
    const qsizetype available = micBuffer.size() / bytesPerFrame;
    // to 48 kHz mono, whatever the device gave
    const double step = double(f.sampleRate()) / Rate;
    QByteArray out;
    while (micRatePos + 1 < available) {
        const qsizetype i = qsizetype(micRatePos);
        const float frac = float(micRatePos - double(i));
        const auto mono = [&](qsizetype frame) {
            float v = 0;
            for (int c = 0; c < f.channelCount(); ++c)
                v += sampleAt(micBuffer.constData() + frame * bytesPerFrame + c * f.bytesPerSample(), f.sampleFormat());
            return v / f.channelCount();
        };
        const float v = mono(i) * (1 - frac) + mono(i + 1) * frac;
        char s[2];
        putSample(s, QAudioFormat::Int16, v);
        out.append(s, 2);
        micRatePos += step;
    }
    const qsizetype used = qsizetype(micRatePos);
    micBuffer.remove(0, used * bytesPerFrame);
    micRatePos -= double(used);
    frameBuffer += out;
    while (frameBuffer.size() >= FrameSamples * 2) {
        sendFrame(frameBuffer.left(FrameSamples * 2));
        frameBuffer.remove(0, FrameSamples * 2);
    }
}

void VoiceConnection::sendFrame(const QByteArray &input)
{
    if (st != State::Connected || !encoder || !udp || !discovered)
        return;
    // noise out first, so the speaking threshold goes by the voice and not the fan
    QByteArray mono = input;
    if (pref(Prefs::NoiseSuppression)) {
        if (!denoiser)
            denoiser = rnnoise_create(nullptr);
        auto *s = reinterpret_cast<qint16 *>(mono.data());
        const int step = rnnoise_get_frame_size(); // 480, 10 ms
        float in[480], out[480];
        for (int at = 0; at + step <= FrameSamples && step <= 480; at += step) {
            for (int i = 0; i < step; ++i)
                in[i] = s[at + i];
            rnnoise_process_frame(denoiser, out, in);
            for (int i = 0; i < step; ++i)
                s[at + i] = qint16(std::clamp(out[i], -32768.0f, 32767.0f));
        }
    }
    // how loud, in dB below full scale: voice activity is being louder than the threshold, and a
    // little while after so words don't get their ends cut off
    const auto *pcm = reinterpret_cast<const qint16 *>(mono.constData());
    double sum = 0;
    for (int i = 0; i < FrameSamples; ++i)
        sum += double(pcm[i]) * pcm[i];
    const double rms = std::sqrt(sum / FrameSamples) / 32768.0;
    const double db = rms > 0 ? 20 * std::log10(rms) : -100;
    bool wantTalk = false;
    if (pref(Prefs::PushToTalk)) {
        // held, or let go less than the release delay ago
        if (pushToTalkHeld())
            quietFrames = 0;
        else
            ++quietFrames;
        wantTalk = !muted && quietFrames * 20 <= prefInt(Prefs::PushToTalkRelease) && (quietFrames == 0 || talking);
    } else {
        const bool loud = db > prefInt(Prefs::VoiceThreshold);
        quietFrames = loud ? 0 : quietFrames + 1;
        wantTalk = !muted && (loud || quietFrames < 15); // 300 ms of hangover
    }

    if (wantTalk && !talking)
        setSpeaking(true);
    QByteArray opus;
    if (wantTalk) {
        qint16 stereo[FrameSamples * 2];
        for (int i = 0; i < FrameSamples; ++i)
            stereo[i * 2] = stereo[i * 2 + 1] = pcm[i];
        opus.resize(MaxPacket);
        const int n = opus_encode(encoder, stereo, FrameSamples, reinterpret_cast<unsigned char *>(opus.data()), MaxPacket);
        if (n <= 0)
            return;
        opus.truncate(n);
        markSpeaking(server.userId);
    } else if (talking) {
        // five silent frames, then stop
        if (silenceToSend == 0)
            silenceToSend = 5;
        opus = QByteArray("\xF8\xFF\xFE", 3);
        if (--silenceToSend == 0)
            setSpeaking(false);
    } else {
        return;
    }
    sendAudioPacket(opus);
}

void VoiceConnection::sendSound(const QByteArray &stereo48k)
{
    if (!streaming() || st != State::Connected || !encoder || !udp || !discovered)
        return;
    if (!soundSetUp) {
        // music and games, not a voice: the full band, a bit more of it
        opus_encoder_ctl(encoder, OPUS_SET_APPLICATION(OPUS_APPLICATION_AUDIO));
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(128000));
        soundSetUp = true;
    }
    soundBuffer += stereo48k;
    constexpr qsizetype FrameBytes = FrameSamples * 2 * 2;
    while (soundBuffer.size() >= FrameBytes) {
        const auto *pcm = reinterpret_cast<const qint16 *>(soundBuffer.constData());
        double sum = 0;
        for (int i = 0; i < FrameSamples * 2; ++i)
            sum += double(pcm[i]) * pcm[i];
        // nothing playing: nothing sent, after the five silent frames discord wants
        const bool audible = std::sqrt(sum / (FrameSamples * 2)) / 32768.0 > 0.0002;
        QByteArray opus;
        if (audible) {
            soundQuiet = 0;
            if (!talking)
                setSpeaking(true);
            opus.resize(MaxPacket);
            const int n = opus_encode(encoder, pcm, FrameSamples, reinterpret_cast<unsigned char *>(opus.data()), MaxPacket);
            opus.truncate(std::max(n, 0));
        } else if (talking && ++soundQuiet <= 5) {
            opus = QByteArray("\xF8\xFF\xFE", 3);
            if (soundQuiet == 5)
                setSpeaking(false);
        }
        soundBuffer.remove(0, FrameBytes);
        if (!opus.isEmpty())
            sendAudioPacket(opus);
    }
    // behind by more than a fifth of a second: catch up
    if (soundBuffer.size() > FrameBytes * 10)
        soundBuffer.clear();
}

void VoiceConnection::sendAudioPacket(const QByteArray &opus)
{
    const QByteArray frame = dave->encrypt(ssrc, opus);
    if (frame.isEmpty())
        return;
    QByteArray header(12, '\0');
    header[0] = char(0x80);
    header[1] = char(0x78);
    qToBigEndian<quint16>(sequence++, header.data() + 2);
    qToBigEndian<quint32>(timestamp, header.data() + 4);
    qToBigEndian<quint32>(ssrc, header.data() + 8);
    timestamp += FrameSamples;
    QByteArray nonceBytes(12, '\0');
    qToBigEndian<quint32>(nonce, nonceBytes.data());
    ++nonce;
    QByteArray sealed;
    if (!cipher->encrypt(nonceBytes, header, frame.constData(), frame.size(), sealed))
        return;
    udp->writeDatagram(header + sealed + nonceBytes.left(4), QHostAddress(udpHost), udpPort);
}

bool VoiceConnection::pushToTalkHeld() const
{
#ifdef Q_OS_WIN
    // the key's state right now, whichever window has focus (a game, say)
    if (const int vk = prefInt(Prefs::PushToTalkNative))
        return GetAsyncKeyState(vk) & 0x8000;
#endif
    return keyHeld;
}

bool VoiceConnection::eventFilter(QObject *watched, QEvent *e)
{
    // elsewhere, or a key windows has no code for: while one of our windows has focus
    if (e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) {
        auto *k = static_cast<QKeyEvent *>(e);
        if (!k->isAutoRepeat() && k->key() == prefInt(Prefs::PushToTalkKey) && k->key())
            keyHeld = e->type() == QEvent::KeyPress;
    }
    return QObject::eventFilter(watched, e);
}

void VoiceConnection::setSpeaking(bool on)
{
    talking = on;
    silenceToSend = 0;
    if (ws.state() == QAbstractSocket::ConnectedState)
        // a stream's sound is soundshare (2), a call's the microphone (1)
        send(Speaking, QJsonObject { { QStringLiteral("speaking"), on ? (streaming() ? 2 : 1) : 0 },
                                     { QStringLiteral("delay"), 0 },
                                     { QStringLiteral("ssrc"), qint64(ssrc) } });
    if (!on) {
        lastHeard.remove(server.userId);
        emit speakingChanged(server.userId, false);
    }
}

void VoiceConnection::setMuted(bool m)
{
    muted = m;
    if (muted && talking)
        setSpeaking(false);
}

void VoiceConnection::setDeafened(bool d)
{
    deafened = d;
    if (d)
        jitter.clear();
    setMuted(d || muted);
}

namespace {

QHash<Snowflake, double> &volumes()
{
    static QHash<Snowflake, double> v = [] {
        QHash<Snowflake, double> out;
        const QVariantMap saved = QSettings().value(QStringLiteral("voice/volumes")).toMap();
        for (auto it = saved.cbegin(); it != saved.cend(); ++it)
            out.insert(it.key().toULongLong(), it.value().toDouble());
        return out;
    }();
    return v;
}

} // namespace

namespace {

QHash<Snowflake, double> &streamVolumes()
{
    static QHash<Snowflake, double> v = [] {
        QHash<Snowflake, double> out;
        const QVariantMap saved = QSettings().value(QStringLiteral("voice/streamVolumes")).toMap();
        for (auto it = saved.cbegin(); it != saved.cend(); ++it)
            out.insert(it.key().toULongLong(), it.value().toDouble());
        return out;
    }();
    return v;
}

QSet<Snowflake> &streamsMuted()
{
    static QSet<Snowflake> v = [] {
        QSet<Snowflake> out;
        for (const QString &id : QSettings().value(QStringLiteral("voice/streamsMuted")).toStringList())
            out.insert(id.toULongLong());
        return out;
    }();
    return v;
}

} // namespace

double VoiceConnection::streamVolume(Snowflake userId)
{
    return streamVolumes().value(userId, 1.0);
}

void VoiceConnection::setStreamVolume(Snowflake userId, double volume)
{
    volume = std::clamp(volume, 0.0, 2.0);
    if (qFuzzyCompare(volume, 1.0))
        streamVolumes().remove(userId);
    else
        streamVolumes().insert(userId, volume);
    QVariantMap saved;
    for (auto it = streamVolumes().cbegin(); it != streamVolumes().cend(); ++it)
        saved.insert(QString::number(it.key()), it.value());
    QSettings().setValue(QStringLiteral("voice/streamVolumes"), saved);
}

bool VoiceConnection::streamMuted(Snowflake userId)
{
    return streamsMuted().contains(userId);
}

void VoiceConnection::setStreamMuted(Snowflake userId, bool muted)
{
    if (muted)
        streamsMuted().insert(userId);
    else
        streamsMuted().remove(userId);
    QStringList saved;
    for (Snowflake id : std::as_const(streamsMuted()))
        saved << QString::number(id);
    QSettings().setValue(QStringLiteral("voice/streamsMuted"), saved);
}

double VoiceConnection::userVolume(Snowflake userId)
{
    return volumes().value(userId, 1.0);
}

void VoiceConnection::setUserVolume(Snowflake userId, double volume)
{
    volume = std::clamp(volume, 0.0, 2.0);
    if (qFuzzyCompare(volume, 1.0))
        volumes().remove(userId);
    else
        volumes().insert(userId, volume);
    QVariantMap saved;
    for (auto it = volumes().cbegin(); it != volumes().cend(); ++it)
        saved.insert(QString::number(it.key()), it.value());
    QSettings().setValue(QStringLiteral("voice/volumes"), saved);
}

} // namespace tc
