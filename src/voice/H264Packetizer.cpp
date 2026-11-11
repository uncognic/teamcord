#include "voice/H264Packetizer.h"

namespace tc {

namespace {

// the nal units: between start codes (three or four bytes)
QList<QByteArray> nalUnits(const QByteArray &annexB)
{
    QList<QByteArray> units;
    const QByteArray code("\x00\x00\x01", 3);
    qsizetype at = annexB.indexOf(code);
    while (at >= 0) {
        const qsizetype start = at + 3;
        const qsizetype next = annexB.indexOf(code, start);
        qsizetype end = next < 0 ? annexB.size() : next;
        // a four byte code's leading zero belongs to it, not to the unit before
        if (next >= 0 && end > start && annexB.at(end - 1) == 0)
            --end;
        if (end > start)
            units << annexB.mid(start, end - start);
        at = next;
    }
    return units;
}

} // namespace

QList<QByteArray> packetizeH264(const QByteArray &annexB, int maxPayload)
{
    QList<QByteArray> out;
    for (const QByteArray &unit : nalUnits(annexB)) {
        if (unit.size() <= maxPayload) {
            out << unit;
            continue;
        }
        // fu-a: the unit's header goes into each piece's two bytes, start and end flagged
        const quint8 header = quint8(unit.at(0));
        const qsizetype piece = maxPayload - 2;
        for (qsizetype pos = 1; pos < unit.size(); pos += piece) {
            QByteArray fu(2, '\0');
            fu[0] = char((header & 0xe0) | 28);
            fu[1] = char((header & 0x1f) | (pos == 1 ? 0x80 : 0) | (pos + piece >= unit.size() ? 0x40 : 0));
            out << fu + unit.mid(pos, piece);
        }
    }
    return out;
}

QByteArray h264WithoutDelimiters(const QByteArray &annexB)
{
    QByteArray out;
    out.reserve(annexB.size());
    for (const QByteArray &unit : nalUnits(annexB))
        if ((unit.at(0) & 0x1f) != 9) {
            out += QByteArray("\x00\x00\x00\x01", 4);
            out += unit;
        }
    return out;
}

bool h264IsKeyframe(const QByteArray &annexB)
{
    for (const QByteArray &unit : nalUnits(annexB))
        if ((unit.at(0) & 0x1f) == 5)
            return true;
    return false;
}

} // namespace tc
