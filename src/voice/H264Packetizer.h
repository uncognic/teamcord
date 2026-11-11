#pragma once

#include <QByteArray>
#include <QList>

namespace tc {

// one annex b frame into rtp payloads (rfc 6184, packetization mode 1): small nal units whole,
// big ones as fu-a pieces. access unit delimiters are left out, rtp marks frame ends itself
QList<QByteArray> packetizeH264(const QByteArray &annexB, int maxPayload = 1100);

} // namespace tc
