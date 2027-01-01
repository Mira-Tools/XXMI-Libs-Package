#pragma once

#include <string>
#include <vector>

#include "Dxbc.h"

// Lamps, lanterns and fires light the scenery and leave characters out: the pixel shader that adds up a light asks the
// G-buffer for the kind of surface, and gives characters a kind that nothing lights. What it asks and what it answers
// are known from rabbitfx/lamp_dxil.cpp of lekarsenten/wwmi-dx12 (GPL-3.0); this finds the same in DXBC.

namespace Mira {

enum class LampShader {
	NONE,
	MANY, // of the small lights around, out of a list in a buffer
	ONE,  // of a single light, the sun included
};

struct LampFinding {
	LampShader kind = LampShader::NONE;
	uint32_t character_instruction = 0; // what tells characters apart, and where its answer goes
	uint32_t character_register = 0;
	uint8_t character_component = 0;
	std::vector<uint32_t> kinds; // tokens that hold a character's kind of surface
};

// A character is a kind with both of its high bits, (kind & 12) == 12, asked before the first branch. Its answers, 13
// or 12, are chosen between somewhere after that. A shader that does both and writes one colour is taken for one.
LampFinding FindLamp(const Dxbc &shader);

// The shader that treats characters as an ordinary surface, their light multiplied by brightness.
std::vector<uint8_t> LightCharacters(const Dxbc &shader, const LampFinding &lamp, float brightness, std::string *why);

} // namespace Mira
