#pragma once

#include <string>
#include <vector>

#include "Dxbc.h"

// The dissolving of characters near the camera, see NearFade.h, in DXBC.

namespace Mira {

struct FadeFinding {
	enum Kind {
		NONE,  // no such choice between two opacities
		FOUND,
		LEFT,  // there is one, and what its other side does is not certain enough
	};
	Kind kind = NONE;
	struct Share {
		uint32_t instruction = 0, reg = 0;
		uint8_t component = 0;
		float visible = 1;
	};
	std::vector<Share> shares;
	std::string why; // for LEFT
};

FadeFinding FindNearFade(const Dxbc &shader);

// The shader in which the distance to the camera hides nothing.
std::vector<uint8_t> ClearNearFade(const Dxbc &shader, const FadeFinding &fade);

} // namespace Mira
