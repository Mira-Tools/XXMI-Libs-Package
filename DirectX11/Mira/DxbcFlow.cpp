#include "DxbcFlow.h"

#include <algorithm>

#include "../../ThirdPartyLibs/WindowsSDK/um/d3d11TokenizedProgramFormat.hpp"

namespace Mira {

namespace {

// How many operands an instruction writes, which are always its first:
unsigned destinations(uint32_t opcode)
{
	switch (opcode) {
		case D3D10_SB_OPCODE_SINCOS: case D3D10_SB_OPCODE_UDIV: case D3D10_SB_OPCODE_IMUL: case D3D10_SB_OPCODE_UMUL:
		case D3D11_SB_OPCODE_SWAPC: case D3D11_SB_OPCODE_UADDC: case D3D11_SB_OPCODE_USUBB:
			return 2;
		case D3D10_SB_OPCODE_BREAK: case D3D10_SB_OPCODE_BREAKC: case D3D10_SB_OPCODE_CALL: case D3D10_SB_OPCODE_CALLC:
		case D3D10_SB_OPCODE_CASE: case D3D10_SB_OPCODE_CONTINUE: case D3D10_SB_OPCODE_CONTINUEC: case D3D10_SB_OPCODE_CUT:
		case D3D10_SB_OPCODE_DEFAULT: case D3D10_SB_OPCODE_DISCARD: case D3D10_SB_OPCODE_ELSE: case D3D10_SB_OPCODE_EMIT:
		case D3D10_SB_OPCODE_EMITTHENCUT: case D3D10_SB_OPCODE_ENDIF: case D3D10_SB_OPCODE_ENDLOOP: case D3D10_SB_OPCODE_ENDSWITCH:
		case D3D10_SB_OPCODE_IF: case D3D10_SB_OPCODE_LABEL: case D3D10_SB_OPCODE_LOOP: case D3D10_SB_OPCODE_NOP:
		case D3D10_SB_OPCODE_RET: case D3D10_SB_OPCODE_RETC: case D3D10_SB_OPCODE_SWITCH: case D3D11_SB_OPCODE_INTERFACE_CALL:
		case D3D11_SB_OPCODE_STORE_UAV_TYPED: case D3D11_SB_OPCODE_STORE_RAW: case D3D11_SB_OPCODE_STORE_STRUCTURED:
		case D3D11_SB_OPCODE_ATOMIC_AND: case D3D11_SB_OPCODE_ATOMIC_OR: case D3D11_SB_OPCODE_ATOMIC_XOR:
		case D3D11_SB_OPCODE_ATOMIC_CMP_STORE: case D3D11_SB_OPCODE_ATOMIC_IADD: case D3D11_SB_OPCODE_ATOMIC_IMAX:
		case D3D11_SB_OPCODE_ATOMIC_IMIN: case D3D11_SB_OPCODE_ATOMIC_UMAX: case D3D11_SB_OPCODE_ATOMIC_UMIN:
		case D3D11_SB_OPCODE_SYNC:
			return 0;
	}
	return 1;
}

// How many leading components of its sources each written component is made of, 0 for only the one it stands below.
unsigned gathered(uint32_t opcode)
{
	switch (opcode) {
		case D3D10_SB_OPCODE_DP2: return 2;
		case D3D10_SB_OPCODE_DP3: return 3;
		case D3D10_SB_OPCODE_DP4: return 4;

		case D3D10_SB_OPCODE_ADD: case D3D10_SB_OPCODE_AND: case D3D10_SB_OPCODE_DERIV_RTX: case D3D10_SB_OPCODE_DERIV_RTY:
		case D3D10_SB_OPCODE_DIV: case D3D10_SB_OPCODE_EQ: case D3D10_SB_OPCODE_EXP: case D3D10_SB_OPCODE_FRC:
		case D3D10_SB_OPCODE_FTOI: case D3D10_SB_OPCODE_FTOU: case D3D10_SB_OPCODE_GE: case D3D10_SB_OPCODE_IADD:
		case D3D10_SB_OPCODE_IEQ: case D3D10_SB_OPCODE_IGE: case D3D10_SB_OPCODE_ILT: case D3D10_SB_OPCODE_IMAD:
		case D3D10_SB_OPCODE_IMAX: case D3D10_SB_OPCODE_IMIN: case D3D10_SB_OPCODE_IMUL: case D3D10_SB_OPCODE_INE:
		case D3D10_SB_OPCODE_INEG: case D3D10_SB_OPCODE_ISHL: case D3D10_SB_OPCODE_ISHR: case D3D10_SB_OPCODE_ITOF:
		case D3D10_SB_OPCODE_LOG: case D3D10_SB_OPCODE_LT: case D3D10_SB_OPCODE_MAD: case D3D10_SB_OPCODE_MIN:
		case D3D10_SB_OPCODE_MAX: case D3D10_SB_OPCODE_MOV: case D3D10_SB_OPCODE_MOVC: case D3D10_SB_OPCODE_MUL:
		case D3D10_SB_OPCODE_NE: case D3D10_SB_OPCODE_NOT: case D3D10_SB_OPCODE_OR: case D3D10_SB_OPCODE_ROUND_NE:
		case D3D10_SB_OPCODE_ROUND_NI: case D3D10_SB_OPCODE_ROUND_PI: case D3D10_SB_OPCODE_ROUND_Z: case D3D10_SB_OPCODE_RSQ:
		case D3D10_SB_OPCODE_SINCOS: case D3D10_SB_OPCODE_SQRT: case D3D10_SB_OPCODE_UDIV: case D3D10_SB_OPCODE_ULT:
		case D3D10_SB_OPCODE_UGE: case D3D10_SB_OPCODE_UMUL: case D3D10_SB_OPCODE_UMAD: case D3D10_SB_OPCODE_UMAX:
		case D3D10_SB_OPCODE_UMIN: case D3D10_SB_OPCODE_USHR: case D3D10_SB_OPCODE_UTOF: case D3D10_SB_OPCODE_XOR:
		case D3D11_SB_OPCODE_RCP: case D3D11_SB_OPCODE_F32TOF16: case D3D11_SB_OPCODE_F16TOF32: case D3D11_SB_OPCODE_UBFE:
		case D3D11_SB_OPCODE_IBFE: case D3D11_SB_OPCODE_BFI: case D3D11_SB_OPCODE_BFREV: case D3D11_SB_OPCODE_SWAPC:
		case D3D11_SB_OPCODE_COUNTBITS: case D3D11_SB_OPCODE_FIRSTBIT_HI: case D3D11_SB_OPCODE_FIRSTBIT_LO:
		case D3D11_SB_OPCODE_DERIV_RTX_COARSE: case D3D11_SB_OPCODE_DERIV_RTX_FINE:
		case D3D11_SB_OPCODE_DERIV_RTY_COARSE: case D3D11_SB_OPCODE_DERIV_RTY_FINE:
			return 0;
	}
	return 4; // textures, buffers and whatever else: all of what it is given
}

} // namespace

DxbcFlow::DxbcFlow(const Dxbc &shader) : shader(shader)
{
	std::map<uint32_t, std::vector<uint32_t>> temps; // register * 4 + component -> the values it may hold
	unsigned depth = 0;

	for (uint32_t n = shader.FirstExecutable(); n < shader.instructions.size(); n++) {
		const Dxbc::Instruction &i = shader.instructions[n];
		switch (i.opcode) {
			case D3D10_SB_OPCODE_LOOP:
				loop = true;
				[[fallthrough]];
			case D3D10_SB_OPCODE_IF: case D3D10_SB_OPCODE_SWITCH:
				depth++;
				break;
			case D3D10_SB_OPCODE_ENDIF: case D3D10_SB_OPCODE_ENDLOOP: case D3D10_SB_OPCODE_ENDSWITCH:
				depth -= depth ? 1 : 0;
				break;
		}

		const unsigned written = std::min<unsigned>(destinations(i.opcode), (unsigned)i.operands.size());
		const unsigned leading = gathered(i.opcode);
		const uint32_t first_value = (uint32_t)values.size();
		for (unsigned d = 0; d < written; d++) {
			for (uint8_t c = 0; c < 4; c++) {
				if (!(i.operands[d].mask >> c & 1))
					continue;
				Value value;
				value.instruction = n;
				value.component = c;
				for (uint32_t k = written; k < i.operands.size(); k++) {
					const Dxbc::Operand &source = i.operands[k];
					for (uint8_t s = leading ? 0 : c; s < (leading ? leading : c + 1); s++) {
						Read read;
						read.operand = k;
						read.component = source.swizzle[s];
						if (source.type == D3D10_SB_OPERAND_TYPE_TEMP) {
							auto held = temps.find(source.index[0] * 4 + read.component);
							if (held != temps.end())
								read.values = held->second;
						}
						value.reads.push_back(std::move(read));
					}
				}
				values.push_back(std::move(value));
			}
		}

		// Written only once everything is read:
		uint32_t next = first_value;
		for (unsigned d = 0; d < written; d++) {
			for (uint8_t c = 0; c < 4; c++) {
				if (!(i.operands[d].mask >> c & 1))
					continue;
				const uint32_t value = next++, place = i.operands[d].index[0] * 4 + c;
				if (i.operands[d].type == D3D10_SB_OPERAND_TYPE_OUTPUT) {
					outputs[place].push_back(value);
				} else if (i.operands[d].type == D3D10_SB_OPERAND_TYPE_TEMP) {
					if (!depth)
						temps[place].clear();
					temps[place].push_back(value);
				}
			}
		}
	}
}

const std::vector<uint32_t> &DxbcFlow::Output(uint32_t reg, uint8_t component) const
{
	static const std::vector<uint32_t> none;
	auto i = outputs.find(reg * 4 + component);
	return i == outputs.end() ? none : i->second;
}

std::optional<uint32_t> DxbcFlow::Literal(uint32_t value, unsigned depth) const
{
	const Value &v = values[value];
	const Dxbc::Instruction &i = shader.instructions[v.instruction];
	if (i.opcode != D3D10_SB_OPCODE_MOV || i.saturate || v.reads.size() != 1)
		return std::nullopt;
	return Literal(v, v.reads[0], depth);
}

std::optional<uint32_t> DxbcFlow::Literal(const Value &value, const Read &read, unsigned depth) const
{
	const Dxbc::Operand &operand = shader.instructions[value.instruction].operands[read.operand];
	if (operand.negate || operand.absolute || depth > 32)
		return std::nullopt;
	if (operand.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
		return operand.immediate[read.component];
	if (read.values.empty())
		return std::nullopt;

	std::optional<uint32_t> literal = Literal(read.values[0], depth + 1);
	for (uint32_t other : read.values) {
		if (!literal || Literal(other, depth + 1) != literal)
			return std::nullopt;
	}
	return literal;
}

std::vector<bool> DxbcFlow::DependsOnInput(uint32_t reg) const
{
	std::vector<bool> depends(values.size());
	for (size_t v = 0; v < values.size(); v++) {
		for (const Read &read : values[v].reads) {
			depends[v] = depends[v] || shader.instructions[values[v].instruction].operands[read.operand].Is(D3D10_SB_OPERAND_TYPE_INPUT, reg);
			for (uint32_t from : read.values)
				depends[v] = depends[v] || depends[from]; // always an earlier one
		}
	}
	return depends;
}

std::set<uint32_t> DxbcFlow::Closure(const std::vector<uint32_t> &from) const
{
	std::set<uint32_t> closure;
	std::vector<uint32_t> open = from;
	while (!open.empty()) {
		const uint32_t v = open.back();
		open.pop_back();
		if (!closure.insert(v).second)
			continue;
		for (const Read &read : values[v].reads)
			open.insert(open.end(), read.values.begin(), read.values.end());
	}
	return closure;
}

} // namespace Mira
