#pragma once

// The `matches` command of the control channel, see qaqr/docs/control.md.
// Formats what Match.cpp counted and knows neither the engine nor the scripts.

#include "Control.h"
#include "MatchRules.h"

namespace Mira::Match {

struct ScriptMatches {
	std::string path;           // as the `files` command has it, empty outside the runtime's folder
	uint32_t meshes = 0;        // sections with match_first_index or match_index_count
	uint32_t mesh_hits = 0;     // that matched in this run, under either hash
	uint32_t remapped = 0;      // that go by a new hash
	uint32_t suspected = 0;     // whose mesh seems to have a new hash, but not beyond doubt
	uint32_t textures = 0;      // all other sections with a hash
	uint32_t texture_hits = 0;
	Doubt doubt = Doubt::None;  // of the last suspected one
};

struct SectionMatches {
	std::string section;           // in lower case and without the script's namespace
	uint32_t hash = 0, target = 0; // the hash it goes by as well, or zero
	bool mesh = false;
	Doubt doubt = Doubt::None;
	uint32_t first_frame = 0, last_frame = 0; // counted from one, zero for never
};

struct Overview {
	uint32_t frame = 0;        // the present one, counted as those of the sections
	bool remap = true;
	const char *disabled = nullptr; // what keeps meshes from being looked for
	BoneCheck bones;
};

class Source {
public:
	virtual ~Source() = default;
	virtual Overview overview() = 0;
	// Of a script, by its index in the command. Nothing for one that does not exist.
	virtual std::optional<std::string> path(uint32_t script) = 0;
	// A large library has too many sections to go through in one frame. Both are null until that is done, and have
	// to be asked again in the next one. This comes before the first time a request asks:
	virtual void begin() = 0;
	using Scripts = std::shared_ptr<const std::vector<ScriptMatches>>;
	using Sections = std::shared_ptr<const std::vector<SectionMatches>>;
	// Their places are the script's index in the command.
	virtual Scripts scripts() = 0;
	// Always in the same order within a generation.
	virtual Sections sections(uint32_t script) = 0;
	// Starts over without anything that was found out before. Returns how many meshes went by a new hash.
	virtual uint32_t forget() = 0;
};

std::optional<Control::Reply> matches_reply(const Control::Call &call, Source &source);

}
