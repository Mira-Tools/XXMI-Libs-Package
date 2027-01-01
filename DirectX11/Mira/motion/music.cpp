// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#include "music.h"
#include <windows.h>
#include <audioclient.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#pragma comment(lib,"mfuuid.lib") // names of media types

namespace mira::motion {
namespace {
using Microsoft::WRL::ComPtr;
constexpr double ticks=1e7; // 100 ns units

// The output went away: unplugged, or taken over by another mode.
struct DeviceLost {};
void check(HRESULT result,const char *what) {
    if (result==AUDCLNT_E_DEVICE_INVALIDATED || result==AUDCLNT_E_RESOURCES_INVALIDATED) throw DeviceLost{};
    if (FAILED(result)) {
        char text[96];
        sprintf_s(text,"%s 0x%08lx",what,static_cast<unsigned long>(result));
        throw std::runtime_error(text);
    }
}
// Bound by hand, so a game without music never loads the media libraries.
struct Media {
    decltype(&::MFStartup) startup{};
    decltype(&::MFCreateMediaType) mediaType{};
    decltype(&::MFCreateSourceReaderFromURL) reader{};
    Media() {
        const auto platform=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto readers=LoadLibraryExW(L"mfreadwrite.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!platform || !readers) throw std::runtime_error("Media Foundation is not installed");
        startup=reinterpret_cast<decltype(startup)>(GetProcAddress(platform,"MFStartup"));
        mediaType=reinterpret_cast<decltype(mediaType)>(GetProcAddress(platform,"MFCreateMediaType"));
        reader=reinterpret_cast<decltype(reader)>(GetProcAddress(readers,"MFCreateSourceReaderFromURL"));
        if (!startup || !mediaType || !reader) throw std::runtime_error("Media Foundation is incomplete");
        check(startup(MF_VERSION,MFSTARTUP_LITE),"media start");
    }
};
const Media &media() {
    // Stays loaded for the process: shutting down can wait on codecs.
    static const Media m;
    return m;
}
struct Apartment {
    const HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment() {if (SUCCEEDED(result)) CoUninitialize();}
};
constexpr DWORD audio=DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
}

struct Decoder::State {
    ComPtr<IMFSourceReader> reader;
    double length{};
};
Decoder::Decoder(const std::filesystem::path &path):state(std::make_unique<State>()) {
    const auto &m=media();
    auto &reader=state->reader;
    check(m.reader(std::filesystem::absolute(path).c_str(),nullptr,&reader),"open music");
    check(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS),FALSE),"select music");
    check(reader->SetStreamSelection(audio,TRUE),"select music");
    ComPtr<IMFMediaType> type;
    check(m.mediaType(&type),"music format");
    check(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio),"music format");
    check(type->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_Float),"music format");
    check(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,channels),"music format");
    check(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,rate),"music format");
    check(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,32),"music format");
    check(reader->SetCurrentMediaType(audio,nullptr,type.Get()),"convert music");
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE),MF_PD_DURATION,&value)) &&
        value.vt==VT_UI8) state->length=double(value.uhVal.QuadPart)/ticks;
    PropVariantClear(&value);
}
Decoder::~Decoder()=default;
double Decoder::seconds() const {return state->length;}
void Decoder::seek(double seconds) {
    PROPVARIANT value;
    PropVariantInit(&value);
    value.vt=VT_I8;
    value.hVal.QuadPart=LONGLONG(std::max(seconds,0.)*ticks);
    check(state->reader->SetCurrentPosition(GUID_NULL,value),"seek music");
}
bool Decoder::read(std::vector<float> &samples,double &at) {
    samples.clear();
    for (;;) {
        DWORD flags{};
        LONGLONG time{};
        ComPtr<IMFSample> sample;
        check(state->reader->ReadSample(audio,0,nullptr,&flags,&time,&sample),"decode music");
        if (flags&MF_SOURCE_READERF_ENDOFSTREAM) return false;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->ConvertToContiguousBuffer(&buffer),"decode music");
        BYTE *data{};
        DWORD size{};
        check(buffer->Lock(&data,nullptr,&size),"decode music");
        const auto values=reinterpret_cast<const float *>(data);
        samples.assign(values,values+size/sizeof(float)/channels*channels);
        buffer->Unlock();
        at=double(time)/ticks;
        if (!samples.empty()) return true;
    }
}

struct Music::State {
    struct Order {
        std::optional<std::filesystem::path> open;
        std::optional<double> seek;
        bool stop{},quit{};
    };
    mutable std::mutex guard;
    std::condition_variable wake;
    Order order;
    Report now;
    uint64_t measured{}; // when the device stood at now.position, 100 ns
    std::atomic<float> level{1};
    std::atomic<bool> paused{};
    std::thread worker;

    void run();
    void session(const std::filesystem::path &path,double from);
    bool ordered() const {
        std::lock_guard lock(guard);
        return order.open || order.seek || order.stop || order.quit;
    }
    void publish(bool running,double position,uint64_t when,bool finished=false) {
        std::lock_guard lock(guard);
        // A new order already describes another place in the music.
        if (order.open || order.seek || order.stop) return;
        now.running=running;
        now.position=position;
        now.finished=finished;
        measured=when;
    }
    static uint64_t clock() {
        LARGE_INTEGER at,frequency;
        QueryPerformanceCounter(&at);
        QueryPerformanceFrequency(&frequency);
        return uint64_t(double(at.QuadPart)/double(frequency.QuadPart)*ticks);
    }
};
// One file from one position until it ends or another order arrives.
void Music::State::session(const std::filesystem::path &path,double from) {
    Decoder decoder(path);
    {
        std::lock_guard lock(guard);
        now.length=decoder.seconds();
    }
    if (from>0) decoder.seek(from);
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)),"audio devices");
    check(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&device),"audio output");
    check(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&client),"audio output");
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT,WORD(Decoder::channels),Decoder::rate,
                        Decoder::rate*Decoder::channels*4,WORD(Decoder::channels*4),32,0};
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             2000000,0,&format,nullptr),"audio format");
    UINT32 capacity{};
    ComPtr<IAudioRenderClient> output;
    ComPtr<IAudioClock> clock;
    UINT64 frequency{};
    check(client->GetBufferSize(&capacity),"audio buffer");
    check(client->GetService(IID_PPV_ARGS(&output)),"audio buffer");
    check(client->GetService(IID_PPV_ARGS(&clock)),"audio clock");
    check(clock->GetFrequency(&frequency),"audio clock");
    std::vector<float> block;
    size_t used{};
    double base=from;
    bool ended{},first=true,started{},held{};
    uint64_t written{};
    while (!ordered()) {
        const bool hold=paused.load();
        if (started && hold!=held) {
            check(hold?client->Stop():client->Start(),"audio output");
            held=hold;
        }
        UINT32 queued{};
        check(client->GetCurrentPadding(&queued),"audio output");
        while (!hold && queued<capacity && !ended) {
            if (used==block.size()) {
                double at{};
                used=0;
                if (!decoder.read(block,at)) {ended=true;block.clear();break;}
                if (first) {
                    // Decoders seek to a packet. Drop what precedes the
                    // time asked for, or take the later start as it is.
                    const double early=(from-at)*Decoder::rate;
                    if (early>=1) {
                        used=std::min(size_t(early)*Decoder::channels,block.size());
                        if (used==block.size()) continue;
                    } else base=at;
                    first=false;
                }
            }
            const auto frames=std::min<UINT32>(capacity-queued,UINT32((block.size()-used)/Decoder::channels));
            BYTE *data{};
            check(output->GetBuffer(frames,&data),"audio buffer");
            const float gain=level.load();
            const auto to=reinterpret_cast<float *>(data);
            for (size_t i=0;i<size_t(frames)*Decoder::channels;++i) to[i]=block[used+i]*gain;
            check(output->ReleaseBuffer(frames,0),"audio buffer");
            used+=size_t(frames)*Decoder::channels;
            queued+=frames;
            written+=frames;
        }
        if (!started && !hold && (queued==capacity || ended)) {
            check(client->Start(),"audio output");
            started=true;
        }
        UINT64 heard{},when{};
        check(clock->GetPosition(&heard,&when),"audio clock");
        const double position=base+double(heard)/double(frequency);
        const bool done=ended && (!written || !queued);
        publish(started && !done,position,when,done);
        if (done) return;
        std::unique_lock lock(guard);
        wake.wait_for(lock,std::chrono::milliseconds(10),
            [&] {return order.open || order.seek || order.stop || order.quit;});
    }
    client->Stop();
}
void Music::State::run() {
    const Apartment apartment;
    std::filesystem::path path;
    for (;;) {
        double from{};
        {
            std::unique_lock lock(guard);
            wake.wait(lock,[&] {return order.open || order.seek || order.stop || order.quit;});
            if (order.quit) return;
            if (order.stop) path.clear();
            if (order.open) path=*order.open;
            if (order.seek) from=*order.seek;
            order={};
            now={};
            if (path.empty()) continue;
        }
        try {session(path,from);}
        catch (const DeviceLost &) {
            // Windows needs a moment to name the next default output.
            std::unique_lock lock(guard);
            wake.wait_for(lock,std::chrono::milliseconds(300),
                [&] {return order.open || order.seek || order.stop || order.quit;});
            if (!order.open && !order.seek && !order.stop && !order.quit)
                order.seek=now.position+(now.running && measured?double(clock()-measured)/ticks:0);
            now.running=false;
        }
        catch (const std::exception &e) {
            std::lock_guard lock(guard);
            now.running=false;
            now.error=e.what();
            path.clear();
        }
    }
}
Music::Music():state(std::make_unique<State>()) {}
Music::~Music() {
    if (!state->worker.joinable()) return;
    {
        std::lock_guard lock(state->guard);
        state->order.quit=true;
    }
    state->wake.notify_all();
    state->worker.join();
}
void Music::play(const std::filesystem::path &path,double from,float volume) {
    state->level=std::clamp(volume,0.f,1.f);
    state->paused=false;
    {
        std::lock_guard lock(state->guard);
        state->order={path,from,false,false};
        state->now={};
    }
    if (!state->worker.joinable()) state->worker=std::thread([s=state.get()] {s->run();});
    state->wake.notify_all();
}
void Music::seek(double seconds) {
    {
        std::lock_guard lock(state->guard);
        state->order.seek=std::max(seconds,0.);
        // Until the player gets there its old position means nothing.
        state->now.running=false;
    }
    state->wake.notify_all();
}
void Music::pause(bool paused) {state->paused=paused;}
void Music::volume(float value) {state->level=std::clamp(value,0.f,1.f);}
void Music::stop() {
    {
        std::lock_guard lock(state->guard);
        state->order={};
        state->order.stop=true;
        state->now={};
    }
    state->wake.notify_all();
}
Music::Report Music::report() const {
    std::lock_guard lock(state->guard);
    auto r=state->now;
    // The device was asked up to 10 ms ago. A longer silence is a stall.
    if (r.running && !state->paused) {
        const auto now=State::clock();
        if (now>state->measured) r.position+=std::min(double(now-state->measured)/ticks,.08);
    }
    return r;
}
}
