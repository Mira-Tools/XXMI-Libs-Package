#pragma once

#include "Control.h"

namespace Mira::Perf {

// Video memory of the process in bytes. A host with numbers of its own replaces it.
struct Memory { uint64_t used = 0, budget = 0, mods = 0; };
extern Memory (*read_memory)();

// Something is measured or compared, so Frame() has to be called every frame.
inline bool active = false;
// When a frame begins, before requests are answered. Returns whether the Mods
// have to be hidden or shown for a comparison, nothing to leave them alone.
std::optional<bool> Frame(bool hidden, uint32_t generation, bool (*in_front)(), void (*log)(const std::string &line));

// What a request gets to see of the scripts.
struct Library {
	const std::vector<std::string> &scripts, &packs; // relative paths, empty for what is not told
	uint32_t generation;
	bool hidden;
	bool (*in_front)();
	void (*hide)(bool);
};
// The `perf` command (qaqr/docs/control.md).
std::string Command(const Control::Call &call, const Library &library);

}
