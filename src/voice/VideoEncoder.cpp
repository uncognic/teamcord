#include "voice/VideoEncoder.h"

#include <QPainter>

#include <cstring>

#if defined(Q_OS_WIN)
#include <initguid.h> // codecapi's guids, defined here
#include <codecapi.h>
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
#include <libavutil/opt.h>
}
#endif

namespace tc {

namespace {

// rgb32 to y plus chroma, 2x2 averaged. uvStep 2 interleaves u and v (nv12), 1 keeps them apart
void rgbToYuv(const QImage &rgb, uchar *y, int yStride, uchar *u, uchar *v, int uvStep, int uvStride)
{
    const int w = rgb.width() & ~1, h = rgb.height() & ~1;
    for (int row = 0; row < h; row += 2) {
        const auto *a = reinterpret_cast<const QRgb *>(rgb.constScanLine(row));
        const auto *b = reinterpret_cast<const QRgb *>(rgb.constScanLine(row + 1));
        uchar *ya = y + qsizetype(row) * yStride, *yb = ya + yStride;
        uchar *uo = u + qsizetype(row / 2) * uvStride, *vo = v + qsizetype(row / 2) * uvStride;
        for (int col = 0; col < w; col += 2) {
            int rs = 0, gs = 0, bs = 0;
            const QRgb px[4] = { a[col], a[col + 1], b[col], b[col + 1] };
            uchar *out[4] = { ya + col, ya + col + 1, yb + col, yb + col + 1 };
            for (int k = 0; k < 4; ++k) {
                const int r = qRed(px[k]), g = qGreen(px[k]), bl = qBlue(px[k]);
                *out[k] = uchar(((66 * r + 129 * g + 25 * bl + 128) >> 8) + 16);
                rs += r;
                gs += g;
                bs += bl;
            }
            rs >>= 2;
            gs >>= 2;
            bs >>= 2;
            uo[(col / 2) * uvStep] = uchar(((-38 * rs - 74 * gs + 112 * bs + 128) >> 8) + 128);
            vo[(col / 2) * uvStep] = uchar(((112 * rs - 94 * gs - 18 * bs + 128) >> 8) + 128);
        }
    }
}

// the picture letterboxed into the frame
QImage fit(const QImage &picture, QSize size)
{
    if (picture.size() == size && picture.format() == QImage::Format_RGB32)
        return picture;
    QImage canvas(size, QImage::Format_RGB32);
    canvas.fill(Qt::black);
    QPainter p(&canvas);
    const QSize scaled = picture.size().scaled(size, Qt::KeepAspectRatio);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(QRect(QPoint((size.width() - scaled.width()) / 2, (size.height() - scaled.height()) / 2), scaled), picture);
    return canvas;
}

} // namespace

QByteArray toNv12(const QImage &picture)
{
    const QImage rgb = picture.convertToFormat(QImage::Format_RGB32);
    const int w = rgb.width() & ~1, h = rgb.height() & ~1;
    QByteArray out(qsizetype(w) * h * 3 / 2, Qt::Uninitialized);
    auto *y = reinterpret_cast<uchar *>(out.data());
    uchar *uv = y + qsizetype(w) * h;
    rgbToYuv(rgb, y, w, uv, uv + 1, 2, w);
    return out;
}

#if defined(Q_OS_WIN)

struct VideoEncoder::Impl {
    ComPtr<IMFTransform> mft;
    ComPtr<ICodecAPI> codec;
    bool comHere = false;
    bool mfUp = false;
};

VideoEncoder::VideoEncoder(QSize size, int framesPerSecond, int kbps)
    : d(std::make_unique<Impl>()), frameSize(QSize(size.width() & ~1, size.height() & ~1)), fps(framesPerSecond)
{
    d->comHere = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    d->mfUp = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    if (!d->mfUp || FAILED(CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d->mft)))) {
        lastError = QStringLiteral("no h264 encoder in windows (an N edition without the media feature pack?)");
        return;
    }
    const auto describe = [&](IMFMediaType *t, const GUID &sub) {
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, sub);
        MFSetAttributeSize(t, MF_MT_FRAME_SIZE, UINT32(frameSize.width()), UINT32(frameSize.height()));
        MFSetAttributeRatio(t, MF_MT_FRAME_RATE, UINT32(fps), 1);
        MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    };
    // before the formats, or it goes by its defaults (a second's delay, a keyframe a second)
    if (SUCCEEDED(d->mft.As(&d->codec))) {
        VARIANT v;
        VariantInit(&v);
        // live: steady bitrate, nothing held back, a keyframe every few seconds (and when asked)
        v.vt = VT_UI4;
        v.ulVal = eAVEncCommonRateControlMode_CBR;
        d->codec->SetValue(&CODECAPI_AVEncCommonRateControlMode, &v);
        v.ulVal = UINT32(kbps) * 1000;
        d->codec->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &v);
        v.ulVal = UINT32(fps * 4);
        d->codec->SetValue(&CODECAPI_AVEncMPVGOPSize, &v);
        v.ulVal = 0;
        d->codec->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &v);
        v.vt = VT_BOOL;
        v.boolVal = VARIANT_TRUE;
        d->codec->SetValue(&CODECAPI_AVLowLatencyMode, &v);
    }
    // the encoder wants its output described first
    ComPtr<IMFMediaType> out, in;
    MFCreateMediaType(&out);
    describe(out.Get(), MFVideoFormat_H264);
    out->SetUINT32(MF_MT_AVG_BITRATE, UINT32(kbps) * 1000);
    out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base);
    MFCreateMediaType(&in);
    describe(in.Get(), MFVideoFormat_NV12);
    if (FAILED(d->mft->SetOutputType(0, out.Get(), 0)) || FAILED(d->mft->SetInputType(0, in.Get(), 0))) {
        lastError = QStringLiteral("the h264 encoder wouldn't take %1x%2 at %3 fps").arg(frameSize.width()).arg(frameSize.height()).arg(fps);
        return;
    }
    d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
}

VideoEncoder::~VideoEncoder()
{
    if (d->mft)
        d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    d->codec.Reset();
    d->mft.Reset();
    if (d->mfUp)
        MFShutdown();
    if (d->comHere)
        CoUninitialize();
}

bool VideoEncoder::available()
{
    return true;
}

QByteArray VideoEncoder::encode(const QImage &picture, qint64 timestampUs, bool force, bool *keyframe)
{
    if (keyframe)
        *keyframe = false;
    if (!ok() || picture.isNull())
        return {};
    const QByteArray nv12 = toNv12(fit(picture, frameSize));
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(DWORD(nv12.size()), &buffer)))
        return {};
    BYTE *p = nullptr;
    buffer->Lock(&p, nullptr, nullptr);
    memcpy(p, nv12.constData(), size_t(nv12.size()));
    buffer->Unlock();
    buffer->SetCurrentLength(DWORD(nv12.size()));
    ComPtr<IMFSample> sample;
    MFCreateSample(&sample);
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(timestampUs * 10);
    sample->SetSampleDuration(10000000 / fps);
    if (force && d->codec) {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_UI4;
        v.ulVal = 1;
        d->codec->SetValue(&CODECAPI_AVEncVideoForceKeyFrame, &v);
    }
    QByteArray out;
    const auto drain = [&] {
        for (;;) {
            MFT_OUTPUT_STREAM_INFO info {};
            d->mft->GetOutputStreamInfo(0, &info);
            ComPtr<IMFSample> outSample;
            ComPtr<IMFMediaBuffer> outBuffer;
            if (!(info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
                MFCreateMemoryBuffer((std::max<DWORD>)(info.cbSize, DWORD(nv12.size())), &outBuffer);
                MFCreateSample(&outSample);
                outSample->AddBuffer(outBuffer.Get());
            }
            MFT_OUTPUT_DATA_BUFFER o {};
            o.pSample = outSample.Get();
            DWORD status = 0;
            const HRESULT hr = d->mft->ProcessOutput(0, 1, &o, &status);
            if (o.pEvents)
                o.pEvents->Release();
            if (FAILED(hr))
                return;
            ComPtr<IMFMediaBuffer> contiguous;
            if (!o.pSample || FAILED(o.pSample->ConvertToContiguousBuffer(&contiguous)))
                continue;
            BYTE *data = nullptr;
            DWORD length = 0;
            if (SUCCEEDED(contiguous->Lock(&data, nullptr, &length))) {
                out.append(reinterpret_cast<const char *>(data), qsizetype(length));
                contiguous->Unlock();
            }
            UINT32 clean = 0;
            if (keyframe && SUCCEEDED(o.pSample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean)
                *keyframe = true;
            // one the encoder made itself is ours to let go of
            if (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)
                o.pSample->Release();
        }
    };
    HRESULT hr = d->mft->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
        drain();
        hr = d->mft->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
        lastError = QStringLiteral("the encoder refused a picture (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
        return {};
    }
    drain();
    return out;
}

#elif defined(TEAMCORD_HAVE_AVCODEC)

struct VideoEncoder::Impl {
    AVCodecContext *ctx = nullptr;
    AVFrame *frame = nullptr;
    AVPacket *packet = nullptr;
};

VideoEncoder::VideoEncoder(QSize size, int framesPerSecond, int kbps)
    : d(std::make_unique<Impl>()), frameSize(QSize(size.width() & ~1, size.height() & ~1)), fps(framesPerSecond)
{
    // x264 when ffmpeg has it, else openh264, else whatever h264 encoder there is
    const AVCodec *codec = avcodec_find_encoder_by_name("libx264");
    if (!codec)
        codec = avcodec_find_encoder_by_name("libopenh264");
    if (!codec)
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    if (!codec) {
        lastError = QStringLiteral("this ffmpeg has no h264 encoder");
        return;
    }
    d->ctx = avcodec_alloc_context3(codec);
    d->ctx->width = frameSize.width();
    d->ctx->height = frameSize.height();
    d->ctx->time_base = AVRational { 1, 1000000 };
    d->ctx->framerate = AVRational { fps, 1 };
    d->ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    d->ctx->bit_rate = qint64(kbps) * 1000;
    d->ctx->gop_size = fps * 4;
    d->ctx->max_b_frames = 0;
    av_opt_set(d->ctx->priv_data, "profile", "baseline", 0);
    av_opt_set(d->ctx->priv_data, "preset", "veryfast", 0);
    av_opt_set(d->ctx->priv_data, "tune", "zerolatency", 0);
    if (avcodec_open2(d->ctx, codec, nullptr) < 0) {
        avcodec_free_context(&d->ctx);
        lastError = QStringLiteral("the h264 encoder didn't open");
        return;
    }
    d->frame = av_frame_alloc();
    d->frame->format = AV_PIX_FMT_YUV420P;
    d->frame->width = frameSize.width();
    d->frame->height = frameSize.height();
    av_frame_get_buffer(d->frame, 0);
    d->packet = av_packet_alloc();
}

VideoEncoder::~VideoEncoder()
{
    av_packet_free(&d->packet);
    av_frame_free(&d->frame);
    avcodec_free_context(&d->ctx);
}

bool VideoEncoder::available()
{
    return true;
}

QByteArray VideoEncoder::encode(const QImage &picture, qint64 timestampUs, bool force, bool *keyframe)
{
    if (keyframe)
        *keyframe = false;
    if (!d->ctx || picture.isNull())
        return {};
    av_frame_make_writable(d->frame);
    const QImage rgb = fit(picture, frameSize).convertToFormat(QImage::Format_RGB32);
    rgbToYuv(rgb, d->frame->data[0], d->frame->linesize[0], d->frame->data[1], d->frame->data[2], 1, d->frame->linesize[1]);
    d->frame->pts = timestampUs;
    d->frame->pict_type = force ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    if (avcodec_send_frame(d->ctx, d->frame) < 0)
        return {};
    QByteArray out;
    while (avcodec_receive_packet(d->ctx, d->packet) == 0) {
        out.append(reinterpret_cast<const char *>(d->packet->data), d->packet->size);
        if (keyframe && (d->packet->flags & AV_PKT_FLAG_KEY))
            *keyframe = true;
        av_packet_unref(d->packet);
    }
    return out;
}

#else

struct VideoEncoder::Impl {
};

VideoEncoder::VideoEncoder(QSize size, int framesPerSecond, int)
    : d(std::make_unique<Impl>()), frameSize(size), fps(framesPerSecond)
{
    lastError = QStringLiteral("this build has no video encoder (ffmpeg's libavcodec wasn't found)");
}

VideoEncoder::~VideoEncoder() = default;

bool VideoEncoder::available()
{
    return false;
}

QByteArray VideoEncoder::encode(const QImage &, qint64, bool, bool *keyframe)
{
    if (keyframe)
        *keyframe = false;
    return {};
}

#endif

} // namespace tc
