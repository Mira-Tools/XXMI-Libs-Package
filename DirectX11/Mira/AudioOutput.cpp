#include "AudioOutput.h"
#include "MediaFoundation.h"
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <utility>

namespace Mira {
struct AudioOutput::Endpoint {
	struct Event {
		const HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		~Event() { CloseHandle(handle); }
	} due;
	ComPtr<IAudioClient> client;
	ComPtr<IAudioRenderClient> output;
	UINT32 capacity = 0;
	REFERENCE_TIME delay = 0;

	explicit Endpoint(IMMDeviceEnumerator *devices)
	{
		ComPtr<IMMDevice> device;
		CheckMedia(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device), "finding an audio device");
		CheckMedia(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client), "opening the audio device");
		// Windows converts to whatever rate and speakers the device has.
		const WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, AudioMixer::rate, AudioMixer::rate * 8, 8, 32, 0};
		CheckMedia(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
			AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 300000, 0, &format, &AudioOutput::session),
			"setting the audio format");
		CheckMedia(client->SetEventHandle(due.handle), "setting up the audio buffer");
		CheckMedia(client->GetBufferSize(&capacity), "setting up the audio buffer");
		CheckMedia(client->GetService(IID_PPV_ARGS(&output)), "setting up the audio buffer");
		client->GetStreamLatency(&delay);
		ComPtr<IAudioSessionControl> control;
		if (SUCCEEDED(client->GetService(IID_PPV_ARGS(&control))))
			control->SetDisplayName(L"Mira", nullptr);
	}
	~Endpoint() { client->Stop(); }
};

// Lives as long as the output that owns it, so it is not counted.
struct AudioOutput::Watcher final : IMMNotificationClient {
	AudioOutput &owner;
	explicit Watcher(AudioOutput &owner) : owner(owner) {}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		const bool known = id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient);
		*out = known ? this : nullptr;
		return known ? S_OK : E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
	ULONG STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
	{
		if (flow == eRender && role == eConsole)
			owner.Move();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

AudioOutput::AudioOutput(AudioMixer &mixer) : mixer(mixer), wake(CreateEventW(nullptr, FALSE, FALSE, nullptr))
{
}

void AudioOutput::Wake()
{
	std::lock_guard lock(guard);
	if (!running)
		running = StartMediaThread([this] { Run(); });
	else
		SetEvent(wake);
}

void AudioOutput::Move()
{
	moved = true;
	SetEvent(wake);
}

std::string AudioOutput::Error()
{
	std::lock_guard lock(guard);
	return std::exchange(error, {});
}

void AudioOutput::Say(const std::string &text)
{
	std::lock_guard lock(guard);
	error = text;
}

void AudioOutput::Stamp()
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	mixed.store(now.QuadPart);
}

// Leaves `running` false when it says so, under the lock Wake() asks with.
bool AudioOutput::Finished(ULONGLONG quiet_since)
{
	if (GetTickCount64() - quiet_since < linger)
		return false;
	std::lock_guard lock(guard);
	if (mixer.Waiting())
		return false;
	mixer.Drop();
	running = false;
	return true;
}

// Until the device goes away (false) or nothing has been playing for a while (true).
bool AudioOutput::Play(Endpoint &endpoint, ULONGLONG &quiet_since)
{
	bool started = false;
	for (;;) {
		if (moved)
			return false;
		UINT32 queued = 0;
		BYTE *data = nullptr;
		if (FAILED(endpoint.client->GetCurrentPadding(&queued)))
			return false;
		if (const UINT32 room = endpoint.capacity - queued) {
			if (FAILED(endpoint.output->GetBuffer(room, &data)))
				return false;
			const ULONGLONG now = GetTickCount64();
			const bool sounding = mixer.Mix(reinterpret_cast<float *>(data), room, int64_t(now));
			Stamp();
			if (FAILED(endpoint.output->ReleaseBuffer(room, sounding ? 0 : AUDCLNT_BUFFERFLAGS_SILENT)))
				return false;
			latency.store(double(endpoint.capacity) / AudioMixer::rate + double(endpoint.delay) / 1e7, std::memory_order_relaxed);
			blocks.fetch_add(1, std::memory_order_relaxed);
			if (sounding)
				quiet_since = now;
		}
		if (!started && FAILED(endpoint.client->Start()))
			return false;
		started = true;
		if (Finished(quiet_since))
			return true;
		// A device that stops asking has gone without saying so.
		if (WaitForSingleObject(endpoint.due.handle, 1000) != WAIT_OBJECT_0 && FAILED(endpoint.client->GetCurrentPadding(&queued)))
			return false;
	}
}

// Keeps the voices moving while there is no device. True when nothing plays any more.
bool AudioOutput::Pretend(DWORD for_ms, ULONGLONG &quiet_since)
{
	float unheard[AudioMixer::block * 2];
	latency = 0;
	const ULONGLONG begin = GetTickCount64();
	for (uint64_t frames = 0; !moved;) {
		const ULONGLONG now = GetTickCount64();
		while (frames < (now - begin) * AudioMixer::rate / 1000) {
			if (mixer.Mix(unheard, AudioMixer::block, int64_t(now)))
				quiet_since = now;
			Stamp();
			frames += AudioMixer::block;
			blocks.fetch_add(1, std::memory_order_relaxed);
		}
		if (Finished(quiet_since))
			return true;
		if (now - begin >= for_ms)
			return false;
		WaitForSingleObject(wake, 10);
	}
	return false;
}

void AudioOutput::Run()
{
	const MediaApartment apartment;
	thread = GetCurrentThreadId();
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	ComPtr<IMMDeviceEnumerator> devices;
	Watcher watcher(*this);
	if (use_device && SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))))
		devices->RegisterEndpointNotificationCallback(&watcher);
	ULONGLONG quiet_since = GetTickCount64();
	for (bool done = false; !done;) {
		moved = false;
		if (devices) {
			try {
				Endpoint endpoint(devices.Get());
				++opened;
				done = Play(endpoint, quiet_since);
				if (!done)
					Sleep(20); // Windows needs a moment to name the next device
				continue;
			} catch (const std::exception &e) {
				Say(e.what());
			}
		}
		done = Pretend(3000, quiet_since);
	}
	if (devices)
		devices->UnregisterEndpointNotificationCallback(&watcher);
	DWORD own = GetCurrentThreadId(); // the next thread may already be there
	thread.compare_exchange_strong(own, 0);
}
}
