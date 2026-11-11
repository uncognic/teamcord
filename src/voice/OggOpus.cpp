#include "voice/OggOpus.h"

#include <QtEndian>

#include <array>

namespace tc {

namespace {

// ogg's crc: polynomial 0x04c11db7, no reflection, starting from 0
quint32 oggCrc(const QByteArray &page)
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t {};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 r = i << 24;
            for (int b = 0; b < 8; ++b)
                r = (r & 0x80000000u) ? (r << 1) ^ 0x04c11db7u : r << 1;
            t[i] = r;
        }
        return t;
    }();
    quint32 crc = 0;
    for (char c : page)
        crc = (crc << 8) ^ table[((crc >> 24) ^ quint8(c)) & 0xff];
    return crc;
}

struct Writer {
    QByteArray out;
    quint32 serial = 0x7c0ffee5;
    quint32 sequence = 0;

    // one page holding these packets whole. flags: 2 first page, 4 last
    void page(const QList<QByteArray> &packets, quint64 granule, quint8 flags)
    {
        QByteArray lacing, body;
        for (const QByteArray &p : packets) {
            qsizetype left = p.size();
            while (left >= 255) {
                lacing += char(255);
                left -= 255;
            }
            lacing += char(left); // a packet that's a multiple of 255 ends with a 0
            body += p;
        }
        QByteArray header(27, '\0');
        memcpy(header.data(), "OggS", 4);
        header[5] = char(flags);
        qToLittleEndian<quint64>(granule, header.data() + 6);
        qToLittleEndian<quint32>(serial, header.data() + 14);
        qToLittleEndian<quint32>(sequence++, header.data() + 18);
        header[26] = char(lacing.size());
        QByteArray page = header + lacing + body;
        qToLittleEndian<quint32>(oggCrc(page), page.data() + 22);
        out += page;
    }
};

} // namespace

QByteArray oggOpus(const QList<QByteArray> &packets, int samplesPerPacket, int channels, int preSkip)
{
    Writer w;
    QByteArray head("OpusHead", 8);
    head += char(1); // version
    head += char(channels);
    QByteArray rest(10, '\0');
    qToLittleEndian<quint16>(quint16(preSkip), rest.data());
    qToLittleEndian<quint32>(48000, rest.data() + 2); // what it was recorded at
    // output gain 0, channel mapping 0 (mono or stereo)
    w.page({ head + rest }, 0, 2);
    const QByteArray vendor("teamcord");
    QByteArray tags("OpusTags", 8);
    QByteArray len(4, '\0');
    qToLittleEndian<quint32>(quint32(vendor.size()), len.data());
    tags += len + vendor + QByteArray(4, '\0'); // no comments
    w.page({ tags }, 0, 0);

    // audio: up to 50 packets (a second) a page. a page's granule is where its last packet ends
    quint64 samples = quint64(preSkip);
    for (qsizetype at = 0; at < packets.size(); at += 50) {
        const QList<QByteArray> chunk = packets.mid(at, 50);
        samples += quint64(chunk.size()) * quint64(samplesPerPacket);
        w.page(chunk, samples, at + 50 >= packets.size() ? 4 : 0);
    }
    if (packets.isEmpty())
        w.page({}, quint64(preSkip), 4);
    return w.out;
}

} // namespace tc
