#pragma once

#include <QByteArray>
#include <QList>

namespace tc {

// one annex b frame into rtp payloads (rfc 6184, packetization mode 1): small nal units whole,
// big ones as fu-a pieces. every byte of every unit goes: the frame is end to end encrypted by
// then, and what the far side puts back together has to be exactly what was sealed
QList<QByteArray> packetizeH264(const QByteArray &annexB, int maxPayload = 1100);

// the frame without access unit delimiters (rtp marks frame ends itself), four byte start
// codes. before end to end encryption, never after
QByteArray h264WithoutDelimiters(const QByteArray &annexB);

// the frame has an idr slice: a picture that needs nothing before it
bool h264IsKeyframe(const QByteArray &annexB);

} // namespace tc
