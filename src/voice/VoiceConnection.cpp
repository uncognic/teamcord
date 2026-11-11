#include "voice/VoiceConnection.h"

#include "model/Prefs.h"
#include "net/Identity.h"
#include "voice/Dave.h"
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
#include <QSettings>
#include <QUdpSocket>
#include <QtEndian>
#include <QtMath>

#include <opus/opus.h>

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
    ClientDisconnect = 13,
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

// what everyone says, mixed, for the speakers: per ssrc queues of 48 kHz stereo floats, pulled by
// the audio sink and turned into whatever format it runs at
class VoiceMixer : public QIODevice
{
public:
    VoiceMixer(const QAudioFormat &format, QObject *parent) : QIODevice(parent), out(format) { open(QIODevice::ReadOnly); }

    // decoded 48 kHz stereo int16
    void push(quint32 ssrc, const qint16 *pcm, int frames, float volume)
    {
        QList<float> &q = queues[ssrc];
        for (int i = 0; i < frames * 2; ++i)
            q << pcm[i] / 32768.0f * volume;
        // more than a third of a second behind: catch up rather than lag further
        if (q.size() > Rate * 2 / 3)
            q.remove(0, q.size() - Rate * 2 / 10);
    }
    void forget(quint32 ssrc) { queues.remove(ssrc); }
    bool deaf = false;

protected:
    qint64 readData(char *data, qint64 maxlen) override
    {
        const int bytesPerSample = out.bytesPerSample();
        const int channels = out.channelCount();
        const qint64 frames = maxlen / (qint64(bytesPerSample) * channels);
        const double step = double(Rate) / out.sampleRate();
        for (qint64 i = 0; i < frames; ++i) {
            // the 48 kHz frame this output frame falls on, each queue moves along by step
            float left = 0, right = 0;
            pos += step;
            const int advance = int(pos);
            pos -= advance;
            for (auto it = queues.begin(); it != queues.end(); ++it) {
                QList<float> &q = it.value();
                if (q.size() >= 2) {
                    left += q.at(0);
                    right += q.at(1);
                }
                q.remove(0, std::min<qsizetype>(q.size(), qsizetype(advance) * 2));
            }
            if (deaf)
                left = right = 0;
            char *frame = data + i * bytesPerSample * channels;
            for (int c = 0; c < channels; ++c)
                putSample(frame + c * bytesPerSample, out.sampleFormat(), channels == 1 ? (left + right) / 2 : c % 2 ? right : left);
        }
        return frames * bytesPerSample * channels;
    }
    qint64 writeData(const char *, qint64) override { return -1; }
    qint64 bytesAvailable() const override { return 1 << 20; }

private:
    QAudioFormat out;
    QHash<quint32, QList<float>> queues;
    double pos = 0;
};

VoiceConnection::VoiceConnection(const VoiceServer &s, QObject *parent)
    : QObject(parent), server(s)
{
    clock.start();
    cipher = std::make_unique<TransportCipher>();
    dave = std::make_unique<Dave>(server.userId, server.channelId);
    connect(&ws, &QWebSocket::connected, this, [this] {
        // the server id is the guild, or for a dm call the channel
        const QString serverId = QString::number(server.guildId ? server.guildId : server.channelId);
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
        send(Identify, d);
    });
    connect(&ws, &QWebSocket::textMessageReceived, this, &VoiceConnection::onText);
    connect(&ws, &QWebSocket::binaryMessageReceived, this, &VoiceConnection::onBinary);
    connect(&ws, &QWebSocket::disconnected, this, &VoiceConnection::onClosed);
    connect(&heartbeatTimer, &QTimer::timeout, this, &VoiceConnection::heartbeat);
    reconnectTimer.setSingleShot(true);
    connect(&reconnectTimer, &QTimer::timeout, this, &VoiceConnection::connectSocket);
    discoveryTimer.setInterval(1000);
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
        bool modeOk = false;
        for (const QJsonValue &m : d.value(QStringLiteral("modes")).toArray())
            modeOk = modeOk || m.toString() == QLatin1String(Mode);
        if (!modeOk) {
            setState(State::Failed, tr("the voice server doesn't offer the encryption Teamcord uses"));
            ws.close();
            return;
        }
        delete udp;
        udp = new QUdpSocket(this);
        connect(udp, &QUdpSocket::readyRead, this, &VoiceConnection::onUdp);
        udp->bind();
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
        qInfo("voice: session described, mode %s, dave version %d", qPrintable(d.value(QStringLiteral("mode")).toString()), version);
        if (version > 0) {
            const QByteArray kp = dave->start(version);
            if (!kp.isEmpty())
                sendBinary(DaveKeyPackage, kp);
        }
        reconnects = 0;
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
    case ClientsConnect:
        for (const QJsonValue &v : d.value(QStringLiteral("user_ids")).toArray())
            dave->addUser(v.toString().toULongLong());
        break;
    case ClientDisconnect: {
        const Snowflake user = d.value(QStringLiteral("user_id")).toString().toULongLong();
        dave->removeUser(user);
        for (auto it = ssrcUsers.begin(); it != ssrcUsers.end();) {
            if (it.value() != user) {
                ++it;
                continue;
            }
            if (OpusDecoder *dec = decoders.take(it.key()))
                opus_decoder_destroy(dec);
            if (mixer)
                mixer->forget(it.key());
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
    if (st == State::Failed)
        return;
    const int code = ws.closeCode();
    lastCloseCode = code;
    qInfo("voice: socket closed, code %d, \"%s\"", code, qPrintable(ws.closeReason()));
    // 4014: disconnected on purpose (kicked, moved, channel gone), 4004/4006/4009: the session is no
    // good any more, 4017: discord wants end to end encryption we couldn't do, 4021/4022: rate
    // limited, the call ended. the rest (a server restarting, the network dropping) is worth a resume
    static const QList<int> final { 4004, 4006, 4009, 4011, 4014, 4016, 4017, 4021, 4022 };
    if (final.contains(code) || reconnects >= 5) {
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
    if (!resuming) {
        stopAudio();
        dave = std::make_unique<Dave>(server.userId, server.channelId);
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
            qInfo("voice: ip discovery answered");
            const QString address = QString::fromLatin1(packet.constData() + 8);
            const quint16 port = qFromBigEndian<quint16>(packet.constData() + 72);
            send(SelectProtocol, QJsonObject {
                                     { QStringLiteral("protocol"), QStringLiteral("udp") },
                                     { QStringLiteral("data"), QJsonObject { { QStringLiteral("address"), address },
                                                                             { QStringLiteral("port"), port },
                                                                             { QStringLiteral("mode"), QLatin1String(Mode) } } },
                                 });
            continue;
        }
        receivePacket(packet);
    }
}

void VoiceConnection::receivePacket(const QByteArray &p)
{
    // rtp, payload type 120 is opus. rtcp and the rest aren't for us
    if (p.size() < 12 + TransportCipher::TagSize + 4 || (quint8(p.at(1)) & 0x7f) != 0x78 || !cipher->ready())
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
    if (deafened)
        return;

    const quint32 theirs = qFromBigEndian<quint32>(p.constData() + 8);
    const Snowflake user = ssrcUsers.value(theirs);
    if (!user)
        return; // their speaking message says who they are, it comes first
    const QByteArray frame = dave->decrypt(user, plain);
    if (frame.isEmpty())
        return;
    OpusDecoder *&dec = decoders[theirs];
    if (!dec) {
        int err = 0;
        dec = opus_decoder_create(Rate, 2, &err);
        if (!dec)
            return;
    }
    qint16 pcm[FrameSamples * 2 * 6]; // up to 120 ms
    const int frames = opus_decode(dec, reinterpret_cast<const unsigned char *>(frame.constData()), opus_int32(frame.size()), pcm,
                                   FrameSamples * 6, 0);
    if (frames <= 0)
        return;
    // the silent frames discord sends after someone stops
    if (frame.size() > 3)
        markSpeaking(user);
    if (mixer)
        mixer->push(theirs, pcm, frames, float(userVolume(user)));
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
        const QAudioFormat outFormat = formatFor(outDev, 2);
        speakers = new QAudioSink(outDev, outFormat, this);
        speakers->setBufferSize(outFormat.bytesForDuration(80000)); // 80 ms, low delay without crackling
        mixer = new VoiceMixer(outFormat, this);
        mixer->deaf = deafened;
        speakers->start(mixer);
    }

    // "off": listening only
    if (wantIn == QLatin1String("off"))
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
    delete mixer;
    mixer = nullptr;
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

void VoiceConnection::sendFrame(const QByteArray &mono)
{
    if (st != State::Connected || !encoder || !udp || !discovered)
        return;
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
        send(Speaking, QJsonObject { { QStringLiteral("speaking"), on ? 1 : 0 },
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
    if (mixer)
        mixer->deaf = d;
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
