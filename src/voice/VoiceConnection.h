#pragma once

#include "model/Types.h"
#include "voice/H264Depacketizer.h"
#include "voice/VideoDecoder.h"

#include <QAudioFormat>
#include <QSize>
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QObject>
#include <QTimer>

#include <deque>
#include <QWebSocket>

#include <QVideoFrame>

#include <array>
#include <map>
#include <memory>

class QUdpSocket;
class QAudioSource;
class QAudioSink;
class QIODevice;
struct OpusEncoder;
struct OpusDecoder;
struct DenoiseState;

namespace tc {

class Dave;
class TransportCipher;

// one call: the voice server's websocket, the udp stream of encrypted audio both ways, opus,
// discord's end to end encryption on top, and the microphone and speakers
class VoiceConnection : public QObject
{
    Q_OBJECT
public:
    enum class State { Connecting, Connected, Reconnecting, Failed };

    explicit VoiceConnection(const VoiceServer &server, QObject *parent = nullptr);
    ~VoiceConnection() override;

    State state() const { return st; }
    // for the status bar: where it's at, or why it stopped
    QString statusText() const;
    int ping() const { return lastPing; }
    // the call is end to end encrypted
    bool encrypted() const;
    // the voice server ended it on purpose (we were moved or disconnected): the gateway says what's next
    bool endedByDiscord() const { return lastCloseCode == 4014; }
    Snowflake channelId() const { return server.channelId; }
    // a connection to someone's stream rather than to the call
    bool watching() const { return !server.streamKey.isEmpty(); }
    QString streamKey() const { return server.streamKey; }
    // our own go live: we send the video on this one
    bool streaming() const { return watching() && server.streamOwner && server.streamOwner == server.userId; }
    // what we'll send, for the server to tell viewers: before it connects
    void setOutgoingVideo(QSize size, int fps, int kbps);
    // an encoded frame of our stream, out to the server
    void sendVideoFrame(const QByteArray &annexB, bool keyframe, quint32 timestamp90k);
    // our camera in a call: on says what we'll send (setOutgoingVideo first), off says it stopped
    void setCamera(bool on);
    // our stream's sound: what the computer plays, 48 kHz stereo int16
    void sendSound(const QByteArray &stereo48k);
    bool sendingVideo() const { return streaming() || cameraOn; }
    // what the stream's in, when discord has said (h264 is all that shows)
    QString streamCodec() const { return videoCodec; }

    void setMuted(bool muted);
    void setDeafened(bool deafened);
    // someone's volume for us, 0 (muted just for us) to 2, 1 as they come. kept between calls
    static double userVolume(Snowflake userId);
    static void setUserVolume(Snowflake userId, double volume);
    // the sound of someone's stream, apart from their microphone: 0 to 2, and muted or not
    // (muting keeps the volume for when it's back on). kept between runs
    static double streamVolume(Snowflake userId);
    static void setStreamVolume(Snowflake userId, double volume);
    static bool streamMuted(Snowflake userId);
    static void setStreamMuted(Snowflake userId, bool muted);

signals:
    void stateChanged(tc::VoiceConnection::State state);
    // someone (us included) started or stopped talking
    void speakingChanged(Snowflake userId, bool speaking);
    // a picture of someone's stream (only on a stream connection)
    void videoFrame(Snowflake userId, const QVideoFrame &frame);
    // streaming: the next frame needs to be a keyframe (we just started, or a viewer lost some)
    void keyframeWanted();
    // someone's camera (or stream) stopped: their picture can go
    void videoStopped(Snowflake userId);

protected:
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    bool pushToTalkHeld() const;
    void connectSocket();
    void onText(const QString &text);
    void onBinary(const QByteArray &data);
    void onClosed();
    void send(int op, const QJsonObject &d);
    void sendBinary(int op, const QByteArray &payload);
    void heartbeat();
    void discoverIp();
    void onUdp();
    void startAudio();
    void stopAudio();
    QByteArray wantedDevices() const;
    void followDevices();
    void onMicrophone();
    void sendFrame(const QByteArray &pcm48kMono);
    void sendAudioPacket(const QByteArray &opus);
    void setSpeaking(bool on);
    void receivePacket(const QByteArray &packet);
    void receiveVideo(quint32 mediaSsrc, quint16 seq, quint32 ts, bool marker, const QByteArray &payload);
    void askForKeyframe(quint32 mediaSsrc);
    // a nack (rfc 4585): these packets of theirs again, please
    void askForPackets(quint32 mediaSsrc, const QList<quint16> &seqs);
    // rtcp feedback: our ssrc in the clear, the media ssrc and the rest encrypted
    void sendFeedback(int fmt, int type, quint32 mediaSsrc, const QByteArray &fci);
    void announceVideo();
    void forgetVideo(Snowflake user);
    void sendSealed(const QByteArray &header, const QByteArray &payload);
    void receiveRtcp(const QByteArray &packet);
    void resend(quint16 seq);
    void sendSenderReport();
    // the end to end encryption group: the channel, or for a stream one less than its rtc server
    Snowflake daveGroup() const { return server.rtcServerId ? server.rtcServerId - 1 : server.channelId; }
    // keeps the speakers fed: what's due from each jitter buffer, mixed
    void playout();
    void setState(State s, const QString &why = {});
    void markSpeaking(Snowflake userId);

    VoiceServer server;
    QWebSocket ws;
    QTimer heartbeatTimer;
    QTimer reconnectTimer;
    QTimer discoveryTimer;
    QTimer keepAliveTimer;
    quint32 keepAlives = 0;
    bool resumable() const { return resuming; }
    QTimer silenceTimer; // people stop "speaking" a moment after their last packet
    QTimer deviceTimer;
    bool audioOn = false;
    QByteArray devicesInUse; // input and output ids, as wantedDevices() says
    int seqAck = -1;
    int lastPing = -1;
    int reconnects = 0;
    int lastCloseCode = 0;
    bool resuming = false;
    State st = State::Connecting;
    QString reason;

    QUdpSocket *udp = nullptr;
    QString udpHost;
    quint16 udpPort = 0;
    quint32 ssrc = 0;
    bool discovered = false;
    int discoveryTries = 0;

    std::unique_ptr<TransportCipher> cipher;
    std::unique_ptr<Dave> dave;
    quint32 nonce = 0;
    quint16 sequence = 0;
    quint32 timestamp = 0;

    OpusEncoder *encoder = nullptr;
    QHash<quint32, OpusDecoder *> decoders;
    // per ssrc: packets by (unwrapped) sequence number, waiting their turn. a little is kept back
    // before playing so packets arriving late or out of order still make it
    struct Jitter {
        QMap<qint64, QByteArray> packets;
        qint64 highest = -1;
        quint16 highestRaw = 0;
        qint64 next = 0;
        qint64 lastReal = -1; // the last one that was really there
        bool playing = false;
        bool begun = false; // next means something once it has played
        // packets to have before starting: 80 ms, what the speakers are kept ahead by plus 30 ms
        // for packets running late. more when they do
        int target = 4;
        qint64 waitingSince = 0;
        int concealed = 0; // made up frames in a row
        qint64 lastLate = 0;
    };
    QHash<quint32, Jitter> jitter;
    // a stream's pictures, per ssrc
    struct VideoIn {
        H264Depacketizer depacketizer;
        VideoDecodeThread *decoder = nullptr; // a child of ours
        qint64 lastKeyframeAsk = -10000;
    };
    std::map<quint32, VideoIn> video;
    QHash<quint32, Snowflake> videoUsers;
    QHash<quint32, quint32> rtxMedia; // their retransmission ssrcs, to the video ssrc each is for
    QString videoCodec;
    // our stream going out
    quint32 videoSsrc = 0;
    quint32 rtxSsrc = 0;
    quint16 videoSeq = 0;
    quint16 rtxSeq = 0;
    quint32 lastVideoTimestamp = 0;
    quint32 videoPackets = 0;
    quint32 videoOctets = 0;
    QSize outSize { 1280, 720 };
    int outFps = 30;
    int outKbps = 2500;
    // a video packet without its header extensions: those are written as it goes out
    struct SentPacket {
        quint16 seq = 0;
        QByteArray header;  // the fixed 12 bytes
        QByteArray payload; // after the extensions (a retransmission's starts with the original sequence number)
    };
    static constexpr int SentKept = 1024;
    std::array<SentPacket, SentKept> sentVideo;
    // a frame didn't go out (or nothing has yet): what follows waits for a keyframe, since
    // viewers can't make anything of pictures built on one they never got
    bool needKeyframe = true;
    // video packets go out spread over time, not all of a big frame at once: a burst gets
    // dropped along the way, and then a viewer waits on a keyframe that never arrives whole
    std::deque<SentPacket> paced;
    // numbers every video packet on the connection, resent ones too (transport-wide congestion
    // control): the server reports back which arrived when
    quint16 transportSeq = 1;
    // a packet's extensions written, then sealed and out: sealed in the order they go
    void sendVideoPacket(const SentPacket &packet);
    qsizetype pacedBytes = 0;
    double paceBudget = 0;
    qint64 lastPaced = 0;
    QTimer paceTimer;
    void sendPaced();
    QTimer senderReportTimer;
    qint64 lastVideoMs = 0; // when lastVideoTimestamp went out
    // what happened to video, logged every few seconds while anything does
    struct VideoStats {
        int framesSent = 0, keyframesSent = 0, heldForKeyframe = 0, unencryptable = 0, keyframeAsks = 0, resent = 0, backlogDrops = 0;
        int awaitingKeys = 0; // frames held back while the end to end keys aren't agreed yet
        // rtcp from the server while we send: how many, which kinds, and any that didn't decrypt
        int rtcpIn = 0, rtcpUndecryptable = 0;
        QMap<QString, int> rtcpKinds; // "type/fmt" -> count
        // the last receiver report on our video, bandwidth estimate, and discord's own app packets
        int reportedLost = -1;          // of 256, since the report before
        int reportedCumulative = 0;
        quint32 reportedHighest = 0;    // extended highest sequence number it has had
        qint64 estimate = -1;           // remb, bits per second
        QSet<QString> apps;             // name/subtype and the first bytes
        int framesIn = 0, keyframesIn = 0, undecryptable = 0, nacked = 0, rtxIn = 0, keyframesAsked = 0;
        bool any() const
        {
            return framesSent || heldForKeyframe || unencryptable || keyframeAsks || resent || awaitingKeys || framesIn || undecryptable || nacked
                || rtxIn || keyframesAsked;
        }
    } stats;
    QTimer statsTimer;
    void logStats();
    bool cameraOn = false;
    QByteArray soundBuffer;
    DenoiseState *denoiser = nullptr;
    bool soundSetUp = false;
    int soundQuiet = 0;
    // their next 20 ms (or more) of 48 kHz stereo, 0 when they've stopped
    int nextFrame(quint32 ssrc, Jitter &j, qint16 *pcm);
    QTimer playoutTimer;
    QHash<quint32, Snowflake> ssrcUsers;
    QHash<Snowflake, qint64> lastHeard; // ms, for the speaking lights

    QAudioSource *mic = nullptr;
    QIODevice *micIo = nullptr;
    QByteArray micBuffer;    // what the device gave, in its own format
    QByteArray frameBuffer;  // 48 kHz mono int16, cut into 20 ms frames
    double micRatePos = 0;   // resampling position into the device's samples
    QAudioSink *speakers = nullptr;
    QIODevice *speakerIo = nullptr; // written to as frames come due
    QAudioFormat outFormat;
    double outPos = 0;              // resampling position into the next 48 kHz block
    bool muted = false;
    bool deafened = false;
    bool talking = false;
    bool keyHeld = false;    // the push to talk key, as our windows saw it
    int quietFrames = 0;     // since the voice dropped below the threshold
    int silenceToSend = 0;   // the five silent frames discord wants after talking
    QElapsedTimer clock;
};

} // namespace tc
