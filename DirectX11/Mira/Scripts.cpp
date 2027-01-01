#include "Scripts.h"

#include "Commands.h"
#include "Control.h"
#include "Host.h"
#include "KnownCast.h"
#include "MediaScript.h"
#include "Options.h"
#include "PackCommand.h"
#include "PackSwitch.h"
#include "Perf.h"
#include "PerfCommand.h"
#include "SettingsFiles.h"
#include "Stage.h"
#include "unreal/Runtime.h"

#include "globals.h"
#include "IniHandler.h"
#include "Override.h"
#include "input.h"
#include "vkeys.h"

#include <algorithm>
#include <fstream>
#include <iterator>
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

constexpr uint32_t None = NoScript;
constexpr const wchar_t *Marker = L"mira-menu-only.txt";

struct Script {
	std::wstring path;
	std::wstring name_space; // empty when it is the path
	uint32_t next = None;    // the next file in the same namespace
	const ScriptClock *clock = nullptr;
	bool animated = false;   // has [NativeAnimation...] sections, so its own time stays alone
	bool silent = false;     // below a folder with the marker
};
struct KeySection {
	std::wstring id; // the engine only keeps the sections while it loads them
	uint32_t script;
	KeyOverrideType type;
	std::shared_ptr<KeyOverrideBase> key;
	bool bound; // unless its Mod is silenced, see keys_open()
	std::vector<std::string> keys, back; // of a bound one
};
enum class Animated { Track, Curve, Motion };
struct AnimationSection { std::wstring id; uint32_t script; Animated kind; };
// Where another file's lines start in a section like [Present].
struct Part { const void *lines; size_t start; uint32_t script; }; // NoScript for d3dx.ini and the saved settings

struct State {
	Options options;
	std::vector<Bind> binds;
	uint32_t generation = 0, warnings = 0;

	std::vector<Script> files;
	std::unordered_map<uint64_t, uint32_t> by_namespace; // its first file

	// Mods that can be switched off while the game goes on:
	PackFolders folders;
	std::map<std::pair<uint32_t, uint32_t>, std::wstring> uses; // from a script of one whose namespace it is, with the first name
	std::wstring used_space; // the last one that was named, and its first script
	uint32_t used = None;
	std::vector<PackNeed> needs;
	PackChoices choices;
	std::string choices_text; // of the file they were read from last
	std::vector<bool> pack_on;
	std::vector<std::optional<bool>> pack_keys; // nothing where the folders with the marker decide
	std::vector<bool> pack_next;  // once the rehearsal is over
	unsigned rehearsal = 0;       // frames it goes on
	ULONGLONG rehearsed = 0;      // when it began
	bool packs_due = false;       // some are off since the load, which has to be put into effect
	bool index_wanted = false;    // somebody looks at them, so finding what belongs to them is next
	std::vector<KeySection> keys;
	std::vector<AnimationSection> sections;
	std::vector<Part> parts;
	size_t moved = 0; // parts already past in Moved()
	size_t part = 0;  // the next one in Line()
	uint32_t open = None; // the file whose sections are read
	std::vector<std::wstring> silent; // folders in lower case, ending in a backslash
	std::unique_ptr<Animations> animations = std::make_unique<Animations>(), previous;
	std::vector<std::pair<size_t, SoundTrack>> sounds; // by the track they belong to
	std::string mods_key_lost; // the shortcut that has the key instead, or
	uint32_t mods_key_owner = None; // the script key

	// What clients ask for, built for the first request of a generation. The
	// keys with their texts are put together over as many frames as it takes,
	// and only brought up to date for the next request.
	std::vector<std::string> paths;
	std::vector<std::string> script_names, pack_names; // by their places, empty outside of the runtime's folder
	std::vector<CommandListVariable *> variables;
	std::unordered_map<const CommandListVariable *, uint32_t> variable_index;
	size_t numbered = 0; // keys whose variables have their index
	std::shared_ptr<Control::Snapshot> list;
	std::shared_ptr<Control::Hotkeys> hotkeys;
	std::unordered_map<uint32_t, uint32_t> hotkey_files; // places of scripts in it

	const wchar_t *section = nullptr; // where the parser is
	const void *lines = nullptr;

	HackerDevice *device = nullptr;
	bool fresh = false; // no keys were handled since the scripts were loaded
	Control::Service service;
	bool pipe_tried = false; // with the present options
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
	lower_text(&text);
	return text;
}

std::wstring wide(std::string_view text) { return utf8_to_wstring(text.data(), text.data() + text.size()); }

std::vector<std::function<void()>> &switched()
{
	static auto &listeners = *new std::vector<std::function<void()>>;
	return listeners;
}

// Whether the keys of a script do anything at the keyboard.
bool keys_open(uint32_t script)
{
	const auto &s = state();
	if (script == None)
		return true;
	const uint32_t pack = s.folders.Of(script);
	const bool open = !s.files[script].silent;
	return pack == NoPack ? open : s.pack_on[pack] && s.pack_keys[pack].value_or(open);
}

void warn(const std::wstring &what)
{
	++state().warnings;
	LogOverlayW(LOG_WARNING, L"%ls\n", what.c_str());
}

bool known_key(std::string_view name)
{
	if (name.starts_with("xb") || name.starts_with("ps") || name.starts_with("ns")) try {
		XInputButton probe(wide(name).c_str());
		return true;
	} catch (...) {
		return false;
	}
	return !name.starts_with("0x") && ParseVKey(wide(name).c_str()) > 0;
}

// The keys of a chord in order, so that two spellings of a key compare equal.
std::vector<std::string> codes(std::string_view chord)
{
	std::vector<std::string> out;
	for (const auto &key : pressed_keys(chord)) {
		const int code = ParseVKey(wide(key).c_str());
		out.push_back(code > 0 ? std::to_string(code) : utf8(lower(XboxButtonName(wide(key).c_str()))));
	}
	std::sort(out.begin(), out.end());
	return out;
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

// Which file the line belongs to that is being parsed, or None.
uint32_t script_of(const std::wstring *name_space)
{
	const auto &s = state();
	const uint32_t first = name_space && !name_space->empty() ? first_file(*name_space) : None;
	// Several files can share a namespace.
	return first == None || s.files[first].next == None || parsed_script == None ? first : parsed_script;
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
		if (equal_insensitive(line.first, key))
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

// False when this frame's share ends before the last of them.
bool number_variables(const Control::Share *share = nullptr)
{
	auto &s = state();
	for (; s.numbered < s.keys.size(); ++s.numbered) {
		if (share && share->used())
			return false;
		const auto &key = s.keys[s.numbered];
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
	return true;
}

// The one that is kept, to be written to. Whoever still reads the last one, as
// the pipe does while it formats it, keeps that.
template <class Made> Made &writable(std::shared_ptr<Made> &kept)
{
	if (!kept)
		kept = std::make_shared<Made>();
	else if (kept.use_count() > 1)
		kept = std::make_shared<Made>(*kept);
	return *kept;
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
	out.gone = !PackOn(section.script);
	if (section.bound && keys_open(section.script)) {
		out.keys = section.keys;
		if (section.type == KeyOverrideType::CYCLE)
			out.back = section.back;
	}
	if (auto *cycle = known_cast<KeyOverrideCycle *>(section.key.get()))
		out.steps = uint32_t(MiraKeyAccess::steps(*cycle));
	else if (known_cast<KeyOverride *>(section.key.get()))
		out.steps = 1;
	return out;
}

// What changes of it while the scripts run:
void update(Control::KeyItem &out, const KeySection &section)
{
	auto &s = state();
	if (auto *cycle = known_cast<KeyOverrideCycle *>(section.key.get())) {
		out.current = MiraKeyAccess::current(*cycle, s.device);
	} else if (auto *key = known_cast<KeyOverride *>(section.key.get())) {
		out.on = MiraKeyAccess::active(*key);
		out.current = out.on ? 0 : -1;
	}
	for (auto &variable : out.variables)
		variable.value = s.variables[variable.index]->fval;
}

// The adapter for the control channel.
class Engine final : public Control::ScriptEngine {
public:
	Control::Status status() override
	{
		const auto &s = state();
		return {true, hidden, s.options.menu_only, G->gReloadConfigPending, s.generation, uint32_t(s.files.size()), s.warnings};
	}

	std::shared_ptr<Control::Snapshot> describe(const Control::Share &share) override
	{
		auto &s = state();
		if (!number_variables(&share))
			return nullptr;
		auto &out = writable(s.list);
		out.keys.reserve(s.keys.size());
		while (out.keys.size() < s.keys.size()) {
			if (share.used())
				return nullptr;
			const auto &section = s.keys[out.keys.size()];
			auto &item = out.keys.emplace_back(Scripts::describe(section));
			std::set<uint32_t> own;
			MiraKeyAccess::variables(*section.key, [&](CommandListVariable *variable) { own.insert(s.variable_index[variable]); });
			for (const uint32_t index : own)
				item.variables.push_back({index, utf8(s.variables[index]->name)});
		}
		for (size_t i = 0; i < out.keys.size(); ++i)
			update(out.keys[i], s.keys[i]);
		return s.list;
	}

	std::shared_ptr<Control::Hotkeys> hotkeys(const Control::Share &share) override
	{
		auto &s = state();
		auto &out = writable(s.hotkeys);
		out.keys.reserve(s.keys.size());
		while (out.keys.size() < s.keys.size()) {
			if (share.used())
				return nullptr;
			const auto &section = s.keys[out.keys.size()];
			auto &item = out.keys.emplace_back(Scripts::describe(section));
			item.scope = relative(std::move(item.scope));
			auto path = section.script == None ? std::string() : relative(utf8(s.files[section.script].path));
			if (path.empty())
				continue;
			const auto [place, added] = s.hotkey_files.try_emplace(section.script, uint32_t(out.files.size()));
			if (added)
				out.files.push_back(std::move(path));
			item.file = place->second;
		}
		for (size_t i = 0; i < out.keys.size(); ++i)
			update(out.keys[i], s.keys[i]);
		out.menuOnly = s.options.menu_only;
		out.hunting = G->hunting == HUNTING_MODE_ENABLED;
		out.shortcuts.clear();
		auto &mods = out.shortcuts.emplace_back(Control::Shortcut{"framework:mods_key", shown(s.options.mods_key)});
		mods.row = s.mods_key_lost;
		if (s.mods_key_owner != None)
			mods.index = s.mods_key_owner;
		out.shortcuts.push_back({"framework:reload", shown(s.options.reload_key.empty() ?
			setting(L"Hunting", L"reload_config") : s.options.reload_key)});
		out.shortcuts.push_back({"framework:capture", shown(setting(L"Hunting", L"analyse_frame"))});
		for (const auto &bind : s.binds)
			out.shortcuts.push_back({"bind:" + bind.name, shown(bind.key)});
		return s.hotkeys;
	}

	const std::vector<std::string> &files() override
	{
		auto &s = state();
		if (s.paths.empty())
			for (const auto &file : s.files)
				if (auto path = ClientPath(file.path); !path.empty())
					s.paths.push_back(std::move(path));
		return s.paths;
	}

	Error press(uint32_t index, bool back) override
	{
		auto &s = state();
		if (index >= s.keys.size())
			return Error::NotFound;
		if (!PackOn(s.keys[index].script))
			return Error::Inactive;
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
		if (hide && s.rehearsal)
			s.rehearsal = 1; // there is nothing to rehearse with
		log(hide ? "Mods hidden" : "Mods shown");
		return true;
	}

	void reload() override { GetHost().reload(); }
	void log(const std::string &line) override { LogInfo("%s\n", line.c_str()); }
} engine;

// The engine takes a key that is held through a reload for a new press. Of the
// keys here, that would reload again and again, or undo what was just done.
class UserKey : public InputListener {
	virtual void press() = 0;
	void DownEvent(HackerDevice *) final
	{
		if (!state().fresh)
			press();
	}
};

// A key of a script, which works as long as its Mod is on and, at the keyboard, not silenced.
class ScriptKey final : public InputListener {
	std::shared_ptr<InputListener> key;
	uint32_t script;
	bool own; // the user's own binding, which a silenced Mod still has
public:
	ScriptKey(std::shared_ptr<InputListener> key, uint32_t script, bool own) : key(std::move(key)), script(script), own(own) {}
	void DownEvent(HackerDevice *device) override
	{
		if (own ? PackOn(script) : keys_open(script))
			key->DownEvent(device);
	}
	void UpEvent(HackerDevice *device) override { key->UpEvent(device); }
};

class ModsKey final : public UserKey {
	void press() override { engine.hide(!hidden); }
};

class ReloadKey final : public UserKey {
	void press() override { engine.reload(); }
};

class TrackKey final : public UserKey {
	size_t track;
	Bind bind;
public:
	TrackKey(size_t track, const Bind &bind) : track(track), bind(bind) {}
	void press() override
	{
		if (hidden)
			return;
		auto &animations = *state().animations;
		const auto &row = animations.tracks()[track];
		if (row.suspended)
			return;
		switch (bind.action) {
		case Bind::Toggle:
			if (row.active && !row.paused) animations.pause(track);
			else animations.play(track);
			break;
		case Bind::Play: animations.play(track); break;
		case Bind::Pause: animations.pause(track); break;
		case Bind::Stop: animations.stop(track); break;
		case Bind::Speed: animations.speed(track, bind.speed); break;
		default: break;
		}
	}
};

void register_key(const wchar_t *what, const std::string &chord, std::shared_ptr<InputListener> listener)
{
	RegisterKeyBinding(what, wide(chord).c_str(), std::move(listener), 0, 0, 0, InputDisableScope::ALL);
}

// The hide key gives way to every other use of the same keys.
void bind_mods_key()
{
	auto &s = state();
	s.mods_key_lost.clear();
	s.mods_key_owner = None;
	if (s.options.mods_key.empty())
		return;
	const auto wanted = codes(s.options.mods_key);
	static constexpr std::pair<const wchar_t *, const char *> runtime[]{
		{L"reload_config", "framework:reload"}, {L"wipe_user_config", "hunting:wipe_user_config"},
		{L"toggle_hunting", "hunting:toggle_hunting"}, {L"show_original", "hunting:show_original"},
		{L"monitor_performance", "hunting:monitor_performance"}, {L"freeze_performance_monitor", "hunting:freeze_performance_monitor"},
	};
	if (codes(s.options.reload_key) == wanted)
		s.mods_key_lost = "framework:reload";
	for (const auto &[key, row] : runtime)
		if (s.mods_key_lost.empty() && codes(setting(L"Hunting", key)) == wanted)
			s.mods_key_lost = row;
	for (uint32_t i = 0; i < s.keys.size() && s.mods_key_lost.empty() && s.mods_key_owner == None; ++i) {
		if (!s.keys[i].bound || !keys_open(s.keys[i].script))
			continue;
		for (const auto *list : {&s.keys[i].keys, &s.keys[i].back})
			for (const auto &chord : *list)
				if (codes(chord) == wanted)
					s.mods_key_owner = i;
	}
	if (s.mods_key_lost.empty() && s.mods_key_owner == None)
		register_key(L"mods_key", s.options.mods_key, std::make_shared<ModsKey>());
	else
		warn(L"mira-options.ini: mods_key is already in use and stays off");
}

void bind_user_keys()
{
	auto &s = state();
	const auto rows = s.animations->tracks();
	// The script of a Mod that is switched off is not there, which is no mistake:
	const auto leave_out = [&](const Bind &bind, const wchar_t *what, const std::wstring &name) {
		const auto file = wide(bind.file);
		if (file == L"d3dx.ini" || std::any_of(s.files.begin(), s.files.end(), [&](const Script &script) { return lower(script.path) == file; }))
			warn(L"mira-binds.ini: " + std::wstring(what) + L"\n - " + name);
		else
			LogInfoW(L"mira-binds.ini: %ls waits for %ls\n", name.c_str(), file.c_str());
		return true;
	};
	std::erase_if(s.binds, [&](const Bind &bind) {
		const auto name = L"[Bind" + wide(bind.name) + L"]";
		if (bind.section.empty()) {
			const auto track = std::find_if(rows.begin(), rows.end(), [&](const Track &row) {
				return lower(wide(row.source)) == wide(bind.file) && (bind.track.empty() || lower(wide(row.name)) == lower(wide(bind.track)));
			});
			if (track == rows.end())
				return leave_out(bind, L"no such animation track", name);
			register_key(name.c_str(), bind.key, std::make_shared<TrackKey>(track - rows.begin(), bind));
			return false;
		}
		for (const auto &section : s.keys) {
			if (section.script == None || lower(s.files[section.script].path) != wide(bind.file))
				continue;
			if (section_name(section.id, wcslen(L"Key"), &s.files[section.script]) != bind.section)
				continue;
			auto cycle = std::dynamic_pointer_cast<KeyOverrideCycle>(section.key);
			if (bind.action == Bind::Press)
				register_key(name.c_str(), bind.key, std::make_shared<ScriptKey>(section.key, section.script, true));
			else if (cycle)
				register_key(name.c_str(), bind.key, std::make_shared<ScriptKey>(std::make_shared<KeyOverrideCycleBack>(cycle), section.script, true));
			else
				break;
			return false;
		}
		return leave_out(bind, L"no such [Key...] section for this action", name);
	});
}

std::string file_text(const std::wstring &path)
{
	std::ifstream in(path, std::ios::binary);
	return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string();
}

std::filesystem::path packs_file()
{
	wchar_t path[MAX_PATH];
	return GetModuleFileName(migoto_handle, path, MAX_PATH) ? std::filesystem::path(path).replace_filename(L"mira-packs.ini") : std::filesystem::path();
}

// Mods that the user has switched off. What a tool has switched since stays until the file is another one.
void read_choices()
{
	auto &s = state();
	auto &outcome = SettingsFiles::Begin("packs");
	const auto text = file_text(packs_file());
	if (text == s.choices_text)
		return;
	if (const auto error = ReadPackChoices(text, s.choices); error.empty()) {
		s.choices_text = text;
	} else {
		outcome.refuse("mira-packs.ini", error);
		warn(L"mira-packs.ini: " + wide(error) + L", the previous choices stay in effect");
	}
}

void read_settings()
{
	auto &s = state();
	read_choices();
	wchar_t folder[MAX_PATH];
	if (!GetModuleFileName(migoto_handle, folder, MAX_PATH))
		return;
	wcsrchr(folder, L'\\')[1] = 0;

	std::vector<std::string> notes;
	Options options;
	const auto error = read_options(file_text(folder + std::wstring(L"mira-options.ini")), known_key, options, notes);
	if (error.empty()) s.options = options;
	else warn(L"mira-options.ini: " + wide(error) + L", the previous settings stay in effect");
	for (const auto &name : notes)
		LogInfo("mira-options.ini: %s is not known to this version\n", name.c_str());

	notes.clear();
	s.binds = read_binds(file_text(folder + std::wstring(L"mira-binds.ini")), known_key, notes);
	for (const auto &note : notes)
		warn(L"mira-binds.ini: " + wide(note));
	s.pipe_tried = false;
}

const std::vector<std::string> &pack_names()
{
	auto &s = state();
	if (s.pack_names.empty())
		for (const auto &pack : s.folders.packs)
			s.pack_names.push_back(ClientPath(pack.path));
	return s.pack_names;
}

std::optional<std::string> perf(const Control::Call &call)
{
	auto &s = state();
	if (s.script_names.empty())
		for (const auto &file : s.files)
			s.script_names.push_back(ClientPath(file.path));
	return Perf::Command(call, {s.script_names, pack_names(), s.generation, hidden, GameInFront, [](bool hide) { engine.hide(hide); }});
}

// ---- Mods that are switched off and on ----

// How long a Mod rehearses. In the first frame it may only find out that it is there, in the second it gathers its
// skeleton, which is passed on at the end of it, and one is to spare.
constexpr unsigned RehearsalFrames = 3;
// How long a host may hold them back for what they still load. The pipe waits for twice that.
constexpr unsigned LongestRehearsal = 5000; // ms

// What was made from the scripts for clients is another one now.
void keys_changed()
{
	auto &s = state();
	s.list.reset();
	s.hotkeys.reset();
	s.hotkey_files.clear();
	++s.generation;
}

// A held key is let go, as nothing else would do it any more.
template <class Of> void release_keys(Of &&of)
{
	auto &s = state();
	for (const auto &section : s.keys)
		if (auto *key = dynamic_cast<KeyOverride *>(section.key.get()); key && MiraKeyAccess::active(*key) && of(section.script))
			key->UpEvent(s.device);
}

// Everything but the engine's lists follows s.pack_on.
void follow_packs()
{
	auto &s = state();
	const auto off = [](uint32_t script) { return !PackOn(script); };
	s.animations->suspend(off);
	if (media_in_use)
		SilenceMedia(off);
	for (const auto &then : switched())
		then();
}

void settle_packs()
{
	auto &s = state();
	s.rehearsal = 0;
	release_keys([&](uint32_t script) { const auto pack = s.folders.Of(script); return pack != NoPack && s.pack_on[pack] && !s.pack_next[pack]; });
	s.pack_on = s.pack_next;
	std::vector<Packs::Part> parts;
	for (const bool on : s.pack_on)
		parts.push_back(on ? Packs::Part::On : Packs::Part::Off);
	Packs::Apply(s.folders, parts, s.device);
	follow_packs();
	keys_changed();
	LogInfo("Mods switched: %Iu of %Iu off\n", size_t(std::count(s.pack_on.begin(), s.pack_on.end(), false)), s.pack_on.size());
}

// Puts s.choices into effect, after a rehearsal if one of these Mods can have any.
void switch_packs()
{
	auto &s = state();
	if (s.rehearsal)
		settle_packs();
	s.pack_next.clear();
	for (const auto &pack : s.folders.packs)
		s.pack_next.push_back(s.choices.On(FoldedPath(pack.path)));
	if (s.pack_next == s.pack_on)
		return;
	bool added = false;
	std::vector<Packs::Part> parts;
	for (size_t i = 0; i < s.pack_on.size(); ++i) {
		added |= s.pack_next[i] && !s.pack_on[i];
		parts.push_back(s.pack_on[i] ? s.pack_next[i] ? Packs::Part::On : Packs::Part::Leaves : s.pack_next[i] ? Packs::Part::Rehearses : Packs::Part::Off);
	}
	if (!added || !Packs::host.rehearse || hidden)
		return settle_packs();
	Packs::Apply(s.folders, parts, s.device);
	s.rehearsal = RehearsalFrames;
	s.rehearsed = GetTickCount64();
}

// Puts what s.choices says about keys into effect.
void switch_pack_keys()
{
	auto &s = state();
	std::vector<std::optional<bool>> keys;
	for (const auto &pack : s.folders.packs)
		keys.push_back(PackChoices::For(s.choices.keys, FoldedPath(pack.path)));
	if (keys == s.pack_keys)
		return;
	const bool loading = s.pack_keys.size() != keys.size();
	s.pack_keys = std::move(keys);
	if (loading)
		return;
	release_keys([](uint32_t script) { return !keys_open(script); });
	keys_changed();
}

std::optional<Control::Reply> pack(const Control::Call &call)
{
	using namespace Control;
	auto &s = state();
	static LARGE_INTEGER began, frequency;
	const auto done = [&] {
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return reload_reply(call.id, {true, {}, s.generation, uint32_t(s.files.size()), s.warnings, double(now.QuadPart - began.QuadPart) * 1000 / double(frequency.QuadPart)});
	};
	if (call.again)
		return s.rehearsal ? std::optional<Reply>() : done();
	const auto request = parse_pack(call.args);
	if (!request)
		return error_reply(call.id, Error::Malformed);
	const auto &names = pack_names();
	if (request->kind == PackRequest::List) {
		s.index_wanted = true; // one of them is likely to be switched next
		std::vector<PackRow> rows(s.folders.packs.size());
		for (size_t i = 0; i < rows.size(); ++i)
			rows[i] = {names[i], s.pack_on[i], s.pack_keys[i].value_or(false), s.folders.packs[i].scripts};
		for (size_t i = 0; i < s.files.size(); ++i)
			if (const auto pack = s.folders.Of(uint32_t(i)); pack != NoPack && !s.pack_keys[pack])
				rows[pack].keys |= !s.files[i].silent; // as long as any script of it has its own
		for (const auto &section : s.keys)
			if (const auto pack = s.folders.Of(section.script); pack != NoPack)
				++rows[pack].bindings;
		for (const auto &need : s.needs) {
			// Only the last one that is left of those that could do has to stay:
			uint32_t last = NoPack, count = 0;
			for (const auto i : need.providers)
				if (s.pack_on[i])
					last = i, ++count;
			if (s.pack_on[need.user] && count == 1)
				if (auto &by = rows[last].required_by; by.empty() || by.back() != need.user)
					by.push_back(need.user);
		}
		return Reply([id = std::string(call.id), generation = s.generation, rows = std::move(rows)] { return packs_reply(id, generation, rows); });
	}
	if (request->generation != s.generation)
		return error_reply(call.id, Error::Stale);
	for (const auto *list : {&request->on, &request->off})
		for (const auto i : *list)
			if (i >= names.size())
				return error_reply(call.id, Error::NotFound);
	QueryPerformanceFrequency(&frequency);
	QueryPerformanceCounter(&began);
	if (request->kind == PackRequest::Keys) {
		for (const auto *list : {&request->on, &request->off})
			for (const auto i : *list)
				s.choices.keys[FoldedPath(s.folders.packs[i].path)] = list == &request->on;
		switch_pack_keys();
		return done();
	}
	if (const auto blocking = BrokenNeeds(s.pack_on, s.needs, {request->off.begin(), request->off.end()}); !blocking.empty() && !request->force) {
		for (const auto *need : blocking)
			engine.log("Mod kept for " + names[need->user] + " name=" + need->name);
		return required_reply(call.id, names, blocking);
	}
	for (const auto i : request->on)
		PackChoices::Choose(s.choices.on, FoldedPath(s.folders.packs[i].path), true, true);
	for (const auto i : request->off)
		PackChoices::Choose(s.choices.on, FoldedPath(s.folders.packs[i].path), false, true);
	switch_packs();
	return s.rehearsal ? std::optional<Reply>() : done();
}

// What variables hold now, for a tool that shows many of them all the time.
std::optional<Control::Reply> values(const Control::Call &call)
{
	using namespace Control;
	auto &s = state();
	const auto &args = call.args;
	uint32_t generation{}, pack{};
	std::vector<uint32_t> wanted;
	const bool of_pack = args.size() == 3 && args[1] == "pack";
	if ((args.size() != 2 && !of_pack) || !whole(args[0], generation) || !(of_pack ? whole(args[2], pack) : parse_indices(args[1], wanted)))
		return error_reply(call.id, Error::Malformed);
	if (generation != s.generation)
		return error_reply(call.id, Error::Stale);
	const Share share;
	if (!number_variables(&share))
		return {};
	if (of_pack) {
		if (pack >= s.folders.packs.size())
			return error_reply(call.id, Error::NotFound);
		std::set<uint32_t> own;
		for (const auto &section : s.keys)
			if (s.folders.Of(section.script) == pack)
				MiraKeyAccess::variables(*section.key, [&](CommandListVariable *variable) { own.insert(s.variable_index[variable]); });
		wanted.assign(own.begin(), own.end());
	}
	std::vector<std::pair<uint32_t, float>> found;
	for (const uint32_t index : wanted) {
		if (index >= s.variables.size())
			return error_reply(call.id, Error::NotFound);
		found.emplace_back(index, s.variables[index]->fval);
	}
	return Reply([id = std::string(call.id), generation, found = std::move(found)] {
		auto w = reply_head(id, true);
		w.field("generation", generation).key("values").open('[');
		for (const auto &[index, value] : found)
			w.open('{').field("index", index).field("value", value).close('}');
		return w.close(']').close('}').take();
	});
}

const bool packs_known = SettingsFiles::Add("packs", [] { return std::vector<std::filesystem::path>{packs_file()}; }, [] {
	read_choices();
	if (!GetHost().ready())
		return;
	switch_pack_keys();
	switch_packs();
});

// Which Mods would miss something without another one.
void find_needs()
{
	auto &s = state();
	std::map<std::pair<uint32_t, std::vector<uint32_t>>, std::string> found;
	for (const auto &[pair, name] : s.uses) {
		const uint32_t user = s.folders.Of(pair.first);
		if (user == NoPack)
			continue;
		std::set<uint32_t> givers;
		for (uint32_t i = pair.second; i != None; i = s.files[i].next)
			givers.insert(s.folders.Of(i));
		if (givers.contains(user) || givers.contains(NoPack))
			continue;
		auto &known = found[{user, {givers.begin(), givers.end()}}];
		if (const auto text = utf8(name); known.empty() || text < known)
			known = text;
	}
	s.needs.clear();
	for (auto &[key, name] : found)
		s.needs.push_back({key.first, key.second, std::move(name)});
	s.uses.clear();
}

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
	bool audible = false;
	for (const auto &line : *vector) {
		auto key = lower(std::wstring(line.first));
		if (section.kind == Animated::Track && key.starts_with(L"sound"))
			audible = true; // for SoundTrack, which reads them itself
		else
			lines.emplace_back(utf8(key), utf8(line.second));
	}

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

	std::string error;
	if (section.kind == Animated::Curve) {
		error = s.animations->add_curve(lines, resolve, section.script);
	} else if (section.kind == Animated::Motion) {
		error = s.animations->add_motion_clock(lines, resolve, section.script);
	} else {
		const auto prefix = wcslen(L"NativeAnimation");
		auto name = section_name(section.id, prefix, script).substr(prefix);
		const auto source = script ? script->path : L"d3dx.ini";
		if (name.empty())
			name = utf8(source.substr(source.find_last_of(L"\\/") + 1));
		error = s.animations->add_track(utf8(source), name, lines, resolve, section.script);
		SoundTrack sound;
		if (error.empty() && audible && sound.Parse(section.id.c_str(), space.empty() ? nullptr : &space))
			s.sounds.emplace_back(s.animations->tracks().size() - 1, std::move(sound));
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
	s.sounds.clear();
	s.parts.clear();
	s.silent.clear();
	s.paths.clear();
	s.script_names.clear();
	s.pack_names.clear();
	s.variables.clear();
	s.variable_index.clear();
	s.numbered = 0;
	s.list.reset();
	s.hotkeys.reset();
	s.hotkey_files.clear();
	s.warnings = 0;
	s.section = nullptr;
	s.lines = nullptr;
	s.open = None;
	parsed_script = None;
	ForgetNativeSounds();
	s.folders = {};
	s.uses.clear();
	s.used_space.clear();
	s.used = None;
	s.needs.clear();
	s.pack_on.clear();
	s.pack_keys.clear();
	s.rehearsal = 0;
	s.packs_due = s.index_wanted = false;
	Control::configured_log_level = int(gLogVerbosity);
	Packs::Forget();
	// The scripts' operands point into the old tracks until they are gone.
	s.previous = std::exchange(s.animations, std::make_unique<Animations>());
	read_settings();
}

void File(const std::wstring &path, const std::wstring &name_space)
{
	// Neither d3dx.ini, which has no name here, nor the saved settings.
	auto &s = state();
	s.open = None;
	if (path.empty() || path == G->user_config)
		return;
	const auto index = uint32_t(s.files.size());
	s.open = index;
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

uint32_t Section(const std::wstring &section, const void *lines, size_t count)
{
	auto &s = state();
	const auto script = s.open;
	if (lines)
		s.parts.push_back({lines, count, script});
	if ((section[0] | 0x20) != L'n')
		return script;
	const auto starts = [&](const wchar_t *with) { return !fast_wcsnicmp(section.c_str(), with, wcslen(with)); };
	const auto kind = starts(L"NativeCurve") ? Animated::Curve : starts(L"NativeMotionClock") ? Animated::Motion : Animated::Track;
	if (kind == Animated::Track && !starts(L"NativeAnimation"))
		return script;
	std::wstring space;
	const bool named = get_section_namespace(section.c_str(), &space);
	s.sections.push_back({section, named ? script : None, kind});
	if (named && kind == Animated::Track)
		s.files[script].animated = true;
	return script;
}

void Line(const wchar_t *section, const void *lines, size_t index)
{
	auto &s = state();
	if (section != s.section || lines != s.lines || !index) {
		s.section = section;
		s.lines = lines;
		parsed_script = get_section_script(section);
		s.part = lines && parsed_script == None ? 0 : s.parts.size();
	}
	for (; s.part < s.parts.size(); ++s.part) {
		const auto &part = s.parts[s.part];
		if (part.lines != lines)
			continue;
		if (part.start > index)
			break;
		parsed_script = part.script;
	}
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

void OtherFile(const std::wstring &folder, const wchar_t *name)
{
	if (!fast_wcsicmp(name, Marker))
		state().silent.push_back(lower(folder) + L'\\');
}

bool KeysBound() { return !state().options.menu_only; }

std::shared_ptr<InputListener> Bound(const wchar_t *section, const std::shared_ptr<InputListener> &key)
{
	return std::make_shared<ScriptKey>(key, get_section_script(section), false);
}

void Needs(const std::wstring &name)
{
	auto &s = state();
	const size_t from = name.find(L'\\') + 1, to = name.rfind(L'\\');
	if (parsed_script == None || !from || to < from)
		return;
	// Nearly all of them name the framework, line after line:
	if (name.compare(from, to - from, s.used_space)) {
		s.used_space = name.substr(from, to - from);
		s.used = first_file(s.used_space);
		// What is outside of Mods cannot be switched off.
		if (s.used != None && s.files[s.used].next == None && fast_wcsnicmp(s.files[s.used].path.c_str(), L"Mods\\", 5))
			s.used = None;
	}
	if (s.used != None && s.used != parsed_script)
		s.uses.try_emplace({parsed_script, s.used}, name);
}

void Needs(const CustomResource &resource)
{
	if (resource.filename.empty() && !resource.initial_data_size && !resource.media)
		Needs(resource.name);
}

uint32_t PackOf(uint32_t script) { return state().folders.Of(script); }

bool PackOn(uint32_t script)
{
	const auto &s = state();
	const uint32_t pack = s.folders.Of(script);
	return pack == NoPack || s.pack_on[pack];
}

void OnPacksSwitched(std::function<void()> then) { switched().push_back(std::move(then)); }

void Key(const wchar_t *section, KeyOverrideType type, const std::shared_ptr<KeyOverrideBase> &key)
{
	auto &s = state();
	const auto script = get_section_script(section);
	auto &added = s.keys.emplace_back(KeySection{section, script, type, key, KeysBound()});
	if (added.bound) {
		added.keys = chords(section, L"Key");
		added.back = chords(section, L"Back");
	}
}

void Warned() { ++state().warnings; }

std::string ClientPath(const std::wstring &path) { return relative(utf8(path)); }

std::wstring Namespace(const std::wstring &path)
{
	const auto &files = state().files;
	const auto file = std::find_if(files.begin(), files.end(), [&](const auto &f) { return f.path == path; });
	return file == files.end() ? std::wstring() : space_of(*file);
}

std::string ClientSection(std::wstring section, size_t prefix, const std::wstring &name_space)
{
	if (!name_space.empty())
		section.erase(prefix, name_space.size() + 2);
	return utf8(lower(std::move(section)));
}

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
		file.clock = s.animations->script_clock(utf8(file.path), utf8(file.path.substr(file.path.find_last_of(L'\\') + 1)), index);
	return file.clock;
}

void Loaded()
{
	auto &s = state();
	s.section = nullptr;
	s.lines = nullptr;
	parsed_script = None;
	std::vector<std::wstring> paths;
	for (auto &file : s.files) {
		paths.push_back(file.path);
		if (!s.silent.empty()) {
			const auto low = lower(file.path);
			file.silent = std::any_of(s.silent.begin(), s.silent.end(), [&](const auto &folder) { return low.starts_with(folder); });
		}
	}
	s.folders = PackFolders::From(paths);
	Perf::SetScripts(s.folders.owners, uint32_t(s.folders.packs.size()));
	find_needs();
	for (const auto &pack : s.folders.packs)
		s.pack_on.push_back(s.choices.On(FoldedPath(pack.path)));
	s.packs_due = std::find(s.pack_on.begin(), s.pack_on.end(), false) != s.pack_on.end();
	switch_pack_keys();
	for (const auto &section : s.sections)
		add_section(section);
	if (const size_t dropped = s.animations->finish(s.previous.get()))
		warn(L"A [NativeCurve...] section reads the output of another one\n - " + std::to_wstring(dropped) + L" left out");
	s.previous.reset();
	s.parts = {};
	s.sections = {};
	if (!s.options.reload_key.empty())
		register_key(L"reload_key", s.options.reload_key, std::make_shared<ReloadKey>());
	bind_mods_key();
	if (!s.files.empty()) // the load at the start can leave the scripts for later
		bind_user_keys();
	++s.generation;
	s.fresh = true;
}

// Mods that are off from the start. Their sections are only complete by now, and nothing of them has run.
static void packs_loaded()
{
	auto &s = state();
	if (!std::exchange(s.packs_due, false))
		return;
	std::vector<Packs::Part> parts;
	for (const bool on : s.pack_on)
		parts.push_back(on ? Packs::Part::On : Packs::Part::Off);
	Packs::Apply(s.folders, parts, s.device);
	follow_packs();
	LogInfo("Mods off since the load: %Iu of %Iu\n", size_t(std::count(s.pack_on.begin(), s.pack_on.end(), false)), s.pack_on.size());
}

void Reloaded(float seconds)
{
	Unreal::Reload();
	auto &s = state();
	packs_loaded();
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
	packs_loaded();
	if (s.rehearsal && !--s.rehearsal) {
		if (Packs::host.ready && !hidden && GetTickCount64() - s.rehearsed < LongestRehearsal && !Packs::host.ready())
			s.rehearsal = 1;
		else
			settle_packs();
	}
	if (s.index_wanted) {
		const Control::Share share;
		s.index_wanted = !Packs::Index(s.folders, &share);
	}
	s.animations->observe(host.frame());
	if (Perf::active)
		if (const auto hide = Perf::Frame(hidden, s.generation, GameInFront, [](const std::string &line) { engine.log(line); }))
			engine.hide(*hide);
	if (s.service.running() != s.options.control_pipe && !std::exchange(s.pipe_tried, true)) {
		if (s.options.control_pipe) {
			for (const char *name : {"animation", "binds", "menu_only", "mods_key", "set"})
				Control::add_feature(name);
			Control::RegisterCommands();
			Control::add_command("perf", perf);
			Control::add_feature("perf");
			Control::add_command("pack", pack);
			Control::add_feature("pack");
			Control::add_command("values", values);
			Control::add_feature("values");
			s.service.start(engine, host.version);
		} else {
			s.service.stop();
			engine.log("Control pipe closed by mira-options.ini");
		}
	}
	if (!Unreal::idle)
		Unreal::Frame();
	s.service.begin(engine);
	if (s.animations->watches_motion())
		s.animations->perform(StageNow());
	s.animations->tick(host.time());
	// A sound that is not followed falls silent by itself.
	if (!hidden)
		for (auto &[index, sound] : s.sounds)
			if (const auto &track = s.animations->tracks()[index]; track.active && !track.paused && !track.stopped && !track.finished && !track.suspended)
				sound.Follow(device, track.seconds, track.speed);
}

void FrameInput(HackerDevice *device)
{
	auto &s = state();
	s.device = device;
	s.fresh = false;
	if (s.service.acting())
		s.service.act(engine);
	if (hidden)
		GetHost().hide_mods(true); // releasing the show_original key turns them on
}

void FrameEnd() { state().animations->sample(); }

void Shutdown()
{
	state().service.stop();
	Unreal::Shutdown();
}

}
