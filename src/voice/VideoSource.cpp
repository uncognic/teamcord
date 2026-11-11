#include "voice/VideoSource.h"

#include "voice/VideoEncoder.h"

#include <QCamera>
#include <QCameraDevice>
#include <QElapsedTimer>
#include <QMediaCaptureSession>
#include <QScreen>
#include <QScreenCapture>
#include <QThread>
#include <QTimer>
#include <QVideoSink>
#include <QWindowCapture>

namespace tc {

namespace {

// on the encoding thread, with its encoder (made there, gone there)
class EncodeWorker : public QObject
{
public:
    std::unique_ptr<VideoEncoder> encoder;
};

QElapsedTimer &clock()
{
    static QElapsedTimer c = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return c;
}

} // namespace

VideoSource::VideoSource(QScreen *screen, const Settings &settings, QObject *parent)
    : QObject(parent), chosen(settings), session(new QMediaCaptureSession(this)), sink(new QVideoSink(this)), thread(new QThread),
      worker(new EncodeWorker), busy(std::make_shared<std::atomic<int>>(0))
{
    screenCapture = new QScreenCapture(this);
    screenCapture->setScreen(screen);
    session->setScreenCapture(screenCapture);
    connect(screenCapture, &QScreenCapture::errorOccurred, this, [this](QScreenCapture::Error, const QString &why) {
        problem = why;
        emit failed(why);
    });
    start();
}

VideoSource::VideoSource(const QCapturableWindow &window, const Settings &settings, QObject *parent)
    : QObject(parent), chosen(settings), session(new QMediaCaptureSession(this)), sink(new QVideoSink(this)), thread(new QThread),
      worker(new EncodeWorker), busy(std::make_shared<std::atomic<int>>(0))
{
    windowCapture = new QWindowCapture(this);
    windowCapture->setWindow(window);
    session->setWindowCapture(windowCapture);
    connect(windowCapture, &QWindowCapture::errorOccurred, this, [this](QWindowCapture::Error, const QString &why) {
        problem = why;
        emit failed(why);
    });
    start();
}

VideoSource::~VideoSource()
{
    if (screenCapture)
        screenCapture->setActive(false);
    if (windowCapture)
        windowCapture->setActive(false);
    if (camera)
        camera->stop();
    thread->quit();
    thread->wait();
    delete thread;
}

VideoSource::VideoSource(const QCameraDevice &device, const Settings &settings, QObject *parent)
    : QObject(parent), chosen(settings), session(new QMediaCaptureSession(this)), sink(new QVideoSink(this)), thread(new QThread),
      worker(new EncodeWorker), busy(std::make_shared<std::atomic<int>>(0))
{
    camera = new QCamera(device, this);
    // the format nearest what's wanted: as big as it goes up to the stream's size, fast enough
    QCameraFormat best;
    const auto score = [&](const QCameraFormat &f) {
        const QSize r = f.resolution();
        const bool fits = r.width() <= settings.size.width() && r.height() <= settings.size.height();
        return (fits ? 1000000000LL : 0) + (f.maxFrameRate() + 0.5 >= settings.fps ? 100000000LL : 0) + (fits ? r.width() * r.height() : -r.width() * r.height());
    };
    for (const QCameraFormat &f : device.videoFormats())
        if (best.isNull() || score(f) > score(best))
            best = f;
    if (!best.isNull())
        camera->setCameraFormat(best);
    session->setCamera(camera);
    connect(camera, &QCamera::errorOccurred, this, [this](QCamera::Error, const QString &why) {
        problem = why;
        emit failed(why);
    });
    start();
}

void VideoSource::start()
{
    thread->setObjectName(QStringLiteral("video encoder"));
    worker->moveToThread(thread);
    connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    thread->start();
    session->setVideoSink(sink);
    connect(sink, &QVideoSink::videoFrameChanged, this, &VideoSource::onFrame);
    // a still screen sends no new frames: the last one again now and then, so new viewers (and
    // keyframe requests) get a picture
    auto *again = new QTimer(this);
    again->setInterval(500);
    connect(again, &QTimer::timeout, this, [this] {
        if (clock().elapsed() - lastFrameMs > 900 && sink->videoFrame().isValid())
            onFrame(sink->videoFrame());
    });
    again->start();
    if (screenCapture)
        screenCapture->setActive(true);
    if (windowCapture)
        windowCapture->setActive(true);
    if (camera)
        camera->start();
}

void VideoSource::onFrame(const QVideoFrame &frame)
{
    if (!frame.isValid())
        return;
    const qint64 now = clock().elapsed();
    if (startedMs < 0)
        startedMs = now;
    // no faster than asked, and nothing piling up while the encoder catches up
    if (now - lastFrameMs < 1000 / chosen.fps - 3 || busy->load() > 1)
        return;
    lastFrameMs = now;
    const quint32 ts = quint32((now - startedMs) * 90);
    const bool key = keyframeWanted.exchange(false);
    ++*busy;
    auto counter = busy;
    const Settings s = chosen;
    QPointer<VideoSource> self(this);
    QMetaObject::invokeMethod(worker, [w = static_cast<EncodeWorker *>(worker), frame, ts, key, s, counter, self] {
        if (!w->encoder)
            w->encoder = std::make_unique<VideoEncoder>(s.size, s.fps, s.kbps);
        bool isKey = false;
        // converting the capture to pixels happens here too, it's the slow part for a big screen
        const QByteArray out = w->encoder->ok() ? w->encoder->encode(frame.toImage(), qint64(ts) * 100 / 9, key, &isKey) : QByteArray();
        const QString broken = w->encoder->error();
        --*counter;
        QMetaObject::invokeMethod(self, [self, out, isKey, ts, broken, key] {
            if (!self)
                return;
            if (!broken.isEmpty() && self->problem.isEmpty()) {
                self->problem = broken;
                emit self->failed(broken);
            }
            if (out.isEmpty()) {
                if (key)
                    self->keyframeWanted = true; // try again with the next one
                return;
            }
            emit self->frameEncoded(out, isKey, ts);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

} // namespace tc
