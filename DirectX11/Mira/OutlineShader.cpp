#include "OutlineShader.h"

#include <algorithm>
#include <bit>
#include <map>
#include <set>

#include "../../ThirdPartyLibs/WindowsSDK/um/d3d11TokenizedProgramFormat.hpp"
#include "DxbcFlow.h"
#include "DxbcWriter.h"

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

std::vector<uint8_t> ScaleOutline(const Dxbc &shader, float width, std::string *why)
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

	// By instruction, the operand of an addition that is the position, and the components pushed along the normal.
	// Of a multiply-add, operand 3 is what is added and 1 stands for the product:
	std::map<uint32_t, std::pair<uint32_t, uint8_t>> pushed;
	std::set<uint32_t> seen;     // values
	std::vector<uint32_t> pushes; // values the pushes are made of
	auto look = [&](const Dxbc::Parameter &output) -> int {
		std::vector<uint32_t> open;
		for (uint8_t c = 0; c < 4; c++) {
			const auto &values = flow.Output(output.reg, c);
			open.insert(open.end(), values.begin(), values.end());
		}
		int components = 0;
		while (!open.empty()) {
			const uint32_t v = open.back();
			open.pop_back();
			if (!seen.insert(v).second)
				continue;
			const DxbcFlow::Value &value = flow.Values()[v];
			const uint32_t opcode = shader.instructions[value.instruction].opcode;
			uint32_t position = 0;
			if (opcode == D3D10_SB_OPCODE_ADD || opcode == D3D10_SB_OPCODE_MAD) {
				const uint32_t second = opcode == D3D10_SB_OPCODE_ADD ? 2 : 3;
				const Side a = opcode == D3D10_SB_OPCODE_ADD ? side(value, {1}) : side(value, {1, 2}), b = side(value, {second});
				if (a.normal && b.position && !b.normal)
					position = second;
				else if (b.normal && a.position && !a.normal)
					position = 1;
			}
			for (const DxbcFlow::Read &read : value.reads) {
				const bool push = position && (position == 1 ? opcode == D3D10_SB_OPCODE_ADD ? read.operand == 2 : read.operand == 3 : read.operand != position);
				auto &to = push ? pushes : open;
				to.insert(to.end(), read.values.begin(), read.values.end());
			}
			if (!position)
				continue;

			auto entry = pushed.try_emplace(value.instruction, position, (uint8_t)0).first;
			if (entry->second.first != position)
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
	for (uint32_t v : flow.Closure(pushes)) {
		const DxbcFlow::Value &value = flow.Values()[v];
		auto entry = pushed.find(value.instruction);
		if (width && entry != pushed.end() && entry->second.second >> value.component & 1) {
			*why = "a push is made of another one, and would be scaled twice";
			return {};
		}
	}

	DxbcWriter w;
	const uint32_t push = shader.Temps();
	bool temps_declared = !width;
	for (uint32_t n = 0; n < shader.instructions.size(); n++) {
		const Dxbc::Instruction &i = shader.instructions[n];
		if (!temps_declared && (i.opcode == D3D10_SB_OPCODE_DCL_TEMPS || n == shader.FirstExecutable())) {
			w.Temps(push + 1);
			temps_declared = true;
			if (i.opcode == D3D10_SB_OPCODE_DCL_TEMPS)
				continue;
		}
		auto edit = pushed.find(n);
		if (edit == pushed.end()) {
			w.out.insert(w.out.end(), shader.tokens.begin() + i.at, shader.tokens.begin() + i.at + i.size);
			continue;
		}
		auto copy = [&](uint32_t operand) {
			const Dxbc::Operand &o = i.operands[operand];
			w.out.insert(w.out.end(), shader.tokens.begin() + o.at, shader.tokens.begin() + o.at + o.size);
		};
		const auto [position, components] = edit->second;
		const bool multiplies = i.opcode == D3D10_SB_OPCODE_MAD;
		const uint32_t written = i.operands[0].mask;

		if (width) {
			// push = what is pushed * width, and the instruction reads that in its place. Of a product one factor does:
			const uint32_t scaled = position == 1 ? multiplies ? 3 : 2 : 1;
			std::array<float, 4> by;
			for (int c = 0; c < 4; c++)
				by[c] = components >> c & 1 ? width : 1;
			w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MUL, 8 + i.operands[scaled].size) | (shader.tokens[i.at] & D3D11_SB_INSTRUCTION_PRECISE_VALUES_MASK));
			w.Temp(push, written);
			copy(scaled);
			w.Literal(by);

			const size_t start = w.out.size();
			w.out.push_back(shader.tokens[i.at] & ~D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH_MASK);
			for (uint32_t o = 0; o < i.operands.size(); o++) {
				if (o == scaled)
					w.Source(push, DxbcWriter::XYZW);
				else
					copy(o);
			}
			w.out[start] |= ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(w.out.size() - start);
			continue;
		}

		if (components != written) {
			*why = "an addition offsets only some of what it writes";
			return {};
		}
		const bool product = multiplies && position == 1;
		const size_t start = w.out.size();
		// Saturation and precision stay; extended opcode tokens only belong to texture instructions
		const uint32_t kept = shader.tokens[i.at] & ~(D3D10_SB_OPCODE_TYPE_MASK | D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH_MASK | D3D10_SB_OPCODE_EXTENDED_MASK);
		w.out.push_back(kept | ENCODE_D3D10_SB_OPCODE_TYPE(product ? D3D10_SB_OPCODE_MUL : D3D10_SB_OPCODE_MOV));
		copy(0);
		copy(product ? 1 : position);
		if (product)
			copy(2);
		w.out[start] |= ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(w.out.size() - start);
	}
	return shader.Save(w.out);
}

} // namespace Mira
