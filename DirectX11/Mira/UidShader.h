#pragma once

#include <string>
#include <vector>

#include "Dxbc.h"

// The player's number, coordinates and time kept off the screen: which of the game's pixel shaders draws interface
// text, and that shader without the pixels where these stand. The places and their colours are those of hud/uid_hide.cpp
// of lekarsenten/wwmi-dx12 (GPL-3.0); the game's interface is the same under both APIs.

namespace Mira {

// Pixels of the render target from [x0, y0) to [x1, y1) are discarded where the text's colour is within [low, high].
struct TextCut {
	float x0, y0, x1, y1;
	float low[3], high[3];
};

// Told by its interface: the colour, the texture coordinate and what a material's vertices bring along, two textures
// with a sampler each, four constant buffers of which the material's has three rows, and one target.
bool IsTextShader(const Dxbc &shader);

// Where these stand on a back buffer of this size:
std::vector<TextCut> UidCuts(uint32_t width, uint32_t height);

// The shader with the cuts in front of its own code. Empty if it cannot be done, for the reason in why.
std::vector<uint8_t> CutText(Dxbc shader, const std::vector<TextCut> &cuts, std::string *why);

} // namespace Mira
