#pragma once

// The Mod folders that tools see (qaqr/docs/control.md, "pack"). The rule is
// EFMR's: scripts belong to the outermost folder below Mods that holds a script
// itself, so folders that only sort others are none, and a script directly in
// Mods stands alone. d3dx.ini and everything outside of Mods, such as the
// framework in Core, is in none.

#include "ScriptOwner.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Mira {

constexpr uint32_t NoPack = UINT32_MAX;

struct PackFolders {
	struct Pack {
		std::wstring path; // relative to the runtime, as on disk
		uint32_t scripts = 0;
	};
	std::vector<Pack> packs; // in the order of their first scripts
	std::vector<uint32_t> owners; // by script

	// Of scripts by their paths relative to the runtime:
	static PackFolders Of(const std::vector<std::wstring> &scripts);
};

}
