#pragma once

// What the game's files hold, loaded or not. A packaged game can bring a list
// of them along, which Unreal calls the asset registry and shows its
// blueprints. A game that left the list out has an empty one.

#include "Look.h"

namespace Mira::Game {

struct Asset {
	std::string name, path; // "Body" and "/Game/Role/Body.Body"
};

class Registry {
public:
	enum class Is : uint8_t { Searching, There, Missing };
	// Whether it can be asked. Classes are found little by little, so look again.
	Is Look(UeEngine &engine);
	// Whether it knows anything below a folder, such as "/Game".
	bool Knows(UeEngine &engine, std::string_view folder);

	// All files of a class in a folder and below it. This is one call of the
	// engine, which cannot be cut in pieces, and a list of its own that nobody
	// can free: ask once. False when it did not answer.
	bool Ask(UeEngine &engine, std::string_view cls, std::string_view folder);
	// Goes on with reading what came. True when all of it is in `out`.
	bool Read(UeEngine &engine, const Scene &scene, std::vector<Asset> &out);

private:
	static constexpr const char *Interface = "AssetRegistry", *Helpers = "AssetRegistryHelpers";

	UeWeakObjectHandle object;
	uint32_t tries = 0;
	// Of the last answer:
	const uint8_t *entries = nullptr;
	size_t count = 0, next = 0, size = 0, path_at = 0;
};

}
