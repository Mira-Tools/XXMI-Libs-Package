#pragma once

// Playback of script animation: one track for each file that reads the time,
// the [NativeAnimation...] and [NativeCurve...] sections (qaqr/docs/animation.md).
// Adapted from EFMR, src/script/animation.cpp and animation_driver.{h,cpp}
// (MIT License, Copyright (c) 2026 QAQ-Revival). It knows variables only as
// the addresses of their values.

#include "ScriptClock.h"
#include "ScriptOwner.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Mira {

struct Track {
	std::string source, name, group; // the script's path, its title, and the other tracks it excludes
	bool active = true, paused = false;
	float speed = 1;
	double seconds = 0, frame = 0;
	bool driven = false, stopped = false, finished = false; // with a duration or frequency
	uint32_t script = NoScript;
	bool suspended = false; // its Mod is switched off: it stands still and writes nothing
};

// The performance that characters dance to now (qaqr/docs/motion.md). `set` is the name of its folder.
struct Performed { bool on = false; double time = 0, length = 0; std::string_view set; };

class Animations {
public:
	using Line = std::pair<std::string, std::string>; // key in lower case
	// The value of a variable of the section's file, or null with the reason.
	// `output` asks for one that may be written every frame.
	using Resolve = std::function<float *(std::string_view name, bool output, std::string &error)>;

	Animations() = default;
	Animations(const Animations &) = delete;
	Animations &operator=(const Animations &) = delete;

	// ---- While the scripts load ----
	// The clock of a file without tracks of its own.
	const ScriptClock *script_clock(std::string source, std::string name, uint32_t script = NoScript);
	// Add a section. Returns what is wrong with it, and then it is left out.
	std::string add_track(std::string source, std::string name, std::span<const Line> lines, const Resolve &resolve, uint32_t script = NoScript);
	std::string add_curve(std::span<const Line> lines, const Resolve &resolve, uint32_t script = NoScript);
	// [NativeMotionClock...]: tells a script where the performance is.
	std::string add_motion_clock(std::span<const Line> lines, const Resolve &resolve, uint32_t script = NoScript);
	// After the last section: takes the playback of unchanged tracks over.
	// Returns the number of curves dropped because they read another's output.
	size_t finish(const Animations *previous);

	// ---- On the render thread ----
	std::span<const Track> tracks() const { return rows; }
	bool play(size_t index);
	bool pause(size_t index);
	bool stop(size_t index);
	bool speed(size_t index, float value);
	// Suspends everything from these scripts, and only that.
	void suspend(const std::function<bool(uint32_t script)> &off);
	// Before the scripts of a frame. First the frame_number that the last draws
	// have seen, then requests for this frame, then the time in seconds.
	void observe(double number) { last_number = number; }
	void tick(double now);
	// Before tick(), while any section asks for it.
	bool watches_motion() const { return !motions.empty(); }
	void perform(const Performed &now);
	// Writes every output again, for baselines that have just changed.
	void publish();
	// After the scripts of a frame, so that the next draws see its changes.
	void sample();

private:
	struct Driver {
		enum Playback { Loop, Once, Release } playback = Loop;
		enum Wave { Sawtooth, Pingpong, Sine, Jitter, Step } wave = Sawtooth;
		double duration = 0;
		float *phase{}, *value{}, *finished{}, *playing{}, *baseline{};
		float low = 0, high = 1;
	};
	struct Clock {
		ScriptClock *script{};
		float *seconds{}, *frame{}, *active{};
		Driver driver;
		bool running = false; // had a frame since it was loaded or restarted
	};
	struct Motion {
		std::string set; // in lower case, empty for any
		float *active{}, *time{}, *phase{};
		float values[3]{};
		uint32_t script = NoScript;
		bool suspended = false;
	};
	struct Curve {
		struct Point { float coordinate = 0, value = 0; float *weight{}; };
		std::vector<Point> points;
		float *source{}, *target{}, *available{};
		float neutral = 0;
		uint32_t script = NoScript;
		bool suspended = false;
	};

	static double waveform(Driver::Wave wave, double phase);
	static void halt(Track &track);
	static void advance(Track &track, const Driver &driver, double elapsed);
	bool claim(std::span<float *const> outputs);
	void leave_engine(size_t index);
	void publish(size_t index);
	static void publish(const Motion &motion);

	std::vector<Track> rows;
	std::vector<Clock> clocks;
	std::vector<Curve> curves;
	std::vector<Motion> motions;
	std::deque<ScriptClock> scripts; // operands point into it
	std::unordered_set<const float *> written;
	double last_time = 0, last_number = 0;
	bool ticking = false; // some track is not simply the engine's clock
};

}
