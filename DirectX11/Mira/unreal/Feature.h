#pragma once

// A part of the game layer that is its own, such as the language of the voices: it has a name, a section in mira-game.ini
// and a word of the `game` command, and costs nothing while it is off. Follows SPF, src/features/spf_feature.h (MIT
// License, Copyright (c) 2026 QAQ-Revival).
//
// Everything here runs on the game thread between two frames of the game, once the layer has proven that it understands
// the game's memory. A feature checks itself whether the classes, functions and parameters it needs are there, says in
// Describe what is missing, and leaves the game alone then. It undoes what it did as soon as it is switched off, and in Stop.

#include "Engine.h"
#include "../ControlProtocol.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Mira::Unreal {

// A line "key = value" of mira-game.ini. The key is in lower case.
struct FeatureSetting {
	std::string key, value;
	unsigned line = 0;
};

struct FeatureTick {
	uint64_t now_ms = 0;       // GetTickCount64
	double dt = 0.0;           // real seconds since the last tick, at most 0.1
	bool map_changed = false;  // objects of the last map are gone
};

class Feature {
public:
	virtual ~Feature() = default;

	// Lower case ASCII: its section in mira-game.ini and its word after `game` on the pipe. Not "game", "status", "find" or "class".
	virtual const char *Name() const = 0;

	// The lines of its section: at the start, and whenever the file was read again and they are different. Returns what is
	// wrong, as "line 3: ...", and keeps the settings it had; empty when all is well.
	virtual std::string ApplySettings(std::span<const FeatureSetting> /*lines*/) { return {}; }

	// How often Tick has to run: 0 while it has nothing to do, 1 for every frame. Asked from any thread and often.
	virtual uint32_t IntervalMs() const { return 0; }
	// Only while there is a world. At most about half a millisecond for all features together, so long work goes in slices.
	virtual void Tick(UeEngine & /*engine*/, const FeatureTick & /*tick*/) {}

	// `game <name> <words>` on the pipe, without the first two words. What it adds to `out` goes into the reply. Returning
	// nothing asks to be called again in the next frame, with an `out` that is empty again.
	virtual std::optional<Control::Error> Control(UeEngine & /*engine*/, std::span<const std::string> /*words*/, JsonWriter & /*out*/) { return Control::Error::Unsupported; }

	// Undoes everything. With `calls` false the game is going down: write memory at most, call nothing.
	virtual void Stop(UeEngine & /*engine*/, bool /*calls*/) {}
	// Lines for mira-game-report.txt: which classes and functions it found and what is missing. Names of the engine and
	// the game only, nothing of Mods, accounts or the player.
	virtual void Describe(std::string & /*out*/) const {}
};

// Once per feature, at static initialisation: `static const bool added = AddFeature(std::make_unique<Voices>());`
bool AddFeature(std::unique_ptr<Feature> feature);

}
