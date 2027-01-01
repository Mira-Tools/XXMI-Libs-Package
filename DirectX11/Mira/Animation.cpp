// Adapted from EFMR, src/script/animation.cpp and animation_driver.cpp (MIT
// License, Copyright (c) 2026 QAQ-Revival).

#include "Animation.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>

namespace Mira {
namespace {

struct Fault { std::string what; };

std::string_view trimmed(std::string_view s)
{
	const auto first = s.find_first_not_of(" \t");
	return first == s.npos ? std::string_view() : s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

std::vector<std::string_view> split(std::string_view s)
{
	std::vector<std::string_view> out;
	for (;;) {
		const auto comma = s.find(',');
		out.push_back(trimmed(s.substr(0, comma)));
		if (comma == s.npos)
			return out;
		s.remove_prefix(comma + 1);
	}
}

std::string lower(std::string_view s)
{
	std::string out(s);
	for (char &c : out)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	return out;
}

float scalar(std::string_view s)
{
	float value = 0;
	const auto end = s.data() + s.size();
	const auto result = std::from_chars(s.data(), end, value);
	if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(value))
		throw Fault{"invalid number " + std::string(s)};
	return value;
}

void output(float *target, float value)
{
	if (target)
		*target = value;
}

// The setting's variable. A name that belongs to another file or that is an
// expression is refused, because the outputs are written every frame.
float *variable(std::string_view value, bool write, const Animations::Resolve &resolve)
{
	if (value.size() < 2 || value[0] != '$' || value.find_first_of("\\ \t!+-*/%<>|&^=,()[]~") != value.npos)
		throw Fault{"expected a variable of this file, not " + std::string(value)};
	std::string error;
	float *found = resolve(lower(value), write, error);
	if (!found)
		throw Fault{error.empty() ? "unknown variable " + std::string(value) : error};
	return found;
}

}

// The endpoint belongs to a completed once track. Loop tracks only reach [0,1).
// The phase is quantized before computing jitter so that reloads agree.
double Animations::waveform(Driver::Wave wave, double phase)
{
	switch (wave) {
	case Driver::Pingpong: return 1 - std::abs(2 * phase - 1);
	case Driver::Sine: return (1 - std::cos(2 * std::numbers::pi * phase)) * .5;
	case Driver::Step: return phase >= .5;
	case Driver::Jitter: {
		const double cell = std::min(63., std::floor(phase * 64));
		const double sample = 43758.5453 * std::sin(12.9898 * cell);
		return sample - std::floor(sample);
	}
	case Driver::Sawtooth: return phase;
	}
	return 0;
}

void Animations::halt(Track &track)
{
	track.stopped = track.paused = true;
	track.finished = false;
	track.seconds = track.frame = 0;
}

void Animations::advance(Track &track, const Driver &driver, double elapsed)
{
	if (!driver.duration || !track.speed || !std::isfinite(elapsed))
		return;
	const double duration = driver.duration, step = elapsed * track.speed;
	track.frame += track.speed;
	if (step < duration - track.seconds) {
		track.seconds += step;
	} else if (driver.playback == Driver::Loop) {
		track.seconds = std::fmod(track.seconds + std::fmod(step, duration), duration);
	} else if (driver.playback == Driver::Once) {
		track.seconds = duration;
		track.finished = track.paused = true;
	} else {
		halt(track);
	}
}

// Every output has one writer. Takes all of them or none.
bool Animations::claim(std::span<float *const> outputs)
{
	std::vector<const float *> taken;
	for (const float *target : outputs) {
		if (!target)
			continue;
		if (!written.insert(target).second) {
			for (const float *other : taken)
				written.erase(other);
			return false;
		}
		taken.push_back(target);
	}
	return true;
}

const ScriptClock *Animations::script_clock(std::string source, std::string name, uint32_t script)
{
	auto &row = rows.emplace_back();
	row.source = std::move(source);
	row.name = std::move(name);
	row.script = script;
	auto &clock = clocks.emplace_back();
	clock.script = &scripts.emplace_back();
	return clock.script;
}

std::string Animations::add_track(std::string source, std::string name, std::span<const Line> lines, const Resolve &resolve, uint32_t script) try
{
	Track row;
	Clock clock;
	auto &driver = clock.driver;
	std::unordered_set<std::string> keys;
	row.source = std::move(source);
	row.name = std::move(name);
	row.script = script;
	for (const auto &[key, value] : lines) {
		if (value.empty() || !keys.insert(key).second)
			throw Fault{"missing or duplicate setting " + key};
		if (key == "name") row.name = value;
		else if (key == "group") row.group = lower(value);
		else if (key == "time") clock.seconds = variable(value, true, resolve);
		else if (key == "frame") clock.frame = variable(value, true, resolve);
		else if (key == "active") clock.active = variable(value, true, resolve);
		else {
			row.driven = true;
			const auto text = lower(value);
			if (key == "duration") {
				driver.duration = scalar(value);
				if (driver.duration <= 0)
					throw Fault{"duration must be positive"};
			} else if (key == "base_frequency") {
				const double hz = scalar(value);
				if (hz < 0 || hz > 10)
					throw Fault{"base_frequency must be 0 to 10"};
				driver.duration = hz ? 1 / hz : 0;
			} else if (key == "speed_multiplier") {
				row.speed = scalar(value);
				if (row.speed < 0 || row.speed > 10)
					throw Fault{"speed_multiplier must be 0 to 10"};
			} else if (key == "default_playing") {
				if (text == "false" || text == "0") row.stopped = row.paused = true;
				else if (text != "true" && text != "1") throw Fault{"default_playing must be true or false"};
			} else if (key == "playback") {
				if (text == "loop") driver.playback = Driver::Loop;
				else if (text == "once") driver.playback = Driver::Once;
				else if (text == "release") driver.playback = Driver::Release;
				else throw Fault{"unknown playback " + value};
			} else if (key == "waveform") {
				if (text == "sawtooth") driver.wave = Driver::Sawtooth;
				else if (text == "pingpong") driver.wave = Driver::Pingpong;
				else if (text == "sine") driver.wave = Driver::Sine;
				else if (text == "step") driver.wave = Driver::Step;
				else if (text == "jitter") driver.wave = Driver::Jitter;
				else throw Fault{"unknown waveform " + value};
			} else if (key == "range") {
				const auto bounds = split(value);
				if (bounds.size() != 2)
					throw Fault{"range needs two numbers"};
				driver.low = scalar(bounds[0]);
				driver.high = scalar(bounds[1]);
			} else if (key == "baseline") driver.baseline = variable(value, false, resolve);
			else if (key == "phase") driver.phase = variable(value, true, resolve);
			else if (key == "value") driver.value = variable(value, true, resolve);
			else if (key == "finished") driver.finished = variable(value, true, resolve);
			else if (key == "playing") driver.playing = variable(value, true, resolve);
			else throw Fault{"unknown setting " + key};
		}
	}
	if (row.driven) {
		if (keys.contains("duration") == keys.contains("base_frequency"))
			throw Fault{"needs either duration or base_frequency"};
		if (!driver.value && (driver.baseline || keys.contains("range") || keys.contains("waveform")))
			throw Fault{"baseline, range and waveform need value"};
		if (!driver.phase && !driver.value && !driver.finished && !driver.playing && !clock.seconds && !clock.frame)
			throw Fault{"nothing to write to"};
	} else if (!clock.seconds && !clock.frame) {
		throw Fault{"needs time or frame"};
	}
	if (!row.group.empty() && !clock.active)
		throw Fault{"group needs active"};
	for (const auto &other : rows) {
		if (other.source == row.source && other.name == row.name)
			throw Fault{"another track of this file is called " + row.name};
		if (!row.group.empty() && row.group == other.group)
			row.active = false;
	}
	float *const outputs[]{clock.seconds, clock.frame, clock.active, driver.phase, driver.value, driver.finished, driver.playing};
	if (driver.baseline && std::find(std::begin(outputs), std::end(outputs), driver.baseline) != std::end(outputs))
		throw Fault{"baseline must not be an output"};
	if (!claim(outputs))
		throw Fault{"an output already has a writer"};
	rows.push_back(std::move(row));
	clocks.push_back(clock);
	return {};
} catch (const Fault &fault) {
	return fault.what;
}

std::string Animations::add_curve(std::span<const Line> lines, const Resolve &resolve, uint32_t script) try
{
	Curve curve;
	curve.script = script;
	bool neutral = false;
	std::unordered_set<std::string> keys;
	for (const auto &[key, value] : lines) {
		if (value.empty() || (key != "frame" && !keys.insert(key).second))
			throw Fault{"missing or duplicate setting " + key};
		if (key == "source") curve.source = variable(value, false, resolve);
		else if (key == "available_when") curve.available = variable(value, false, resolve);
		else if (key == "target") curve.target = variable(value, true, resolve);
		else if (key == "neutral") {
			if (neutral)
				throw Fault{"duplicate neutral coordinate"};
			curve.neutral = scalar(value);
		} else if (key == "samples") {
			const auto values = split(value);
			if (!curve.points.empty() || values.size() < 2 || values.size() > 65536)
				throw Fault{"samples needs 2 to 65536 numbers and no frame"};
			curve.points.reserve(values.size());
			for (size_t i = 0; i < values.size(); ++i)
				curve.points.push_back({float(i) / float(values.size() - 1), scalar(values[i])});
		} else if (key == "frame") {
			const auto args = split(value);
			if (keys.contains("samples") || args.size() != 2 || curve.points.size() >= 64)
				throw Fault{"frame needs a coordinate and a value, at most 64 times and without samples"};
			Curve::Point point{scalar(args[0])};
			if (!curve.points.empty() && !(curve.points.back().coordinate < point.coordinate))
				throw Fault{"frame coordinates must increase"};
			if (lower(args[1]) == "neutral") {
				if (neutral || keys.contains("neutral"))
					throw Fault{"duplicate neutral coordinate"};
				neutral = true;
				curve.neutral = point.coordinate;
			} else if (args[1].starts_with('$')) {
				point.weight = variable(args[1], true, resolve);
			} else {
				point.value = scalar(args[1]);
			}
			curve.points.push_back(point);
		} else {
			throw Fault{"unknown setting " + key};
		}
	}
	if (!curve.source || curve.points.size() < 2)
		throw Fault{"needs source and samples or frames"};
	std::vector<float *> outputs{curve.target};
	for (const auto &point : curve.points)
		if (point.weight)
			outputs.push_back(point.weight);
	if (curve.target) {
		if (neutral || outputs.size() > 1)
			throw Fault{"a curve with target takes numbers only"};
	} else if (!neutral || outputs.size() != curve.points.size()) {
		// The neutral frame has no output, but the empty target counts.
		throw Fault{"needs target, or one neutral frame with a weight for every other"};
	}
	if (std::find(outputs.begin(), outputs.end(), curve.source) != outputs.end() ||
	    (curve.available && std::find(outputs.begin(), outputs.end(), curve.available) != outputs.end()))
		throw Fault{"a curve cannot read its own output"};
	if (!claim(outputs))
		throw Fault{"an output already has a writer"};
	curves.push_back(std::move(curve));
	return {};
} catch (const Fault &fault) {
	return fault.what;
}

std::string Animations::add_motion_clock(std::span<const Line> lines, const Resolve &resolve, uint32_t script) try
{
	Motion motion;
	motion.script = script;
	std::unordered_set<std::string> keys;
	for (const auto &[key, value] : lines) {
		if (value.empty() || !keys.insert(key).second)
			throw Fault{"missing or duplicate setting " + key};
		if (key == "set") motion.set = lower(value);
		else if (key == "active") motion.active = variable(value, true, resolve);
		else if (key == "time") motion.time = variable(value, true, resolve);
		else if (key == "phase") motion.phase = variable(value, true, resolve);
		else throw Fault{"unknown setting " + key};
	}
	float *const outputs[]{motion.active, motion.time, motion.phase};
	if (std::none_of(std::begin(outputs), std::end(outputs), [](const float *target) { return target; }))
		throw Fault{"needs active, time or phase"};
	if (!claim(outputs))
		throw Fault{"an output already has a writer"};
	motions.push_back(std::move(motion));
	return {};
} catch (const Fault &fault) {
	return fault.what;
}

size_t Animations::finish(const Animations *previous)
{
	// Curves run in any order, so none may wait for another.
	std::unordered_set<const float *> sampled;
	for (const auto &curve : curves) {
		if (curve.target)
			sampled.insert(curve.target);
		for (const auto &point : curve.points)
			if (point.weight)
				sampled.insert(point.weight);
	}
	const size_t dropped = std::erase_if(curves, [&](const Curve &curve) {
		return sampled.contains(curve.source) || (curve.available && sampled.contains(curve.available));
	});

	std::map<std::pair<std::string_view, std::string_view>, size_t> by_name;
	if (previous)
		for (size_t i = 0; i < previous->rows.size(); ++i)
			by_name.emplace(std::pair<std::string_view, std::string_view>{previous->rows[i].source, previous->rows[i].name}, i);
	std::map<std::string_view, size_t> selected;
	for (size_t i = 0; i < rows.size() && !by_name.empty(); ++i) {
		auto &row = rows[i];
		auto &clock = clocks[i];
		const auto found = by_name.find({row.source, row.name});
		if (found == by_name.end())
			continue;
		const auto &prior = previous->rows[found->second];
		const auto &before = previous->clocks[found->second];
		if (prior.group != row.group || prior.driven != row.driven || !before.script != !clock.script)
			continue;
		if (before.script && !before.script->own)
			continue; // it has only ever followed the engine
		if (row.driven) {
			if (before.driver.playback != clock.driver.playback)
				continue;
			row.seconds = before.driver.duration ? prior.seconds / before.driver.duration * clock.driver.duration : 0;
			row.stopped = prior.stopped;
			row.finished = prior.finished;
		} else {
			row.seconds = prior.seconds;
		}
		row.paused = prior.paused;
		row.speed = prior.speed;
		row.frame = prior.frame;
		if (clock.script)
			clock.script->own = true;
		if (prior.active && !row.group.empty())
			selected[row.group] = i;
	}
	for (size_t i = 0; i < rows.size(); ++i) {
		if (auto found = selected.find(rows[i].group); found != selected.end())
			rows[i].active = found->second == i;
		if (!clocks[i].script || clocks[i].script->own)
			ticking = true;
		if (clocks[i].script)
			publish(i); // a file can read its clock from [Constants]
	}
	if (previous) {
		last_time = previous->last_time;
		last_number = previous->last_number;
	}
	return dropped;
}

// A file whose playback changes goes on from what its last draws have seen.
void Animations::leave_engine(size_t index)
{
	auto &clock = clocks[index];
	if (!clock.script || clock.script->own)
		return;
	rows[index].seconds = last_time;
	rows[index].frame = last_number;
	clock.running = true;
	clock.script->own = true;
	ticking = true;
	publish(index);
}

bool Animations::play(size_t index)
{
	if (index >= rows.size())
		return false;
	auto &row = rows[index];
	const bool activating = !row.active;
	if (activating) {
		for (size_t i = 0; i < rows.size(); ++i) {
			if (!rows[i].active || rows[i].group != row.group)
				continue;
			rows[i].active = false;
			publish(i);
		}
		row.active = true;
	}
	if (row.finished || row.stopped) {
		row.seconds = row.frame = 0;
		row.stopped = row.finished = false;
		clocks[index].running = false;
	}
	row.paused = false;
	if (activating || row.driven) {
		publish(index);
		sample();
	}
	return true;
}

bool Animations::pause(size_t index)
{
	if (index >= rows.size() || !rows[index].active || rows[index].stopped || rows[index].finished)
		return false;
	leave_engine(index);
	rows[index].paused = true;
	return true;
}

bool Animations::stop(size_t index)
{
	if (index >= rows.size() || !rows[index].driven)
		return false;
	halt(rows[index]);
	publish(index);
	sample();
	return true;
}

bool Animations::speed(size_t index, float value)
{
	if (index >= rows.size() || !(value >= .1f && value <= 4.f))
		return false;
	if (value != 1)
		leave_engine(index);
	rows[index].speed = value;
	return true;
}

void Animations::suspend(const std::function<bool(uint32_t script)> &off)
{
	for (size_t i = 0; i < rows.size(); ++i)
		if (const bool was = std::exchange(rows[i].suspended, off(rows[i].script)); was && !rows[i].suspended) {
			clocks[i].running = false; // it goes on from where it was
			if (!clocks[i].script || clocks[i].script->own)
				publish(i);
		}
	for (auto &curve : curves)
		curve.suspended = off(curve.script);
	for (auto &motion : motions)
		motion.suspended = off(motion.script);
	sample();
}

void Animations::tick(double now)
{
	const double step = std::max(0., now - last_time);
	last_time = now;
	if (ticking) {
		for (size_t i = 0; i < rows.size(); ++i) {
			auto &row = rows[i];
			auto &clock = clocks[i];
			if ((clock.script && !clock.script->own) || row.suspended)
				continue;
			if (row.active && !row.paused && clock.running) {
				if (row.driven) {
					advance(row, clock.driver, step);
				} else {
					row.seconds += step * row.speed;
					row.frame += row.speed;
				}
			}
			clock.running = true;
			publish(i);
		}
	}
	sample();
}

void Animations::publish(const Motion &motion)
{
	if (motion.suspended)
		return;
	output(motion.active, motion.values[0]);
	output(motion.time, motion.values[1]);
	output(motion.phase, motion.values[2]);
}

void Animations::perform(const Performed &now)
{
	for (auto &motion : motions) {
		const bool on = now.on && (motion.set.empty() || motion.set == lower(now.set));
		motion.values[0] = on ? 1.f : 0.f;
		motion.values[1] = on ? float(now.time) : 0;
		motion.values[2] = on && now.length > 0 ? float(std::clamp(now.time / now.length, 0., 1.)) : 0;
		publish(motion);
	}
}

void Animations::publish()
{
	for (const auto &motion : motions)
		publish(motion);
	for (size_t i = 0; i < rows.size(); ++i)
		if (!clocks[i].script || clocks[i].script->own)
			publish(i);
	sample();
}

void Animations::publish(size_t index)
{
	const auto &row = rows[index];
	const auto &clock = clocks[index];
	if (row.suspended)
		return;
	const float seconds = float(row.seconds), frame = float(std::floor(row.frame));
	if (clock.script) {
		clock.script->time = seconds;
		clock.script->frame = frame;
		return;
	}
	const bool enabled = row.active && !row.stopped;
	output(clock.seconds, seconds);
	output(clock.frame, frame);
	output(clock.active, enabled ? 1.f : 0.f);
	if (!row.driven)
		return;
	const auto &d = clock.driver;
	const double phase = enabled && d.duration ? std::clamp(row.seconds / d.duration, 0., 1.) : 0.;
	output(d.phase, float(phase));
	output(d.finished, enabled && row.finished ? 1.f : 0.f);
	output(d.playing, enabled && !row.paused ? 1.f : 0.f);
	if (enabled)
		output(d.value, float(std::lerp(double(d.low), double(d.high), waveform(d.wave, phase))));
	else
		output(d.value, d.baseline ? *d.baseline : d.low);
}

void Animations::sample()
{
	for (const auto &curve : curves) {
		if (curve.suspended)
			continue;
		const auto &points = curve.points;
		const float raw = *curve.source;
		const bool available = !curve.available || *curve.available != 0;
		const float x = std::clamp(available && std::isfinite(raw) ? raw : curve.neutral,
			points.front().coordinate, points.back().coordinate);
		const auto right = std::lower_bound(points.begin() + 1, points.end(), x,
			[](const auto &point, float v) { return point.coordinate < v; });
		const auto &a = *(right - 1), &b = *right;
		const double t = (double(x) - a.coordinate) / (double(b.coordinate) - a.coordinate);
		if (curve.target) {
			output(curve.target, float(std::lerp(double(a.value), double(b.value), t)));
			continue;
		}
		for (const auto &point : points)
			output(point.weight, 0);
		output(a.weight, float(1 - t));
		output(b.weight, float(t));
	}
}

}
