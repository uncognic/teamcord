#pragma once

#include <QByteArray>
#include <QList>

namespace tc {

// opus packets into an ogg file (rfc 7845): the two header pages, then the audio, 48 kHz.
// preSkip is the encoder's lookahead, the samples a player drops at the start
QByteArray oggOpus(const QList<QByteArray> &packets, int samplesPerPacket, int channels, int preSkip);

} // namespace tc
