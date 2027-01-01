#include "Scripts.h"

#include "Animation.h"
#include "Host.h"

#include "globals.h"
#include "IniHandler.h"

#include <algorithm>
#include <unordered_map>

namespace Mira::Scripts {

namespace {

constexpr uint32_t None = UINT32_MAX;

struct Script {
	std::wstring path;
	std::wstring name_space; // empty when it is the path
	uint32_t next = None;    // the next file in the same namespace
	const ScriptClock *clock = nullptr;
	bool animated = false;   // has [NativeAnimation...] sections, so its own time stays alone
};
struct AnimationSection { std::wstring id; uint32_t script; bool curve; };
// Where another file's lines start in a section like [Present]. Kept only for
// files that chose a namespace, since the lines name that and not the file.
struct Part { const void *lines; size_t start; uint32_t script; };

struct State {
	std::vector<Script> files;
	std::unordered_map<uint64_t, uint32_t> by_namespace; // its first file
	std::vector<AnimationSection> sections;
	std::vector<Part> parts;
	size_t moved = 0; // parts already past in Moved()
	std::unique_ptr<Animations> animations = std::make_unique<Animations>(), previous;

	const wchar_t *section = nullptr; // where the parser is
	const void *lines = nullptr;
	size_t line = 0;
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

// [NativeAnimation\name\space\Idle] is `nativeanimationidle`.
std::string section_name(const std::wstring &id, size_t prefix, const Script *script)
{
	std::wstring name = id;
	if (script)
		name.erase(prefix, space_of(*script).size() + 2);
	return utf8(lower(name));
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
	s.sections.clear();
	s.parts.clear();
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
}

void Reloaded(float) { state().animations->publish(); }

void FrameBegin()
{
	auto &s = state();
	const auto &host = GetHost();
	if (!host.ready())
		return;
	s.animations->observe(host.frame());
	s.animations->tick(host.time());
}

void FrameEnd() { state().animations->sample(); }

}
