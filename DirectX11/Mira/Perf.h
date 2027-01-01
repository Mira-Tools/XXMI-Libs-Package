#pragma once

// What the engine spends of a frame, by stage, script and Mod. Measured only
// while a tool asks over the control channel (`perf`, qaqr/docs/control.md):
// otherwise every place below costs the test of `sampling`. See
// qaqr/docs/performance.md, "Measuring in the game".
//
// Any thread may be measured. Each has counters of its own, which only it
// writes, and the thread that presents adds them up.

#include "ScriptOwner.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Mira::Perf {

// Changes between frames. Whoever started to measure also ends it, so a thread
// can be between the two when it does.
inline std::atomic<bool> sampling = false;
inline bool Sampling() { return sampling.load(std::memory_order_relaxed); }

enum class Stage : uint8_t {
	Draws,      // before and after each draw of the game: matching, scripts, binding
	Dispatches, // the same for its compute shaders
	Uploads,    // watching what it writes into its resources
	Resources,  // hashing what it creates
	Shaders,    // looking through new shaders for [ShaderRegex], a part of Draws and Dispatches
	Present,    // everything once a frame, [Present] included
	Count
};
inline constexpr const char *StageNames[] = {"draws", "dispatches", "uploads", "resources", "shaders", "present"};
static_assert(std::size(StageNames) == size_t(Stage::Count));

struct Tally;
Tally *Enter(Stage stage, int64_t *start);
void Leave(Tally *tally, Stage stage, int64_t start, bool call);

// The time from its making to Stop() goes to a stage.
class Clock {
	Tally *tally = nullptr;
	int64_t start;
	Stage stage;
	bool call;
public:
	// The second half of one call is none of its own.
	explicit Clock(Stage stage, bool call = true) : stage(stage), call(call)
	{
		if (Sampling()) [[unlikely]]
			tally = Enter(stage, &start);
	}
	void Stop()
	{
		if (tally) [[unlikely]] {
			Leave(tally, stage, start, call);
			tally = nullptr;
		}
	}
	Clock(const Clock &) = delete;
	Clock &operator=(const Clock &) = delete;
};

// The time of its scope does.
class Timer : public Clock {
public:
	using Clock::Clock;
	~Timer() { Stop(); }
};

// The same for what the game calls thousands of times a frame, for no more than the one test. With a Timer inside
// of it, `body` would also keep what it takes to unwind that, whether anybody measures or not.
template <class Body> __forceinline decltype(auto) Timed(Stage stage, bool call, Body &&body)
{
	if (!Sampling()) [[likely]]
		return body();
	Timer timer(stage, call);
	return body();
}

// For the time of its scope the thread runs commands of `script`, and after it
// those of whoever ran before. `entry` is a section that runs by itself, such
// as [TextureOverride] or [Present], whoever had it looked up. Everything else,
// such as [CommandList], works for the Mod that calls it. Only made while
// sampling.
class Turn {
	Tally *tally;
	uint32_t script, pack;
public:
	Turn(uint32_t script, bool entry);
	~Turn();
	// The next command is from another script, in a section like [Present] that several add to.
	void Change(uint32_t script);
	Turn(const Turn &) = delete;
	Turn &operator=(const Turn &) = delete;
};

// A script issued a draw or dispatch. Only called while sampling.
void Issued(bool dispatch);

// ---- For the thread that presents ----

// Which Mod each script belongs to, NoScript for none. The places of scripts are others from here on.
void SetScripts(std::span<const uint32_t> packs, uint32_t pack_count);
// On or off, from the next frame on.
void Sample(bool on);
// Once a frame while sampling.
void EndFrame(uint64_t now);

// Per frame, averaged over the last two seconds.
struct Averages {
	double frames = 0; // that the rest is made of
	struct StageTime { double ms, calls; } stages[size_t(Stage::Count)] = {};
	struct Script { uint32_t script; double ms, runs; };  // of its own commands
	struct Pack { uint32_t pack; double ms, draws, dispatches; }; // with all it calls
	std::vector<Script> scripts; // the most expensive first, without the ones that did nothing
	std::vector<Pack> packs;
	double draws = 0, dispatches = 0; // that Mods issue
};
Averages Average();

}
