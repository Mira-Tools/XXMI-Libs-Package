#include "PerfCommand.h"
#include "Perf.h"
#include "PerfWindow.h"
#include "TextureMemory.h"

#include <cstdio>

namespace Mira::Perf {
namespace {

constexpr uint64_t Patience = 5 * Second; // without anybody asking
constexpr size_t Rows = 32;

struct State {
	uint64_t frame = 0; // when the last one began, 0 after a pause
	uint64_t asked = 0;
	bool measuring = false;
	FrameWindow window;
	Comparison comparison;
	uint64_t peak = 0;
} s;

uint64_t now()
{
	static const LONGLONG frequency = [] {
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		return f.QuadPart;
	}();
	LARGE_INTEGER t;
	QueryPerformanceCounter(&t);
	return uint64_t(t.QuadPart / frequency) * Second + uint64_t(t.QuadPart % frequency) * Second / uint64_t(frequency);
}

// The meters rest while a comparison runs, as they would count for the Mods.
void update()
{
	active = s.measuring || s.comparison.running();
	Sample(s.measuring && !s.comparison.running());
	if (!active)
		s.frame = 0;
}

void stats_json(JsonWriter &w, const FrameStats &f)
{
	w.field("frames", f.frames);
	w.key("average").number(f.average, 3).key("median").number(f.median, 3).key("p95").number(f.p95, 3)
		.key("p99").number(f.p99, 3).key("worst").number(f.worst, 3).key("fps").number(f.fps(), 1).key("low1").number(f.low1, 1);
}

void compare_json(JsonWriter &w, const Comparison::View &c)
{
	static constexpr std::string_view states[] = {"idle", "running", "done", "stopped"};
	w.open('{').field("state", states[c.state]).key("part");
	if (c.state == Comparison::Running) w.text(c.part ? "hidden" : "shown");
	else w.null();
	w.key("remaining").number(c.remaining, 1).key("reason");
	if (c.reason.empty()) w.null();
	else w.text(c.reason);
	for (const auto &[name, half] : {std::pair{"shown", &c.shown}, std::pair{"hidden", &c.hidden}}) {
		w.key(name);
		if (!*half) {
			w.null();
			continue;
		}
		w.open('{');
		stats_json(w, **half);
		w.close('}');
	}
	w.close('}');
}

std::string reply(const Control::Call &call, const Library &library)
{
	constexpr double MiB = 1024. * 1024;
	const auto frames = s.window.stats();
	const auto costs = Average();
	const auto memory = read_memory();
	s.peak = std::max(s.peak, memory.used);

	auto w = Control::reply_head(call.id, true);
	w.field("panel", false).field("hidden", library.hidden).field("generation", library.generation);
	w.key("seconds").number(s.window.seconds(), 2);
	stats_json(w, frames);
	w.field("hitches", s.window.hitches()).key("hitch");
	if (const auto hitch = s.window.hitch(now()))
		w.open('{').key("ms").number(hitch->ms, 1).key("ago").number(hitch->ago, 1).close('}');
	else
		w.null();
	w.key("memory");
	if (memory.budget)
		w.open('{').key("usage").number(double(memory.used) / MiB, 1).key("budget").number(double(memory.budget) / MiB, 1)
			.key("peak").number(double(s.peak) / MiB, 1).key("mods").number(double(memory.mods) / MiB, 1).close('}');
	else
		w.null();

	double total = 0;
	for (size_t i = 0; i < size_t(Stage::Count); ++i)
		if (Stage(i) != Stage::Shaders) // in the others already
			total += costs.stages[i].ms;
	w.key("mods").open('{').key("ms").number(total, 3).key("draws").number(costs.draws, 1).key("dispatches").number(costs.dispatches, 1).close('}');
	w.key("stages").open('{');
	for (size_t i = 0; i < size_t(Stage::Count); ++i)
		w.key(StageNames[i]).open('{').key("ms").number(costs.stages[i].ms, 3).key("calls").number(costs.stages[i].calls, 1).close('}');
	w.close('}');

	w.key("packs").open('[');
	size_t rows = 0;
	for (const auto &p : costs.packs)
		if (p.pack < library.packs.size() && !library.packs[p.pack].empty() && rows++ < Rows)
			w.open('{').field("index", p.pack).field("path", std::string_view(library.packs[p.pack])).key("ms").number(p.ms, 3)
				.key("draws").number(p.draws, 1).key("dispatches").number(p.dispatches, 1).close('}');
	w.close(']').key("scripts").open('[');
	rows = 0;
	for (const auto &p : costs.scripts)
		if (p.script < library.scripts.size() && !library.scripts[p.script].empty() && rows++ < Rows)
			w.open('{').field("path", std::string_view(library.scripts[p.script])).key("ms").number(p.ms, 3).key("runs").number(p.runs, 1).close('}');
	w.close(']').key("compare");
	compare_json(w, s.comparison.view(now()));
	return w.close('}').take();
}

Memory of_textures()
{
	const auto stats = Textures::GetStats();
	return {stats.used, stats.budget, stats.texture_bytes + stats.buffer_bytes};
}

}

Memory (*read_memory)() = of_textures;

std::optional<bool> Frame(bool hidden, uint32_t generation, bool (*in_front)(), void (*log)(const std::string &line))
{
	const uint64_t time = now(), last = std::exchange(s.frame, time);
	if (!last)
		return {};
	const uint64_t ns = time - last;
	std::optional<bool> hide;
	if (s.comparison.running()) {
		hide = s.comparison.frame(hidden, in_front(), generation, time, ns);
		s.asked = time; // for the result
		if (!s.comparison.running()) {
			const auto view = s.comparison.view(time);
			char line[160];
			if (view.state == Comparison::Done)
				snprintf(line, sizeof(line), "Performance comparison done shown=%.3f ms low1=%.1f hidden=%.3f ms low1=%.1f",
					view.shown->median, view.shown->low1, view.hidden->median, view.hidden->low1);
			else
				snprintf(line, sizeof(line), "Performance comparison stopped reason=%.*s", int(view.reason.size()), view.reason.data());
			log(line);
		}
	} else if (s.measuring) {
		s.window.add(time, ns);
		if (Sampling())
			EndFrame(time);
		if (time - s.asked > Patience) {
			s.measuring = false;
			s.window.clear();
		}
	}
	update();
	return hide;
}

std::string Command(const Control::Call &call, const Library &library)
{
	const auto word = call.args.empty() ? std::string_view() : std::string_view(call.args[0]);
	if (call.args.size() > 1 || (!word.empty() && word != "compare" && word != "cancel"))
		return Control::error_reply(call.id, Control::Error::Malformed);
	std::optional<bool> hide;
	if (word == "compare") {
		if (!library.in_front())
			return Control::error_reply(call.id, Control::Error::Unavailable);
		hide = s.comparison.start(library.hidden, library.generation, now());
	} else if (word == "cancel") {
		hide = s.comparison.stop("cancelled");
	}
	s.asked = now();
	s.measuring = true;
	update();
	if (hide && *hide != library.hidden)
		library.hide(*hide);
	return reply(call, {library.scripts, library.packs, library.generation, hide.value_or(library.hidden), library.in_front, library.hide});
}

}
