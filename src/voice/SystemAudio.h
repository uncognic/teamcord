#pragma once

#include <QObject>

#include <atomic>
#include <thread>

class QAudioSource;
class QIODevice;

namespace tc {

// what the computer is playing, for a stream's sound: everything but teamcord itself (so the call
// isn't sent back into the call). 48 kHz stereo int16. windows' process loopback, or on linux the
// output's monitor source
class SystemAudio : public QObject
{
    Q_OBJECT
public:
    explicit SystemAudio(QObject *parent = nullptr);
    ~SystemAudio() override;

    bool ok() const { return problem.isEmpty(); }
    QString error() const { return problem; }

signals:
    void pcm(const QByteArray &stereo48k);

private:
    QString problem;
    std::atomic<bool> stopping { false };
    std::thread worker;
    QAudioSource *source = nullptr;
    QIODevice *io = nullptr;
};

} // namespace tc
