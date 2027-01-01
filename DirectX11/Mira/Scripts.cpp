#include "Scripts.h"

#include "Control.h"
#include "Host.h"
#include "Options.h"

#include "globals.h"
#include "IniHandler.h"
#include "Override.h"

#include <algorithm>
#include <set>

// The engine keeps the state of its keys to itself.
struct MiraKeyAccess {
	static bool met(Override &step, HackerDevice *device)
	{
		return !step.is_conditional || step.condition.evaluate(NULL, device) != 0;
	}

	static Mira::Control::Error press(KeyOverride &key, HackerDevice *device)
	{
		using enum Mira::Control::Error;
		if (key.type == KeyOverrideType::HOLD)
			return Unsupported;
		if (!met(key, device))
			return Unavailable;
		key.DownEvent(device);
		return None;
	}

	// As DownEvent() and BackEvent(), except that a step whose condition is
	// not met leaves the cycle where it was.
	static Mira::Control::Error press(KeyOverrideCycle &key, bool back, HackerDevice *device)
	{
		using enum Mira::Control::Error;
		const int count = int(key.presets.size());
		if (!count)
			return Unavailable;
		if (key.smart)
			key.UpdateCurrent(device);
		int next = key.current < 0 ? (back ? count - 1 : 0) : key.current + (back ? -1 : 1);
		if (next < 0 || next >= count) {
			if (!key.wrap)
				return Unavailable;
			next = back ? count - 1 : 0;
		}
		if (!met(key.presets[next], device))
			return Unavailable;
		key.current = next;
		key.presets[next].Activate(device, false);
		return None;
	}

	// Where the next press of a cycle starts from.
	static int current(KeyOverrideCycle &key, HackerDevice *device)
	{
		if (!key.smart || (key.current >= 0 && key.presets[key.current].MatchesCurrent(device)))
			return key.current;
		for (int i = 0; i < int(key.presets.size()); ++i)
			if (key.presets[i].MatchesCurrent(device))
				return i;
		return key.current;
	}

	static bool active(const KeyOverride &key) { return key.active; }
	static size_t steps(const KeyOverrideCycle &key) { return key.presets.size(); }

	template <class Visit> static void variables(KeyOverrideBase &base, Visit &&visit)
	{
		if (auto *cycle = dynamic_cast<KeyOverrideCycle *>(&base)) {
			for (const auto &step : cycle->presets)
				for (const auto &[variable, value] : step.mOverrideVars)
					visit(variable);
		} else if (auto *key = dynamic_cast<KeyOverride *>(&base)) {
			for (const auto &[variable, value] : key->mOverrideVars)
				visit(variable);
		}
	}
};

namespace Mira::Scripts {

bool hidden = false;

namespace {

using Control::Error;

constexpr uint32_t None = UINT32_MAX;

struct Script {
	std::wstring path;
	std::wstring name_space; // empty when it is the path
	uint32_t next = None;    // the next file in the same namespace
	const ScriptClock *clock = nullptr;
	bool animated = false;   // has [NativeAnimation...] sections, so its own time stays alone
};
struct KeySection {
	const wchar_t *id; // the engine keeps the name while the scripts are loaded
	uint32_t script;
	KeyOverrideType type;
	std::shared_ptr<KeyOverrideBase> key;
};
struct AnimationSection { std::wstring id; uint32_t script; bool curve; };
// Where another file's lines start in a section like [Present]. Kept only for
// files that chose a namespace, since the lines name that and not the file.
struct Part { const void *lines; size_t start; uint32_t script; };

struct State {
	uint32_t generation = 0, warnings = 0;

	std::vector<Script> files;
	std::unordered_map<uint64_t, uint32_t> by_namespace; // its first file
	std::vector<KeySection> keys;
	std::vector<AnimationSection> sections;
	std::vector<Part> parts;
	size_t moved = 0; // parts already past in Moved()
	std::unique_ptr<Animations> animations = std::make_unique<Animations>(), previous;

	// What clients ask for, built for the first request of a generation.
	std::vector<std::string> paths;
	std::vector<CommandListVariable *> variables;
	std::unordered_map<const CommandListVariable *, uint32_t> variable_index;

	const wchar_t *section = nullptr; // where the parser is
	const void *lines = nullptr;
	size_t line = 0;

	HackerDevice *device = nullptr;
	Control::Service service;
	bool pipe_tried = false;
};

State &state()
{
	// Not destroyed at exit, when the engine's objects may be gone.
	static State &instance = *new State;
	return instance;
}

std::string utf8(std::wstring_view text)
{
	const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), NULL, 0, NULL, NULL);
	std::string out(size_t(size), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, NULL, NULL);
	return out;
}

std::wstring lower(std::wstring text)
{
	std::transform(text.begin(), text.end(), text.begin(), fast_towlower);
	return text;
}

std::wstring wide(std::string_view text) { return utf8_to_wstring(text.data(), text.data() + text.size()); }

void warn(const std::wstring &what)
{
	++state().warnings;
	LogOverlayW(LOG_WARNING, L"%ls\n", what.c_str());
}

const std::wstring &space_of(const Script &file) { return file.name_space.empty() ? file.path : file.name_space; }

uint64_t hash(const std::wstring &name_space)
{
	uint64_t out = 0xcbf29ce484222325;
	for (const wchar_t c : name_space)
		out = (out ^ fast_towlower(c)) * 0x100000001b3;
	return out;
}

// The first file of a namespace, or None.
uint32_t first_file(const std::wstring &name_space)
{
	const auto &s = state();
	const auto found = s.by_namespace.find(hash(name_space));
	if (found == s.by_namespace.end() || fast_wcsicmp(space_of(s.files[found->second]).c_str(), name_space.c_str()))
		return None;
	return found->second;
}

uint32_t file_of_section(const wchar_t *section)
{
	const auto &s = state();
	std::wstring path, space;
	if (!get_section_namespace(section, &space) || !get_section_path(section, &path))
		return None;
	for (uint32_t i = first_file(space); i != None; i = s.files[i].next)
		if (s.files[i].path == path)
			return i;
	return None;
}

// Which file the line belongs to that is being parsed, or None.
uint32_t script_of(const std::wstring *name_space)
{
	const auto &s = state();
	const uint32_t first = name_space && !name_space->empty() ? first_file(*name_space) : None;
	if (first == None || s.files[first].next == None)
		return first;
	// Several files share this namespace.
	uint32_t script = None;
	for (const auto &part : s.parts)
		if (part.lines == s.lines && part.start <= s.line)
			script = part.script;
	if (script == None && s.section)
		script = file_of_section(s.section);
	return script == None ? first : script;
}

// [Key\name\space\Coat] is `keycoat` for clients.
std::string section_name(const std::wstring &id, size_t prefix, const Script *script)
{
	std::wstring name = id;
	if (script)
		name.erase(prefix, space_of(*script).size() + 2);
	return utf8(lower(name));
}

std::vector<std::string> chords(const wchar_t *section, const wchar_t *key)
{
	std::vector<std::string> out;
	IniSectionVector *lines = NULL;
	GetIniSection(&lines, section);
	for (const auto &line : *lines)
		if (!fast_wcsicmp(line.first.c_str(), key))
			out.push_back(plain_chord(utf8(line.second)));
	return out;
}

std::string setting(const wchar_t *section, const wchar_t *key)
{
	wchar_t value[MAX_PATH];
	return GetIniString(section, key, 0, value, MAX_PATH) ? plain_chord(utf8(value)) : std::string();
}

// Without the modifiers it forbids, as a client shows a shortcut.
std::string shown(const std::string &chord)
{
	std::string out;
	for (const auto &key : pressed_keys(chord))
		out += (out.empty() ? "" : " ") + key;
	return out;
}

std::string script_scope(uint32_t script)
{
	return script == None ? std::string() : utf8(lower(space_of(state().files[script])));
}

void number_variables()
{
	auto &s = state();
	if (!s.variables.empty())
		return;
	for (const auto &key : s.keys) {
		std::vector<CommandListVariable *> own;
		MiraKeyAccess::variables(*key.key, [&](CommandListVariable *variable) {
			if (s.variable_index.try_emplace(variable, 0).second)
				own.push_back(variable);
		});
		// The engine holds them by address, which differs with every load.
		std::sort(own.begin(), own.end(), [](auto *a, auto *b) { return a->name < b->name; });
		for (auto *variable : own) {
			s.variable_index[variable] = uint32_t(s.variables.size());
			s.variables.push_back(variable);
		}
	}
}

// A script's path, or nothing for one that would tell a client about folders
// outside the runtime's.
std::string relative(std::string path)
{
	const auto separator = [](char c) { return c == '\\' || c == '/'; };
	if (path.empty() || separator(path[0]) || path.find(':') != path.npos)
		return {};
	for (size_t start = 0; start < path.size();) {
		const size_t end = std::find_if(path.begin() + start, path.end(), separator) - path.begin();
		if (path.compare(start, end - start, "..") == 0)
			return {};
		start = end + 1;
	}
	return path;
}

Control::KeyItem describe(const KeySection &section)
{
	auto &s = state();
	Control::KeyItem out;
	const auto *script = section.script == None ? nullptr : &s.files[section.script];
	out.scope = script_scope(section.script);
	out.section = section_name(section.id, wcslen(L"Key"), script);
	out.type = utf8(lookup_enum_name(KeyOverrideTypeNames, section.type));
	out.keys = chords(section.id, L"Key");
	if (section.type == KeyOverrideType::CYCLE)
		out.back = chords(section.id, L"Back");
	if (auto *cycle = dynamic_cast<KeyOverrideCycle *>(section.key.get())) {
		out.steps = uint32_t(MiraKeyAccess::steps(*cycle));
		out.current = MiraKeyAccess::current(*cycle, s.device);
	} else if (auto *key = dynamic_cast<KeyOverride *>(section.key.get())) {
		out.steps = 1;
		out.on = MiraKeyAccess::active(*key);
		out.current = out.on ? 0 : -1;
	}
	return out;
}

// The adapter for the control channel.
class Engine final : public Control::ScriptEngine {
public:
	Control::Status status() override
	{
		const auto &s = state();
		return {true, hidden, false, G->gReloadConfigPending, s.generation, uint32_t(s.files.size()), s.warnings};
	}

	void describe(Control::Snapshot &out) override
	{
		auto &s = state();
		number_variables();
		for (const auto &section : s.keys) {
			auto &item = out.keys.emplace_back(Scripts::describe(section));
			std::set<uint32_t> own;
			MiraKeyAccess::variables(*section.key, [&](CommandListVariable *variable) { own.insert(s.variable_index[variable]); });
			for (const uint32_t index : own)
				item.variables.push_back({index, utf8(s.variables[index]->name), s.variables[index]->fval});
		}
	}

	void hotkeys(Control::Hotkeys &out) override
	{
		auto &s = state();
		out.hunting = G->hunting == HUNTING_MODE_ENABLED;
		std::unordered_map<uint32_t, uint32_t> places;
		for (const auto &section : s.keys) {
			auto &item = out.keys.emplace_back(Scripts::describe(section));
			item.scope = relative(std::move(item.scope));
			auto path = section.script == None ? std::string() : relative(utf8(s.files[section.script].path));
			if (path.empty())
				continue;
			const auto [place, added] = places.try_emplace(section.script, uint32_t(out.files.size()));
			if (added)
				out.files.push_back(std::move(path));
			item.file = place->second;
		}
		out.shortcuts.push_back({"framework:reload", shown(setting(L"Hunting", L"reload_config"))});
		out.shortcuts.push_back({"framework:capture", shown(setting(L"Hunting", L"analyse_frame"))});
	}

	const std::vector<std::string> &files() override
	{
		auto &s = state();
		if (s.paths.empty())
			for (const auto &file : s.files)
				if (auto path = relative(utf8(file.path)); !path.empty())
					s.paths.push_back(std::move(path));
		return s.paths;
	}

	Error press(uint32_t index, bool back) override
	{
		auto &s = state();
		if (index >= s.keys.size())
			return Error::NotFound;
		auto *base = s.keys[index].key.get();
		if (auto *cycle = dynamic_cast<KeyOverrideCycle *>(base))
			return MiraKeyAccess::press(*cycle, back, s.device);
		if (auto *key = dynamic_cast<KeyOverride *>(base); key && !back)
			return MiraKeyAccess::press(*key, s.device);
		return Error::Unsupported;
	}

	Error assign(std::span<const Control::Assignment> values) override
	{
		auto &s = state();
		number_variables();
		for (const auto &next : values)
			if (next.variable >= s.variables.size())
				return Error::NotFound;
		for (const auto &next : values) {
			auto *variable = s.variables[next.variable];
			CurrentTransition.vars.erase(variable);
			if (variable->fval == next.value)
				continue;
			variable->fval = next.value;
			if (variable->flags & VariableFlags::PERSIST)
				MarkPersistentVariableDirty(variable);
		}
		return Error::None;
	}

	Animations &animations() override { return *state().animations; }

	bool hide(bool hide) override
	{
		auto &s = state();
		if (hidden == hide)
			return false;
		hidden = hide;
		GetHost().hide_mods(hide);
		// A held key is let go, as nothing else would do it any more.
		if (hide)
			for (const auto &section : s.keys)
				if (auto *key = dynamic_cast<KeyOverride *>(section.key.get()); key && MiraKeyAccess::active(*key))
					key->UpEvent(s.device);
		log(hide ? "Mods hidden" : "Mods shown");
		return true;
	}

	void reload() override { GetHost().reload(); }
	void log(const std::string &line) override { LogInfo("%s\n", line.c_str()); }
} engine;

// A track or curve, whose variables are those of its file.
void add_section(const AnimationSection &section)
{
	auto &s = state();
	const auto *script = section.script == None ? nullptr : &s.files[section.script];
	std::wstring space;
	get_section_namespace(section.id.c_str(), &space);

	std::vector<Animations::Line> lines;
	IniSectionVector *vector = NULL;
	GetIniSection(&vector, section.id.c_str());
	for (const auto &line : *vector)
		lines.emplace_back(utf8(lower(line.first)), utf8(line.second));

	const auto resolve = [&](std::string_view name, bool output, std::string &error) -> float * {
		auto full = wide(name);
		if (!space.empty())
			full = get_namespaced_var_name_lower(full, &space);
		const auto found = command_list_globals.find(full);
		if (found == command_list_globals.end()) {
			error = "undeclared variable " + std::string(name);
			return nullptr;
		}
		if (output && (found->second.flags & VariableFlags::PERSIST)) {
			error = std::string(name) + " is persistent, but this writes it every frame";
			return nullptr;
		}
		return &found->second.fval;
	};

	const auto prefix = section.curve ? wcslen(L"NativeCurve") : wcslen(L"NativeAnimation");
	std::string error;
	if (section.curve) {
		error = s.animations->add_curve(lines, resolve);
	} else {
		auto name = section_name(section.id, prefix, script).substr(prefix);
		const auto source = script ? script->path : L"d3dx.ini";
		if (name.empty())
			name = utf8(source.substr(source.find_last_of(L"\\/") + 1));
		error = s.animations->add_track(utf8(source), name, lines, resolve);
	}
	if (!error.empty())
		warn(wide(error) + L"\n - [" + section.id + L"]");
}

}

void Loading()
{
	auto &s = state();
	s.files.clear();
	s.by_namespace.clear();
	s.keys.clear();
	s.sections.clear();
	s.parts.clear();
	s.paths.clear();
	s.variables.clear();
	s.variable_index.clear();
	s.warnings = 0;
	s.section = nullptr;
	s.lines = nullptr;
	// The scripts' operands point into the old tracks until they are gone.
	s.previous = std::exchange(s.animations, std::make_unique<Animations>());
}

void File(const std::wstring &path, const std::wstring &name_space)
{
	// Neither d3dx.ini, which has no name here, nor the saved settings.
	if (path.empty() || path == G->user_config)
		return;
	auto &s = state();
	const auto index = uint32_t(s.files.size());
	auto &file = s.files.emplace_back();
	file.path = path;
	if (name_space != path)
		file.name_space = name_space;
	const auto [first, added] = s.by_namespace.try_emplace(hash(name_space), index);
	if (!added) {
		uint32_t last = first->second;
		while (s.files[last].next != None)
			last = s.files[last].next;
		s.files[last].next = index;
	}
}

void Section(const std::wstring &section, const void *lines, size_t count)
{
	auto &s = state();
	const auto script = s.files.empty() ? None : uint32_t(s.files.size() - 1);
	if (lines && script != None && !s.files[script].name_space.empty())
		s.parts.push_back({lines, count, script});
	if ((section[0] | 0x20) != L'n')
		return;
	const bool curve = !fast_wcsnicmp(section.c_str(), L"NativeCurve", 11);
	if (!curve && fast_wcsnicmp(section.c_str(), L"NativeAnimation", 15))
		return;
	std::wstring space;
	const bool named = get_section_namespace(section.c_str(), &space);
	s.sections.push_back({section, named ? script : None, curve});
	if (named && !curve)
		s.files[script].animated = true;
}

void Line(const wchar_t *section, const void *lines, size_t index)
{
	auto &s = state();
	s.section = section;
	s.lines = lines;
	s.line = index;
}

void Moved(const void *lines, size_t from, size_t to)
{
	auto &s = state();
	if (!from)
		s.moved = 0;
	for (; s.moved < s.parts.size(); ++s.moved) {
		auto &part = s.parts[s.moved];
		if (part.lines != lines)
			continue;
		if (part.start > from)
			break;
		part.start = to;
	}
}

void Key(const wchar_t *section, KeyOverrideType type, const std::shared_ptr<KeyOverrideBase> &key)
{
	auto &s = state();
	s.keys.push_back({section, file_of_section(section), type, key});
}

void Warned() { ++state().warnings; }

const ScriptClock *Clock(const std::wstring *name_space)
{
	auto &s = state();
	const auto index = script_of(name_space);
	if (index == None)
		return nullptr;
	auto &file = s.files[index];
	if (file.animated || fast_wcsnicmp(file.path.c_str(), L"Mods\\", 5))
		return nullptr;
	if (!file.clock)
		file.clock = s.animations->script_clock(utf8(file.path), utf8(file.path.substr(file.path.find_last_of(L'\\') + 1)));
	return file.clock;
}

void Loaded()
{
	auto &s = state();
	s.section = nullptr;
	s.lines = nullptr;
	for (const auto &section : s.sections)
		add_section(section);
	if (const size_t dropped = s.animations->finish(s.previous.get()))
		warn(L"A [NativeCurve...] section reads the output of another one\n - " + std::to_wstring(dropped) + L" left out");
	s.previous.reset();
	s.parts = {};
	s.sections = {};
	++s.generation;
}

void Reloaded(float seconds)
{
	auto &s = state();
	if (hidden) {
		hidden = false;
		GetHost().hide_mods(false);
		engine.log("Mods shown after reload");
	}
	s.animations->publish();
	s.service.settled(engine, {true, {}, s.generation, uint32_t(s.files.size()), s.warnings, seconds * 1000.});
}

void FrameBegin(HackerDevice *device)
{
	auto &s = state();
	const auto &host = GetHost();
	s.device = device;
	if (!host.ready())
		return;
	s.animations->observe(host.frame());
	if (!std::exchange(s.pipe_tried, true)) {
		for (const char *name : {"animation", "set"})
			Control::add_feature(name);
		s.service.start(engine, host.version);
	}
	s.service.begin(engine);
	s.animations->tick(host.time());
}

void FrameInput(HackerDevice *device)
{
	auto &s = state();
	s.device = device;
	if (s.service.acting())
		s.service.act(engine);
	if (hidden)
		GetHost().hide_mods(true); // releasing the show_original key turns them on
}

void FrameEnd() { state().animations->sample(); }

void Shutdown() { state().service.stop(); }

}
