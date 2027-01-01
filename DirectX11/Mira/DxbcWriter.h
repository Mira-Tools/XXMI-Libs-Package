#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <vector>

#include "../../ThirdPartyLibs/WindowsSDK/um/d3d11TokenizedProgramFormat.hpp"

// Puts together the few instructions that are added to the game's shaders, see Dxbc.h.

namespace Mira {

class DxbcWriter {
public:
	using Swizzle = std::array<uint8_t, 4>;
	static constexpr Swizzle XYZW = {0, 1, 2, 3};
	static constexpr Swizzle All(uint8_t component) { return {component, component, component, component}; }

	std::vector<uint32_t> out;

	static constexpr uint32_t Opcode(uint32_t opcode, uint32_t length)
	{
		return ENCODE_D3D10_SB_OPCODE_TYPE(opcode) | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(length);
	}
	// A register with the components of a mask, as declarations and destinations have it:
	static constexpr uint32_t Masked(uint32_t type, uint32_t mask) { return Register(type) | mask << D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT; }

	void Destination(uint32_t type, uint32_t reg, uint32_t mask) { out.insert(out.end(), {Masked(type, mask), reg}); }
	void Temp(uint32_t reg, uint32_t mask) { Destination(D3D10_SB_OPERAND_TYPE_TEMP, reg, mask); }
	void Source(uint32_t type, uint32_t reg, Swizzle swizzle)
	{
		uint32_t token = Register(type) | ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE);
		for (int c = 0; c < 4; c++)
			token |= swizzle[c] << (4 + c * 2);
		out.insert(out.end(), {token, reg});
	}
	void Source(uint32_t reg, Swizzle swizzle) { Source(D3D10_SB_OPERAND_TYPE_TEMP, reg, swizzle); }
	void Literal(std::array<float, 4> values)
	{
		out.push_back(ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) | ENCODE_D3D10_SB_OPERAND_TYPE(D3D10_SB_OPERAND_TYPE_IMMEDIATE32));
		for (float value : values)
			out.push_back(std::bit_cast<uint32_t>(value));
	}
	void And(uint32_t temp, uint32_t mask, uint32_t a, Swizzle a_swizzle, uint32_t b, Swizzle b_swizzle)
	{
		out.push_back(Opcode(D3D10_SB_OPCODE_AND, 7));
		Temp(temp, mask);
		Source(a, a_swizzle);
		Source(b, b_swizzle);
	}
	void DiscardIf(uint32_t temp, uint8_t component)
	{
		out.push_back(Opcode(D3D10_SB_OPCODE_DISCARD, 3) | ENCODE_D3D10_SB_INSTRUCTION_TEST_BOOLEAN(D3D10_SB_INSTRUCTION_TEST_NONZERO));
		out.push_back(Register(D3D10_SB_OPERAND_TYPE_TEMP) | ENCODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE) | component << 4);
		out.push_back(temp);
	}
	void Temps(uint32_t count) { out.insert(out.end(), {Opcode(D3D10_SB_OPCODE_DCL_TEMPS, 2), count}); }

private:
	static constexpr uint32_t Register(uint32_t type)
	{
		return ENCODE_D3D10_SB_OPERAND_NUM_COMPONENTS(D3D10_SB_OPERAND_4_COMPONENT) | ENCODE_D3D10_SB_OPERAND_TYPE(type)
			| ENCODE_D3D10_SB_OPERAND_INDEX_DIMENSION(D3D10_SB_OPERAND_INDEX_1D)
			| ENCODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, D3D10_SB_OPERAND_INDEX_IMMEDIATE32);
	}
};

} // namespace Mira
