#include "windows_audio_sink.hpp"
#include "audio_device_policy.hpp"
#include <algorithm>
#include <cstring>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Audioclient.h>
#include <Mmdeviceapi.h>
#include <Mmreg.h>
#include <Avrt.h>
#include <wrl/client.h>

namespace djfila {
using Microsoft::WRL::ComPtr;
namespace {
struct CloseHandleGuard {
    HANDLE h{};
    ~CloseHandleGuard() { if(h) CloseHandle(h); }
};
struct ComScope {
    HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~ComScope(){ if(SUCCEEDED(result)) CoUninitialize(); }
};
struct AudioPriority {
    DWORD index{};
    HANDLE h=AvSetMmThreadCharacteristicsW(L"Pro Audio",&index);
    ~AudioPriority(){ if(h) AvRevertMmThreadCharacteristics(h); }
};
struct FreeMix {
    WAVEFORMATEX* p{};
    ~FreeMix(){ if(p) CoTaskMemFree(p); }
};
constexpr GUID pcmGuid={1,0,0x10,{0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71}};
constexpr GUID floatGuid={3,0,0x10,{0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71}};
DWORD layoutMask(int c) noexcept {
    // Standard speaker assignments in WAVEFORMATEXTENSIBLE.
    switch(c){case 1:return 0x4;case 2:return 0x3;case 4:return 0x33;case 6:return 0x3f;case 8:return 0x63f;default:return 0;}
}
HRESULT makeFormat(const QAudioFormat& f,const WAVEFORMATEX* mix,WAVEFORMATEXTENSIBLE& w) {
    const int channels=f.channelCount(),bytes=f.bytesPerSample(),rate=f.sampleRate();
    if(!layoutMask(channels)||bytes<=0||rate<8000||rate>384000||f.sampleFormat()==QAudioFormat::Unknown) return E_INVALIDARG;
    DWORD mask=layoutMask(channels);
    if(mix && mix->nChannels==channels && mix->wFormatTag==WAVE_FORMAT_EXTENSIBLE &&
       mix->cbSize>=22) {
        const auto* ext=reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix);
        if(ext->dwChannelMask) mask=ext->dwChannelMask;
    }
    // Do not downmix a multi-output cue/booth/stage routing to a different
    // endpoint channel count. Stereo and mono remain explicit normal outputs.
    if(channels>2 && (!mix || mix->nChannels!=channels)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
    w.Format.wFormatTag=WAVE_FORMAT_EXTENSIBLE;
    w.Format.nChannels=WORD(channels);
    w.Format.nSamplesPerSec=DWORD(rate);
    w.Format.nBlockAlign=WORD(bytes*channels);
    w.Format.nAvgBytesPerSec=DWORD(rate*bytes*channels);
    w.Format.wBitsPerSample=WORD(bytes*8);
    w.Format.cbSize=22;
    w.Samples.wValidBitsPerSample=w.Format.wBitsPerSample;
    w.dwChannelMask=mask;
    w.SubFormat=f.sampleFormat()==QAudioFormat::Float?floatGuid:pcmGuid;
    return S_OK;
}
}
struct WindowsAudioSink::Impl {
    std::thread thread;
    CloseHandleGuard stopEvent;
    std::mutex startMutex;
    std::condition_variable startCv;
    bool started{};
};

WindowsAudioSink::WindowsAudioSink(const QAudioDevice& device,const QAudioFormat& format)
    :WindowsAudioSink(QString::fromUtf8(device.id()),format){}
WindowsAudioSink::WindowsAudioSink(QString endpointId,const QAudioFormat& format)
    :endpointId_(std::move(endpointId)),format_(format),impl_(std::make_unique<Impl>()){}
WindowsAudioSink::~WindowsAudioSink(){stop();}

QString WindowsAudioSink::nativeErrorText() const {
    const auto hr=nativeError_.load(std::memory_order_relaxed);
    return hr?QStringLiteral("WASAPI 0x%1").arg(hr,8,16,QLatin1Char('0')):QString{};
}

bool WindowsAudioSink::fillPacket(const Pull& pull,char* data,qsizetype frames,int frameBytes,bool unsigned8) noexcept {
    if(!data||frames<=0||frameBytes<=0||frameBytes>32||frames>262144) return false;
    bool complete=true;
    // Same real-time adapter as Android and legacy Windows; bounded requests
    // honor its maximum transport size even if an endpoint has a large buffer.
    while(frames>0){
        const auto count=std::min<qsizetype>(frames,16384);
        const auto size=count*frameBytes;
        qint64 copied=0;
        try { if(pull) copied=pull(data,size); } catch(...) { copied=0; }
        if(copied<0||copied>size||copied%frameBytes!=0) copied=0;
        if(copied!=size){
            std::memset(data+copied,unsigned8?0x80:0,static_cast<size_t>(size-copied));
            complete=false;
        }
        data+=size;frames-=count;
    }
    return complete;
}

void WindowsAudioSink::start(Pull pull,qint64) {
    stop();
    underruns_.store(0,std::memory_order_relaxed);
    nativeError_.store(0,std::memory_order_relaxed);
    error_.store(QtAudio::NoError,std::memory_order_release);
    impl_->stopEvent.h=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!impl_->stopEvent.h){
        nativeError_.store(quint32(HRESULT_FROM_WIN32(GetLastError())));
        error_.store(QtAudio::OpenError);return;
    }
    {std::lock_guard lock(impl_->startMutex);impl_->started=false;}
    try{
        impl_->thread=std::thread([this,pull=std::move(pull)]() mutable {
            try {run(std::move(pull));}
            catch(...) {
                nativeError_.store(quint32(E_FAIL),std::memory_order_relaxed);
                error_.store(QtAudio::IOError,std::memory_order_release);
                state_.store(QtAudio::StoppedState,std::memory_order_release);
                {std::lock_guard lock(impl_->startMutex);impl_->started=true;}
                impl_->startCv.notify_one();
                emit stateChanged(QtAudio::StoppedState);
            }
        });
    }catch(...){
        nativeError_.store(quint32(E_OUTOFMEMORY));error_.store(QtAudio::OpenError);return;
    }
    std::unique_lock lock(impl_->startMutex);
    impl_->startCv.wait(lock,[this]{return impl_->started;});
}

void WindowsAudioSink::stop(){
    if(impl_->stopEvent.h) SetEvent(impl_->stopEvent.h);
    if(impl_->thread.joinable()) impl_->thread.join();
    if(impl_->stopEvent.h){CloseHandle(impl_->stopEvent.h);impl_->stopEvent.h=nullptr;}
    state_.store(QtAudio::StoppedState,std::memory_order_release);
    actualBytes_.store(0,std::memory_order_relaxed);
}

void WindowsAudioSink::run(Pull pull){
    // All platform interfaces live and die here; never take GUI mutexes
    // or post a synchronous GUI callback from the event/render loop.
    bool reachedActive=false;
    auto notifyStartup=[this]{
        {std::lock_guard lock(impl_->startMutex);impl_->started=true;}
        impl_->startCv.notify_one();
    };
    HRESULT result=E_FAIL;
    {
        ComScope com;
        result=com.result;
        if(SUCCEEDED(result)){
            // Keep COM objects alive until they are stopped and released on
            // this same thread, before the COM apartment is uninitialized.
            CloseHandleGuard ready;
            ComPtr<IMMDeviceEnumerator> enumerator;
            ComPtr<IMMDevice> device;
            ComPtr<IAudioClient> client;
            ComPtr<IAudioRenderClient> render;
            FreeMix mix;
            do {
                if(endpointId_.isEmpty()||!format_.isValid()){result=E_INVALIDARG;break;}
                result=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(enumerator.GetAddressOf()));
                if(FAILED(result)) break;
                const auto endpoint=endpointId_.toStdWString();
                result=enumerator->GetDevice(endpoint.c_str(),device.GetAddressOf());
                if(FAILED(result)) break; // never switch to the default endpoint
                result=device->Activate(__uuidof(IAudioClient),CLSCTX_INPROC_SERVER,nullptr,
                    reinterpret_cast<void**>(client.GetAddressOf()));
                if(FAILED(result)) break;
                result=client->GetMixFormat(&mix.p);
                if(FAILED(result)) break;
                WAVEFORMATEXTENSIBLE wave{};
                result=makeFormat(format_,mix.p,wave);
                if(FAILED(result)) break;
                const int frameBytes=format_.bytesPerFrame(),rate=format_.sampleRate();
                if(frameBytes<=0||rate<=0){ result=E_INVALIDARG;break; }
                const auto wanted=std::clamp<qsizetype>(requestedBytes_/frameBytes,1,16384);
                REFERENCE_TIME defaultPeriod=0;
                if(FAILED(client->GetDevicePeriod(&defaultPeriod,nullptr))) defaultPeriod=0;
                const REFERENCE_TIME duration=windowsSharedBufferDuration((10000000LL*wanted+rate-1)/rate,defaultPeriod);
                const auto periodFrames=windowsDevicePeriodFrames(defaultPeriod,rate);
                // Shared-mode conversion stays inside the Windows audio
                // engine; the transport never changes PHANTOM's 48 kHz clock.
                const bool mixFloat=mix.p->wFormatTag==WAVE_FORMAT_IEEE_FLOAT ||
                    (mix.p->wFormatTag==WAVE_FORMAT_EXTENSIBLE && mix.p->cbSize>=22 &&
                     IsEqualGUID(reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix.p)->SubFormat,floatGuid));
                const bool mixPcm=mix.p->wFormatTag==WAVE_FORMAT_PCM ||
                    (mix.p->wFormatTag==WAVE_FORMAT_EXTENSIBLE && mix.p->cbSize>=22 &&
                     IsEqualGUID(reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix.p)->SubFormat,pcmGuid));
                const bool nativeMatch=mix.p->nChannels==format_.channelCount() &&
                    mix.p->nSamplesPerSec==DWORD(rate) && mix.p->nBlockAlign==frameBytes &&
                    mix.p->wBitsPerSample==format_.bytesPerSample()*8 &&
                    (format_.sampleFormat()==QAudioFormat::Float ? mixFloat : mixPcm);
                const DWORD flags=static_cast<DWORD>(AUDCLNT_STREAMFLAGS_EVENTCALLBACK) |
                    (nativeMatch ? 0u : static_cast<DWORD>(AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY));
                result=client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,duration,0,
                    nativeMatch?mix.p:&wave.Format,nullptr);
                if(FAILED(result)) break;
                UINT32 capacity=0;
                result=client->GetBufferSize(&capacity);
                if(FAILED(result)) break;
                if(capacity==0||capacity>262144){result=E_FAIL;break;}
                actualBytes_.store(qsizetype(capacity)*frameBytes,std::memory_order_relaxed);
                ready.h=CreateEventW(nullptr,FALSE,FALSE,nullptr);
                if(!ready.h){result=HRESULT_FROM_WIN32(GetLastError());break;}
                result=client->SetEventHandle(ready.h);
                if(FAILED(result)) break;
                result=client->GetService(IID_PPV_ARGS(render.GetAddressOf()));
                if(FAILED(result)) break;
                auto refill=[&](UINT32 frames)->HRESULT {
                    if(!frames)return S_OK;
                    BYTE* bytes=nullptr;
                    const auto hr=render->GetBuffer(frames,&bytes);
                    if(FAILED(hr))return hr;
                    const bool full=fillPacket(pull,reinterpret_cast<char*>(bytes),frames,frameBytes,
                                               format_.sampleFormat()==QAudioFormat::UInt8);
                    if(!full)underruns_.fetch_add(1,std::memory_order_relaxed);
                    return render->ReleaseBuffer(frames,0);
                };
                // Prime before Start and register an event-driven render thread.
                result=refill(capacity);
                if(FAILED(result))break;
                AudioPriority priority;
                result=client->Start();
                if(FAILED(result))break;
                reachedActive=true;
                state_.store(QtAudio::ActiveState,std::memory_order_release);
                notifyStartup();
                emit stateChanged(QtAudio::ActiveState);
                HANDLE events[]={impl_->stopEvent.h,ready.h};
                for(;;){
                    const auto wait=WaitForMultipleObjects(2,events,FALSE,500);
                    if(wait==WAIT_OBJECT_0){ result=S_OK;break; }
                    if(wait!=WAIT_OBJECT_0+1&&wait!=WAIT_TIMEOUT){
                        result=HRESULT_FROM_WIN32(GetLastError());break;
                    }
                    UINT32 padding=0;
                    result=client->GetCurrentPadding(&padding);
                    if(FAILED(result))break;
                    if(padding>capacity){result=E_FAIL;break;}
                    if(windowsEmptyPaddingUnderrun(capacity,padding,periodFrames))underruns_.fetch_add(1,std::memory_order_relaxed);
                    result=refill(capacity-padding);
                    if(FAILED(result))break;
                }
                client->Stop();
            }while(false);
        }
    }
    if(FAILED(result)){
        nativeError_.store(quint32(result),std::memory_order_relaxed);
        error_.store(reachedActive?QtAudio::IOError:QtAudio::OpenError,std::memory_order_release);
    }
    state_.store(QtAudio::StoppedState,std::memory_order_release);
    if(!reachedActive)notifyStartup();
    if(reachedActive && FAILED(result))emit stateChanged(QtAudio::StoppedState);
}
} // namespace djfila
