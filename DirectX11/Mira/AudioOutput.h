#pragma once
// Carries the mixer's sound to the default output device, next to the game's own.
// The thread exists only while something plays.
#include "AudioMixer.h"
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>

namespace Mira {
class AudioOutput {
public:
	explicit AudioOutput(AudioMixer &mixer);
	AudioOutput(const AudioOutput &) = delete;
	void Wake(); // a voice has orders; starts the thread when needed
	void Move();         // the default device is another one now
	std::string Error(); // why there is no output device, once per change

	// Without a device the voices run against the clock and nobody hears them.
	std::atomic<bool> use_device{true};
	std::atomic<double> latency{}; // seconds until what is mixed now is heard
	std::atomic<int64_t> mixed{};  // performance counter at the end of the last Mix()
	std::atomic<DWORD> thread{};   // 0 while there is none
	std::atomic<uint32_t> opened{}, blocks{}; // devices opened, buffers filled
	static constexpr DWORD linger = 2000; // milliseconds of silence before the device and the thread go
	// Ours in Windows' mixer. Without one of its own it would share the game's volume, and GameVolume.h turns that down.
	static constexpr GUID session{0x3a6f10c2, 0x7d4b, 0x4e0a, {0xa8, 0x15, 0x2f, 0x91, 0xc4, 0x6b, 0x0d, 0x37}};

private:
	AudioMixer &mixer;
	const HANDLE wake;
	std::atomic<bool> moved{}; // Windows names another default device
	std::mutex guard;
	bool running{};
	std::string error;

	struct Endpoint;
	struct Watcher;
	void Run();
	void Stamp();
	bool Finished(ULONGLONG quiet_since);
	bool Play(Endpoint &endpoint, ULONGLONG &quiet_since);
	bool Pretend(DWORD for_ms, ULONGLONG &quiet_since);
	void Say(const std::string &text);
};
}
