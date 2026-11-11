#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>

namespace tc::pb {

// walks the fields of one protobuf message. no schema, the caller knows what each number means
//
//     Reader r(data);
//     while (r.next())
//         if (r.field() == 3) name = r.string();
class Reader
{
public:
    enum WireType { Varint = 0, Fixed64 = 1, Bytes = 2, Fixed32 = 5 };

    explicit Reader(QByteArrayView data) : data(data) {}

    // moves to the next field. false at the end, or if the data is malformed (see failed())
    bool next();
    bool failed() const { return bad; }

    int field() const { return number; }
    WireType wireType() const { return type; }

    quint64 varint() const { return type == Varint ? scalar : 0; }
    quint64 fixed64() const { return type == Fixed64 ? scalar : 0; }
    quint32 fixed32() const { return type == Fixed32 ? quint32(scalar) : 0; }
    // strings, bytes, nested messages and packed repeated scalars
    QByteArrayView bytes() const { return type == Bytes ? payload : QByteArrayView(); }
    QString string() const { return QString::fromUtf8(bytes()); }

    // a repeated fixed64 field, packed or not. call for each occurrence and append
    QList<quint64> fixed64s() const;

private:
    bool readVarint(quint64 &out);

    QByteArrayView data;
    qsizetype pos = 0;
    int number = 0;
    WireType type = Varint;
    quint64 scalar = 0;
    QByteArrayView payload;
    bool bad = false;
};

// one length-delimited field (a string, bytes or a nested message), for building small messages
QByteArray lengthDelimited(int field, QByteArrayView payload);
// a fixed64 field
QByteArray fixed64(int field, quint64 value);

} // namespace tc::pb
