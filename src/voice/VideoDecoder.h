#pragma once

#include <QByteArray>
#include <QObject>
#include <QVideoFrame>

#include <atomic>
#include <memory>

class QThread;

namespace tc {

// h264 frames in, pictures out. media foundation's decoder on windows (part of windows), ffmpeg's
// libavcodec elsewhere when the build found it
class VideoDecoder
{
public:
    VideoDecoder();
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder &) = delete;
    VideoDecoder &operator=(const VideoDecoder &) = delete;

    // this build can show video at all
    static bool available();
    // one whole frame, annex b (start codes before each nal unit). the picture it finishes, if
    // any: decoders hold on to a frame or two before giving them back
    QVideoFrame decode(const QByteArray &annexB, qint64 timestampUs);
    // what went wrong last, for the log
    QString error() const { return lastError; }

private:
    struct Impl;
    std::unique_ptr<Impl> d;
    QString lastError;
};

// a decoder on a thread of its own, so a big stream doesn't hold up the window or the call's sound.
// frames go in from anywhere in order, pictures come back as signals
class VideoDecodeThread : public QObject
{
    Q_OBJECT
public:
    explicit VideoDecodeThread(QObject *parent = nullptr);
    ~VideoDecodeThread() override;

    void submit(const QByteArray &annexB, qint64 timestampUs, bool keyframe);

signals:
    void picture(const QVideoFrame &frame);
    // it couldn't keep up and dropped what was waiting: a keyframe gets it going again
    void fellBehind();

private:
    QThread *thread;
    QObject *worker;
    std::shared_ptr<std::atomic<int>> waiting;
    // bumped when what's waiting is dropped: anything queued before then is skipped
    std::shared_ptr<std::atomic<int>> generation;
    bool skipping = false; // until a keyframe
};

} // namespace tc
