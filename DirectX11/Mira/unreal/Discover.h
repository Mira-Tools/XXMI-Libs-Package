#pragma once

// Finds out where things are in the memory of a running Unreal 4.26 game, from nothing but the shape of its data. No
// address and no pattern of one build is written down here. What is found is measured against what is known of the
// engine's own classes, and whatever does not agree with it means that the game is left alone.
//
// Runs on a thread of its own that only reads. Everything it says goes into the report.

#include "Bridge.h"

#include <span>

namespace Mira::Unreal {

struct Image { // the program as it is loaded
	const uint8_t *begin = nullptr;
	size_t size = 0;
	bool Has(const void *at) const { return size_t(static_cast<const uint8_t *>(at) - begin) < size && at >= begin; }
	static Image OfProgram();
};

struct Cancelled {};
// Called every few hundred reads, so that the search stays in the background. Throws Cancelled to end it.
using Rest = std::function<void()>;

// Lines for mira-game-report.txt.
class Findings {
public:
	std::vector<std::string> lines;
	std::string missing; // what it stopped at
	int agree = 0, differ = 0, absent = 0;

	void Say(const char *format, ...);
	bool Stop(std::string what) { missing = std::move(what); return false; }
};

// Places within the image, zero for unknown. They are the same as long as the program is, so they are kept for the next start.
struct Spots { uint32_t names = 0, objects = 0, thread = 0; };

struct Discovery {
	Layout layout;
	Symbols symbols;
	Spots spots;
	bool thread = false; // the engine itself has written down this thread as the game's
	std::vector<void *> types;
	void *engine = nullptr;
};

// The tables of names and objects, and the thread. False when there are none, as in a game that only starts up.
bool FindTables(Memory &memory, const Image &image, uint32_t thread, const Spots &hint, const Rest &rest, Findings &say, Discovery &out);
// Where the parts of objects, classes, functions and properties are.
bool FindOffsets(Memory &memory, const Image &image, const Rest &rest, Findings &say, Discovery &out);
// Binds the bridge to what was found, for reading, with all types known to it.
void Bind(Bridge &bridge, const Discovery &found, const Rest &rest);
// The classes and functions that every 4.26 has, and the numbers in some default objects. True when enough agree and nothing differs.
bool CheckFacts(Bridge &bridge, Findings &say);
// The place of ProcessEvent among the virtual functions: the one function there that reads from a UFunction what only it has to know.
bool FindEvent(Bridge &bridge, const Image &image, const std::vector<void *> &types, const Rest &rest, Findings &say);

// What a piece of code reads of a UFunction.
struct EventReads {
	bool native = false, outs = false; // tests the flags for these
	bool size = false, result = false; // reads the size of the parameters and the offset of the result
	bool All() const { return native && outs && (size || result); }
};
EventReads ReadsOf(std::span<const uint8_t> code, const Layout &layout);

}
