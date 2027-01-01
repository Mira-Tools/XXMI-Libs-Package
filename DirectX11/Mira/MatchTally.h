#pragma once

#include <cstdint>

namespace Mira::Match {

// When a [TextureOverride] section matched in this run, and the script it is
// from. Part of the section itself, so that a match costs no lookup. Frames
// count from one: zero is never.
struct Tally {
	uint32_t first = 0, last = 0;
	uint32_t script = 0;

	void hit(uint32_t frame)
	{
		last = frame + 1;
		if (!first)
			first = last;
	}
};

}
