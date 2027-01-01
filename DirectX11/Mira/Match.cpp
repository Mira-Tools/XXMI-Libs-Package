#include "Match.h"

#include "globals.h"

#include <io.h>

namespace Mira::Match {

namespace {

constexpr wchar_t MainScript[] = L"d3dx.ini"; // whose sections have no namespace

bool loaded;
std::vector<std::wstring> scripts;
std::unordered_map<std::wstring, uint32_t> script_ids;

// What matched before a reload, by section.
std::unordered_map<std::wstring, Tally> &kept = *new std::unordered_map<std::wstring, Tally>;

bool names_mesh(const TextureOverride &t) { return t.match_first_index.op != FuzzyMatchOp::ALWAYS || t.match_index_count.op != FuzzyMatchOp::ALWAYS; }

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

}

void Unloading()
{
	if (!loaded)
		return;
	EnterCriticalSectionPretty(&G->mCriticalSection);
	const Totals t = totals();
	if (t.meshes)
		LogInfo("Match: %u of %u mesh sections matched, %u of %u texture sections\n", t.mesh_hits, t.meshes, t.texture_hits, t.textures);
	for (const auto &[hash, list] : G->mTextureOverrideMap)
		for (const TextureOverride &section : list)
			if (section.tally.first)
				kept.insert_or_assign(section.ini_section, section.tally);
	loaded = false;
	scripts.clear();
	script_ids.clear();
	LeaveCriticalSection(&G->mCriticalSection);
}

uint32_t Script(const std::wstring &path)
{
	// Sections of a script follow each other:
	static uint32_t last;
	if (last < scripts.size() && scripts[last] == path)
		return last;
	const auto [i, added] = script_ids.try_emplace(path, uint32_t(scripts.size()));
	if (added)
		scripts.push_back(path);
	return last = i->second;
}

void Loaded()
{
	EnterCriticalSectionPretty(&G->mCriticalSection);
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
	loaded = true;
	LeaveCriticalSection(&G->mCriticalSection);
}

void Exit()
{
	// Neither the heap nor the log's own lock can be trusted here, so this only counts and writes to the file as such.
	if (!loaded || !LogFile || gLogVerbosity < LogVerbosity::INFO)
		return;
	const Totals t = totals();
	if (!t.meshes)
		return;
	char text[200];
	const int size = sprintf_s(text, "Match: %u of %u mesh sections matched, %u of %u texture sections\r\n", t.mesh_hits, t.meshes, t.texture_hits, t.textures);
	DWORD written;
	_fflush_nolock(LogFile);
	WriteFile(HANDLE(_get_osfhandle(_fileno(LogFile))), text, size, &written, nullptr);
}

std::vector<ScriptMatches> Scripts()
{
	std::vector<ScriptMatches> out(scripts.size());
	for (size_t i = 0; i < out.size(); i++)
		out[i].path = scripts[i].empty() ? MainScript : scripts[i];
	for (const auto &[hash, list] : G->mTextureOverrideMap) {
		for (const TextureOverride &t : list) {
			if (t.tally.script >= out.size())
				continue;
			ScriptMatches &s = out[t.tally.script];
			const bool mesh = names_mesh(t);
			(mesh ? s.meshes : s.textures)++;
			(mesh ? s.mesh_hits : s.texture_hits) += t.tally.first != 0;
		}
	}
	return out;
}

std::vector<SectionMatches> Sections(const std::wstring &path)
{
	std::vector<SectionMatches> out;
	const auto script = script_ids.find(path == MainScript ? std::wstring() : path);
	if (script == script_ids.end())
		return out;
	for (const auto &[hash, list] : G->mTextureOverrideMap)
		for (const TextureOverride &t : list)
			if (t.tally.script == script->second)
				out.push_back({t.ini_section, hash, names_mesh(t), t.tally.first, t.tally.last});
	return out;
}

}
