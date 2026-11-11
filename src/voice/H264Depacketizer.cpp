#include "voice/H264Depacketizer.h"

#include <utility>

namespace tc {

namespace {

const QByteArray StartCode("\x00\x00\x00\x01", 4);

// an idr slice, or the parameter sets that come with one
bool startsPicture(int nalType)
{
    return nalType == 5 || nalType == 7;
}

} // namespace

void H264Depacketizer::startFrame(quint32 timestamp)
{
    frame.clear();
    frameTimestamp = timestamp;
    inFrame = true;
    broken = false;
    keyframe = false;
    inFragment = false;
}

QList<H264Depacketizer::Frame> H264Depacketizer::push(quint16 seq, quint32 timestamp, bool marker, const QByteArray &payload,
                                                      qint64 nowMs)
{
    QList<Frame> out;
    if (!haveExpected) {
        haveExpected = true;
        expected = seq;
        highestSeen = quint16(seq - 1);
    }
    const qint16 ahead = qint16(quint16(seq - expected));
    if (ahead < 0)
        return out; // already went past it
    // further on than anything yet: what's between went missing (or is still on its way)
    const qint16 beyond = qint16(quint16(seq - highestSeen));
    if (beyond > 0) {
        for (quint16 s = quint16(highestSeen + 1); s != seq && missing.size() < 200; ++s)
            missing << s;
        highestSeen = seq;
    }
    held.insert(seq, Held { timestamp, marker, payload, nowMs });
    const auto drainFrom = [&] {
        // everything from expected on that's here, in order
        for (auto it = held.find(expected); it != held.end(); it = held.find(expected)) {
            const Held h = it.value();
            held.erase(it);
            if (auto f = process(expected, h.timestamp, h.marker, h.payload))
                out << *f;
            ++expected;
        }
    };
    drainFrom();
    // waited long enough on one (or far too much piled up behind it): it's lost, carry on from
    // the oldest that's here
    const auto waitedTooLong = [&] {
        if (held.isEmpty())
            return false;
        if (held.size() > 1000)
            return true;
        qint64 first = nowMs;
        for (const Held &h : std::as_const(held))
            first = qMin(first, h.arrived);
        return nowMs - first > WaitMs;
    };
    while (waitedTooLong()) {
        quint16 oldest = held.firstKey();
        for (auto it = held.cbegin(); it != held.cend(); ++it)
            if (qint16(quint16(it.key() - expected)) < qint16(quint16(oldest - expected)))
                oldest = it.key();
        expected = oldest;
        drainFrom();
    }
    return out;
}

std::optional<H264Depacketizer::Frame> H264Depacketizer::process(quint16 seq, quint32 timestamp, bool marker, const QByteArray &payload)
{
    // a gap: whatever it belonged to is spoiled
    const bool lost = haveSeq && quint16(lastSeq + 1) != seq;
    if (haveSeq && qint16(quint16(seq - lastSeq)) <= 0)
        return std::nullopt; // a duplicate or one from the past
    haveSeq = true;
    lastSeq = seq;
    if (lost) {
        broken = true;
        waitingForKeyframe = true;
    }
    // padding only (bandwidth probing): no part of any frame
    if (payload.isEmpty())
        return std::nullopt;
    // a new timestamp is a new frame, even if the last one never saw its marker
    if (!inFrame || timestamp != frameTimestamp) {
        // one left unfinished: everything after it would be built on a hole
        if (inFrame)
            waitingForKeyframe = true;
        startFrame(timestamp);
        // the packets lost could have been this frame's first
        broken = lost;
    }

    const auto *p = reinterpret_cast<const quint8 *>(payload.constData());
    const int type = p[0] & 0x1f;
    if (type >= 1 && type <= 23) {
        frame += StartCode;
        frame += payload;
        keyframe = keyframe || startsPicture(type);
        inFragment = false;
    } else if (type == 24) {
        // stap-a: two byte sizes, each followed by a whole nal unit
        qsizetype at = 1;
        while (at + 2 <= payload.size()) {
            const int size = (p[at] << 8) | p[at + 1];
            at += 2;
            if (size == 0 || at + size > payload.size()) {
                broken = true;
                break;
            }
            frame += StartCode;
            frame += payload.mid(at, size);
            keyframe = keyframe || startsPicture(p[at] & 0x1f);
            at += size;
        }
        inFragment = false;
    } else if (type == 28 && payload.size() >= 2) {
        // fu-a: one nal unit in pieces. the first carries what its header was
        const bool first = p[1] & 0x80;
        const int inner = p[1] & 0x1f;
        if (first) {
            frame += StartCode;
            frame += char((p[0] & 0xe0) | inner);
            inFragment = true;
            keyframe = keyframe || startsPicture(inner);
        } else if (!inFragment) {
            broken = true; // the start of this unit went missing
        }
        frame += payload.mid(2);
        if (p[1] & 0x40)
            inFragment = false;
    } else {
        broken = true; // stap-b, mtap, fu-b: not something discord sends
    }

    if (!marker)
        return std::nullopt;
    inFrame = false;
    if (broken || inFragment) {
        waitingForKeyframe = true;
        return std::nullopt;
    }
    if (waitingForKeyframe && !keyframe)
        return std::nullopt;
    waitingForKeyframe = false;
    return Frame { std::exchange(frame, {}), frameTimestamp, keyframe };
}

} // namespace tc
