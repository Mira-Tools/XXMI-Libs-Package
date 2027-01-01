#include "Perf.h"

#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <mutex>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>

namespace Mira::Perf {
namespace {

// Written by one thread and read by another, which may miss the last few.
struct Counter {
	std::atomic<uint64_t> value = 0;
	void add(uint64_t n) { value.store(value.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
	uint64_t read() const { return value.load(std::memory_order_relaxed); }
};

struct ScriptCount { Counter ticks, runs; };
struct PackCount { Counter ticks, draws, dispatches; };

// The processor's own clock, a third of the cost of Windows', as it is read several times for every draw. How fast it
// goes is told by reading both, see Reading.
int64_t ticks() { return int64_t(__rdtsc()); }

int64_t counter()
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return now.QuadPart;
}

}

// Nothing in here is ever taken back: what was counted when is told by reading it twice.
struct Tally {
	struct StageCount { Counter ticks, calls; } stages[size_t(Stage::Count)];
	// For the scripts of this load. Replaced under the lock by the thread itself:
	std::vector<ScriptCount> scripts;
	std::vector<PackCount> packs;
	std::shared_ptr<const std::vector<uint32_t>> owners; // the pack of each script
	unsigned load = 0;
	// Whose commands the thread runs, and since when. Only the thread itself looks at these:
	uint32_t script = NoScript, pack = NoScript;
	int64_t since = 0;
	bool free = false; // its thread has ended

	void charge(int64_t now)
	{
		if (script < scripts.size())
			scripts[script].ticks.add(uint64_t(now - since));
		if (pack < packs.size())
			packs[pack].ticks.add(uint64_t(now - since));
		since = now;
	}
	uint32_t pack_of(uint32_t of) const { return owners && of < owners->size() ? (*owners)[of] : NoScript; }
	void run(uint32_t of)
	{
		if (of < scripts.size())
			scripts[of].runs.add(1);
	}
	void turn(uint32_t to, uint32_t for_pack)
	{
		if (script == to && pack == for_pack)
			return;
		charge(ticks());
		script = to;
		pack = for_pack;
	}
};

namespace {

// One reading of all counters.
struct Reading {
	uint64_t time = 0, frames = 0;
	int64_t tick = ticks(), counted = counter();
	std::array<std::array<uint64_t, 2>, size_t(Stage::Count)> stages{};
	std::vector<std::array<uint64_t, 2>> scripts;
	std::vector<std::array<uint64_t, 3>> packs;
};

struct Registry {
	std::mutex lock;
	std::vector<std::shared_ptr<Tally>> tallies;
	std::shared_ptr<const std::vector<uint32_t>> owners = std::make_shared<std::vector<uint32_t>>();
	uint32_t packs = 0;
	std::atomic<unsigned> load = 1; // changes with the scripts

	// Of the thread that presents:
	uint64_t frames = 0;
	std::deque<Reading> readings;
};
Registry &registry()
{
	// Never destroyed, as threads may end after the static objects.
	static Registry &instance = *new Registry;
	return instance;
}

struct Mine {
	std::shared_ptr<Tally> tally;
	~Mine()
	{
		if (!tally)
			return;
		std::lock_guard hold(registry().lock);
		tally->free = true;
	}
};
thread_local Mine mine;

Tally &own()
{
	auto &r = registry();
	if (!mine.tally) {
		std::lock_guard hold(r.lock);
		for (auto &t : r.tallies)
			if (t->free) {
				t->free = false;
				t->script = t->pack = NoScript;
				mine.tally = t;
				return *t;
			}
		mine.tally = r.tallies.emplace_back(std::make_shared<Tally>());
	}
	return *mine.tally;
}

// With counters for the scripts that are loaded.
Tally &current()
{
	auto &r = registry();
	auto &t = own();
	if (const unsigned load = r.load.load(std::memory_order_acquire); t.load != load) {
		std::lock_guard hold(r.lock);
		t.owners = r.owners;
		t.scripts = std::vector<ScriptCount>(r.owners->size());
		t.packs = std::vector<PackCount>(r.packs);
		t.load = r.load.load(std::memory_order_relaxed);
		t.script = t.pack = NoScript;
	}
	return t;
}

Reading read(uint64_t time)
{
	auto &r = registry();
	Reading out;
	out.time = time;
	out.frames = r.frames;
	std::lock_guard hold(r.lock);
	out.scripts.resize(r.owners->size());
	out.packs.resize(r.packs);
	for (const auto &t : r.tallies) {
		for (size_t i = 0; i < out.stages.size(); ++i) {
			out.stages[i][0] += t->stages[i].ticks.read();
			out.stages[i][1] += t->stages[i].calls.read();
		}
		if (t->load != r.load.load(std::memory_order_relaxed))
			continue;
		for (size_t i = 0; i < t->scripts.size(); ++i) {
			out.scripts[i][0] += t->scripts[i].ticks.read();
			out.scripts[i][1] += t->scripts[i].runs.read();
		}
		for (size_t i = 0; i < t->packs.size(); ++i) {
			out.packs[i][0] += t->packs[i].ticks.read();
			out.packs[i][1] += t->packs[i].draws.read();
			out.packs[i][2] += t->packs[i].dispatches.read();
		}
	}
	return out;
}

constexpr uint64_t Window = 2'000'000'000, Interval = 250'000'000; // of the readings, in nanoseconds

}

Tally *Enter(Stage, int64_t *start)
{
	auto &t = own();
	*start = ticks();
	return &t;
}

void Leave(Tally *tally, Stage stage, int64_t start, bool call)
{
	auto &count = tally->stages[size_t(stage)];
	count.ticks.add(uint64_t(ticks() - start));
	count.calls.add(call);
}

Turn::Turn(uint32_t to, bool entry) : tally(&current()), script(tally->script), pack(tally->pack)
{
	// The blocks of an `if` have no script of their own and run as part of the list they are in.
	if (to == NoScript)
		return;
	tally->turn(to, entry || pack == NoScript ? tally->pack_of(to) : pack);
	tally->run(to);
}

Turn::~Turn() { tally->turn(script, pack); }

void Turn::Change(uint32_t to)
{
	if (tally->script == to)
		return;
	tally->turn(to, tally->pack_of(to));
	tally->run(to);
}

void Issued(bool dispatch)
{
	auto &t = current();
	if (t.pack < t.packs.size())
		(dispatch ? t.packs[t.pack].dispatches : t.packs[t.pack].draws).add(1);
}

void SetScripts(std::span<const uint32_t> packs, uint32_t pack_count)
{
	auto &r = registry();
	std::lock_guard hold(r.lock);
	r.owners = std::make_shared<std::vector<uint32_t>>(packs.begin(), packs.end());
	r.packs = pack_count;
	r.load.fetch_add(1, std::memory_order_release);
	r.readings.clear();
}

void Sample(bool on)
{
	if (Sampling() == on)
		return;
	if (on) // what was read last stays when it ends
		registry().readings.clear();
	sampling.store(on, std::memory_order_relaxed);
}

void EndFrame(uint64_t now)
{
	auto &r = registry();
	++r.frames;
	if (!r.readings.empty() && now - r.readings.back().time < Interval)
		return;
	r.readings.push_back(read(now));
	while (r.readings.size() > 2 && now - r.readings[1].time >= Window)
		r.readings.pop_front();
}

Averages Average()
{
	auto &r = registry();
	Averages out;
	if (r.readings.size() < 2)
		return out;
	const auto &first = r.readings.front(), &last = r.readings.back();
	out.frames = double(last.frames - first.frames);
	if (!out.frames)
		return out;
	LARGE_INTEGER frequency;
	QueryPerformanceFrequency(&frequency);
	if (last.tick <= first.tick || last.counted <= first.counted)
		return {};
	const double ms = double(last.counted - first.counted) / double(last.tick - first.tick) * 1000. / double(frequency.QuadPart) / out.frames;
	const auto less = [&](uint64_t now, uint64_t before) { return now > before ? double(now - before) : 0; };
	for (size_t i = 0; i < first.stages.size(); ++i)
		out.stages[i] = {less(last.stages[i][0], first.stages[i][0]) * ms, less(last.stages[i][1], first.stages[i][1]) / out.frames};
	for (size_t i = 0; i < std::min(first.scripts.size(), last.scripts.size()); ++i)
		if (last.scripts[i] != first.scripts[i])
			out.scripts.push_back({uint32_t(i), less(last.scripts[i][0], first.scripts[i][0]) * ms, less(last.scripts[i][1], first.scripts[i][1]) / out.frames});
	for (size_t i = 0; i < std::min(first.packs.size(), last.packs.size()); ++i)
		if (last.packs[i] != first.packs[i]) {
			const auto &a = first.packs[i], &b = last.packs[i];
			out.packs.push_back({uint32_t(i), less(b[0], a[0]) * ms, less(b[1], a[1]) / out.frames, less(b[2], a[2]) / out.frames});
			out.draws += out.packs.back().draws;
			out.dispatches += out.packs.back().dispatches;
		}
	const auto dearer = [](const auto &a, const auto &b) { return a.ms > b.ms; };
	std::stable_sort(out.scripts.begin(), out.scripts.end(), dearer);
	std::stable_sort(out.packs.begin(), out.packs.end(), dearer);
	return out;
}

}
