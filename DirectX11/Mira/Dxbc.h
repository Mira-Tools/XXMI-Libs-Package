#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A compiled Shader Model 4 or 5 shader, read to the level that recognising it and changing single instructions needs.
// Works on the tokens themselves: no disassembly, no D3D, safe on any thread.

namespace Mira {

class Dxbc {
public:
	// One parameter of the input or output signature.
	struct Parameter {
		std::string name; // as the source spells it, the number at its end apart
		uint32_t index = 0;
		uint32_t reg = 0;
		uint32_t type = 0; // D3D10_REGISTER_COMPONENT_TYPE: 1 unsigned, 2 signed, 3 float
		uint8_t mask = 0;
		uint8_t used = 0; // of an input: components always read; of an output: components never written
	};

	struct Operand {
		uint32_t at = 0;   // first token, counted from the start of the program's instructions
		uint32_t size = 0;
		uint32_t type = 0; // D3D10_SB_OPERAND_TYPE
		uint32_t dimensions = 0;
		std::array<uint32_t, 3> index{}; // the constant part
		std::array<bool, 3> relative{};
		uint8_t mask = 0;                // of a destination
		std::array<uint8_t, 4> swizzle{}; // of a source, one component or one read by all four included
		bool negate = false;
		bool absolute = false;
		std::array<uint32_t, 4> immediate{};

		bool Is(uint32_t operand_type, uint32_t reg) const { return type == operand_type && dimensions == 1 && !relative[0] && index[0] == reg; }
	};

	struct Instruction {
		uint32_t at = 0;
		uint32_t size = 0;
		uint32_t opcode = 0;
		bool saturate = false;
		bool declaration = false;
		std::vector<Operand> operands; // of a declaration only the first, the register it is about
	};

	bool Load(const void *code, size_t size);

	bool IsPixelShader() const { return program_type == 0; }
	bool IsVertexShader() const { return program_type == 1; }
	const Parameter *Find(const std::vector<Parameter> &signature, std::string_view name, uint32_t index = 0) const;

	std::vector<Parameter> inputs, outputs;
	std::vector<uint32_t> tokens; // the program's, without its version and length
	std::vector<Instruction> instructions;

	uint32_t Temps() const { return temps; }
	uint32_t FirstExecutable() const; // index of the first instruction that is not a declaration

	// Returns the container with replacement as its instructions, or nothing if it is too large to be one.
	std::vector<uint8_t> Save(const std::vector<uint32_t> &replacement) const;
	// Marks components of an input as read, in the signature Save writes.
	void UseInput(const Parameter &input, uint8_t components);

private:
	bool ReadSignature(uint32_t offset, uint32_t size, uint32_t stride, bool stream, std::vector<Parameter> *out, std::vector<uint32_t> *places);
	bool ReadProgram();
	bool ReadOperand(uint32_t at, uint32_t end, Operand *out) const;

	std::vector<uint8_t> container;
	std::vector<uint32_t> input_places; // of each input's mask bytes in the container
	uint32_t program_offset = 0;
	uint32_t program_type = 0;
	uint32_t temps = 0;
};

} // namespace Mira
