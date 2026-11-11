#include "net/Protobuf.h"

#include <QtEndian>

namespace tc::pb {

bool Reader::readVarint(quint64 &out)
{
    out = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (pos >= data.size())
            return false;
        const quint8 b = quint8(data[pos++]);
        out |= quint64(b & 0x7f) << shift;
        if (!(b & 0x80))
            return true;
    }
    return false; // more than ten bytes
}

bool Reader::next()
{
    if (bad || pos >= data.size())
        return false;

    quint64 key = 0;
    if (!readVarint(key) || (key >> 3) == 0 || (key >> 3) > 0x1fffffff) {
        bad = true;
        return false;
    }
    number = int(key >> 3);
    const int wire = int(key & 7);

    switch (wire) {
    case Varint:
        type = Varint;
        if (!readVarint(scalar)) {
            bad = true;
            return false;
        }
        return true;
    case Fixed64:
        type = Fixed64;
        if (data.size() - pos < 8) {
            bad = true;
            return false;
        }
        scalar = qFromLittleEndian<quint64>(data.data() + pos);
        pos += 8;
        return true;
    case Fixed32:
        type = Fixed32;
        if (data.size() - pos < 4) {
            bad = true;
            return false;
        }
        scalar = qFromLittleEndian<quint32>(data.data() + pos);
        pos += 4;
        return true;
    case Bytes: {
        type = Bytes;
        quint64 len = 0;
        if (!readVarint(len) || len > quint64(data.size() - pos)) {
            bad = true;
            return false;
        }
        payload = data.sliced(pos, qsizetype(len));
        pos += qsizetype(len);
        return true;
    }
    default:
        // groups (3, 4) are long deprecated and nothing we read uses them
        bad = true;
        return false;
    }
}

QList<quint64> Reader::fixed64s() const
{
    if (type == Fixed64)
        return { scalar };
    QList<quint64> out;
    if (type != Bytes)
        return out;
    // packed: back to back little endian values
    for (qsizetype i = 0; i + 8 <= payload.size(); i += 8)
        out << qFromLittleEndian<quint64>(payload.data() + i);
    return out;
}

namespace {

void appendVarint(QByteArray &out, quint64 v)
{
    while (v >= 0x80) {
        out += char((v & 0x7f) | 0x80);
        v >>= 7;
    }
    out += char(v);
}

} // namespace

QByteArray lengthDelimited(int field, QByteArrayView payload)
{
    QByteArray out;
    appendVarint(out, (quint64(field) << 3) | Reader::Bytes);
    appendVarint(out, quint64(payload.size()));
    out += payload;
    return out;
}

QByteArray fixed64(int field, quint64 value)
{
    QByteArray out;
    // the key: field number and wire type 1, as a varint
    quint64 key = (quint64(field) << 3) | 1;
    while (key >= 0x80) {
        out += char((key & 0x7f) | 0x80);
        key >>= 7;
    }
    out += char(key);
    for (int i = 0; i < 8; ++i)
        out += char((value >> (8 * i)) & 0xff);
    return out;
}

} // namespace tc::pb
