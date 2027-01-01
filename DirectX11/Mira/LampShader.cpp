#include "LampShader.h"

#include <algorithm>

#include "DxbcFlow.h"
#include "DxbcWriter.h"

namespace Mira {

namespace {

constexpr uint32_t CHARACTER_BITS = 12, CHARACTER_KINDS[] = {12, 13}, ORDINARY_KIND = 1;

// Of a value made from two operands, the one that is not this literal, or nothing:
const DxbcFlow::Read *other_than(const DxbcFlow &flow, const DxbcFlow::Value &value, uint32_t literal)
{
	if (value.reads.size() != 2)
		return nullptr;
	for (int i = 0; i < 2; i++) {
		if (flow.Literal(value, value.reads[i]) == literal)
			return &value.reads[1 - i];
	}
	return nullptr;
}

} // namespace

LampFinding FindLamp(const Dxbc &shader)
{
	LampFinding lamp;
	if (!shader.IsPixelShader() || shader.outputs.size() != 1 || !shader.Find(shader.outputs, "SV_Target"))
		return lamp;

	// Cheap to ask, and rarely so: it reads the G-buffer, and holds the constants somewhere
	unsigned textures = 0;
	bool light_list = false;
	for (const Dxbc::Instruction &i : shader.instructions) {
		if (i.opcode != D3D10_SB_OPCODE_DCL_RESOURCE)
			continue;
		const uint32_t dimension = DECODE_D3D10_SB_RESOURCE_DIMENSION(shader.tokens[i.at]);
		textures += dimension == D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D;
		light_list = light_list || dimension == D3D10_SB_RESOURCE_DIMENSION_BUFFER;
	}
	if (textures < 3 || std::find(shader.tokens.begin(), shader.tokens.end(), CHARACTER_KINDS[1]) == shader.tokens.end())
		return lamp;

	uint32_t first_branch = 0;
	while (first_branch < shader.instructions.size() && shader.instructions[first_branch].opcode != D3D10_SB_OPCODE_IF
			&& shader.instructions[first_branch].opcode != D3D10_SB_OPCODE_LOOP && shader.instructions[first_branch].opcode != D3D10_SB_OPCODE_SWITCH)
		first_branch++;

	const DxbcFlow flow(shader);
	bool character = false;
	for (const DxbcFlow::Value &value : flow.Values()) {
		const Dxbc::Instruction &i = shader.instructions[value.instruction];
		if (!character && i.opcode == D3D10_SB_OPCODE_IEQ && value.instruction < first_branch && i.operands[0].type == D3D10_SB_OPERAND_TYPE_TEMP) {
			const DxbcFlow::Read *bits = other_than(flow, value, CHARACTER_BITS);
			if (!bits || bits->values.size() != 1)
				continue;
			const DxbcFlow::Value &from = flow.Values()[bits->values[0]];
			if (shader.instructions[from.instruction].opcode != D3D10_SB_OPCODE_AND || !other_than(flow, from, CHARACTER_BITS))
				continue;
			character = true;
			lamp.character_instruction = value.instruction;
			lamp.character_register = i.operands[0].index[0];
			lamp.character_component = value.component;
		}
		if (i.opcode != D3D10_SB_OPCODE_MOVC || value.reads.size() != 3)
			continue;
		uint32_t kinds[2], places[2];
		bool literal = true;
		for (int side = 0; side < 2; side++) {
			const Dxbc::Operand &operand = i.operands[2 + side];
			literal = literal && operand.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 && !operand.negate;
			kinds[side] = operand.immediate[value.component];
			places[side] = operand.at + (operand.size == 5 ? 1 + value.component : 1);
		}
		if (literal && std::minmax(kinds[0], kinds[1]) == std::minmax(CHARACTER_KINDS[0], CHARACTER_KINDS[1]))
			lamp.kinds.insert(lamp.kinds.end(), {places[0], places[1]});
	}
	if (character && !lamp.kinds.empty())
		lamp.kind = light_list ? LampShader::MANY : LampShader::ONE;
	return lamp;
}

std::vector<uint8_t> LightCharacters(const Dxbc &shader, const LampFinding &lamp, float brightness, std::string *why)
{
	std::vector<uint32_t> tokens = shader.tokens;
	for (uint32_t place : lamp.kinds)
		tokens[place] = ORDINARY_KIND;

	DxbcWriter w;
	const uint32_t character = shader.Temps(), colour = character + 1;
	auto copy = [&](const Dxbc::Instruction &i) { w.out.insert(w.out.end(), tokens.begin() + i.at, tokens.begin() + i.at + i.size); };
	const uint32_t first = shader.FirstExecutable();
	for (uint32_t n = 0; n < first; n++) {
		if (shader.instructions[n].opcode != D3D10_SB_OPCODE_DCL_TEMPS)
			copy(shader.instructions[n]);
	}
	w.Temps(colour + 1);
	for (uint32_t temp : {character, colour}) {
		w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MOV, 8));
		w.Temp(temp, 0xf);
		w.Literal({});
	}

	for (uint32_t n = first; n < shader.instructions.size(); n++) {
		const Dxbc::Instruction &i = shader.instructions[n];
		if (i.opcode == D3D10_SB_OPCODE_RETC) {
			*why = "it returns on a condition";
			return {};
		}
		if (i.opcode == D3D10_SB_OPCODE_RET) {
			// character.y = its share of the light. It leaves the target's alpha alone, as the game's lamps do
			w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MOVC, 15));
			w.Temp(character, 0x2);
			w.Source(character, w.All(0));
			w.Literal({brightness, brightness, brightness, brightness});
			w.Literal({1, 1, 1, 1});
			w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MUL, 7));
			w.Destination(D3D10_SB_OPERAND_TYPE_OUTPUT, 0, 0x7);
			w.Source(colour, w.XYZW);
			w.Source(character, w.All(1));
			w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MOVC, 12));
			w.Destination(D3D10_SB_OPERAND_TYPE_OUTPUT, 0, 0x8);
			w.Source(character, w.All(0));
			w.Literal({});
			w.Source(colour, w.All(3));
		}
		const size_t start = w.out.size();
		copy(i);
		for (const Dxbc::Operand &operand : i.operands) {
			if (operand.type == D3D10_SB_OPERAND_TYPE_OUTPUT) {
				w.out[start + operand.at - i.at] = DxbcWriter::Masked(D3D10_SB_OPERAND_TYPE_TEMP, operand.mask);
				w.out[start + operand.at - i.at + 1] = colour;
			}
		}
		if (n == lamp.character_instruction) {
			w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MOV, 5));
			w.Temp(character, 0x1);
			w.Source(lamp.character_register, w.All(lamp.character_component));
		}
	}
	return shader.Save(w.out);
}

} // namespace Mira
