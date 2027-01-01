// Adapted from EFMR, src/control/perf.cpp (MIT License, Copyright (c) 2026
// QAQ-Revival).

#include "PerfWindow.h"

#include <algorithm>

namespace Mira::Perf {

FrameStats frame_stats(std::vector<uint64_t> intervals)
{
	FrameStats out;
	if (intervals.empty())
		return out;
	std::sort(intervals.begin(), intervals.end());
	const auto n = intervals.size(), worst = (n + 99) / 100;
	uint64_t total = 0, slow = 0;
	for (const auto ns : intervals)
		total += ns;
	for (size_t i = 0; i < worst; ++i)
		slow += intervals[n - 1 - i];
	const auto at = [&](size_t percent) { return double(intervals[(n * percent - 1) / 100]) / 1e6; };
	out.frames = uint32_t(n);
	out.average = double(total) / double(n) / 1e6;
	out.median = at(50);
	out.p95 = at(95);
	out.p99 = at(99);
	out.worst = at(100);
	out.low1 = slow ? 1e9 * double(worst) / double(slow) : 0;
	return out;
}

void FrameWindow::add(uint64_t end, uint64_t ns)
{
	if (!ns)
		return;
	const bool hitch = usual > 0 && ns >= HitchFloor && double(ns) >= 2 * usual;
	const Frame frame{end, ns, hitch};
	if (hitch) slow = frame;
	else usual = usual > 0 ? usual + .05 * (double(ns) - usual) : double(ns);
	frames.push_back(frame);
	while (!frames.empty() && end - frames.front().end > Span)
		frames.pop_front();
}

FrameStats FrameWindow::stats() const
{
	std::vector<uint64_t> intervals;
	intervals.reserve(frames.size());
	for (const auto &f : frames)
		intervals.push_back(f.ns);
	return frame_stats(std::move(intervals));
}

double FrameWindow::seconds() const
{
	uint64_t total = 0;
	for (const auto &f : frames)
		total += f.ns;
	return double(total) / Second;
}

uint32_t FrameWindow::hitches() const
{
	return uint32_t(std::count_if(frames.begin(), frames.end(), [](const Frame &f) { return f.hitch; }));
}

std::optional<FrameWindow::Hitch> FrameWindow::hitch(uint64_t now) const
{
	if (!slow.ns)
		return {};
	return Hitch{double(slow.ns) / 1e6, now > slow.end ? double(now - slow.end) / Second : 0};
}

std::optional<bool> Comparison::start(bool hidden, uint32_t generation, uint64_t now)
{
	if (running())
		return {};
	*this = {};
	state = Running;
	before = hidden;
	scripts = generation;
	begun = now;
	return false;
}

std::optional<bool> Comparison::stop(std::string_view why)
{
	if (!running())
		return {};
	state = Stopped;
	reason = why;
	intervals.clear();
	return before;
}

std::optional<bool> Comparison::frame(bool hidden, bool focused, uint32_t generation, uint64_t now, uint64_t ns)
{
	if (!running())
		return {};
	if (generation != scripts || hidden != (part == 1)) {
		// The new state is someone's choice, so nothing is put back.
		stop(generation != scripts ? "reload" : "switched");
		return {};
	}
	// In the background the game draws at another rate.
	if (!focused)
		return stop("unfocused");
	const auto passed = now - begun;
	// The frame that ends within the pause may have begun before the switch.
	if (passed > Settle && ns <= passed - Settle)
		intervals.push_back(ns);
	if (passed < Settle + Measure)
		return {};
	results[part] = frame_stats(std::move(intervals));
	intervals.clear();
	begun = now;
	if (!part++)
		return true;
	part = 1;
	state = Done;
	return before;
}

Comparison::View Comparison::view(uint64_t now) const
{
	View out{state, part, 0, reason, results[0], results[1]};
	if (running()) {
		const auto left = begun + Settle + Measure;
		out.remaining = (now < left ? double(left - now) : 0) / Second + (part ? 0 : double(Settle + Measure) / Second);
	}
	return out;
}

}
