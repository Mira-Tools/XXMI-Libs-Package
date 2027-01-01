#include "OutlineShader.h"

#include <algorithm>
#include <bit>
#include <map>
#include <set>

#include "../../ThirdPartyLibs/WindowsSDK/um/d3d11TokenizedProgramFormat.hpp"
#include "DxbcFlow.h"

namespace Mira {

bool IsOutlinePixelShader(const Dxbc &shader)
{
	constexpr uint32_t TARGETS = 7;
	if (!shader.IsPixelShader() || shader.outputs.size() != TARGETS)
		return false;
	for (uint32_t t = 0; t < TARGETS; t++) {
		if (!shader.Find(shader.outputs, "SV_Target", t))
			return false;
	}
	if (!shader.Find(shader.inputs, "VELOCITY_PREV_POS"))
		return false;

	static const std::set<std::pair<uint32_t, float>> CONSTANTS = {
		{0 * 4 + 3, 0.f}, {1 * 4 + 2, 1.f}, {3 * 4 + 3, 0.f},
		{5 * 4 + 0, 0.f}, {5 * 4 + 1, 0.f}, {5 * 4 + 2, 0.f}, {5 * 4 + 3, 0.f},
		{6 * 4 + 0, 0.f}, {6 * 4 + 1, 0.f}, {6 * 4 + 2, 0.f}, {6 * 4 + 3, 0.f},
	};
	const DxbcFlow flow(shader);
	std::set<std::pair<uint32_t, float>> found;
	for (uint32_t t = 0; t < TARGETS; t++) {
		for (uint8_t c = 0; c < 4; c++) {
			for (uint32_t value : flow.Output(t, c)) {
				if (auto literal = flow.Literal(value))
					found.emplace(t * 4 + c, std::bit_cast<float>(*literal));
			}
		}
	}
	return found == CONSTANTS;
}

bool IsSkinnedVertexShader(const Dxbc &shader)
{
	constexpr uint32_t UNSIGNED = 1, FLOAT = 3;
	const Dxbc::Parameter *indices = shader.Find(shader.inputs, "ATTRIBUTE", 3), *weights = shader.Find(shader.inputs, "ATTRIBUTE", 4);
	return shader.IsVertexShader() && indices && weights && indices->type == UNSIGNED && weights->type == FLOAT;
}

std::vector<uint8_t> FlattenOutline(const Dxbc &shader, std::string *why)
{
	const Dxbc::Parameter *position_in = shader.Find(shader.inputs, "ATTRIBUTE", 0), *normal_in = shader.Find(shader.inputs, "ATTRIBUTE", 2);
	const Dxbc::Parameter *position_out = shader.Find(shader.outputs, "SV_Position"), *previous_out = shader.Find(shader.outputs, "VELOCITY_PREV_POS");
	if (!shader.IsVertexShader() || !position_in || !normal_in || !position_out) {
		*why = "it has no position or normal";
		return {};
	}

	const DxbcFlow flow(shader);
	if (flow.HasLoop()) {
		*why = "it has a loop";
		return {};
	}
	const std::vector<bool> from_normal = flow.DependsOnInput(normal_in->reg), from_position = flow.DependsOnInput(position_in->reg);

	struct Side { bool normal = false, position = false; };
	auto side = [&](const DxbcFlow::Value &value, std::initializer_list<uint32_t> operands) {
		Side s;
		for (const DxbcFlow::Read &read : value.reads) {
			if (std::find(operands.begin(), operands.end(), read.operand) == operands.end())
				continue;
			const Dxbc::Operand &operand = shader.instructions[value.instruction].operands[read.operand];
			s.normal = s.normal || operand.Is(D3D10_SB_OPERAND_TYPE_INPUT, normal_in->reg);
			s.position = s.position || operand.Is(D3D10_SB_OPERAND_TYPE_INPUT, position_in->reg);
			for (uint32_t from : read.values) {
				s.normal = s.normal || from_normal[from];
				s.position = s.position || from_position[from];
			}
		}
		return s;
	};

	// By instruction, the operand to keep of an addition, and the components it has to be kept for.
	// Of a multiply-add, operand 3 is what is added and 1 stands for the product:
	std::map<uint32_t, std::pair<uint32_t, uint8_t>> kept;
	auto look = [&](const Dxbc::Parameter &output) -> int {
		std::vector<uint32_t> written;
		for (uint8_t c = 0; c < 4; c++) {
			const auto &values = flow.Output(output.reg, c);
			written.insert(written.end(), values.begin(), values.end());
		}
		int components = 0;
		for (uint32_t v : flow.Closure(written)) {
			const DxbcFlow::Value &value = flow.Values()[v];
			const uint32_t opcode = shader.instructions[value.instruction].opcode;
			if (opcode != D3D10_SB_OPCODE_ADD && opcode != D3D10_SB_OPCODE_MAD)
				continue;

			const uint32_t second = opcode == D3D10_SB_OPCODE_ADD ? 2 : 3;
			const Side a = opcode == D3D10_SB_OPCODE_ADD ? side(value, {1}) : side(value, {1, 2}), b = side(value, {second});
			uint32_t keep;
			if (a.normal && b.position && !b.normal)
				keep = second;
			else if (b.normal && a.position && !a.normal)
				keep = 1;
			else
				continue;

			auto entry = kept.try_emplace(value.instruction, keep, (uint8_t)0).first;
			if (entry->second.first != keep)
				return -1;
			entry->second.second |= 1 << value.component;
			components++;
		}
		return components;
	};
	const int components = look(*position_out);
	if (components < 0 || (previous_out && look(*previous_out) < 0)) {
		*why = "an addition offsets different coordinates from different sides";
		return {};
	}
	if (components < 3) {
		*why = "the push along the normal is not found in " + std::to_string(3 - components) + " coordinates";
		return {};
	}

	std::vector<uint32_t> out(shader.tokens.begin(), shader.tokens.begin() + shader.instructions[shader.FirstExecutable()].at);
	for (uint32_t n = shader.FirstExecutable(); n < shader.instructions.size(); n++) {
		const Dxbc::Instruction &i = shader.instructions[n];
		auto edit = kept.find(n);
		if (edit == kept.end()) {
			out.insert(out.end(), shader.tokens.begin() + i.at, shader.tokens.begin() + i.at + i.size);
			continue;
		}
		if (edit->second.second != i.operands[0].mask) {
			*why = "an addition offsets only some of what it writes";
			return {};
		}

		const bool product = i.opcode == D3D10_SB_OPCODE_MAD && edit->second.first == 1;
		std::vector<uint32_t> operands = product ? std::vector<uint32_t>{0, 1, 2} : std::vector<uint32_t>{0, edit->second.first};
		uint32_t length = 1;
		for (uint32_t o : operands)
			length += i.operands[o].size;
		// Saturation and precision stay; extended opcode tokens only belong to texture instructions
		const uint32_t kept_bits = shader.tokens[i.at] & ~(D3D10_SB_OPCODE_TYPE_MASK | D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH_MASK | D3D10_SB_OPCODE_EXTENDED_MASK);
		out.push_back(kept_bits | ENCODE_D3D10_SB_OPCODE_TYPE(product ? D3D10_SB_OPCODE_MUL : D3D10_SB_OPCODE_MOV) | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(length));
		for (uint32_t o : operands)
			out.insert(out.end(), shader.tokens.begin() + i.operands[o].at, shader.tokens.begin() + i.operands[o].at + i.operands[o].size);
	}
	return shader.Save(out);
}

} // namespace Mira
