#pragma once
// A music player on top of Sound, with the names of the one in EFMR (src/motion/music.h), so that code which
// keeps a performance in time with its music is the same in both. There is no other player in the runtime:
// this one is a voice of the common mixer, and its file is decoded while it plays.
#include "Audio.h"
#include <filesystem>

namespace Mira {
class Music {
	std::unique_ptr<Sound> sound;
	float level = 1, rate = 1;
public:
	using Report = SoundNow;
	// Every call returns at once. One that was paused plays again after play() and stays paused over seek().
	void play(const std::filesystem::path &path, double from = 0, float volume = 1)
	{
		const std::wstring name = std::filesystem::absolute(path).wstring();
		if (!sound || sound->defaults.path != name)
			sound = std::make_unique<Sound>(SoundOptions{.path = name, .stream = true, .music = true});
		level = volume;
		sound->Play(volume, false, from, rate);
	}
	void seek(double seconds)
	{
		if (sound && sound->Position() >= 0)
			sound->Seek(seconds);
		else if (sound)
			sound->Play(level, false, seconds, rate);
	}
	void pause(bool paused) { if (sound) sound->Pause(paused); }
	void volume(float value)
	{
		level = value;
		if (sound)
			sound->Gain(value);
	}
	void speed(float value) // and with it the pitch, for this file and the next ones
	{
		rate = value;
		if (sound)
			sound->Speed(value);
	}
	void stop() { if (sound) sound->Stop(); }
	// position is what the listener hears now, the delay of the output device included.
	Report report() const { return sound ? sound->Now() : Report{}; }
};
}
