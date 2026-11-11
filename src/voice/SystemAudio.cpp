#include "voice/SystemAudio.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSource>
#include <QMediaDevices>
#include <QPointer>

#ifdef Q_OS_WIN
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
using Microsoft::WRL::ComPtr;
#endif

namespace tc {

#ifdef Q_OS_WIN
namespace {

// activation finishes on another thread and says so here
class Activated : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Microsoft::WRL::FtmBase,
                                                     IActivateAudioInterfaceCompletionHandler>
{
public:
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Activated() override { CloseHandle(done); }
    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation *) override
    {
        SetEvent(done);
        return S_OK;
    }
};

} // namespace
#endif

SystemAudio::SystemAudio(QObject *parent)
    : QObject(parent)
{
#ifdef Q_OS_WIN
    // its own thread: activating, then reading every 10 ms until told to stop
    std::shared_ptr<QString> failure = std::make_shared<QString>();
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    QPointer<SystemAudio> self(this);
    worker = std::thread([this, self, failure, ready] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const auto fail = [&](const QString &why) {
            *failure = why;
            SetEvent(ready);
            CoUninitialize();
        };
        // everything playing except this process (and what it starts)
        AUDIOCLIENT_ACTIVATION_PARAMS params {};
        params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        params.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
        params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;
        PROPVARIANT prop {};
        prop.vt = VT_BLOB;
        prop.blob.cbSize = sizeof params;
        prop.blob.pBlobData = reinterpret_cast<BYTE *>(&params);
        ComPtr<Activated> handler = Microsoft::WRL::Make<Activated>();
        ComPtr<IActivateAudioInterfaceAsyncOperation> op;
        if (FAILED(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &prop, handler.Get(), &op)))
            return fail(QStringLiteral("this version of Windows can't capture other programs' sound (needs Windows 10 2004 or later)"));
        WaitForSingleObject(handler->done, 5000);
        HRESULT result = E_FAIL;
        ComPtr<IUnknown> unknown;
        op->GetActivateResult(&result, &unknown);
        ComPtr<IAudioClient> client;
        if (FAILED(result) || !unknown || FAILED(unknown.As(&client)))
            return fail(QStringLiteral("Windows wouldn't let Teamcord capture the sound"));
        WAVEFORMATEX format {};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 2;
        format.nSamplesPerSec = 48000;
        format.wBitsPerSample = 16;
        format.nBlockAlign = 4;
        format.nAvgBytesPerSec = 48000 * 4;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 2000000, 0, &format, nullptr)))
            return fail(QStringLiteral("the sound capture didn't start"));
        ComPtr<IAudioCaptureClient> capture;
        if (FAILED(client->GetService(IID_PPV_ARGS(&capture))) || FAILED(client->Start()))
            return fail(QStringLiteral("the sound capture didn't start"));
        SetEvent(ready);
        while (!stopping) {
            Sleep(10);
            QByteArray got;
            UINT32 next = 0;
            while (SUCCEEDED(capture->GetNextPacketSize(&next)) && next > 0) {
                BYTE *data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr)))
                    break;
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
                    got.append(QByteArray(qsizetype(frames) * 4, '\0'));
                else
                    got.append(reinterpret_cast<const char *>(data), qsizetype(frames) * 4);
                capture->ReleaseBuffer(frames);
            }
            if (!got.isEmpty())
                QMetaObject::invokeMethod(self, [self, got] {
                    if (self)
                        emit self->pcm(got);
                }, Qt::QueuedConnection);
        }
        client->Stop();
        CoUninitialize();
    });
    WaitForSingleObject(ready, 6000);
    CloseHandle(ready);
    problem = *failure;
#else
    // pulseaudio and pipewire show each output's sound as a "monitor" input
    QAudioDevice monitor;
    for (const QAudioDevice &d : QMediaDevices::audioInputs())
        if (d.id().endsWith(".monitor") || d.description().startsWith(QLatin1String("Monitor of")))
            monitor = d;
    if (monitor.isNull()) {
        problem = QStringLiteral("no monitor source to capture the sound from");
        return;
    }
    QAudioFormat format;
    format.setSampleRate(48000);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Int16);
    source = new QAudioSource(monitor, format, this);
    io = source->start();
    if (!io) {
        problem = QStringLiteral("the sound capture didn't start");
        return;
    }
    connect(io, &QIODevice::readyRead, this, [this] { emit pcm(io->readAll()); });
#endif
}

SystemAudio::~SystemAudio()
{
    stopping = true;
    if (worker.joinable())
        worker.join();
    if (source)
        source->stop();
}

} // namespace tc
