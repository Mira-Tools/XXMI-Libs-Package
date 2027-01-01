#pragma once
// The audio thread's side of the sounds: eight voices mixed into 48 kHz stereo.
// Mix() takes no lock, allocates nothing and calls nothing. The game's side sends each voice
// its orders through a slot the mixer rereads when it was caught halfway through a change.
#include <array>
#include <atomic>
#include <cstdint>

namespace Mira {
class AudioSource {
public:
	virtual ~AudioSource() = default;
	// Copies up to count stereo frames from first on and returns how many are settled.
	// Frames in front of the start and after a known end are silence, and settled.
	virtual uint32_t Fetch(int64_t first, uint32_t count, bool loop, float *out) = 0;
	virtual int64_t Length() const = 0;       // frames, -1 while it is not known
	virtual void Release(int64_t /*before*/) {} // nothing in front of this is asked for again
};

struct AudioOrder {
	AudioSource *source{};  // nullptr silences the voice
	uint32_t start{};       // a new number starts source at `from`; the rest may change in between
	double from{};          // frames
	float gain{1}, speed{1};
	bool loop{};
	bool paused{};          // keeps its place, as it does at speed 0
	int64_t until{INT64_MAX}; // milliseconds; the voice fades out unless this is renewed
};

class AudioMixer {
public:
	static constexpr uint32_t rate = 48000, voices = 8, block = 480;
	static constexpr float max_speed = 4;

	struct Report {
		uint32_t start{};
		bool live{};
		double at{};     // frames into the source, after the last mixed one
	};

	// Game's side. One thread at a time.
	void Send(uint32_t voice, const AudioOrder &order);
	Report Heard(uint32_t voice) const;
	bool Holds(const AudioSource *source) const; // the audio thread may still read it
	void Volume(float value) { volume.store(value, std::memory_order_relaxed); }

	// Audio thread. Writes interleaved stereo and returns whether any voice made a sound.
	bool Mix(float *out, uint32_t frames, int64_t now);
	bool Waiting() const; // an order is there that Mix() has not seen
	void Drop();          // forgets every voice at once, for when there is no more output

private:
	struct Slot {
		std::atomic<uint32_t> sequence{}; // odd while it is written
		std::atomic<AudioSource *> source{};
		std::atomic<uint32_t> start{};
		std::atomic<double> from{};
		std::atomic<float> gain{}, speed{};
		std::atomic<bool> loop{}, paused{};
		std::atomic<int64_t> until{};
		// What the audio thread reads now: first the current source, then the one fading out.
		std::array<std::atomic<AudioSource *>, 2> held{};
		std::atomic<uint32_t> moves{}; // odd while a source changes its place among those
		std::atomic<uint32_t> heard{};
		std::atomic<bool> live{};
		std::atomic<double> at{};
	};
	struct Head {
		AudioSource *source{};
		double at{};
		float gain{}, speed{1};
		bool loop{};
	};
	struct Voice {
		uint32_t start{};
		Head now, fading;
	};
	std::array<Slot, voices> slots;
	std::array<Voice, voices> playing;
	std::atomic<float> volume{1};
	float level{1};
	bool sounded{};
	std::array<float, block * 2> scratch{};

	bool Take(Slot &slot, Voice &voice, AudioOrder &order);
	static bool Render(Head &head, float target, bool held, float *out, uint32_t frames);
};
}
