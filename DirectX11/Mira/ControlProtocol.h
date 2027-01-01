#pragma once

// Requests and replies of the control pipe (qaqr/docs/control.md). Parsing and
// formatting only: nothing here knows Windows, the graphics API or the engine.
// Adapted from EFMR, src/control/protocol.{h,cpp} (MIT License, Copyright (c)
// 2026 QAQ-Revival).

#include "Json.h"

#include <functional>
#include <optional>
#include <vector>

namespace Mira::Control {

constexpr unsigned Protocol = 1;
constexpr size_t MaxRequest = 1024;
constexpr size_t MaxReply = size_t(1) << 20;
constexpr size_t MaxId = 64;

enum class Command : uint8_t {
	Status, Reload, Mods, List, Key, Button, Slider, Set, Hotkeys, Files, Play, Pause, Speed, Stop,
	Custom // one that another module added
};
enum class Error : uint8_t {
	None, Malformed, Version, TooLong, UnknownCommand, NotReady, Stale, NotFound, Unsupported,
	Inactive, Unavailable, Range, MenuDisabled, ModsHidden, Failed, ReloadFailed, TooLarge, Timeout, Closing, Required
};
std::string_view error_name(Error error);

struct Assignment { uint32_t variable; float value; };

struct Request {
	std::string id;
	Command command{};
	uint32_t generation{}, target{}, control{}; // target is the cursor for files
	bool alternate{}; // back for a key, secondary for a button, hide for mods
	float value{};
	std::vector<Assignment> assignments;
	std::vector<std::string> words; // a custom command and its arguments
};
// On error, request.id holds the identifier if it was valid.
struct Parsed {
	Request request;
	Error error = Error::None;
};
// `custom` tells whether another module added that command.
Parsed parse(std::string_view message, const std::function<bool(std::string_view)> &custom = {});
std::string_view command_name(const Request &request);
// A number in a request: decimal without sign or leading zeros.
bool whole(std::string_view text, uint32_t &out);

// State the frame thread publishes for the pipe.
struct Status {
	bool ready{}, hidden{}, menuOnly{}, reloading{};
	uint32_t generation{}, scripts{}, failures{};
	bool operator==(const Status &) const = default;
};
// Admission on the frame thread of a request that the pipe passed on.
Error admit(const Request &request, const Status &status);

struct Value { uint32_t index{}; std::string name; float value{}; };
struct Write {
	enum Kind : uint8_t { Set, Cycle, Copy, Other } kind{};
	std::string variable;
	float operand{}; // the value of set, the count of cycle
	float value{};
};
struct Action {
	std::vector<Write> writes;
	std::optional<uint32_t> page;
	bool close{}, run{};
};
struct ControlItem {
	uint32_t id{};
	std::optional<uint32_t> page; // empty on every page
	std::string image;
	bool enabled{}, slider{};
	std::optional<Action> primary, secondary;
	std::string variable;
	float value{}, min{}, max{};
};
struct MenuItem {
	std::string scope, section;
	bool active{}, open{};
	uint32_t page{};
	std::vector<ControlItem> controls;
};
struct KeyItem {
	std::string scope, section, type;
	std::vector<std::string> keys, back;
	uint32_t steps{};
	int current = -1;
	bool on{};
	std::vector<Value> variables;
	std::optional<uint32_t> file; // only for hotkeys
	bool gone{}; // its Mod is switched off, so it is left out
};
struct TrackItem {
	std::string source, name, group;
	bool active{}, paused{};
	float speed = 1;
	bool driven{}, stopped{}, finished{};
	bool gone{};
};
struct Snapshot {
	std::vector<KeyItem> keys;
	std::vector<MenuItem> menus;
	std::vector<TrackItem> animations;
};

struct Binding {
	std::string event; // as in control.md, "hotkeys"
	std::vector<std::string> chords;
	std::optional<uint32_t> page;
	std::optional<std::pair<float, float>> step;
	bool enabled{};
};
struct HotMenu {
	std::string scope, section;
	bool active{}, open{};
	uint32_t page{};
	std::vector<Binding> bindings;
	std::optional<uint32_t> file;
};
struct Shortcut {
	std::string id, key; // no key when it is off
	std::optional<uint32_t> index, binding; // lost to a script key, or to a menu and its binding
	std::string row; // lost to another shortcut
};
struct Hotkeys {
	bool menuOnly{}, menu{}, hunting{};
	std::vector<std::string> files;
	std::vector<KeyItem> keys;
	std::vector<HotMenu> menus;
	std::vector<Shortcut> shortcuts;
};

struct Reload {
	bool ok{};
	std::string_view reason; // when not ok
	uint32_t generation{}, scripts{}, failures{};
	double ms{};
};

// An open object with the fields every reply has.
JsonWriter reply_head(std::string_view id, bool ok);
std::string error_reply(std::string_view id, Error error);
std::string done_reply(std::string_view id);
std::string status_reply(std::string_view id, std::string_view version, const Status &status, std::span<const std::string> features);
std::string mods_reply(std::string_view id, bool hidden, bool changed);
std::string reload_reply(std::string_view id, const Reload &reload);
// An oversize list returns a marked subset with original indices.
std::string list_reply(std::string_view id, uint32_t generation, const Snapshot &snapshot);
// A hotkey snapshot must fit in one reply or returns too_large.
std::string hotkeys_reply(std::string_view id, uint32_t generation, bool hidden, const Hotkeys &snapshot);
std::string files_reply(std::string_view id, uint32_t generation, uint32_t offset, std::span<const std::string> files);
// The fixed log line, without a newline. requests joins identifiers with commas.
std::string settled_line(std::string_view requests, const Reload &reload);

}
