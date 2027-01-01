#pragma once

// Switches Mod folders off and on while the game goes on, between two frames.
// See qaqr/docs/performance.md, "Switching Mods", and for the rules Packs.h.
//
// Nothing asks during a draw whether a Mod is switched off. What the game's
// draws and frames run is changed instead: a [TextureOverride] is given a draw
// to match that there is none of, and the commands of a Mod are taken out of
// the lists of [ShaderOverride], [ShaderRegex], [Present] and the like. Every
// object of the Mod stays where it is, so switching it on is putting that back.
//
// A Mod with a skeleton of its own shows the bones it gathered in the frame
// before. So that it neither shows old ones nor lets the game's model through
// for a frame, it can rehearse: for a few frames its sections run as if it was
// there, while nothing that they draw or bind is left and the Mod it replaces
// is still on screen.

#include "Packs.h"

#include <functional>
#include <span>
#include <vector>

class CommandListState;
class HackerDevice;
struct ID3D11Resource;

namespace Mira::Control { class Share; }

namespace Mira::Packs {

enum class Part : uint8_t {
	On,
	Off,
	Rehearses, // is switched on in a few frames
	Leaves,    // is on until then, in whose place the others come
};

// What depends on the graphics API. DirectX 11 fills it in Packs11.cpp. Without
// it a Mod is switched on at once, and the host puts the rest in its
// `switched` (Scripts::OnPacksSwitched).
struct Host {
	// Runs commands so that afterwards everything is bound as before. They see
	// what the game has bound, also when a leaving Mod came first.
	void (*rehearse)(CommandListState *state, const std::function<void()> &run) = nullptr;
	// A leaving Mod is about to run commands. A host that gives every section what the game has bound needs none.
	void (*witness)(CommandListState *state) = nullptr;
	// These belong to Mods that were switched off, and nothing may have them bound any longer.
	void (*unbind)(HackerDevice *device, std::span<ID3D11Resource *const> resources) = nullptr;
	// These [ShaderRegex] groups, by their place in shader_regex_group_index, were switched off or on, so
	// the shaders they had changed, or may change now, have to be looked through again.
	void (*shaders)(std::span<const uint32_t> groups) = nullptr;
	// Nobody rehearses or leaves any longer.
	void (*settled)() = nullptr;
	// Once the frames of a rehearsal are over: whether what the Mods need is there. Asked again in every frame until
	// it is, for a while. Without it they come after these frames.
	bool (*ready)() = nullptr;
};
extern Host host;

// While commands of a rehearsal run: draws are left out, as `hunting_skip` of the call says, dispatches are not.
inline thread_local bool rehearsing = false;

// Between frames, under whatever protects the engine.

// Finds what belongs to which Mod. False when this frame's share ended before it was done.
bool Index(const PackFolders &folders, const Control::Share *share);
// Puts these into effect, one for each pack.
void Apply(const PackFolders &folders, std::span<const Part> parts, HackerDevice *device);
// Before the scripts are thrown away.
void Forget();

// What a Mod does now. For a host that runs sections by itself and keeps things of Mods outside of the engine.
Part PartOf(uint32_t pack);
// Of how many that is known. All others are on.
uint32_t Count();
// Another number whenever that changed for any of them.
unsigned Revision();

}
