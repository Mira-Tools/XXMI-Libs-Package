#pragma once

// The Mod folders that tools see and can switch off without loading the scripts
// again (qaqr/docs/control.md, "pack"). Names and rules only: PackSwitch.h does
// the switching. What a pack is and when it may be switched off alone follows
// EFMR, src/script/packs.h and compiler/packs.cpp (MIT License, Copyright (c)
// 2026 QAQ-Revival).

#include "ScriptOwner.h"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Mira {

constexpr uint32_t NoPack = UINT32_MAX;

// A path as it is compared: in lower case, with backslashes and without one at the end.
std::wstring FoldedPath(std::wstring path);

// Scripts belong to the outermost folder below Mods that holds a script itself,
// so folders that only sort others are none, and a script directly in Mods
// stands alone. d3dx.ini and everything outside of Mods, such as the framework
// in Core, is in none.
struct PackFolders {
	struct Pack {
		std::wstring path; // relative to the runtime, as on disk
		uint32_t scripts = 0;
	};
	std::vector<Pack> packs; // in the order of their first scripts
	std::vector<uint32_t> owners; // by script

	uint32_t Of(uint32_t script) const { return script < owners.size() ? owners[script] : NoPack; }

	// Of scripts by their paths relative to the runtime:
	static PackFolders From(const std::vector<std::wstring> &scripts);
};

// The user's choices, by folders in folded form. One for a folder covers what is
// in it, and the innermost folder with a choice decides.
struct PackChoices {
	std::map<std::wstring, bool> on, keys;

	static std::optional<bool> For(const std::map<std::wstring, bool> &choices, const std::wstring &path);
	bool On(const std::wstring &path) const { return For(on, path).value_or(true); }
	// Chooses for this one folder, without an entry that says nothing new.
	static void Choose(std::map<std::wstring, bool> &choices, const std::wstring &path, bool value, bool otherwise);
	bool operator==(const PackChoices &) const = default;
};
// Reads the whole text of mira-packs.ini, or leaves `out` alone and returns what is wrong.
std::string ReadPackChoices(std::string_view text, PackChoices &out);

// `user` reads, binds or calls something that only the providers define. Without all of them it does not work as made.
struct PackNeed {
	uint32_t user{};
	std::vector<uint32_t> providers;
	std::string name;
};
// Needs that would break if the packs in `off` were switched off as well.
std::vector<const PackNeed *> BrokenNeeds(const std::vector<bool> &on, const std::vector<PackNeed> &needs, const std::set<uint32_t> &off);

}
