#pragma once

// Counts which [TextureOverride] sections match anything in the game. See
// qaqr/docs/match.md.

#include "MatchTally.h"

#include <string>
#include <vector>

namespace Mira::Match {

// ---- Called by the engine, from one place each ----

// The sections are about to be thrown away, and all of the new ones are there.
void Unloading();
void Loaded();
// A number for the script a section is from.
uint32_t Script(const std::wstring &path);
// The process ends: no other thread runs any more, and locks may be held for good.
void Exit();

// ---- For the control channel and others, on the render thread ----

struct ScriptMatches {
	std::wstring path;          // relative to the runtime's folder
	uint32_t meshes = 0;        // sections with match_first_index or match_index_count
	uint32_t mesh_hits = 0;     // that matched in this run
	uint32_t textures = 0;      // all other sections with a hash
	uint32_t texture_hits = 0;
};
std::vector<ScriptMatches> Scripts();

struct SectionMatches {
	std::wstring section;
	uint32_t hash = 0;
	bool mesh = false;
	uint32_t first_frame = 0, last_frame = 0; // counted from one, zero for never
};
std::vector<SectionMatches> Sections(const std::wstring &path);

}
