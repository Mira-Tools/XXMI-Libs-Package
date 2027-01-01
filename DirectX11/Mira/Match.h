#pragma once

// Counts which [TextureOverride] sections match anything in the game, and lets
// the ones for a mesh go by its new hash after a game update. See
// qaqr/docs/match.md. MatchRules.h decides, this connects it to the engine, and
// MatchCommand.h has the form in which tools get to see it.

#include "../DrawCallInfo.h"
#include "MatchRules.h"
#include "MatchTally.h"

struct ID3D11Resource;
struct TextureOverride;
class CommandListState;
class HackerContext;
class ResourceCopyTarget;

namespace Mira::Match {

// All of these are called by the engine, from one place each.

// The sections are about to be thrown away, and all of the new ones are there.
void Unloading();
void Loaded();
// [Constants] has run, and the lines of the scripts may be let go after this.
void Keep();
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

}
