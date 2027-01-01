// The rules of the file follow EFMR, src/script/options.cpp (MIT License,
// Copyright (c) 2026 QAQ-Revival).

#include "Options.h"

#include <algorithm>
#include <charconv>
#include <set>

namespace Mira {
namespace {

constexpr size_t MaxFile = 65536;

std::string_view trimmed(std::string_view s)
{
	const auto first = s.find_first_not_of(" \t\r");
	return first == s.npos ? std::string_view() : s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

std::string lower(std::string_view s)
{
	std::string out(s);
	for (char &c : out)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	return out;
}

// Calls line(number, section, key, value) for each setting and section(name)
// for each header, both until one returns false.
template <class Section, class Line> bool each_line(std::string_view text, Section &&section, Line &&line)
{
	if (text.starts_with("\xef\xbb\xbf"))
		text.remove_prefix(3);
	for (unsigned number = 1; !text.empty(); ++number) {
		const auto end = text.find('\n');
		const auto raw = trimmed(text.substr(0, end));
		text.remove_prefix(end == text.npos ? text.size() : end + 1);
		if (raw.empty() || raw.front() == ';' || raw.front() == '#')
			continue;
		if (raw.front() == '[') {
			const auto close = raw.find(']');
			if (!section(number, close == raw.npos ? std::string_view() : trimmed(raw.substr(1, close - 1))))
				return false;
			continue;
		}
		const auto eq = raw.find('=');
		const auto key = trimmed(raw.substr(0, eq));
		if (!line(number, lower(key), eq == raw.npos ? std::string_view() : trimmed(raw.substr(eq + 1))))
			return false;
	}
	return true;
}

bool modifier(std::string_view token) { return token == "ctrl" || token == "control" || token == "shift" || token == "alt" || token == "menu"; }

// The chord of a setting, or nothing. One without modifiers needs them up, as
// the runtime's own keys in d3dx.ini do.
std::string chord(std::string_view value, const KeyCheck &known)
{
	auto plain = plain_chord(value);
	const auto keys = pressed_keys(plain);
	if (keys.empty() || !std::all_of(keys.begin(), keys.end(), known))
		return {};
	if (std::all_of(keys.begin(), keys.end(), modifier))
		return {};
	const bool bare = std::none_of(keys.begin(), keys.end(), modifier);
	return bare && plain.find("no_") == plain.npos ? "no_modifiers " + plain : plain;
}

std::string at_line(unsigned number, std::string_view what)
{
	return "line " + std::to_string(number) + ": " + std::string(what);
}

}

std::string plain_chord(std::string_view text)
{
	const auto raw = lower(text);
	std::string out;
	for (size_t at = 0; at < raw.size();) {
		const auto start = raw.find_first_not_of(" \t", at);
		if (start == raw.npos)
			break;
		at = std::min(raw.find_first_of(" \t", start), raw.size());
		std::string_view token(raw.data() + start, at - start);
		if (!out.empty())
			out += ' ';
		if (token.starts_with("no_vk_")) {
			out += "no_";
			token.remove_prefix(6);
		} else if (token.starts_with("vk_")) {
			token.remove_prefix(3);
		}
		out += token;
	}
	return out;
}

std::vector<std::string> pressed_keys(std::string_view chord)
{
	std::vector<std::string> out;
	while (!chord.empty()) {
		const auto end = chord.find(' ');
		const auto token = chord.substr(0, end);
		if (!token.empty() && !token.starts_with("no_"))
			out.emplace_back(token);
		chord.remove_prefix(end == chord.npos ? chord.size() : end + 1);
	}
	return out;
}

std::string read_options(std::string_view text, const KeyCheck &known, Options &out, std::vector<std::string> &unknown)
{
	if (text.size() > MaxFile || text.find('\0') != text.npos)
		return "not a text file of at most 64 KiB";
	Options read;
	std::string error;
	std::set<std::string> seen;
	bool ours = false;
	each_line(text, [&](unsigned, std::string_view name) {
		ours = lower(name) == "mira";
		return true;
	}, [&](unsigned number, const std::string &key, std::string_view value) {
		if (!ours)
			return true;
		if (value.empty() || !seen.insert(key).second) {
			error = at_line(number, "missing or repeated setting");
			return false;
		}
		const auto text = lower(value);
		if (auto *name = key == "mods_key" ? &read.mods_key : key == "reload_key" ? &read.reload_key : nullptr) {
			if (text == "off")
				return true;
			*name = chord(value, known);
			if (name->empty())
				error = at_line(number, "unknown key");
			return error.empty();
		}
		auto *option = key == "control_pipe" ? &read.control_pipe : key == "menu_only" ? &read.menu_only : nullptr;
		if (!option) {
			unknown.push_back(key);
			return true;
		}
		if (text != "on" && text != "off")
			error = at_line(number, "expected on or off");
		*option = text == "on";
		return error.empty();
	});
	if (error.empty())
		out = read;
	return error;
}

std::vector<Bind> read_binds(std::string_view text, const KeyCheck &known, std::vector<std::string> &errors)
{
	struct Entry { Bind bind; unsigned line; std::string action, speed, error; bool other = false; };
	std::vector<Entry> entries;
	if (text.size() > MaxFile || text.find('\0') != text.npos) {
		errors.push_back("not a text file of at most 64 KiB");
		return {};
	}
	each_line(text, [&](unsigned number, std::string_view name) {
		auto &entry = entries.emplace_back();
		entry.line = number;
		const auto low = lower(name);
		if (low.starts_with("bind")) entry.bind.name = low.substr(4);
		else entry.error = "expected [Bind...]";
		return true;
	}, [&](unsigned number, const std::string &key, std::string_view value) {
		if (entries.empty()) {
			errors.push_back(at_line(number, "setting before the first section"));
			return true;
		}
		auto &entry = entries.back();
		auto &b = entry.bind;
		auto *field = key == "key" ? &b.key : key == "file" ? &b.file : key == "track" ? &b.track :
			key == "section" ? &b.section : key == "action" ? &entry.action : key == "speed" ? &entry.speed : nullptr;
		if (!field) entry.error = "unknown setting " + key;
		else if (value.empty() || !field->empty()) entry.error = "missing or repeated " + key;
		else field->assign(value);
		return true;
	});

	std::vector<Bind> out;
	for (auto &entry : entries) {
		auto &b = entry.bind;
		auto fail = [&](std::string_view what) {
			if (entry.error.empty())
				entry.error = what;
		};
		b.key = chord(b.key, known);
		if (b.key.empty())
			fail("needs a known key");
		b.file = lower(b.file);
		std::replace(b.file.begin(), b.file.end(), '/', '\\');
		if (b.file.empty())
			fail("needs the file of the script");
		b.section = lower(b.section);
		if (!b.section.empty() && !b.track.empty())
			fail("takes either track or section");
		const auto action = lower(entry.action);
		if (!b.section.empty()) {
			if (action.empty() || action == "press") b.action = Bind::Press;
			else if (action == "back") b.action = Bind::Back;
			else fail("a section takes action press or back");
		} else if (action.empty() || action == "toggle") b.action = entry.speed.empty() ? Bind::Toggle : Bind::Speed;
		else if (action == "play") b.action = Bind::Play;
		else if (action == "pause") b.action = Bind::Pause;
		else if (action == "stop") b.action = Bind::Stop;
		else if (action == "speed") b.action = Bind::Speed;
		else fail("a track takes action toggle, play, pause, stop or speed");
		if (b.action == Bind::Speed) {
			const auto end = entry.speed.data() + entry.speed.size();
			const auto result = std::from_chars(entry.speed.data(), end, b.speed);
			if (result.ec != std::errc{} || result.ptr != end || !(b.speed >= .1f && b.speed <= 4.f))
				fail("speed must be 0.1 to 4");
		} else if (!entry.speed.empty()) {
			fail("speed goes with action speed");
		}
		if (entry.error.empty()) out.push_back(std::move(b));
		else errors.push_back(at_line(entry.line, entry.error));
	}
	return out;
}

}
