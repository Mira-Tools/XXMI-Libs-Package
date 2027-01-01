#pragma once

// Counts which [TextureOverride] sections match anything in the game, and lets
// the ones for a mesh go by its new hash after a game update. See
// qaqr/docs/match.md. MatchRules.h decides, this connects it to the engine.

#include "../DrawCallInfo.h"
#include "MatchRules.h"
#include "MatchTally.h"

#include <string>
#include <vector>

struct ID3D11Resource;
struct TextureOverride;
class CommandListState;
class HackerContext;
class ResourceCopyTarget;

namespace Mira::Match {

// ---- Called by the engine, from one place each ----

// The sections are about to be thrown away, and all of the new ones are there.
void Unloading();
void Loaded();
// A number for the script a section is from.
uint32_t Script(const std::wstring &path);
// Sections are looked up by this hash, for a resource that is in the game.
void Seen(uint32_t hash);
// Sections of other hashes that go by this one now, or null. Called with
// G->mCriticalSection held, which also covers the use of the list.
const std::vector<TextureOverride*> *Remapped(uint32_t hash);
// The game's resource that was checked during a draw or dispatch, if that is any of our business.
void Observe(const ResourceCopyTarget &target, CommandListState *state, ID3D11Resource *resource);
extern Filter filter;
template <class Target> bool Concerned(const Target &target, const DrawCallInfo *call)
{
	using Type = decltype(target.type);
	if (!filter.watching() || !call)
		return false;
	if (!call->IndexCount)
		return target.type == Type::UNORDERED_ACCESS_VIEW && filter.shapes.load(std::memory_order_relaxed);
	return (target.type == Type::VERTEX_BUFFER || target.type == Type::INDEX_BUFFER)
		&& (filter.passes({call->FirstIndex, call->IndexCount}) || filter.followed.load(std::memory_order_relaxed));
}
void FrameEnd(HackerContext *context);
// The process ends: no other thread runs any more, and locks may be held for good.
void Exit();

// ---- For the control channel and others, on the render thread ----

struct ScriptMatches {
	std::wstring path;          // relative to the runtime's folder
	uint32_t meshes = 0;        // sections with match_first_index or match_index_count
	uint32_t mesh_hits = 0;     // that matched in this run, under either hash
	uint32_t remapped = 0;      // that go by a new hash
	uint32_t suspected = 0;     // whose mesh seems to have a new hash, but not beyond doubt
	uint32_t textures = 0;      // all other sections with a hash
	uint32_t texture_hits = 0;
	Doubt doubt = Doubt::None;  // of the last suspected one
};
std::vector<ScriptMatches> Scripts();

struct SectionMatches {
	std::wstring section;
	uint32_t hash = 0, target = 0; // the hash it goes by as well, or zero
	bool mesh = false;
	Doubt doubt = Doubt::None;
	uint32_t first_frame = 0, last_frame = 0; // counted from one, zero for never
};
std::vector<SectionMatches> Sections(const std::wstring &path);

}
