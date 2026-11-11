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
#include <QPainter>
#include <QSettings>
#include <QWindowCapture>

#include "model/Prefs.h"

#ifdef Q_OS_WIN
#include <QtGui/qguiapplication_platform.h>
#include <QtGui/qscreen_platform.h>
#include <QtMultimedia/private/qcapturablewindow_p.h>
#include <dwmapi.h>
#include <windows.h>
#endif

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
    capturedScreen = screen;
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
#ifdef Q_OS_WIN
    // qt keeps the window's handle as its id
    if (const QCapturableWindowPrivate *p = QCapturableWindowPrivate::handle(window))
        capturedWindow = p->id;
#endif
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
    // keyframe requests) get a picture. and as often as the frame rate allows while the pointer
    // moves over it, or it would only move when something else did
    auto *again = new QTimer(this);
    again->setInterval(screenCapture || windowCapture ? 30 : 500);
    connect(again, &QTimer::timeout, this, [this] {
        if (!sink->videoFrame().isValid())
            return;
        const qint64 idle = clock().elapsed() - lastFrameMs;
        if (idle > 900 || (idle >= 1000 / chosen.fps && pointerChanged()))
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
    const std::optional<Pointer> pointer = pointerOver(frame.size());
    ++*busy;
    auto counter = busy;
    const Settings s = chosen;
    QPointer<VideoSource> self(this);
    QMetaObject::invokeMethod(worker, [w = static_cast<EncodeWorker *>(worker), frame, ts, key, s, counter, self, pointer] {
        if (!w->encoder)
            w->encoder = std::make_unique<VideoEncoder>(s.size, s.fps, s.kbps);
        bool isKey = false;
        // converting the capture to pixels happens here too, it's the slow part for a big screen
        QImage picture = frame.toImage();
        if (pointer && !picture.isNull()) {
            picture = std::move(picture).convertToFormat(QImage::Format_RGB32);
            QPainter p(&picture);
            p.setRenderHint(QPainter::SmoothPixmapTransform, pointer->scale != 1);
            p.drawImage(QRectF(pointer->at, QSizeF(pointer->image.size()) * pointer->scale), pointer->image);
        }
        const QByteArray out = w->encoder->ok() ? w->encoder->encode(picture, qint64(ts) * 100 / 9, key, &isKey) : QByteArray();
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

#ifdef Q_OS_WIN

namespace {

// a cursor's picture and hot spot, kept: the same few come up over and over
struct CursorPicture {
    QImage image;
    QPoint hotSpot;
};

const CursorPicture &cursorPicture(HCURSOR cursor)
{
    static QHash<HCURSOR, CursorPicture> known;
    if (const auto it = known.constFind(cursor); it != known.cend())
        return *it;
    // an app's own cursors come and go, and a handle can be reused for another
    if (known.size() > 64)
        known.clear();
    CursorPicture c;
    ICONINFO info {};
    QSize size;
    if (GetIconInfo(cursor, &info)) {
        c.hotSpot = QPoint(int(info.xHotspot), int(info.yHotspot));
        // a colour cursor is its colour bitmap's size, a monochrome one's mask is two masks tall
        BITMAP bm {};
        if (info.hbmColor && GetObject(info.hbmColor, sizeof bm, &bm))
            size = QSize(bm.bmWidth, bm.bmHeight);
        else if (info.hbmMask && GetObject(info.hbmMask, sizeof bm, &bm))
            size = QSize(bm.bmWidth, bm.bmHeight / 2);
        if (info.hbmMask)
            DeleteObject(info.hbmMask);
        if (info.hbmColor)
            DeleteObject(info.hbmColor);
    }
    if (size.isEmpty())
        return *known.insert(cursor, c);
    // drawn by windows on black and on white: what differs between the two is how see-through it
    // is. (qt's fromHICON gives nothing for cursors.) the inverting kind, like the text cursor,
    // comes out white
    HDC screenDc = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screenDc);
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = size.width();
    bi.bmiHeader.biHeight = -size.height(); // top down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib && bits) {
        HGDIOBJ old = SelectObject(dc, dib);
        const qsizetype bytes = qsizetype(size.width()) * size.height() * 4;
        const auto drawOn = [&](uchar background) {
            memset(bits, background, size_t(bytes));
            DrawIconEx(dc, 0, 0, cursor, size.width(), size.height(), 0, nullptr, DI_NORMAL);
            GdiFlush();
            return QImage(static_cast<const uchar *>(bits), size.width(), size.height(), QImage::Format_RGB32).copy();
        };
        const QImage onBlack = drawOn(0x00);
        const QImage onWhite = drawOn(0xff);
        SelectObject(dc, old);
        c.image = QImage(size, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < size.height(); ++y) {
            const auto *b = reinterpret_cast<const QRgb *>(onBlack.constScanLine(y));
            const auto *w = reinterpret_cast<const QRgb *>(onWhite.constScanLine(y));
            auto *out = reinterpret_cast<QRgb *>(c.image.scanLine(y));
            for (int x = 0; x < size.width(); ++x) {
                // on black what shows is colour times alpha, already premultiplied
                const int alpha = std::clamp(255 - (qGreen(w[x]) - qGreen(b[x])), 0, 255);
                out[x] = qRgba((std::min)(qRed(b[x]), alpha), (std::min)(qGreen(b[x]), alpha), (std::min)(qBlue(b[x]), alpha), alpha);
            }
        }
        DeleteObject(dib);
    }
    DeleteDC(dc);
    ReleaseDC(nullptr, screenDc);
    return *known.insert(cursor, c);
}

// where the captured thing is on the desktop, in physical pixels
std::optional<RECT> capturedArea(QScreen *screen, quintptr window)
{
    RECT area {};
    if (window) {
        const HWND hwnd = reinterpret_cast<HWND>(window);
        if (!IsWindow(hwnd) || IsIconic(hwnd))
            return std::nullopt;
        // the visible bounds, without the invisible resize borders, as the capture has it
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &area, sizeof area)) && !GetWindowRect(hwnd, &area))
            return std::nullopt;
        return area;
    }
    if (!screen)
        return std::nullopt;
    const auto *native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
    MONITORINFO info {};
    info.cbSize = sizeof info;
    if (!native || !GetMonitorInfoW(native->handle(), &info))
        return std::nullopt;
    return info.rcMonitor;
}

} // namespace

std::optional<VideoSource::Pointer> VideoSource::pointerOver(QSize frameSize)
{
    if (camera || frameSize.isEmpty() || !Prefs::instance().value(Prefs::ShareCursor).toBool())
        return std::nullopt;
    CURSORINFO info {};
    info.cbSize = sizeof info;
    if (!GetCursorInfo(&info))
        return std::nullopt;
    lastPointer = QPoint(info.ptScreenPos.x, info.ptScreenPos.y);
    lastPointerShape = reinterpret_cast<quintptr>(info.hCursor);
    if (!(info.flags & CURSOR_SHOWING) || !info.hCursor)
        return std::nullopt;
    const std::optional<RECT> area = capturedArea(capturedScreen, capturedWindow);
    if (!area || area->right <= area->left)
        return std::nullopt;
    const POINT at = info.ptScreenPos;
    if (at.x < area->left || at.x >= area->right || at.y < area->top || at.y >= area->bottom)
        return std::nullopt;
    // over another window that's on top of the one shared: not in its picture
    if (capturedWindow && GetAncestor(WindowFromPoint(at), GA_ROOT) != reinterpret_cast<HWND>(capturedWindow))
        return std::nullopt;
    const CursorPicture &picture = cursorPicture(info.hCursor);
    if (picture.image.isNull())
        return std::nullopt;
    // the capture's pixels against the desktop's (the same unless qt scaled it)
    const double scale = double(frameSize.width()) / double(area->right - area->left);
    return Pointer { picture.image, QPointF(at.x - area->left - picture.hotSpot.x(), at.y - area->top - picture.hotSpot.y()) * scale, scale };
}

bool VideoSource::pointerChanged() const
{
    if (camera || !Prefs::instance().value(Prefs::ShareCursor).toBool())
        return false;
    CURSORINFO info {};
    info.cbSize = sizeof info;
    if (!GetCursorInfo(&info))
        return false;
    return QPoint(info.ptScreenPos.x, info.ptScreenPos.y) != lastPointer || reinterpret_cast<quintptr>(info.hCursor) != lastPointerShape;
}

#else

// elsewhere the pointer isn't drawn in (yet)
std::optional<VideoSource::Pointer> VideoSource::pointerOver(QSize)
{
    return std::nullopt;
}

bool VideoSource::pointerChanged() const
{
    return false;
}

#endif

} // namespace tc
