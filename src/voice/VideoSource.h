#pragma once

#include <QCapturableWindow>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QVideoFrame>

#include <atomic>
#include <memory>
#include <optional>

class QCamera;
class QCameraDevice;
class QMediaCaptureSession;
class QScreen;
class QScreenCapture;
class QThread;
class QVideoSink;
class QWindowCapture;

namespace tc {

// a screen, a window or a camera, captured, scaled and encoded to h264 off the ui thread, a frame at a time
class VideoSource : public QObject
{
    Q_OBJECT
public:
    struct Settings {
        QSize size { 1280, 720 };
        int fps = 30;
        int kbps = 2500;
    };

    // one or the other: a whole screen, or a window
    VideoSource(QScreen *screen, const Settings &settings, QObject *parent = nullptr);
    VideoSource(const QCapturableWindow &window, const Settings &settings, QObject *parent = nullptr);
    VideoSource(const QCameraDevice &camera, const Settings &settings, QObject *parent = nullptr);
    // the picture before encoding, for showing ourselves what's going out
    QVideoSink *preview() const { return sink; }
    ~VideoSource() override;

    Settings settings() const { return chosen; }
    // the next frame out is a keyframe (someone new is watching, or lost some)
    void requestKeyframe() { keyframeWanted = true; }
    // why it isn't capturing, empty while it is
    QString error() const { return problem; }

signals:
    // annex b, its time on the 90 kHz rtp clock
    void frameEncoded(const QByteArray &annexB, bool keyframe, quint32 timestamp90k);
    void failed(const QString &why);

public:
    // the mouse pointer as it should be drawn on a captured frame of this size: its picture, where
    // its top left goes and how much bigger (in the frame's pixels). none when it's elsewhere,
    // hidden, turned off in the preferences, or this is a camera
    struct Pointer {
        QImage image;
        QPointF at;
        double scale = 1;
    };
    std::optional<Pointer> pointerOver(QSize frameSize);

private:
    void start();
    void onFrame(const QVideoFrame &frame);
    // the pointer moved or changed shape since the last frame went to the encoder
    bool pointerChanged() const;

    Settings chosen;
    QMediaCaptureSession *session;
    QVideoSink *sink;
    QScreenCapture *screenCapture = nullptr;
    QWindowCapture *windowCapture = nullptr;
    QCamera *camera = nullptr;
    QPointer<QScreen> capturedScreen;
    quintptr capturedWindow = 0; // its native handle (an HWND on windows)
    QPoint lastPointer { -1000000, -1000000 };
    quintptr lastPointerShape = 0;
    QThread *thread;
    QObject *worker;
    std::shared_ptr<std::atomic<int>> busy;
    std::atomic<bool> keyframeWanted { true };
    qint64 lastFrameMs = -1000;
    qint64 startedMs = -1;
    QString problem;
};

} // namespace tc
