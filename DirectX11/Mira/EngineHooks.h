#pragma once

#include <atomic>
#include <cstdint>

class CommandListState;
struct TextureOverride;
struct ResourceHandleInfo;

namespace Mira {

// What the engine files shared with wwmi-dx12 (CommandList, IniHandler, ResourceHash) call for features that only the
// DX11 runtime has. A feature fills its entry in at static initialisation; where it is not built, the entry stays null
// and the call site costs one test. wwmi-dx12 has its own form of these features and needs none of the files behind them.
struct EngineHooks {
	// Every section is parsed, and no command list has run yet:
	void (*config_loaded)() = nullptr;

	// Around the command list of a [TextureOverride] whose skeleton_component is set. What enter returns goes to leave,
	// and is null when nothing was exchanged:
	void *(*enter_component)(TextureOverride *override, CommandListState *state) = nullptr;
	void (*leave_component)(void *entered) = nullptr;

	// The hash that the Mods know a texture by which no section names by its own, or 0. Asked once per texture, and
	// again when the generation has moved on. G->mCriticalSection is held:
	uint32_t (*texture_alias)(const ResourceHandleInfo &info) = nullptr;
	std::atomic<uint32_t> texture_alias_generation = 0;
};

inline EngineHooks engine_hooks;

} // namespace Mira
