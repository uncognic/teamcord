#pragma once

#include "ui/ClipRecorder.h"

#include <QElapsedTimer>
#include <QList>

class QAudioSource;
class QIODevice;
struct OpusEncoder;

namespace tc {

// the clip recorder: the microphone (the one picked for calls), opus at 48 kHz mono, into ogg
class OpusRecorder : public ClipRecorder
{
    Q_OBJECT
public:
    explicit OpusRecorder(QObject *parent = nullptr);
    ~OpusRecorder() override;

    bool start() override;
    Clip stop() override;
    void cancel() override;
    bool recording() const override { return mic != nullptr; }
    double seconds() const override { return double(packets.size()) * 0.02; }

private:
    void onAudio();
    void close();

    QAudioSource *mic = nullptr;
    QIODevice *io = nullptr;
    OpusEncoder *encoder = nullptr;
    QByteArray pending;      // the device's samples, as it gives them
    QByteArray frame;        // 48 kHz mono int16, cut into 20 ms
    double ratePos = 0;
    QList<QByteArray> packets;
    QList<float> peaks;      // per 20 ms, for the waveform
    qint64 lastProgress = 0;
};

} // namespace tc
