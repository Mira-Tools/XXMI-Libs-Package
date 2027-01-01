#pragma once

// Frame times, and the same scene with and without the Mods. Numbers only,
// without the engine. Adapted from EFMR, src/control/perf.{h,cpp} (MIT License,
// Copyright (c) 2026 QAQ-Revival).

#include <cstdint>
#include <deque>
#include <optional>
#include <string_view>
#include <vector>

namespace Mira::Perf {

inline constexpr uint64_t Second = 1'000'000'000;

// Milliseconds per frame, and the frame rate of the slowest 1%.
struct FrameStats {
	uint32_t frames{};
	double average{}, median{}, p95{}, p99{}, worst{}, low1{};
	double fps() const { return average > 0 ? 1000 / average : 0; }
};
FrameStats frame_stats(std::vector<uint64_t> intervals);

// The frames of the last ten seconds. Times are in nanoseconds.
class FrameWindow {
	struct Frame { uint64_t end, ns; bool hitch; };
	std::deque<Frame> frames;
	Frame slow{};
	double usual{};
public:
	static constexpr uint64_t Span = 10 * Second;
	// A frame this long is a hitch if it is also twice the usual one.
	static constexpr uint64_t HitchFloor = 20'000'000;
	void add(uint64_t end, uint64_t ns);
	void clear() { *this = {}; }
	FrameStats stats() const;
	double seconds() const;
	uint32_t hitches() const;
	struct Hitch { double ms{}, ago{}; }; // ago in seconds
	std::optional<Hitch> hitch(uint64_t now) const;
};

// Measures the same scene with the Mods and without them, and leaves them as
// they were. Whoever else shows or hides them meanwhile ends it and wins.
class Comparison {
public:
	enum State : uint8_t { Idle, Running, Done, Stopped };
	// Each half waits for the switch to settle before it counts frames.
	static constexpr uint64_t Settle = Second / 2, Measure = 3 * Second;
	struct View {
		State state{};
		unsigned part{};    // 0 with Mods, 1 without
		double remaining{}; // seconds
		std::string_view reason;
		std::optional<FrameStats> shown, hidden;
	};
	// These return the visibility to set, nothing to leave it alone.
	std::optional<bool> start(bool hidden, uint32_t generation, uint64_t now);
	std::optional<bool> frame(bool hidden, bool focused, uint32_t generation, uint64_t now, uint64_t ns);
	std::optional<bool> stop(std::string_view reason);
	bool running() const { return state == Running; }
	View view(uint64_t now) const;
private:
	State state{};
	unsigned part{};
	bool before{};
	uint32_t scripts{};
	uint64_t begun{};
	std::string_view reason;
	std::vector<uint64_t> intervals;
	std::optional<FrameStats> results[2];
};

}
