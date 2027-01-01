// Adapted from EFMR, src/control/protocol.cpp (MIT License, Copyright (c) 2026 QAQ-Revival).

#include "ControlProtocol.h"

#include <algorithm>
#include <array>

namespace Mira::Control {
namespace {

constexpr std::array<std::string_view, 20> error_names{
	"", "malformed", "version", "too_long", "unknown_command", "not_ready", "stale", "not_found", "unsupported",
	"inactive", "unavailable", "range", "menu_disabled", "mods_hidden", "failed", "reload_failed", "too_large",
	"timeout", "closing", "required"};
constexpr std::array<std::string_view, 14> command_names{
	"status", "reload", "mods", "list", "key", "button", "slider", "set", "hotkeys", "files", "play", "pause", "speed", "stop"};
constexpr size_t MaxWords = 8; // of a command with a fixed form

bool valid_id(std::string_view id)
{
	if (id.empty() || id.size() > MaxId)
		return false;
	return std::all_of(id.begin(), id.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
	});
}

}

bool whole(std::string_view text, uint32_t &out)
{
	if (text.empty() || text.size() > 10 || (text.size() > 1 && text.front() == '0'))
		return false;
	uint64_t n = 0;
	for (char c : text) {
		if (c < '0' || c > '9')
			return false;
		n = n * 10 + uint64_t(c - '0');
	}
	if (n > UINT32_MAX)
		return false;
	out = uint32_t(n);
	return true;
}

namespace {

bool real(std::string_view text, float &out)
{
	if (text.empty() || text.size() > 32)
		return false;
	const auto end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, out, std::chars_format::general);
	return result.ec == std::errc{} && result.ptr == end && std::isfinite(out);
}

// `7=0.5`, each variable once.
bool assignments(std::span<const std::string_view> words, std::vector<Assignment> &out)
{
	for (auto word : words) {
		const auto split = word.find('=');
		Assignment next{};
		if (split == word.npos || !whole(word.substr(0, split), next.variable) || !real(word.substr(split + 1), next.value))
			return false;
		if (std::any_of(out.begin(), out.end(), [&](const auto &other) { return other.variable == next.variable; }))
			return false;
		out.push_back(next);
	}
	return !out.empty();
}

void strings(JsonWriter &w, std::span<const std::string> values)
{
	w.open('[');
	for (const auto &value : values) {
		w.text(value);
		if (w.size() > MaxReply)
			break;
	}
	w.close(']');
}

template <class T> void optional_integer(JsonWriter &w, std::string_view name, const std::optional<T> &value)
{
	w.key(name);
	if (value) w.integer(*value);
	else w.null();
}

void key_fields(JsonWriter &w, size_t index, const KeyItem &k)
{
	w.open('{').field("index", index).field("scope", std::string_view(k.scope)).field("section", std::string_view(k.section))
	 .field("type", std::string_view(k.type)).key("keys");
	strings(w, k.keys);
	w.key("back");
	strings(w, k.back);
	w.field("steps", k.steps).key("current");
	if (k.current >= 0) w.integer(k.current);
	else w.null();
	w.field("on", k.on);
}

void action_json(JsonWriter &w, const std::optional<Action> &action)
{
	static constexpr std::array<std::string_view, 4> kinds{"set", "cycle", "copy", "other"};
	if (!action) {
		w.null();
		return;
	}
	w.open('{').key("writes").open('[');
	for (const auto &write : action->writes) {
		if (w.size() > MaxReply)
			break;
		w.open('{').field("variable", std::string_view(write.variable)).field("kind", kinds[write.kind]);
		if (write.kind == Write::Set || write.kind == Write::Cycle)
			w.field("operand", write.operand);
		w.field("value", write.value).close('}');
	}
	w.close(']');
	optional_integer(w, "page", action->page);
	w.field("close", action->close).field("run", action->run).close('}');
}

bool useful(const std::optional<Action> &action)
{
	return action && (action->run || !action->writes.empty());
}

// Rolls back whole items only. The compact pass reserves the closing brackets
// before it accepts an item, including those of the empty menus array.
bool write_list(JsonWriter &w, const Snapshot &snapshot, bool compact)
{
	if (compact) {
		size_t total = 0;
		for (const auto &m : snapshot.menus)
			total += m.controls.size();
		w.field("truncated", true).field("totalKeys", snapshot.keys.size())
		 .field("totalMenus", snapshot.menus.size()).field("totalControls", total);
	}
	if (!snapshot.animations.empty()) {
		w.key("animations").open('[');
		for (size_t i = 0; i < snapshot.animations.size(); ++i) {
			const auto &track = snapshot.animations[i];
			if (track.gone)
				continue;
			const auto before = w.mark();
			w.open('{').field("index", i).field("source", std::string_view(track.source))
			 .field("name", std::string_view(track.name)).field("group", std::string_view(track.group))
			 .field("active", track.active).field("paused", track.paused).field("speed", track.speed);
			if (track.driven)
				w.field("driven", true).field("stopped", track.stopped).field("finished", track.finished);
			w.close('}');
			if (w.size() > (compact ? MaxReply / 4 : MaxReply)) {
				if (!compact)
					return false;
				w.rewind(before);
				break;
			}
		}
		w.close(']');
	}
	w.key("keys").open('[');
	for (size_t i = 0; i < snapshot.keys.size(); ++i) {
		const auto &k = snapshot.keys[i];
		if (k.gone || (compact && (k.type == "hold" || k.keys.empty())))
			continue;
		const auto before = w.mark();
		key_fields(w, i, k);
		w.key("variables").open('[');
		for (const auto &v : k.variables) {
			if (w.size() > MaxReply)
				break;
			w.open('{').field("index", v.index).field("name", std::string_view(v.name)).field("value", v.value).close('}');
		}
		w.close(']').close('}');
		if (w.size() + std::string_view("],\"menus\":[]}").size() > MaxReply) {
			if (!compact)
				return false;
			w.rewind(before);
		}
	}
	w.close(']').key("menus").open('[');
	for (size_t i = 0; i < snapshot.menus.size(); ++i) {
		const auto &m = snapshot.menus[i];
		if (compact && !m.active)
			continue;
		const auto start = w.mark();
		w.open('{').field("index", i).field("scope", std::string_view(m.scope)).field("section", std::string_view(m.section))
		 .field("active", m.active).field("open", m.open).field("page", m.page).key("controls").open('[');
		const auto empty = w.size();
		for (const auto &c : m.controls) {
			if (compact && (!c.enabled || (!c.slider && !useful(c.primary) && !useful(c.secondary))))
				continue;
			const auto before = w.mark();
			w.open('{').field("id", c.id).field("kind", c.slider ? "slider" : "button");
			optional_integer(w, "page", c.page);
			w.key("image");
			if (c.image.empty()) w.null();
			else w.text(c.image);
			w.field("enabled", c.enabled);
			if (c.slider) {
				w.field("variable", std::string_view(c.variable)).field("value", c.value)
				 .field("min", c.min).field("max", c.max);
			} else {
				w.key("primary");
				action_json(w, c.primary);
				w.key("secondary");
				action_json(w, c.secondary);
			}
			w.close('}');
			if (w.size() + 4 > MaxReply) {
				if (!compact)
					return false;
				w.rewind(before);
				if (w.size() + 90 > MaxReply) // no control fits in less
					break;
			}
		}
		if (compact && w.size() == empty) {
			w.rewind(start);
			continue;
		}
		w.close(']').close('}');
		if (w.size() + 2 > MaxReply)
			return false;
	}
	w.close(']').close('}');
	return true;
}

}

std::string_view error_name(Error error) { return error_names[size_t(error)]; }

std::string_view command_name(const Request &request)
{
	if (request.command == Command::Custom)
		return request.words.empty() ? std::string_view() : std::string_view(request.words.front());
	return command_names[size_t(request.command)];
}

Parsed parse(std::string_view message, const std::function<bool(std::string_view)> &custom)
{
	Parsed out;
	auto &r = out.request;
	auto fail = [&](Error error) { out.error = error; return out; };

	if (message.size() > MaxRequest)
		return fail(Error::TooLong);
	if (message.ends_with("\r\n")) message.remove_suffix(2);
	else if (message.ends_with('\n')) message.remove_suffix(1);

	// Printable ASCII words separated by single spaces.
	std::vector<std::string_view> words;
	size_t start = 0;
	for (size_t i = 0; i <= message.size(); ++i) {
		if (i < message.size()) {
			const auto c = uint8_t(message[i]);
			if (c != ' ' && (c < 0x21 || c > 0x7e))
				return fail(Error::Malformed);
			if (c != ' ')
				continue;
		}
		if (i == start)
			return fail(Error::Malformed);
		words.push_back(message.substr(start, i - start));
		start = i + 1;
	}
	if (words.size() >= 2 && valid_id(words[1]))
		r.id = words[1];
	if (!words[0].starts_with("xxmi/"))
		return fail(Error::Malformed);
	uint32_t version{};
	if (!whole(words[0].substr(5), version))
		return fail(Error::Malformed);
	if (version != Protocol)
		return fail(Error::Version);
	if (r.id.empty() || words.size() < 3)
		return fail(Error::Malformed);

	const auto name = words[2];
	const std::span<const std::string_view> args(words.data() + 3, words.size() - 3);
	auto option = [&](size_t at, std::string_view flag) {
		if (args.size() == at)
			return true;
		if (args.size() != at + 1 || args[at] != flag)
			return false;
		r.alternate = true;
		return true;
	};
	const bool added = custom && custom(name);
	if (words.size() > MaxWords && name != "set" && !added)
		return fail(Error::Malformed);

	const auto known = std::find(command_names.begin(), command_names.end(), name);
	if (known != command_names.end()) r.command = Command(known - command_names.begin());
	else if (added) r.command = Command::Custom;
	else return fail(Error::UnknownCommand);

	bool valid = false;
	switch (r.command) {
	case Command::Status:
	case Command::Reload:
	case Command::List:
	case Command::Hotkeys:
		valid = args.empty();
		break;
	case Command::Files:
		valid = args.size() == 2 && whole(args[0], r.generation) && whole(args[1], r.target);
		break;
	case Command::Mods:
		valid = args.size() == 1 && (args[0] == "show" || args[0] == "hide");
		r.alternate = valid && args[0] == "hide";
		break;
	case Command::Play:
	case Command::Pause:
	case Command::Stop:
		valid = args.size() == 2 && whole(args[0], r.generation) && whole(args[1], r.target);
		break;
	case Command::Speed:
		valid = args.size() == 3 && whole(args[0], r.generation) && whole(args[1], r.target) && real(args[2], r.value);
		break;
	case Command::Key:
		valid = args.size() >= 2 && whole(args[0], r.generation) && whole(args[1], r.target) && option(2, "back");
		break;
	case Command::Button:
		valid = args.size() >= 3 && whole(args[0], r.generation) && whole(args[1], r.target) &&
			whole(args[2], r.control) && option(3, "secondary");
		break;
	case Command::Slider:
		valid = args.size() == 4 && whole(args[0], r.generation) && whole(args[1], r.target) &&
			whole(args[2], r.control) && real(args[3], r.value);
		break;
	case Command::Set:
		valid = args.size() >= 2 && whole(args[0], r.generation) && assignments(args.subspan(1), r.assignments);
		break;
	case Command::Custom:
		valid = true;
		r.words.assign(words.begin() + 2, words.end());
		break;
	}
	return valid ? out : fail(Error::Malformed);
}

Error admit(const Request &request, const Status &status)
{
	if (!status.ready)
		return Error::NotReady;
	switch (request.command) {
	case Command::Files:
		return request.generation == status.generation ? Error::None : Error::Stale;
	case Command::Key:
	case Command::Button:
	case Command::Slider:
	case Command::Set:
	case Command::Play:
	case Command::Pause:
	case Command::Stop:
	case Command::Speed:
		if (request.generation != status.generation)
			return Error::Stale;
		return status.hidden ? Error::ModsHidden : Error::None;
	default:
		return Error::None;
	}
}

JsonWriter reply_head(std::string_view id, bool ok)
{
	JsonWriter w(MaxReply);
	w.open('{').field("protocol", Protocol).field("id", id).field("ok", ok);
	return w;
}

std::string error_reply(std::string_view id, Error error)
{
	return reply_head(id, false).field("error", error_name(error)).close('}').take();
}

std::string done_reply(std::string_view id) { return reply_head(id, true).close('}').take(); }

// EFMR's counts of native packages stay in the reply, so that a client reads
// both runtimes the same way. This engine has no such packages.
std::string status_reply(std::string_view id, std::string_view version, const Status &s, std::span<const std::string> features)
{
	auto w = reply_head(id, true);
	w.field("version", version).field("ready", s.ready).field("generation", s.generation)
	 .field("hidden", s.hidden).field("menuOnly", s.menuOnly).field("reloading", s.reloading)
	 .field("scripts", s.scripts).field("nativeEntries", 0).field("fallbackPacks", 0)
	 .field("failures", s.failures).key("features");
	strings(w, features);
	return w.close('}').take();
}

std::string mods_reply(std::string_view id, bool hidden, bool changed)
{
	return reply_head(id, true).field("hidden", hidden).field("changed", changed).close('}').take();
}

std::string reload_reply(std::string_view id, const Reload &r)
{
	if (!r.ok)
		return reply_head(id, false).field("error", error_name(Error::ReloadFailed)).field("reason", r.reason)
			.field("generation", r.generation).close('}').take();
	return reply_head(id, true).field("generation", r.generation).field("scripts", r.scripts).field("nativeEntries", 0)
		.field("fallbackPacks", 0).field("shaderConflicts", 0).field("failures", r.failures).field("unprovided", 0)
		.key("ms").number(r.ms, 1).close('}').take();
}

std::string files_reply(std::string_view id, uint32_t generation, uint32_t offset, std::span<const std::string> files)
{
	if (offset && offset >= files.size())
		return error_reply(id, Error::Range);
	auto w = reply_head(id, true);
	w.field("generation", generation).key("files").open('[');
	size_t next = offset;
	constexpr size_t tail = std::string_view("],\"next\":4294967295}").size();
	while (next < files.size() && next - offset < 512) {
		const auto before = w.mark();
		w.text(files[next]);
		if (w.size() + tail > MaxReply) {
			if (next == offset)
				return error_reply(id, Error::TooLarge);
			w.rewind(before);
			break;
		}
		++next;
	}
	w.close(']').key("next");
	if (next == files.size()) w.null();
	else w.integer(next);
	return w.close('}').take();
}

std::string hotkeys_reply(std::string_view id, uint32_t generation, bool hidden, const Hotkeys &s)
{
	auto w = reply_head(id, true);
	w.field("generation", generation).field("hidden", hidden).field("menuOnly", s.menuOnly).field("menu", s.menu)
	 .field("hunting", s.hunting).key("files");
	strings(w, s.files);
	if (w.size() > MaxReply)
		return error_reply(id, Error::TooLarge);
	w.key("keys").open('[');
	for (size_t i = 0; i < s.keys.size(); ++i) {
		if (s.keys[i].gone)
			continue;
		key_fields(w, i, s.keys[i]);
		optional_integer(w, "file", s.keys[i].file);
		w.close('}');
		if (w.size() > MaxReply)
			return error_reply(id, Error::TooLarge);
	}
	w.close(']').key("menus").open('[');
	for (size_t i = 0; i < s.menus.size(); ++i) {
		const auto &m = s.menus[i];
		w.open('{').field("index", i).field("scope", std::string_view(m.scope)).field("section", std::string_view(m.section))
		 .field("active", m.active).field("open", m.open).field("page", m.page);
		optional_integer(w, "file", m.file);
		w.key("bindings").open('[');
		for (const auto &b : m.bindings) {
			w.open('{').field("event", std::string_view(b.event)).key("chords");
			strings(w, b.chords);
			if (b.page)
				w.field("page", *b.page);
			if (b.step)
				w.field("dx", b.step->first).field("dy", b.step->second);
			w.field("enabled", !hidden && b.enabled).close('}');
			if (w.size() > MaxReply)
				return error_reply(id, Error::TooLarge);
		}
		w.close(']').close('}');
	}
	w.close(']').key("shortcuts").open('[');
	for (const auto &item : s.shortcuts) {
		w.open('{').field("id", std::string_view(item.id)).field("key", item.key.empty() ? std::string_view("off") : item.key)
		 .key("disabledBy");
		if (item.binding) w.open('{').field("menu", item.index.value_or(0)).field("binding", *item.binding).close('}');
		else if (item.index) w.open('{').field("key", *item.index).close('}');
		else if (!item.row.empty()) w.open('{').field("row", std::string_view(item.row)).close('}');
		else w.null();
		w.close('}');
	}
	w.close(']').close('}');
	return w.size() > MaxReply ? error_reply(id, Error::TooLarge) : w.take();
}

std::string list_reply(std::string_view id, uint32_t generation, const Snapshot &snapshot)
{
	auto w = reply_head(id, true);
	w.field("generation", generation);
	const auto start = w.mark();
	if (write_list(w, snapshot, false))
		return w.take();
	w.rewind(start);
	if (!write_list(w, snapshot, true))
		return error_reply(id, Error::TooLarge);
	return w.take();
}

std::string settled_line(std::string_view requests, const Reload &r)
{
	std::string line = "Reload settled request=";
	line.append(requests);
	auto add = [&](std::string_view name, uint64_t value) {
		line += ' ';
		line.append(name);
		line += '=';
		line += std::to_string(value);
	};
	add("ok", r.ok);
	if (!r.ok) {
		line += " reason=";
		line.append(r.reason);
		add("generation", r.generation);
		return line;
	}
	add("generation", r.generation);
	add("scripts", r.scripts);
	add("failures", r.failures);
	char buffer[64];
	line += " ms=";
	line.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), std::isfinite(r.ms) ? r.ms : 0.0, std::chars_format::fixed, 1).ptr);
	return line;
}

}
