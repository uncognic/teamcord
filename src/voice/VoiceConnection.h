#pragma once

#include "model/Types.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QWebSocket>

#include <memory>

class QUdpSocket;
class QAudioSource;
class QAudioSink;
class QIODevice;
struct OpusEncoder;
struct OpusDecoder;

namespace tc {

class Dave;
class TransportCipher;
class VoiceMixer;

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

    void setMuted(bool muted);
    void setDeafened(bool deafened);
    // someone's volume for us, 0 (muted just for us) to 2, 1 as they come. kept between calls
    static double userVolume(Snowflake userId);
    static void setUserVolume(Snowflake userId, double volume);

signals:
    void stateChanged(tc::VoiceConnection::State state);
    // someone (us included) started or stopped talking
    void speakingChanged(Snowflake userId, bool speaking);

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
    void setSpeaking(bool on);
    void receivePacket(const QByteArray &packet);
    void setState(State s, const QString &why = {});
    void markSpeaking(Snowflake userId);

    VoiceServer server;
    QWebSocket ws;
    QTimer heartbeatTimer;
    QTimer reconnectTimer;
    QTimer discoveryTimer;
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
    QHash<quint32, Snowflake> ssrcUsers;
    QHash<Snowflake, qint64> lastHeard; // ms, for the speaking lights

    QAudioSource *mic = nullptr;
    QIODevice *micIo = nullptr;
    QByteArray micBuffer;    // what the device gave, in its own format
    QByteArray frameBuffer;  // 48 kHz mono int16, cut into 20 ms frames
    double micRatePos = 0;   // resampling position into the device's samples
    QAudioSink *speakers = nullptr;
    VoiceMixer *mixer = nullptr;
    bool muted = false;
    bool deafened = false;
    bool talking = false;
    bool keyHeld = false;    // the push to talk key, as our windows saw it
    int quietFrames = 0;     // since the voice dropped below the threshold
    int silenceToSend = 0;   // the five silent frames discord wants after talking
    QElapsedTimer clock;
};

} // namespace tc
