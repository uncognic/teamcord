#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>

#include <memory>

namespace tc {

// pictures in, h264 out (annex b, constrained baseline: no reordering, what every viewer can
// play). media foundation's encoder on windows, ffmpeg's libavcodec elsewhere when found
class VideoEncoder
{
public:
    VideoEncoder(QSize size, int fps, int kbps);
    ~VideoEncoder();
    VideoEncoder(const VideoEncoder &) = delete;
    VideoEncoder &operator=(const VideoEncoder &) = delete;

    static bool available();
    bool ok() const { return error().isEmpty(); }
    QString error() const { return lastError; }
    QSize size() const { return frameSize; }

    // a picture of any size (scaled to fit, bars around it), the frame it makes: empty while the
    // encoder holds on to it. keyframe says whether it's one, force asks for one
    QByteArray encode(const QImage &picture, qint64 timestampUs, bool force, bool *keyframe);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
    QSize frameSize;
    int fps;
    QString lastError;
};

// rgb to nv12 (bt.601, limited range), the size of the picture, which must be even both ways
QByteArray toNv12(const QImage &rgb);

} // namespace tc
