#pragma once

#include <QByteArray>
#include <QVideoFrame>

#include <memory>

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

} // namespace tc
