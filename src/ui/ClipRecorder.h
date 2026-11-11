#pragma once

#include <QByteArray>
#include <QObject>

namespace tc {

// records a voice message from the microphone. like ClipPlayer, the real one comes with voice
// support and is set at startup; without one there's no record button
class ClipRecorder : public QObject
{
    Q_OBJECT
public:
    struct Clip {
        QByteArray ogg;      // ogg opus, what discord takes
        double seconds = 0;
        QByteArray waveform; // loudness, a byte per step, up to 256 of them
    };

    using QObject::QObject;
    static ClipRecorder *instance();
    static void setInstance(ClipRecorder *recorder);

    virtual bool start() = 0;
    virtual Clip stop() = 0;
    virtual void cancel() = 0;
    virtual bool recording() const = 0;
    virtual double seconds() const = 0;

signals:
    // now and then while recording: how long so far, how loud just now (0 to 1)
    void progress(double seconds, double level);
    // it couldn't (no microphone, refused)
    void failed(const QString &why);
};

} // namespace tc
