// What `perf` measures, without the engine: frame times, a comparison with and
// without the Mods, whose time a thread spends, and which folder is a Mod.
// with: Mira/Packs.cpp Mira/Perf.cpp Mira/PerfWindow.cpp
// alone

#include "../../DirectX11/Mira/Packs.h"
#include "../../DirectX11/Mira/Perf.h"
#include "../../DirectX11/Mira/PerfWindow.h"

#include <cmath>
#include <cstdio>
#include <iterator>
#include <thread>

#include <windows.h>

#pragma comment(lib, "user32.lib")

using namespace Mira;
using namespace Mira::Perf;

static int failures;
#define CHECK(x) do { if (!(x)) { printf("perf_meters line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static constexpr uint64_t ms = 1'000'000;

static void frames()
{
	CHECK(!frame_stats({}).frames);
	std::vector<uint64_t> even;
	for (uint64_t i = 1; i <= 100; ++i)
		even.push_back((101 - i) * ms);
	const auto s = frame_stats(even);
	CHECK(s.frames == 100 && s.average == 50.5 && s.median == 50 && s.p95 == 95 && s.p99 == 99 && s.worst == 100 && s.low1 == 10);

	FrameWindow w;
	uint64_t t = 0;
	const auto run = [&](int count, uint64_t each) { for (; count; --count) w.add(t += each, each); };
	run(100, 10 * ms);
	CHECK(!w.hitch(t) && !w.hitches());
	run(1, 19 * ms); // long, but short enough not to be seen
	CHECK(!w.hitch(t));
	run(1, 45 * ms);
	run(100, 10 * ms);
	CHECK(w.hitches() == 1 && w.hitch(t)->ms == 45 && std::abs(w.hitch(t)->ago - 1) < 1e-9);
	run(1000, 10 * ms);
	CHECK(w.stats().frames <= 1001 && w.seconds() <= 10.02 && !w.hitches() && w.hitch(t)->ms == 45);
}

static void comparison()
{
	for (const bool before : {false, true}) {
		Comparison c;
		uint64_t t = 1'000'000 * ms;
		bool hidden = before, switched = false;
		const auto set = [&](std::optional<bool> to) { if (to) hidden = *to; };
		set(c.start(hidden, 3, t));
		CHECK(c.running() && !hidden && !c.start(hidden, 3, t));
		while (c.running()) {
			const uint64_t each = hidden ? 5 * ms : 8 * ms;
			t += each;
			set(c.frame(hidden, true, 3, t, each));
			switched |= hidden;
			if (c.running())
				CHECK(c.view(t).part == unsigned(hidden) && c.view(t).remaining > 0);
		}
		const auto v = c.view(t);
		CHECK(switched && hidden == before && v.state == Comparison::Done && v.shown->median == 8 && v.hidden->median == 5 && v.hidden->frames >= 590);
	}

	// Whatever ends it early, the Mods are as they were or as somebody else has set them since:
	const auto until_hidden = [](Comparison &c, uint64_t &t, bool &hidden, bool before) {
		if (const auto to = c.start(before, 1, t)) hidden = *to;
		while (!hidden)
			if (const auto to = c.frame(hidden, true, 1, t += 8 * ms, 8 * ms)) hidden = *to;
	};
	for (const bool before : {false, true}) {
		uint64_t t = 0;
		bool hidden = before;
		Comparison c;
		until_hidden(c, t, hidden, before);
		CHECK(c.frame(hidden, false, 1, t += ms, ms) == before && c.view(t).reason == "unfocused" && !c.running());
		hidden = before;
		until_hidden(c, t, hidden, before);
		CHECK(c.stop("cancelled") == before && !c.stop("cancelled") && c.view(t).state == Comparison::Stopped);
		hidden = before;
		until_hidden(c, t, hidden, before);
		CHECK(!c.frame(false, true, 1, t += ms, ms) && c.view(t).reason == "switched");
		hidden = before;
		until_hidden(c, t, hidden, before);
		CHECK(!c.frame(false, true, 2, t += ms, ms) && c.view(t).reason == "reload" && c.view(t).shown && !c.view(t).hidden);
	}
}

static void folders()
{
	const auto f = PackFolders::From({L"Core\\WWMI\\main.ini", L"Mods\\Role\\Coat\\parts\\a.ini", L"Mods\\Role\\Coat\\mod.ini", L"Mods\\Role\\Shoes\\x\\y\\deep.ini",
		L"Mods\\alone.ini", L"mods\\role\\COAT\\b.ini", L"Mods\\Lib\\lib.ini", L"Mods\\Lib\\More\\more.ini", L"D:\\Else\\Mods\\z.ini", L"Mods2\\q.ini"});
	CHECK(f.packs.size() == 4);
	CHECK(f.packs[0].path == L"Mods\\Role\\Coat" && f.packs[0].scripts == 3); // the outermost folder that holds one
	CHECK(f.packs[1].path == L"Mods\\Role\\Shoes\\x\\y" && f.packs[2].path == L"Mods\\alone.ini" && f.packs[3].path == L"Mods\\Lib" && f.packs[3].scripts == 2);
	const std::vector<uint32_t> owners{NoPack, 0, 0, 1, 2, 0, 3, 3, NoPack, NoPack};
	CHECK(f.owners == owners);
	CHECK(PackFolders::From({}).packs.empty());
}

static void spend(double milliseconds)
{
	LARGE_INTEGER f, a, b;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&a);
	do QueryPerformanceCounter(&b); while (double(b.QuadPart - a.QuadPart) * 1000 / double(f.QuadPart) < milliseconds);
}

static void turns()
{
	// Scripts 0 of the framework, 1 and 2 of Mod 0, 3 of Mod 1:
	const uint32_t owners[] = {NoPack, 0, 0, 1};
	SetScripts(owners, 2);
	CHECK(Average().scripts.empty());
	Sample(true);
	uint64_t t = 1;
	EndFrame(t);
	const auto frame = [] {
		// Time is what is measured here, so other programs had better not take it:
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
		Timer draw(Stage::Draws);
		Turn shader(0, true); // the framework looks up what to run
		spend(1);
		{
			Turn section(1, true); // a section of Mod 0
			spend(1);
			Issued(false);
			{
				Turn block(NoScript, false);
				Turn helper(0, false); // which calls the framework
				spend(2);
				Issued(true);
				Turn other(3, true); // and that finds one of Mod 1
				spend(1);
				Issued(false);
			}
			spend(1);
		}
		Turn lines(NoScript, true);
		lines.Change(2);
		spend(1);
		lines.Change(3);
		lines.Change(NoScript);
		spend(1);
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
	};
	constexpr int Frames = 20;
	for (int i = 0; i < Frames; ++i) {
		std::thread a(frame), b(frame);
		a.join();
		b.join();
		EndFrame(t += 100 * ms);
	}
	Sample(false);
	frame(); // not counted
	const auto a = Average();
	// More only when other programs keep the processor busy:
	const auto near_to = [](double x, double wanted) { return x > wanted * .99 && x < wanted * 3; };
	const auto script = [&](uint32_t n) { for (const auto &s : a.scripts) if (s.script == n) return s; return Averages::Script{NoScript, -1, -1}; };
	const auto pack = [&](uint32_t n) { for (const auto &p : a.packs) if (p.pack == n) return p; return Averages::Pack{NoPack, -1, -1, -1}; };
	CHECK(a.frames >= 10 && a.scripts.size() == 4 && a.packs.size() == 2);
	CHECK(near_to(script(0).ms, 6) && script(0).runs == 4 && near_to(script(1).ms, 4) && near_to(script(2).ms, 2) && near_to(script(3).ms, 2) && script(3).runs == 4);
	CHECK(near_to(pack(0).ms, 10) && pack(0).draws == 2 && pack(0).dispatches == 2 && near_to(pack(1).ms, 2) && pack(1).draws == 2);
	CHECK(a.draws == 4 && a.dispatches == 2 && a.packs[0].pack == 0 && a.scripts[0].script == 0);
	CHECK(near_to(a.stages[0].ms, 16) && a.stages[0].calls == 2 && !a.stages[1].calls);

	// A reload, after which the scripts are others:
	const uint32_t fewer[] = {0};
	SetScripts(fewer, 1);
	Sample(true);
	EndFrame(t += 100 * ms);
	{ Turn gone(3, true); Turn there(0, true); Issued(false); }
	EndFrame(t += 300 * ms);
	CHECK(Average().scripts.size() == 1 && Average().packs.size() == 1 && Average().draws == 1);
	Sample(false);
}

int main()
{
	frames();
	comparison();
	folders();
	turns();
	if (!failures)
		printf("perf checks passed\n");
	return failures != 0;
}
