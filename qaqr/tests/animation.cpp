// Playback of script animation: the clocks of files, tracks, waveforms, curves
// and what a reload keeps. The cases follow EFMR, tests/animation_driver.cpp
// (MIT License, Copyright (c) 2026 QAQ-Revival).

#include "../../DirectX11/Mira/Animation.cpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace Mira;

#define CHECK(x) do { if (!(x)) { printf("animation line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {

// One script file: sections as text, variables by name.
struct Script {
	std::map<std::string, float, std::less<>> values;
	std::vector<std::string> persistent;
	std::unique_ptr<Animations> tracks = std::make_unique<Animations>();
	std::string source = "Mods\\a\\motion.ini";

	float *resolve(std::string_view name, bool output, std::string &error)
	{
		if (output && std::find(persistent.begin(), persistent.end(), name) != persistent.end()) {
			error = "persistent";
			return nullptr;
		}
		const auto found = values.find(name);
		return found == values.end() ? nullptr : &found->second;
	}

	std::string add(const char *kind, const char *name, std::string_view text)
	{
		std::vector<Animations::Line> lines;
		while (!text.empty()) {
			const auto end = text.find('\n');
			const auto line = text.substr(0, end);
			text.remove_prefix(end == text.npos ? text.size() : end + 1);
			const auto eq = line.find('=');
			lines.emplace_back(line.substr(0, eq), line.substr(eq + 1));
		}
		const auto find = [this](std::string_view name, bool output, std::string &error) { return resolve(name, output, error); };
		if (!strcmp(kind, "motion"))
			return tracks->add_motion_clock(lines, find);
		return !strcmp(kind, "curve") ? tracks->add_curve(lines, find) : tracks->add_track(source, name, lines, find);
	}

	// As a reload does: the same sections again, with the old tracks.
	std::unique_ptr<Animations> reload()
	{
		return std::exchange(tracks, std::make_unique<Animations>());
	}
};

int untouched_clock()
{
	Animations a;
	const auto *clock = a.script_clock("Mods\\a.ini", "a.ini");
	a.finish(nullptr);
	CHECK(a.tracks().size() == 1 && a.tracks()[0].active && !a.tracks()[0].driven);
	// The value goes through unchanged, whatever its bits.
	for (const float engine : {0.f, 1e-45f, 16777217.f, 12345.678f, -0.f, 3.4e38f}) {
		const float seen = ScriptTime(clock, engine), number = ScriptFrame(clock, engine), none = ScriptTime(nullptr, engine);
		CHECK(!memcmp(&seen, &engine, 4) && !memcmp(&number, &engine, 4) && !memcmp(&none, &engine, 4));
		a.observe(5);
		a.tick(engine > 0 ? engine : 0);
	}
	CHECK(a.play(0) && a.speed(0, 1) && !clock->own); // nothing to change
	return 0;
}

int file_clock()
{
	Animations a;
	const auto *clock = a.script_clock("Mods\\a.ini", "a.ini"), *other = a.script_clock("Mods\\b.ini", "b.ini");
	a.finish(nullptr);
	a.observe(99); a.tick(10);
	a.observe(100);
	CHECK(a.pause(0));
	a.tick(10.5);
	// It holds what the last draws have seen, and only this file does.
	CHECK(ScriptTime(clock, 10.5f) == 10 && ScriptFrame(clock, 101) == 100 && a.tracks()[0].paused);
	CHECK(ScriptTime(other, 10.5f) == 10.5f && ScriptFrame(other, 101) == 101);
	CHECK(a.play(0) && !a.tracks()[0].paused);
	a.tick(11.5);
	CHECK(ScriptTime(clock, 0) == 11 && ScriptFrame(clock, 0) == 101);
	CHECK(a.speed(0, .5f));
	a.tick(12.5); a.tick(13.5);
	CHECK(ScriptTime(clock, 0) == 12 && ScriptFrame(clock, 0) == 102); // whole frames, the fraction is kept
	CHECK(a.speed(0, 4));
	a.tick(14);
	CHECK(ScriptTime(clock, 0) == 14 && ScriptFrame(clock, 0) == 106);
	CHECK(!a.speed(0, .09f) && !a.speed(0, 4.01f) && !a.speed(0, NAN) && !a.speed(2, 1));
	CHECK(!a.stop(0) && !a.pause(2) && !a.play(2) && !a.stop(2));

	// A reload keeps this clock, does not advance it and leaves the other alone.
	Animations next;
	const auto *again = next.script_clock("Mods\\b.ini", "b.ini"), *kept = next.script_clock("Mods\\a.ini", "a.ini");
	next.finish(&a);
	CHECK(kept->own && kept->time == 14 && kept->frame == 106 && !again->own && next.tracks()[1].speed == 4);
	next.observe(300); next.tick(60);
	CHECK(kept->time == 14);
	next.tick(60.25);
	CHECK(kept->time == 15);
	return 0;
}

int sections()
{
	Script s;
	s.values = {{"$t", 0.f}, {"$p", 0.f}, {"$w", 0.f}, {"$saved", 0.f}, {"$x", 0.f}, {"$a", 0.f}, {"$b", 0.f}};
	s.persistent = {"$saved"};
	for (const char *bad : {"duration=0\nvalue=$w", "duration=nan\nvalue=$w", "base_frequency=-1\nvalue=$w", "base_frequency=11\nvalue=$w",
	     "duration=1\nbase_frequency=2\nvalue=$w", "playback=once\nvalue=$w", "duration=1\nwaveform=sine\nphase=$w",
	     "duration=1\nvalue=$t\nbaseline=$t", "duration=1\nvalue=$t\nplayback=other", "duration=1\nphase=$p\nvalue=$p",
	     "duration=1\nvalue=$saved", "duration=1\nvalue=$missing", "duration=1\nvalue=$t\nvalue=$w", "duration=1\nvalue=",
	     "duration=1\nvalue=$t\nrange=1", "duration=1\nvalue=$t\nspeed_multiplier=11", "duration=1", "name=Only", "group=g\ntime=$t",
	     "time=$t\ncolour=red", "time=t", "time=$\\other\\t", "time=$t+1"})
		if (s.add("animation", "bad", bad).empty()) {
			printf("animation accepts: %s\n", bad);
			return 1;
		}
	for (const char *bad : {"source=$x\ntarget=$w\nsamples=1,nan,2", "source=$x\nframe=0,$a\nframe=1,$b",
	     "source=$x\ntarget=$w\nframe=1,2\nframe=0,3", "source=$x\nframe=0,neutral\nframe=1,$x", "source=$x\nframe=0,neutral\nframe=1,$p\nframe=2,$p",
	     "source=$x\ntarget=$w\nsamples=1", "source=$x\ntarget=$a\nsamples=1,2\nframe=0,3", "target=$a\nsamples=1,2",
	     "source=$x\nframe=0,neutral\nframe=1,neutral", "source=$x\nneutral=0\nframe=0,neutral\nframe=1,$a", "source=$x\ntarget=$saved\nsamples=0,1",
	     "source=$x\ntarget=$a\nframe=0,1\nframe=1,$b", "source=$x\navailable_when=$a\ntarget=$a\nsamples=0,1"})
		if (s.add("curve", "", bad).empty()) {
			printf("curve accepts: %s\n", bad);
			return 1;
		}
	// None of the refused sections keeps an output.
	CHECK(s.tracks->tracks().empty() && s.add("animation", "one", "time=$t\nframe=$p").empty());
	CHECK(!s.add("animation", "one", "time=$w").empty()); // the same name
	CHECK(!s.add("animation", "two", "time=$p").empty()); // the same output
	// Curves cannot be chained, in either order.
	CHECK(s.add("curve", "", "source=$x\ntarget=$a\nsamples=0,1").empty() && s.add("curve", "", "source=$a\ntarget=$b\nsamples=0,1").empty());
	CHECK(s.tracks->finish(nullptr) == 1);
	return 0;
}

constexpr const char *once_track = "name=Move\nplayback=once\ndefault_playing=false\nduration=2\nactive=$active\ntime=$t\n"
	"phase=$phase\nfinished=$done\nrange=10,30\nvalue=$out\nbaseline=$amount";

int driver()
{
	Script s;
	s.values = {{"$active", 9.f}, {"$t", 9.f}, {"$phase", 9.f}, {"$done", 9.f}, {"$out", 9.f}, {"$amount", 20.f}, {"$glow", 9.f}};
	s.persistent = {"$amount"};
	auto &v = s.values;
	const auto load = [&] {
		return s.add("animation", "move", once_track).empty() && s.add("curve", "", "source=$phase\ntarget=$glow\nsamples=0,1,0.5").empty();
	};
	CHECK(load() && !s.tracks->finish(nullptr));
	s.tracks->publish();
	CHECK(v["$out"] == 20 && !v["$active"] && !v["$done"] && s.tracks->tracks()[0].stopped);
	CHECK(!s.tracks->pause(0) && s.tracks->play(0) && v["$active"] == 1 && v["$out"] == 10);
	s.tracks->tick(9); s.tracks->tick(9.5);
	CHECK(v["$phase"] == .25f && v["$out"] == 15 && v["$t"] == .5f && v["$glow"] == .5f);
	CHECK(s.tracks->pause(0));
	s.tracks->tick(20);
	CHECK(v["$phase"] == .25f && s.tracks->speed(0, 2) && s.tracks->play(0));
	s.tracks->tick(20.25);
	CHECK(v["$phase"] == .5f && v["$glow"] == 1);
	s.tracks->tick(22);
	CHECK(v["$phase"] == 1 && v["$done"] == 1 && v["$glow"] == .5f && v["$out"] == 30);
	CHECK(s.tracks->tracks()[0].paused && s.tracks->tracks()[0].finished && s.tracks->tracks()[0].driven);
	// F10 keeps the finished state and the speed.
	auto old = s.reload();
	CHECK(load());
	s.tracks->finish(old.get());
	old.reset();
	for (auto &[name, value] : v)
		if (name != "$amount")
			value = 0;
	s.tracks->publish();
	s.tracks->tick(60);
	CHECK(v["$out"] == 30 && v["$done"] == 1 && s.tracks->tracks()[0].speed == 2);
	CHECK(s.tracks->play(0) && !v["$done"] && v["$phase"] == 0);
	s.tracks->tick(61); s.tracks->tick(61.25);
	CHECK(v["$out"] == 15);
	CHECK(s.tracks->stop(0) && v["$out"] == 20 && !v["$active"] && !v["$glow"]);
	v["$amount"] = 21; // the baseline is read again every frame
	s.tracks->tick(62);
	CHECK(v["$out"] == 21);
	return 0;
}

int waveforms()
{
	Script s;
	s.values = {{"$return", 0.f}, {"$manual", 8.f}, {"$pulse", 0.f}, {"$switch", 0.f}, {"$noise", 0.f}, {"$bounce", 0.f}, {"$fixed", 5.f}, {"$ramp", 0.f}};
	auto &v = s.values;
	CHECK(s.add("animation", "release", "duration=2\nplayback=release\nvalue=$return\nbaseline=$manual").empty());
	CHECK(s.add("animation", "sine", "base_frequency=0.5\nwaveform=sine\nvalue=$pulse").empty());
	CHECK(s.add("animation", "step", "base_frequency=0.5\nwaveform=step\nvalue=$switch").empty());
	CHECK(s.add("animation", "jitter", "base_frequency=0.5\nwaveform=jitter\nvalue=$noise").empty());
	CHECK(s.add("animation", "bounce", "base_frequency=0.5\nwaveform=pingpong\nvalue=$bounce").empty());
	CHECK(s.add("animation", "ramp", "base_frequency=0.5\nvalue=$ramp\nrange=-1,1").empty());
	CHECK(s.add("animation", "fixed", "base_frequency=0\nphase=$fixed").empty());
	s.tracks->finish(nullptr);
	s.tracks->tick(0); s.tracks->tick(.5);
	CHECK(v["$pulse"] == .5f && v["$bounce"] == .5f && !v["$switch"] && v["$return"] == .25f && v["$ramp"] == -.5f);
	const float noise = v["$noise"];
	CHECK(noise >= 0 && noise < 1);
	s.tracks->tick(1);
	CHECK(v["$switch"] == 1 && v["$pulse"] == 1 && v["$bounce"] == 1 && v["$ramp"] == 0);
	s.tracks->tick(64000.5); // many cycles in one step
	CHECK(v["$return"] == 8 && s.tracks->tracks()[0].stopped && !v["$fixed"]);
	CHECK(v["$noise"] == noise && v["$pulse"] == .5f);
	return 0;
}

int groups()
{
	Script s;
	s.values = {{"$idle", 9.f}, {"$idle_t", 0.f}, {"$stretch", 9.f}, {"$stretch_t", 0.f}, {"$hair", 0.f}};
	auto &v = s.values;
	const auto load = [&](bool idle) {
		return (!idle || s.add("animation", "idle", "name=Idle\ngroup=Example.Body\nactive=$idle\ntime=$idle_t").empty()) &&
			s.add("animation", "stretch", "name=Stretch\ngroup=example.body\nactive=$stretch\ntime=$stretch_t").empty() &&
			s.add("animation", "hair", "time=$hair").empty();
	};
	CHECK(load(true));
	s.tracks->finish(nullptr);
	s.tracks->tick(5);
	CHECK(v["$idle"] == 1 && !v["$stretch"] && !v["$idle_t"]);
	s.tracks->tick(6);
	CHECK(v["$idle_t"] == 1 && v["$hair"] == 1 && !v["$stretch_t"] && !s.tracks->pause(1));
	CHECK(s.tracks->play(1) && !v["$idle"] && v["$stretch"] == 1 && s.tracks->tracks()[2].active);
	s.tracks->tick(7);
	CHECK(v["$idle_t"] == 1 && v["$stretch_t"] == 1 && v["$hair"] == 2);
	auto old = s.reload();
	CHECK(load(true));
	s.tracks->finish(old.get());
	CHECK(!s.tracks->tracks()[0].active && s.tracks->tracks()[1].active && s.tracks->tracks()[1].seconds == 1);
	// When the selected member is gone the first of the rest starts active.
	s.tracks->play(0);
	old = s.reload();
	CHECK(load(false));
	s.tracks->finish(old.get());
	CHECK(s.tracks->tracks()[0].name == "Stretch" && s.tracks->tracks()[0].active);
	return 0;
}

int curves()
{
	Script s;
	s.values = {{"$level", 0.f}, {"$enabled", 1.f}, {"$small", 9.f}, {"$large", 9.f}, {"$wide", 9.f}, {"$plain", 9.f}};
	auto &v = s.values;
	CHECK(s.add("curve", "", "source=$level\navailable_when=$enabled\nframe=0,$small\nframe=250,neutral\nframe=500,$large\nframe=1000,$wide").empty());
	CHECK(s.add("curve", "", "source=$level\ntarget=$plain\nframe=0,2\nframe=10,4\nframe=1000,4").empty());
	CHECK(!s.tracks->finish(nullptr) && s.tracks->tracks().empty());
	const auto weights = [&](float level, float small, float large, float wide) {
		v["$level"] = level;
		s.tracks->sample();
		return v["$small"] == small && v["$large"] == large && v["$wide"] == wide;
	};
	CHECK(weights(0, 1, 0, 0) && v["$plain"] == 2);
	CHECK(weights(5, 245 / 250.f, 0, 0) && v["$plain"] == 3);
	CHECK(weights(125, .5f, 0, 0) && v["$plain"] == 4);
	CHECK(weights(250, 0, 0, 0) && weights(500, 0, 1, 0) && weights(750, 0, .5f, .5f));
	CHECK(weights(1000, 0, 0, 1) && weights(1e9f, 0, 0, 1) && weights(-5, 1, 0, 0) && weights(NAN, 0, 0, 0));
	v["$enabled"] = 0; // not available counts as neutral and leaves the slider alone
	CHECK(weights(750, 0, 0, 0) && v["$level"] == 750);
	return 0;
}

int motion_clocks()
{
	Script s;
	s.values = {{"$on", 9.f}, {"$dance", 9.f}, {"$progress", 9.f}, {"$mine", 9.f}, {"$lit", 9.f}, {"$kept", 9.f}, {"$p", 9.f}};
	s.persistent = {"$kept"};
	auto &v = s.values;
	CHECK(s.add("motion", "", "set=My Dance\nactive=$on\ntime=$dance\nphase=$progress").empty());
	CHECK(s.add("motion", "", "active=$mine").empty());
	CHECK(s.add("motion", "", "set=x") == "needs active, time or phase");
	CHECK(s.add("motion", "", "time=$kept") == "persistent" && s.add("motion", "", "time=$dance") == "an output already has a writer");
	CHECK(s.add("motion", "", "time=$p\nspeed=2") == "unknown setting speed" && s.add("motion", "", "time=$p\ntime=$p") == "missing or duplicate setting time");
	CHECK(s.add("motion", "", "time=$p + 1") == "expected a variable of this file, not $p + 1");
	CHECK(s.add("curve", "", "source=$progress\ntarget=$lit\nsamples=0,2,4").empty() && !s.tracks->finish(nullptr));
	CHECK(s.tracks->watches_motion() && !Animations().watches_motion());
	const auto at = [&](const Performed &now) {
		s.tracks->perform(now);
		s.tracks->tick(0);
		return std::array{v["$on"], v["$dance"], v["$progress"], v["$mine"], v["$lit"]};
	};
	CHECK((at({}) == std::array{0.f, 0.f, 0.f, 0.f, 0.f}));
	CHECK((at({true, 5, 20, "MY dance"}) == std::array{1.f, 5.f, .25f, 1.f, 1.f}));
	// The values hold over a reload of [Constants], which sets them to what the script says.
	v["$dance"] = v["$on"] = 0;
	s.tracks->publish();
	CHECK(v["$dance"] == 5 && v["$on"] == 1);
	CHECK((at({true, 5, 20, "Another"}) == std::array{0.f, 0.f, 0.f, 1.f, 0.f}));
	CHECK((at({true, 30, 20, "my dance"}) == std::array{1.f, 30.f, 1.f, 1.f, 4.f}) && (at({true, 3, 0, "my dance"}) == std::array{1.f, 3.f, 0.f, 1.f, 0.f}));
	CHECK((at({}) == std::array{0.f, 0.f, 0.f, 0.f, 0.f}));
	return 0;
}

int playing()
{
	Script s;
	s.values = {{"$moving", 9.f}, {"$done", 9.f}};
	auto &v = s.values;
	CHECK(s.add("track", "Once", "duration=2\nplayback=once\nplaying=$moving\nfinished=$done").empty() && !s.tracks->finish(nullptr));
	s.tracks->tick(1);
	CHECK(v["$moving"] == 1 && v["$done"] == 0);
	s.tracks->pause(0);
	s.tracks->tick(2);
	CHECK(v["$moving"] == 0);
	s.tracks->play(0);
	s.tracks->tick(3);
	CHECK(v["$moving"] == 1);
	s.tracks->tick(9);
	CHECK(v["$moving"] == 0 && v["$done"] == 1);
	s.tracks->play(0);
	CHECK(v["$moving"] == 1);
	s.tracks->stop(0);
	CHECK(v["$moving"] == 0);
	return 0;
}

}

int main()
{
	return untouched_clock() || file_clock() || sections() || driver() || waveforms() || groups() || curves() || motion_clocks() || playing();
}
