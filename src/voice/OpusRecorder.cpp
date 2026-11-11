#include "voice/OpusRecorder.h"

#include "model/Prefs.h"
#include "voice/OggOpus.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QMediaDevices>
#include <QtEndian>

#include <opus/opus.h>

#include <algorithm>
#include <cmath>

namespace tc {

namespace {

constexpr int Rate = 48000;
constexpr int FrameSamples = 960;

float sampleAt(const char *p, QAudioFormat::SampleFormat f)
{
    switch (f) {
    case QAudioFormat::UInt8: return (quint8(*p) - 128) / 128.0f;
    case QAudioFormat::Int16: return qFromLittleEndian<qint16>(p) / 32768.0f;
    case QAudioFormat::Int32: return float(qFromLittleEndian<qint32>(p) / 2147483648.0);
    case QAudioFormat::Float: {
        float v;
        memcpy(&v, p, 4);
        return v;
    }
    default: return 0;
    }
}

} // namespace

OpusRecorder::OpusRecorder(QObject *parent)
    : ClipRecorder(parent)
{
}

OpusRecorder::~OpusRecorder()
{
    close();
}

bool OpusRecorder::start()
{
    if (mic)
        return true;
    // the call's microphone
    const QString want = Prefs::instance().value(Prefs::VoiceInputDevice).toString();
    QAudioDevice device = QMediaDevices::defaultAudioInput();
    for (const QAudioDevice &d : QMediaDevices::audioInputs())
        if (!want.isEmpty() && QString::fromUtf8(d.id()) == want)
            device = d;
    if (device.isNull()) {
        emit failed(tr("no microphone"));
        return false;
    }
    QAudioFormat format;
    format.setSampleRate(Rate);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    if (!device.isFormatSupported(format))
        format = device.preferredFormat();
    int err = 0;
    encoder = opus_encoder_create(Rate, 1, OPUS_APPLICATION_VOIP, &err);
    if (!encoder) {
        emit failed(tr("the encoder didn't start"));
        return false;
    }
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000));
    packets.clear();
    peaks.clear();
    pending.clear();
    frame.clear();
    ratePos = 0;
    mic = new QAudioSource(device, format, this);
    io = mic->start();
    if (!io) {
        close();
        emit failed(tr("the microphone didn't start"));
        return false;
    }
    connect(io, &QIODevice::readyRead, this, &OpusRecorder::onAudio);
    return true;
}

void OpusRecorder::onAudio()
{
    if (!io || !mic)
        return;
    pending += io->readAll();
    const QAudioFormat f = mic->format();
    const int bytesPerFrame = f.bytesPerFrame();
    const int channels = f.channelCount();
    const qsizetype count = pending.size() / bytesPerFrame;
    const double step = double(f.sampleRate()) / Rate;
    // the device's frames, mixed to mono, stepped through at 48 kHz
    while (ratePos < double(count)) {
        const char *p = pending.constData() + qsizetype(ratePos) * bytesPerFrame;
        float v = 0;
        for (int c = 0; c < channels; ++c)
            v += sampleAt(p + c * f.bytesPerSample(), f.sampleFormat());
        v /= float(channels);
        char out[2];
        qToLittleEndian<qint16>(qint16(std::clamp(v * 32767.0f, -32768.0f, 32767.0f)), out);
        frame.append(out, 2);
        ratePos += step;
    }
    const qsizetype used = qMin(count, qsizetype(ratePos));
    pending.remove(0, used * bytesPerFrame);
    ratePos -= double(used);

    float level = 0;
    while (frame.size() >= FrameSamples * 2) {
        const auto *pcm = reinterpret_cast<const opus_int16 *>(frame.constData());
        float peak = 0;
        for (int i = 0; i < FrameSamples; ++i)
            peak = std::max(peak, std::abs(pcm[i] / 32768.0f));
        peaks << peak;
        level = std::max(level, peak);
        QByteArray packet(1500, Qt::Uninitialized);
        const int n = opus_encode(encoder, pcm, FrameSamples, reinterpret_cast<unsigned char *>(packet.data()), int(packet.size()));
        if (n > 0) {
            packet.truncate(n);
            packets << packet;
        }
        frame.remove(0, FrameSamples * 2);
    }
    // a few times a second is plenty for a timer and a level
    if (packets.size() - lastProgress >= 5) {
        lastProgress = packets.size();
        emit progress(seconds(), level);
    }
}

void OpusRecorder::close()
{
    if (mic) {
        mic->stop();
        delete mic;
        mic = nullptr;
        io = nullptr;
    }
    if (encoder) {
        opus_encoder_destroy(encoder);
        encoder = nullptr;
    }
    lastProgress = 0;
}

ClipRecorder::Clip OpusRecorder::stop()
{
    Clip clip;
    if (!mic)
        return clip;
    onAudio();
    opus_int32 lookahead = 312;
    opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&lookahead));
    clip.seconds = seconds();
    clip.ogg = oggOpus(packets, FrameSamples, 1, int(lookahead));
    // the waveform: the loudest of each stretch, at most 256 of them, scaled to the loudest overall
    const qsizetype steps = std::min<qsizetype>(256, std::max<qsizetype>(1, peaks.size()));
    float top = 0.01f;
    for (float p : std::as_const(peaks))
        top = std::max(top, p);
    for (qsizetype s = 0; s < steps && !peaks.isEmpty(); ++s) {
        const qsizetype from = s * peaks.size() / steps, to = std::max(from + 1, (s + 1) * peaks.size() / steps);
        float m = 0;
        for (qsizetype i = from; i < to && i < peaks.size(); ++i)
            m = std::max(m, peaks.at(i));
        clip.waveform += char(std::clamp(int(m / top * 255), 0, 255));
    }
    close();
    return clip;
}

void OpusRecorder::cancel()
{
    close();
    packets.clear();
    peaks.clear();
}

} // namespace tc
