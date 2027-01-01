#pragma once

#include <map>
#include <optional>
#include <set>
#include <vector>

#include "Dxbc.h"

namespace Mira {

// Where every component a shader computes comes from. Registers are reused, so a value here is one component written
// by one instruction, and reading a register names the values that may be in it. Branches are followed as if both sides
// ran; what a loop carries into its next round is not seen, see HasLoop().
class DxbcFlow {
public:
	struct Read {
		uint32_t operand = 0;   // index in the instruction
		uint8_t component = 0;  // of the register or literal, after the swizzle
		std::vector<uint32_t> values; // empty for anything but a temporary register
	};
	struct Value {
		uint32_t instruction = 0;
		uint8_t component = 0;
		std::vector<Read> reads;
	};

	explicit DxbcFlow(const Dxbc &shader);

	const std::vector<Value> &Values() const { return values; }
	// Every value written to an output component:
	const std::vector<uint32_t> &Output(uint32_t reg, uint8_t component) const;
	bool HasLoop() const { return loop; }

	// The constant a value always is, through any number of moves:
	std::optional<uint32_t> Literal(uint32_t value, unsigned depth = 0) const;
	std::optional<uint32_t> Literal(const Value &value, const Read &read, unsigned depth = 0) const;
	// Per value, whether it is computed from an input register, in part or as a whole:
	std::vector<bool> DependsOnInput(uint32_t reg) const;
	// The values that one is computed from, itself included:
	std::set<uint32_t> Closure(const std::vector<uint32_t> &from) const;

private:
	const Dxbc &shader;
	std::vector<Value> values;
	std::map<uint32_t, std::vector<uint32_t>> outputs; // register * 4 + component
	bool loop = false;
};

} // namespace Mira
