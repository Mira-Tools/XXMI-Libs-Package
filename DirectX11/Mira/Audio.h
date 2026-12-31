#pragma once
// Sounds for scripts. Every call returns at once: decoding and mixing have threads of their own,
// and neither thread exists before the first sound plays.
#include <cstdint>
#include <memory>
#include <string>

namespace Mira {
struct AudioSettings {
	float volume = 1;          // of all sounds together
	bool enabled = true;
	bool in_background = true; // keep playing while another program has the focus
};
void SetAudio(const AudioSettings &settings);

struct SoundOptions {
	std::wstring path;
	bool stream = false; // decode while playing; files over 120 s always do
	bool loop = false;
	float gain = 1, speed = 1;
	double offset = 0;   // seconds
};

// One voice. Sounds of the same file share its samples; eight voices play at a time,
// and a ninth takes the place of the one that has been playing the longest.
class Sound {
public:
	explicit Sound(SoundOptions options);
	~Sound(); // silences it
	Sound(const Sound &) = delete;

	const SoundOptions defaults;

	void Play(float gain, bool loop, double offset, float speed); // from the start, also when it is playing
	void Stop();
	void Gain(float value);
	void Loop(bool value);
	void Speed(float value);
	void Seek(double seconds); // of a playing sound
	// Keeps the voice at `seconds` of the sound for as long as this is called every frame with a
	// time that moves. A pause, a jump and a mod that is no longer drawn need no other call.
	void Follow(double seconds, float gain, bool loop, float speed = 1);
	double Position() const; // in seconds, what the listener hears now; -1 when silent
	std::string Error();     // once

private:
	friend struct AudioBank;
	struct State;
	std::unique_ptr<State> state;
};

// Once per presented frame while there are sounds. Inaudible means the mods are hidden.
void AudioFrame(bool audible);
std::string AudioError();  // about the output device, once
uint32_t AudioFailures();  // files that could not be played so far; a change makes Sound::Error() worth asking

struct AudioCounts {
	uint32_t files{}, voices{}, streams{}, retired{}; // sounds in memory, playing, decoding, waiting to be freed
	size_t bytes{};
	uint32_t output_thread{}, opened{}, blocks{};
};
AudioCounts CountAudio();
void UseAudioDevice(bool use); // for tests: false plays against the clock, unheard
}
