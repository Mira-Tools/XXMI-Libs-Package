#pragma once
// [NativeSound...] sections, which EFMR has for sounds of one shot, on the voices of Audio.h: several files of which
// one is picked, a cooldown, fades, and music that steps back meanwhile. Knows nothing of the engine, see
// MediaScript.cpp for that. The syntax is in qaqr/docs/media.md.
#include "Audio.h"
#include <functional>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Mira {
class NativeSound {
public:
	using Line = std::pair<std::string, std::wstring>; // the key in lower case
	// Null with the reason. `path` finds a file that the section names. `note` is for the log: what has no effect here.
	static std::shared_ptr<NativeSound> Parse(std::span<const Line> lines,
		const std::function<std::wstring(const std::wstring &)> &path, std::string &error, std::string &note);
	~NativeSound();
	NativeSound(const NativeSound &) = delete;

	// Of several in a frame the last one counts. Nothing happens before the end of the frame.
	void Play() { asked = Asked::Play; }
	void Stop() { asked = Asked::Stop; }
	// Once a frame while there are any, with the seconds of a steady clock.
	static void FrameAll(double now);
	// Files that could not be played, each told once. Worth asking when AudioFailures() changes.
	static void Problems(const std::function<void(const std::wstring &file, const std::string &why)> &tell);

private:
	enum class Asked { Nothing, Play, Stop };
	enum class Pick { NoRepeat, Random, InOrder };
	struct Voice {
		std::unique_ptr<Sound> sound;
		float level = 0, target = 0;
	};
	std::vector<Voice> voices; // one a file
	Pick pick = Pick::NoRepeat;
	float volume = 1, slowest = 1, fastest = 1, fade = .05f;
	double cooldown = 0, ready = -1e300, before = 0;
	bool loop = false;
	int last = -1;
	Asked asked = Asked::Nothing;
	std::minstd_rand dice;

	NativeSound();
	int Next();
	void Frame(double now);
};
}
