#include "Match.h"

#include "MatchCommand.h"
#include "MatchMesh.h"
#include "Scripts.h"
#include "SettingsFiles.h"

#include "globals.h"
#include "CommandList.h"
#include "HackerContext.h"
#include "HackerInputLayout.h"
#include "IniHandler.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <io.h>

namespace Mira::Match {

Filter filter;

namespace {

constexpr float ShapeKeyLoader = 3381.3333f; // the filter_index WWMI gives the game's shader
constexpr uint32_t SaveInterval = 600;       // frames, for what can wait
constexpr wchar_t SettingsFile[] = L"mira-match.ini", RecordFile[] = L"mira-remap.txt";

// A section as the config parser keeps it until the scripts are loaded.
struct Place {
	const std::wstring *section, *ini_namespace;
	const IniSectionVector *lines;
};

// What the lines of a script say about its meshes.
struct Facts {
	struct Bones { uint32_t hash; Segment segment; uint32_t count; };
	std::vector<Bones> bones; // by hash
	std::vector<uint32_t> shape_hashes;
	std::vector<ShapeBatch> shapes;
};

bool exact(const FuzzyMatch &m) { return m.op == FuzzyMatchOp::EQUAL && m.rhs_type1 == FuzzyMatchOperandType::VALUE && m.mask == UINT_MAX; }
bool names_mesh(const TextureOverride &t) { return t.match_first_index.op != FuzzyMatchOp::ALWAYS || t.match_index_count.op != FuzzyMatchOp::ALWAYS; }

wchar_t lower(wchar_t c) { return c >= L'A' && c <= L'Z' ? wchar_t(c + 32) : c; }
std::wstring lower(std::wstring s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return lower(c); });
	return s;
}
// The same without a copy, for lines there may be a million of. What is looked for is in lower case.
bool starts(std::wstring_view s, std::wstring_view with)
{
	return s.size() >= with.size() && std::equal(with.begin(), with.end(), s.begin(), [](wchar_t w, wchar_t c) { return w == lower(c); });
}
bool same(std::wstring_view s, std::wstring_view other) { return s.size() == other.size() && starts(s, other); }
bool has(std::wstring_view s, std::wstring_view part)
{
	return std::search(s.begin(), s.end(), part.begin(), part.end(), [](wchar_t c, wchar_t w) { return lower(c) == w; }) != s.end();
}

class Engine final : public Host {
public:
	std::vector<std::wstring> scripts;
	std::unordered_map<std::wstring, uint32_t> script_ids;
	std::unordered_map<std::wstring, uint32_t>::const_iterator last_script = script_ids.end();
	bool idle = false; // no resource holds any sections while a config is loaded

	bool scripted(uint32_t hash) override { return G->mTextureOverrideMap.contains(hash); }

	Needs needs(uint32_t script, uint32_t hash) override
	{
		const Facts &f = facts_of(script);
		Needs out = {{}, f.shape_hashes, f.shapes};
		for (const Facts::Bones &b : std::ranges::equal_range(f.bones, hash, {}, &Facts::Bones::hash))
			out.bones.push_back({b.segment, b.count});
		return out;
	}
	// The facts of these scripts, as their lines are not there any longer after this.
	void keep(const std::vector<uint32_t> &of)
	{
		for (uint32_t script : of)
			facts_of(script);
		places = {};
		indexed = true;
	}

	void remap(uint32_t from, uint32_t to, std::span<const uint32_t> of) override
	{
		retire(to);
		std::vector<TextureOverride*> &list = remapped[to];
		const auto i = G->mTextureOverrideMap.find(from);
		if (i != G->mTextureOverrideMap.end())
			for (TextureOverride &t : i->second)
				if (std::ranges::find(of, t.tally.script) != of.end())
					list.push_back(&t);
		refresh(to);
	}
	void unmap(uint32_t, uint32_t to) override
	{
		retire(to);
		refresh(to);
	}
	void log(const std::string &line) override { LogInfo("Match: %s\n", line.c_str()); }

	const std::vector<TextureOverride*> *find(uint32_t hash) const
	{
		if (remapped.empty())
			return nullptr;
		const auto i = remapped.find(hash);
		return i == remapped.end() ? nullptr : &i->second;
	}
	// Where the sections of each script are. Made when the first script is in question, and only the
	// lines of those that are get looked at: a large library has a million of them.
	void index()
	{
		if (std::exchange(indexed, true))
			return;
		for (const wchar_t *kind : {L"TextureOverride", L"CommandList"})
			for_each_ini_section(kind, [&](const std::wstring &section, const std::wstring &path, const std::wstring &ini_namespace, const IniSectionVector &lines) {
				if (const uint32_t *script = script_id(path))
					places[*script].push_back({&section, &ini_namespace, &lines});
			});
	}
	// Null for one without [TextureOverride] sections.
	const uint32_t *script_id(const std::wstring &path)
	{
		// Sections of a script follow each other:
		if (last_script != script_ids.end() && last_script->first == path)
			return &last_script->second;
		last_script = script_ids.find(path);
		return last_script == script_ids.end() ? nullptr : &last_script->second;
	}
	void clear()
	{
		scripts.clear();
		script_ids.clear();
		last_script = script_ids.end();
		places.clear();
		facts.clear();
		remapped.clear();
		retired.clear();
		indexed = false;
	}

private:
	const Facts &facts_of(uint32_t script)
	{
		const auto known = facts.find(script);
		if (known != facts.end())
			return known->second;
		index();
		return facts.emplace(script, read(script)).first->second;
	}

	bool indexed = false;
	std::unordered_map<uint32_t, std::vector<Place>> places; // by script
	std::map<uint32_t, Facts> facts;                         // of the scripts asked for
	std::unordered_map<uint32_t, std::vector<TextureOverride*>> remapped;
	std::vector<decltype(remapped)::node_type> retired;

	// HackerContext::FindTextureOverrides() reads the list of a buffer without the lock, so it stays until the next load.
	void retire(uint32_t to)
	{
		if (auto list = remapped.extract(to))
			retired.push_back(std::move(list));
	}

	// Resources that were already matched against the sections have to do it again.
	void refresh(uint32_t hash) const
	{
		if (idle)
			return;
		EnterCriticalSectionPretty(&G->mResourcesLock);
		for (auto &[resource, info] : G->mResources) {
			if (info.hash == hash) {
				info.texture_override_hash = ~hash;
				info.texture_override_candidates.remapped = nullptr;
			}
		}
		LeaveCriticalSection(&G->mResourcesLock);
	}

	// A number as such, or a global variable of the script with its value from [Constants].
	static bool value(const IniLine &line, const std::wstring &ini_namespace, uint32_t *out)
	{
		float number;
		std::wstring text(line.second);
		lower_text(&text);
		if (text.starts_with(L'$')) {
			auto variable = command_list_globals.find(text.find(L'\\') != text.npos ? text : get_namespaced_var_name_lower(text, &ini_namespace));
			if (variable == command_list_globals.end())
				variable = command_list_globals.find(text);
			if (variable == command_list_globals.end())
				return false;
			number = variable->second.fval;
		} else if (!TryParseFloatLiteral(text, number)) {
			return false;
		}
		// Shaders get these as floats and make integers of them, too:
		*out = number > 0 && number < 4294967040.0f ? uint32_t(number) : 0;
		return true;
	}

	Facts read(uint32_t script)
	{
		Facts out;
		for (const Place &place : places[script]) {
			if (starts(*place.section, L"commandlist"))
				read_shapes(out, place);
			else
				read_mesh(out, place);
		}
		std::ranges::stable_sort(out.bones, {}, &Facts::Bones::hash);
		return out;
	}
	static void read_mesh(Facts &out, const Place &place)
	{
		uint32_t hash = 0, first = 0, count = 0, bones = 0;
		bool mesh = false;
		std::vector<uint32_t> stated;
		for (const IniLine &line : *place.lines) {
			const std::wstring_view key = line.first;
			if (same(key, L"hash"))
				hash = wcstoul(line.second.data(), nullptr, 16);
			else if (same(key, L"match_first_index"))
				mesh = true, first = wcstoul(line.second.data(), nullptr, 10);
			else if (same(key, L"match_index_count"))
				mesh = true, count = wcstoul(line.second.data(), nullptr, 10);
			else if (same(key, L"$\\wwmiv1\\vg_count") && value(line, *place.ini_namespace, &bones) && bones)
				stated.push_back(bones);
		}
		for (uint32_t n : stated)
			if (count)
				out.bones.push_back({hash, {first, count}, n});
		if (!hash || mesh)
			return;
		// Without the namespace, which has the names of folders in it:
		if (has(std::wstring_view(*place.section).substr(place.section->rfind(L'\\') + 1), L"shapekey")
				|| std::ranges::any_of(*place.lines, [](const IniLine &line) { return has(line.raw_line, L"shapekey"); }))
			out.shape_hashes.push_back(hash);
	}
	static void read_shapes(Facts &out, const Place &place)
	{
		constexpr std::wstring_view prefix = L"$\\wwmiv1\\shapekey_";
		ShapeBatch single = {0, ShapeBatch::AnyOffset}, batches[2] = {};
		for (const IniLine &line : *place.lines) {
			if (!starts(line.first, prefix))
				continue;
			const std::wstring key = lower(std::wstring(line.first.substr(prefix.size())));
			const std::wstring_view name = key;
			if (name == L"checksum")
				value(line, *place.ini_namespace, &single.checksum);
			for (int n = 0; n < 2; n++) {
				if (name == (n ? L"checksum_batch1" : L"checksum_batch0"))
					value(line, *place.ini_namespace, &batches[n].checksum);
				if (name == (n ? L"vertex_offset_original_batch1" : L"vertex_offset_original_batch0"))
					value(line, *place.ini_namespace, &batches[n].vertex_offset);
			}
		}
		for (const ShapeBatch &b : {single, batches[0], batches[1]})
			if (b.checksum)
				out.shapes.push_back(b);
	}
};

// Never destroyed: the process may end while the card still works on the copies.
Engine &engine = *new Engine;
Rules &rules = *new Rules(engine, filter);
MeshReader &reader = *new MeshReader;
bool loaded, by_vertex_buffer;
const char *disabled; // what keeps meshes from being looked for
uint32_t told;        // of how many meshes the log has the comparison of bones
uint32_t frame;
std::wstring folder; // of the runtime, with a backslash

// What matched before a reload, by section.
std::unordered_map<std::wstring, Tally> &kept = *new std::unordered_map<std::wstring, Tally>;

// Whether a vertex layout has bones, by its hash with the answer in the lowest bit.
std::array<std::atomic<uint64_t>, 256> layouts;
bool skinned(const HackerInputLayout &layout)
{
	const uint64_t hash = layout.GetLayoutHash() | 1;
	std::atomic<uint64_t> &slot = layouts[(hash ^ hash >> 32) >> 1 & 255];
	const uint64_t known = slot.load(std::memory_order_relaxed);
	if ((known | 1) == hash)
		return known & 1;
	const bool yes = !blend_indices(layout.GetElements(), layout.GetElementCount()).empty();
	slot.store(yes ? hash : hash & ~uint64_t(1), std::memory_order_relaxed);
	return yes;
}

struct Totals { uint32_t meshes, mesh_hits, textures, texture_hits; };
Totals totals()
{
	Totals t = {};
	for (const auto &[hash, list] : G->mTextureOverrideMap) {
		for (const TextureOverride &section : list) {
			const bool mesh = names_mesh(section), hit = section.tally.first != 0;
			(mesh ? t.meshes : t.textures)++;
			(mesh ? t.mesh_hits : t.texture_hits) += hit;
		}
	}
	return t;
}

std::string read_file(const std::wstring &path, size_t limit)
{
	std::string text;
	const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return text;
	LARGE_INTEGER size;
	DWORD read = 0;
	if (GetFileSizeEx(file, &size) && uint64_t(size.QuadPart) <= limit) {
		text.resize(size_t(size.QuadPart));
		if (!ReadFile(file, text.data(), DWORD(text.size()), &read, nullptr) || read != text.size())
			text.clear();
	}
	CloseHandle(file);
	return text;
}

// The version alone may be the engine's and never change, so when the program
// was linked and its size are part of it.
std::string game_version()
{
	std::string out = "0";
	const HMODULE program = GetModuleHandleW(nullptr);
	const HRSRC found = FindResourceW(program, MAKEINTRESOURCEW(1), RT_VERSION);
	const HGLOBAL resource = found ? LoadResource(program, found) : nullptr;
	const uint8_t *data = resource ? static_cast<const uint8_t*>(LockResource(resource)) : nullptr;
	// Three words and L"VS_VERSION_INFO" come before it. Its signature is left out of this code, as tools look for that
	// to find the version of this very file.
	constexpr DWORD fixed = 40;
	if (data && SizeofResource(program, found) >= fixed + sizeof(VS_FIXEDFILEINFO) && reinterpret_cast<const WORD*>(data)[1] == sizeof(VS_FIXEDFILEINFO)) {
		VS_FIXEDFILEINFO info;
		memcpy(&info, data + fixed, sizeof(info));
		char text[64];
		sprintf_s(text, "%u.%u.%u.%u", HIWORD(info.dwFileVersionMS), LOWORD(info.dwFileVersionMS), HIWORD(info.dwFileVersionLS), LOWORD(info.dwFileVersionLS));
		out = text;
	}
	std::wstring path(32768, L'\0');
	path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
	const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return out;
	uint8_t head[4096] = {};
	DWORD read = 0;
	LARGE_INTEGER size = {};
	if (ReadFile(file, head, sizeof(head), &read, nullptr) && GetFileSizeEx(file, &size)) {
		const LONG at = reinterpret_cast<const IMAGE_DOS_HEADER*>(head)->e_lfanew;
		if (at > 0 && at + sizeof(IMAGE_NT_HEADERS64) <= sizeof(head)) {
			char text[64];
			sprintf_s(text, "-%08lx-%llx", reinterpret_cast<const IMAGE_NT_HEADERS64*>(head + at)->FileHeader.TimeDateStamp, size.QuadPart);
			out += text;
		}
	}
	CloseHandle(file);
	return out;
}

// Written by the system's threads, so that no frame waits for a disk.
struct Save {
	static std::mutex mutex;
	static std::atomic<unsigned> last; // that was written or given up
	unsigned number;
	std::wstring path;
	std::string text; // or nothing, to delete it

	static void CALLBACK run(PTP_CALLBACK_INSTANCE, void *context)
	{
		const std::unique_ptr<Save> save(static_cast<Save*>(context));
		std::lock_guard lock(mutex);
		if (int(save->number - last) > 0) {
			save->write();
			last = save->number;
		}
	}
	bool write() const // or leaves the last one as it is
	{
		if (text.empty())
			return DeleteFileW(path.c_str());
		const std::wstring temporary = path + L".tmp";
		const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
			return false;
		DWORD written = 0;
		const bool ok = WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr) && written == text.size();
		CloseHandle(file);
		if (ok && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
			return true;
		DeleteFileW(temporary.c_str());
		return false;
	}
};
std::mutex Save::mutex;
std::atomic<unsigned> Save::last;
unsigned saves; // begun

void write(std::string text)
{
	auto job = std::make_unique<Save>(saves + 1, folder + RecordFile, std::move(text));
	if (TrySubmitThreadpoolCallback(Save::run, job.get(), nullptr)) {
		job.release();
		saves++;
	}
}

void save(bool all)
{
	if (const std::optional<Record> record = rules.take_record(all))
		write(write_record(*record));
}

// The file is read again next, or a tool is told that it is gone. It takes a few milliseconds.
void finish_saving()
{
	for (int i = 0; i < 1000 && Save::last != saves; i++)
		Sleep(1);
}

std::string summary(const Totals &t, uint32_t remapped, uint32_t suspected)
{
	char text[200];
	sprintf_s(text, "%u of %u mesh sections matched, %u by a new hash, %u in doubt; %u of %u texture sections", t.mesh_hits, t.meshes, remapped, suspected, t.texture_hits, t.textures);
	return text;
}

// Once for the numbers at hand, when there will be no more of them for now.
void tell_bones()
{
	const BoneCheck check = rules.bone_check();
	if (std::exchange(told, check.compared) != check.compared)
		LogInfo("Match: bone counts agree for %u of %u meshes the scripts know\n", check.agree, check.compared);
}

// Goes through the sections of all scripts, up to where the frame's share ends and on from there the next time.
class Walk {
	TextureOverrideMap::const_iterator at;
	bool begun = false;
public:
	void stop() { begun = false; }
	bool under_way() const { return begun; }
	template <class Visit> bool go(const Control::Share *share, Visit &&visit)
	{
		if (!std::exchange(begun, true))
			at = G->mTextureOverrideMap.begin();
		for (unsigned n = 1; at != G->mTextureOverrideMap.end(); ++at, ++n) {
			if (share && n % 32 == 0 && share->used())
				return false;
			for (const TextureOverride &t : at->second)
				visit(at->first, t);
		}
		begun = false;
		return true;
	}
};

void count(std::vector<ScriptMatches> &out, uint32_t hash, const TextureOverride &t)
{
	if (t.tally.script >= out.size())
		return;
	ScriptMatches &s = out[t.tally.script];
	if (!names_mesh(t)) {
		s.textures++;
		s.texture_hits += t.tally.first != 0;
		return;
	}
	s.meshes++;
	s.mesh_hits += t.tally.first != 0;
	const Rules::State state = rules.state(hash, t.tally.script);
	s.remapped += state.remapped;
	if (!state.remapped && state.doubt != Doubt::None && state.doubt != Doubt::Watching) {
		s.suspected++;
		s.doubt = state.doubt;
	}
}

std::vector<std::filesystem::path> settings_files() { return folder.empty() ? std::vector<std::filesystem::path>() : std::vector<std::filesystem::path>{folder + SettingsFile}; }

// Gives the rules the sections that are loaded, and what is known from before.
void start(const Settings &settings, bool remember)
{
	std::vector<Section> sections;
	// Regions of a buffer have hashes of their own, which are only known for the draws that sections name:
	disabled = G->track_region_hashes ? "track_region_hashes" : settings.watch ? nullptr : "watch";
	if (!disabled)
		for (const auto &[hash, list] : G->mTextureOverrideMap)
			for (const TextureOverride &t : list)
				if (exact(t.match_first_index) && exact(t.match_index_count))
					sections.push_back({hash, {t.match_first_index.val, t.match_index_count.val}, t.tally.script});
	static const std::string version = game_version();
	Record record;
	if (remember && !sections.empty())
		record = read_record(read_file(folder + RecordFile, size_t(4) << 20)).value_or(Record());
	rules.load(sections, settings, version, std::move(record));
	told = rules.bone_check().compared;
}

// Starts over with the scripts as they are. Draws may be looked at on other threads meanwhile, and the ones
// before keep the table they have.
void restart(const Settings &settings, bool remember)
{
	EnterCriticalSectionPretty(&G->mCriticalSection);
	if (remember)
		save(true);
	else
		write({});
	finish_saving();
	rules.unload();
	reader.clear(); // whatever was asked for the rules before
	start(settings, remember);
	LeaveCriticalSection(&G->mCriticalSection);
}

void read_settings_again()
{
	SettingsFiles::Begin("match");
	const Settings settings = read_settings(read_file(folder + SettingsFile, 65536));
	if (loaded && !(settings == rules.settings()))
		restart(settings, true);
}
const bool settings_known = SettingsFiles::Add("match", settings_files, read_settings_again);

// For the control channel, which asks on the render thread.
class Answers final : public Source {
	Walk walk;
	bool walked = false;
	std::vector<ScriptMatches> counted;
	std::vector<std::pair<uint32_t, const TextureOverride*>> found;
	std::vector<SectionMatches> named;
	std::vector<std::string> paths; // of the scripts, until the next load

	static std::string path_of(size_t script) { return engine.scripts[script].empty() ? "d3dx.ini" : Mira::Scripts::ClientPath(engine.scripts[script]); }
public:
	void begin() override
	{
		walk.stop();
		walked = false;
		found.clear();
		named.clear();
	}
	void unload()
	{
		begin();
		paths.clear();
	}

	Overview overview() override { return {G->frame_no + 1, rules.settings().remap, disabled, rules.bone_check()}; }
	std::optional<std::string> path(uint32_t script) override { return script < engine.scripts.size() ? std::optional(path_of(script)) : std::nullopt; }
	Scripts scripts() override
	{
		const Control::Share share;
		if (!walked && !walk.under_way())
			counted.assign(engine.scripts.size(), {});
		if (!walked && !(walked = walk.go(&share, [&](uint32_t hash, const TextureOverride &t) { count(counted, hash, t); })))
			return nullptr;
		for (; paths.size() < counted.size(); paths.push_back(path_of(paths.size())))
			if (share.used())
				return nullptr;
		for (size_t i = 0; i < counted.size(); i++)
			counted[i].path = paths[i];
		return std::make_shared<std::vector<ScriptMatches>>(std::move(counted));
	}
	Sections sections(uint32_t script) override
	{
		const Control::Share share;
		if (!walked) {
			const auto visit = [&](uint32_t hash, const TextureOverride &t) {
				if (t.tally.script == script)
					found.push_back({hash, &t});
			};
			if (!(walked = walk.go(&share, visit)))
				return nullptr;
			std::ranges::sort(found, {}, [](const auto &s) -> const std::wstring& { return s.second->ini_section; });
		}
		const std::wstring name_space = Mira::Scripts::Namespace(engine.scripts[script]);
		while (named.size() < found.size()) {
			if (share.used())
				return nullptr;
			const auto &[hash, t] = found[named.size()];
			const Rules::State state = names_mesh(*t) ? rules.state(hash, script) : Rules::State();
			named.push_back({Mira::Scripts::ClientSection(t->ini_section, wcslen(L"TextureOverride"), name_space), hash, state.remapped ? rules.target(hash) : 0,
				names_mesh(*t), state.doubt, t->tally.first, t->tally.last});
		}
		return std::make_shared<std::vector<SectionMatches>>(std::move(named));
	}
	uint32_t forget() override
	{
		if (!loaded)
			return 0;
		const uint32_t undone = rules.remapped();
		restart(rules.settings(), false);
		LogInfo("Match: %u meshes are back to their own hashes, and all that was found out is forgotten\n", undone);
		return undone;
	}
};

Answers &answers = *new Answers;

void offer_command()
{
	static bool offered;
	if (std::exchange(offered, true))
		return;
	Control::add_feature("matches");
	Control::add_feature("matches_forget");
	Control::add_command("matches", [](const Control::Call &call) { return matches_reply(call, answers); });
}

}

void Unloading()
{
	answers.unload();
	if (!loaded)
		return;
	EnterCriticalSectionPretty(&G->mCriticalSection);
	uint32_t remapped = 0, suspected = 0;
	std::vector<ScriptMatches> counted(engine.scripts.size());
	Walk().go(nullptr, [&](uint32_t hash, const TextureOverride &t) { count(counted, hash, t); });
	for (const ScriptMatches &s : counted) {
		remapped += s.remapped;
		suspected += s.suspected;
	}
	const Totals t = totals();
	if (t.meshes)
		LogInfo("Match: %s\n", summary(t, remapped, suspected).c_str());
	tell_bones();
	for (const auto &[hash, list] : G->mTextureOverrideMap)
		for (const TextureOverride &section : list)
			if (section.tally.first)
				kept.insert_or_assign(section.ini_section, section.tally);
	save(true);
	finish_saving();
	loaded = by_vertex_buffer = false;
	engine.idle = true;
	rules.unload();
	reader.clear();
	engine.clear();
	LeaveCriticalSection(&G->mCriticalSection);
}

uint32_t Script(const std::wstring &path)
{
	if (const uint32_t *known = engine.script_id(path))
		return *known;
	engine.last_script = engine.script_ids.try_emplace(path, uint32_t(engine.scripts.size())).first;
	engine.scripts.push_back(path);
	return engine.last_script->second;
}

void Loaded()
{
	offer_command();
	EnterCriticalSectionPretty(&G->mCriticalSection);
	if (folder.empty()) {
		folder.resize(32768);
		folder.resize(GetModuleFileNameW(migoto_handle, folder.data(), DWORD(folder.size())));
		folder.resize(folder.rfind(L'\\') + 1);
	}
	engine.idle = true;
	if (!kept.empty()) {
		for (auto &[hash, list] : G->mTextureOverrideMap) {
			for (TextureOverride &t : list) {
				const auto i = kept.find(t.ini_section);
				if (i != kept.end()) {
					t.tally.first = i->second.first;
					t.tally.last = i->second.last;
				}
			}
		}
	}
	SettingsFiles::Begin("match");
	start(read_settings(read_file(folder + SettingsFile, 65536)), true);
	loaded = true;
	engine.idle = false;
	LeaveCriticalSection(&G->mCriticalSection);
}

// Of all scripts with sections for a mesh, as any of their hashes may be in question again once what was found is
// forgotten or the settings change.
void Keep()
{
	std::vector<uint32_t> scripts;
	for (const auto &[hash, list] : G->mTextureOverrideMap)
		for (const TextureOverride &t : list)
			if (exact(t.match_first_index) && exact(t.match_index_count))
				scripts.push_back(t.tally.script);
	std::ranges::sort(scripts);
	scripts.erase(std::ranges::unique(scripts).begin(), scripts.end());
	engine.keep(scripts);
}

void Seen(uint32_t hash) { rules.seen(hash); }
const std::vector<TextureOverride*> *Remapped(uint32_t hash) { return engine.find(hash); }

static uint32_t hash_of(ID3D11Resource *resource)
{
	EnterCriticalSectionPretty(&G->mCriticalSection);
	const uint32_t hash = GetResourceHash(resource);
	LeaveCriticalSection(&G->mCriticalSection);
	return hash;
}

static void observe_shapes(CommandListState *state, ID3D11Resource *resource)
{
	const uint32_t hash = hash_of(resource);
	const auto shader = lookup_shader_hash(state->mHackerContext->mCurrentComputeShaderHandle);
	if (!hash || shader == G->mShaders.end())
		return;
	const auto section = lookup_shaderoverride(shader->second);
	if (section != G->mShaderOverrideMap.end() && std::abs(section->second.filter_index - ShapeKeyLoader) < 0.001f && rules.wants_shape(hash))
		reader.shape(hash, state->mOrigContext1);
}

void Observe(const ResourceCopyTarget &target, CommandListState *state, ID3D11Resource *resource)
{
	// After the draw, scripts may have left something of their own in the slot.
	const DrawCallInfo *call = state->call_info;
	if (state->post)
		return;
	if (!call->IndexCount) {
		if (target.shader_type == L'c')
			observe_shapes(state, resource);
		return;
	}
	// Either buffer tells the mesh. Going by both would find two hashes for each:
	if (target.type == ResourceCopyTargetType::VERTEX_BUFFER) {
		if (target.slot)
			return;
		if (!by_vertex_buffer)
			by_vertex_buffer = true;
	} else if (by_vertex_buffer) {
		return;
	}

	const Segment segment = {call->FirstIndex, call->IndexCount};
	Rules::Slot *slot = rules.find(segment);
	const bool followed = rules.followed(resource);
	if (!followed && (!slot || rules.asked(*slot, resource)))
		return;

	ID3D11InputLayout *current = nullptr;
	state->mHackerContext->IAGetInputLayout(&current);
	if (!current)
		return;
	// It is still set for the draw, so it stays
	current->Release();
	const HackerInputLayout &layout = *static_cast<HackerInputLayout*>(current);
	if (!skinned(layout))
		return;
	if (slot)
		rules.ask(*slot, resource);

	Draw draw = {hash_of(resource), segment, resource};
	Microsoft::WRL::ComPtr<ID3D11Buffer> indices;
	DXGI_FORMAT format;
	UINT offset;
	state->mOrigContext1->IAGetIndexBuffer(&indices, &format, &offset);
	const bool own_indices = indices && hash_of(indices.Get());
	if (own_indices) {
		D3D11_BUFFER_DESC desc;
		indices->GetDesc(&desc);
		draw.indices = desc.ByteWidth > offset ? (desc.ByteWidth - offset) / (format == DXGI_FORMAT_R16_UINT ? 2 : 4) : 0;
	}
	if (!rules.draw(draw))
		return;

	// The game does not bind a mesh again for each part of it, so a script may have left its own
	// buffers there. Those have no hash. Another draw will do:
	const std::vector<BlendIndices> blend = blend_indices(layout.GetElements(), layout.GetElementCount());
	Microsoft::WRL::ComPtr<ID3D11Buffer> vertices;
	UINT stride;
	state->mOrigContext1->IAGetVertexBuffers(blend.front().slot, 1, &vertices, &stride, &offset);
	if (!own_indices || !vertices || !hash_of(vertices.Get())) {
		if (slot)
			rules.ask(*slot, nullptr);
		return;
	}
	if (!reader.bones(draw.hash, rules.wanted_bones(draw.hash), state->mOrigContext1, blend, int(call->FirstVertex)))
		rules.bones(draw.hash, {});
}

void FrameEnd(HackerContext *context)
{
	if (!filter.watching() && !rules.pending())
		return;
	if (reader.busy())
		reader.poll(context->GetPassThroughOrigContext1(),
			[](uint32_t mesh, std::span<const uint32_t> counts) { rules.bones(mesh, counts); },
			[](uint32_t hash, ShapeBatch batch) { rules.shape(hash, batch); });
	// The lists of remapped sections change under it. It also comes first wherever both locks are taken:
	EnterCriticalSectionPretty(&G->mCriticalSection);
	rules.end_frame();
	LeaveCriticalSection(&G->mCriticalSection);
	save(!filter.watching() || !(++frame % SaveInterval));
	const BoneCheck check = rules.bone_check();
	if (check.compared == BoneCheck::Most || (check.compared == BoneCheck::Enough && !check.agree))
		tell_bones();
}

void Exit()
{
	// Neither the heap nor the log's own lock can be trusted here, so this only counts and writes to the file as such.
	if (!loaded || !LogFile || gLogVerbosity < LogVerbosity::INFO)
		return;
	const Totals t = totals();
	if (!t.meshes)
		return;
	char text[300];
	int size = sprintf_s(text, "Match: %u of %u mesh sections matched, %u of %u texture sections\r\n", t.mesh_hits, t.meshes, t.texture_hits, t.textures);
	const BoneCheck check = rules.bone_check();
	if (check.compared != told)
		size += sprintf_s(text + size, sizeof(text) - size, "Match: bone counts agree for %u of %u meshes the scripts know\r\n", check.agree, check.compared);
	DWORD written;
	_fflush_nolock(LogFile);
	WriteFile(HANDLE(_get_osfhandle(_fileno(LogFile))), text, size, &written, nullptr);
}

}
