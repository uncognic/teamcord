#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>

#include <optional>
#include <utility>

namespace tc {

// rtp payloads (rfc 6184: single nal units, stap-a, fu-a) back into whole frames, annex b with
// four byte start codes, which is also what discord's end to end encryption expects to see.
// a frame missing a packet is no use, and nor is anything after it until the next keyframe
class H264Depacketizer
{
public:
    struct Frame {
        QByteArray data;
        quint32 timestamp = 0; // 90 kHz
        bool keyframe = false;
    };

    // packets as they arrive, in any order (resent ones too): the frames that completes, usually
    // none or one. packets after a gap are held a while (WaitMs) for the missing one to be resent
    QList<Frame> push(quint16 seq, quint32 timestamp, bool marker, const QByteArray &payload, qint64 nowMs);
    // sequence numbers that went missing since last asked, each once: to ask the sender for again
    QList<quint16> takeMissing() { return std::exchange(missing, {}); }
    // something was lost and no keyframe has come since: time to ask for one
    bool wantsKeyframe() const { return waitingForKeyframe; }
    // a frame that came out was no use after all (it didn't decrypt): nothing until a keyframe
    void dropUntilKeyframe() { waitingForKeyframe = true; }

    // how long a gap is waited on before what it belonged to counts as lost
    static constexpr qint64 WaitMs = 200;

private:
    struct Held {
        quint32 timestamp;
        bool marker;
        QByteArray payload;
        qint64 arrived;
    };
    std::optional<Frame> process(quint16 seq, quint32 timestamp, bool marker, const QByteArray &payload);
    void startFrame(quint32 timestamp);

    QMap<quint16, Held> held; // by sequence number, waiting for the ones before them
    bool haveExpected = false;
    quint16 expected = 0;
    quint16 highestSeen = 0;
    QList<quint16> missing;

    QByteArray frame;
    quint32 frameTimestamp = 0;
    bool inFrame = false;
    bool broken = false;
    bool keyframe = false;
    bool inFragment = false;
    bool haveSeq = false;
    quint16 lastSeq = 0;
    bool waitingForKeyframe = true; // nothing to build on at the start either
};

} // namespace tc
