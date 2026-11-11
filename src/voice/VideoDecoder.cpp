#include "voice/VideoDecoder.h"

#include <QPointer>
#include <QThread>
#include <QVideoFrameFormat>

#include <cstring>

#if defined(Q_OS_WIN)
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <objbase.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#elif defined(TEAMCORD_HAVE_AVCODEC)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}
#endif

namespace tc {

namespace {

// a picture of w x h from planes the decoder handed over
QVideoFrame copyPlanes(QVideoFrameFormat::PixelFormat format, int w, int h, const uchar *const planes[3], const int strides[3])
{
    QVideoFrame frame(QVideoFrameFormat(QSize(w, h), format));
    if (!frame.map(QVideoFrame::WriteOnly))
        return {};
    const int planeCount = frame.planeCount();
    for (int p = 0; p < planeCount; ++p) {
        // nv12: full size luma, then half height interleaved chroma. yuv420p: luma, then two quarter planes
        const int rows = p == 0 ? h : (h + 1) / 2;
        const int bytes = format == QVideoFrameFormat::Format_NV12 ? (p == 0 ? w : ((w + 1) / 2) * 2) : (p == 0 ? w : (w + 1) / 2);
        uchar *dst = frame.bits(p);
        const int dstStride = frame.bytesPerLine(p);
        for (int y = 0; y < rows; ++y)
            memcpy(dst + y * dstStride, planes[p] + qsizetype(y) * strides[p], size_t((std::min)(bytes, dstStride)));
    }
    frame.unmap();
    return frame;
}

} // namespace

#if defined(Q_OS_WIN)

struct VideoDecoder::Impl {
    ComPtr<IMFTransform> mft;
    bool ready = false;
    bool comHere = false;
    UINT32 width = 0, height = 0;     // the buffer's, padded to 16
    MFVideoArea shown {};             // the part that's the picture
    bool haveArea = false;
    LONG stride = 0;

    bool pickOutput()
    {
        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> type;
            if (FAILED(mft->GetOutputAvailableType(0, i, &type)))
                return false;
            GUID sub {};
            type->GetGUID(MF_MT_SUBTYPE, &sub);
            if (sub != MFVideoFormat_NV12)
                continue;
            if (FAILED(mft->SetOutputType(0, type.Get(), 0)))
                return false;
            MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
            haveArea = SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8 *>(&shown), sizeof shown, nullptr));
            UINT32 s = 0;
            stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)) ? LONG(s) : LONG(width);
            return true;
        }
    }
};

VideoDecoder::VideoDecoder()
    : d(std::make_unique<Impl>())
{
    // qt's thread has com up already, ours to undo only if we did it
    d->comHere = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        lastError = QStringLiteral("media foundation didn't start");
        return;
    }
    if (FAILED(CoCreateInstance(CLSID_MSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d->mft)))) {
        lastError = QStringLiteral("no h264 decoder in windows (an N edition without the media feature pack?)");
        return;
    }
    // a stream to watch live, not a file: no holding frames back to reorder
    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(d->mft->GetAttributes(&attrs)))
        attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    ComPtr<IMFMediaType> in;
    MFCreateMediaType(&in);
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (FAILED(d->mft->SetInputType(0, in.Get(), 0)) || !d->pickOutput()) {
        lastError = QStringLiteral("the h264 decoder wouldn't take the formats");
        return;
    }
    d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    d->ready = true;
}

VideoDecoder::~VideoDecoder()
{
    if (d->mft) {
        d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        d->mft.Reset();
    }
    MFShutdown();
    if (d->comHere)
        CoUninitialize();
}

bool VideoDecoder::available()
{
    return true;
}

QVideoFrame VideoDecoder::decode(const QByteArray &annexB, qint64 timestampUs)
{
    if (!d->ready || annexB.isEmpty())
        return {};
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(DWORD(annexB.size()), &buffer)))
        return {};
    BYTE *p = nullptr;
    buffer->Lock(&p, nullptr, nullptr);
    memcpy(p, annexB.constData(), size_t(annexB.size()));
    buffer->Unlock();
    buffer->SetCurrentLength(DWORD(annexB.size()));
    ComPtr<IMFSample> sample;
    MFCreateSample(&sample);
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(timestampUs * 10);

    QVideoFrame picture;
    const auto drain = [&] {
        for (;;) {
            MFT_OUTPUT_STREAM_INFO info {};
            d->mft->GetOutputStreamInfo(0, &info);
            ComPtr<IMFSample> outSample;
            if (!(info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
                ComPtr<IMFMediaBuffer> outBuffer;
                if (FAILED(MFCreateMemoryBuffer(info.cbSize, &outBuffer)))
                    return;
                MFCreateSample(&outSample);
                outSample->AddBuffer(outBuffer.Get());
            }
            MFT_OUTPUT_DATA_BUFFER out {};
            out.pSample = outSample.Get();
            DWORD status = 0;
            const HRESULT hr = d->mft->ProcessOutput(0, 1, &out, &status);
            if (out.pEvents)
                out.pEvents->Release();
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                // the size is known now (or changed): new output type, then again
                if (!d->pickOutput())
                    return;
                continue;
            }
            if (FAILED(hr))
                return; // needs more input, or broken: either way nothing now
            IMFSample *got = out.pSample;
            ComPtr<IMFMediaBuffer> contiguous;
            if (!got || FAILED(got->ConvertToContiguousBuffer(&contiguous)))
                continue;
            BYTE *data = nullptr;
            DWORD length = 0;
            if (FAILED(contiguous->Lock(&data, nullptr, &length)))
                continue;
            const int stride = int(std::abs(d->stride));
            const int x = d->haveArea ? d->shown.OffsetX.value : 0;
            const int y = d->haveArea ? d->shown.OffsetY.value : 0;
            const int w = d->haveArea ? int(d->shown.Area.cx) : int(d->width);
            const int h = d->haveArea ? int(d->shown.Area.cy) : int(d->height);
            if (qsizetype(stride) * d->height * 3 / 2 <= qsizetype(length) && w > 0 && h > 0) {
                const uchar *luma = data + qsizetype(y) * stride + x;
                const uchar *chroma = data + qsizetype(stride) * d->height + qsizetype(y / 2) * stride + (x & ~1);
                const uchar *planes[3] = { luma, chroma, nullptr };
                const int strides[3] = { stride, stride, 0 };
                picture = copyPlanes(QVideoFrameFormat::Format_NV12, w & ~1, h & ~1, planes, strides);
            }
            contiguous->Unlock();
        }
    };
    HRESULT hr = d->mft->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
        drain();
        hr = d->mft->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
        lastError = QStringLiteral("the decoder refused a frame (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
        return picture;
    }
    drain();
    if (picture.isValid())
        picture.setStartTime(timestampUs);
    return picture;
}

#elif defined(TEAMCORD_HAVE_AVCODEC)

struct VideoDecoder::Impl {
    AVCodecContext *ctx = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
};

VideoDecoder::VideoDecoder()
    : d(std::make_unique<Impl>())
{
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        lastError = QStringLiteral("this ffmpeg has no h264 decoder");
        return;
    }
    d->ctx = avcodec_alloc_context3(codec);
    d->ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (avcodec_open2(d->ctx, codec, nullptr) < 0) {
        avcodec_free_context(&d->ctx);
        lastError = QStringLiteral("the h264 decoder didn't open");
        return;
    }
    d->packet = av_packet_alloc();
    d->frame = av_frame_alloc();
}

VideoDecoder::~VideoDecoder()
{
    av_frame_free(&d->frame);
    av_packet_free(&d->packet);
    avcodec_free_context(&d->ctx);
}

bool VideoDecoder::available()
{
    return true;
}

QVideoFrame VideoDecoder::decode(const QByteArray &annexB, qint64 timestampUs)
{
    if (!d->ctx || annexB.isEmpty())
        return {};
    d->packet->data = reinterpret_cast<uint8_t *>(const_cast<char *>(annexB.constData()));
    d->packet->size = int(annexB.size());
    d->packet->pts = timestampUs;
    if (avcodec_send_packet(d->ctx, d->packet) < 0)
        return {};
    QVideoFrame picture;
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        if (d->frame->format != AV_PIX_FMT_YUV420P && d->frame->format != AV_PIX_FMT_YUVJ420P)
            continue;
        const uchar *planes[3] = { d->frame->data[0], d->frame->data[1], d->frame->data[2] };
        const int strides[3] = { d->frame->linesize[0], d->frame->linesize[1], d->frame->linesize[2] };
        picture = copyPlanes(QVideoFrameFormat::Format_YUV420P, d->frame->width & ~1, d->frame->height & ~1, planes, strides);
    }
    if (picture.isValid())
        picture.setStartTime(timestampUs);
    return picture;
}

#else

struct VideoDecoder::Impl {
};

VideoDecoder::VideoDecoder()
    : d(std::make_unique<Impl>())
{
    lastError = QStringLiteral("this build has no video decoder (ffmpeg's libavcodec wasn't found)");
}

VideoDecoder::~VideoDecoder() = default;

bool VideoDecoder::available()
{
    return false;
}

QVideoFrame VideoDecoder::decode(const QByteArray &, qint64)
{
    return {};
}

#endif

namespace {
// lives on the decoding thread, and so does its decoder (made there, gone there)
class DecodeWorker : public QObject
{
public:
    std::unique_ptr<VideoDecoder> decoder;
};
} // namespace

VideoDecodeThread::VideoDecodeThread(QObject *parent)
    : QObject(parent),
      thread(new QThread),
      worker(new DecodeWorker),
      waiting(std::make_shared<std::atomic<int>>(0)),
      generation(std::make_shared<std::atomic<int>>(0))
{
    thread->setObjectName(QStringLiteral("video decoder"));
    worker->moveToThread(thread);
    // the decoder's made on the thread that uses it (media foundation wants com set up there)
    connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    thread->start();
}

VideoDecodeThread::~VideoDecodeThread()
{
    thread->quit();
    thread->wait();
    delete thread;
}

void VideoDecodeThread::submit(const QByteArray &annexB, qint64 timestampUs, bool keyframe)
{
    // more than half a second waiting: drop it all, start again from a keyframe
    if (waiting->load() > 15 && !skipping) {
        skipping = true;
        ++*generation;
        emit fellBehind();
    }
    if (skipping) {
        if (!keyframe)
            return;
        skipping = false;
    }
    ++*waiting;
    auto counter = waiting;
    auto current = generation;
    const int mine = generation->load();
    QPointer<VideoDecodeThread> self(this);
    QMetaObject::invokeMethod(worker, [w = static_cast<DecodeWorker *>(worker), annexB, timestampUs, counter, current, mine, self] {
        --*counter;
        if (!w->decoder)
            w->decoder = std::make_unique<VideoDecoder>();
        if (current->load() != mine)
            return; // dropped while it waited: the keyframe after it starts things again
        const QVideoFrame pic = w->decoder->decode(annexB, timestampUs);
        if (pic.isValid() && self)
            QMetaObject::invokeMethod(self, [self, pic] {
                if (self)
                    emit self->picture(pic);
            }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

} // namespace tc
