#include "Dxbc.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include "../../ThirdPartyLibs/WindowsSDK/um/d3d11TokenizedProgramFormat.hpp"

namespace Mira {

namespace {

constexpr uint32_t fourcc(const char (&text)[5])
{
	return (uint32_t)(uint8_t)text[0] | (uint32_t)(uint8_t)text[1] << 8 | (uint32_t)(uint8_t)text[2] << 16 | (uint32_t)(uint8_t)text[3] << 24;
}

constexpr uint32_t HEADER_SIZE = 32;

uint32_t read_u32(const std::vector<uint8_t> &data, size_t at)
{
	uint32_t value;
	memcpy(&value, &data[at], sizeof(value));
	return value;
}

void write_u32(std::vector<uint8_t> &data, size_t at, uint32_t value)
{
	memcpy(&data[at], &value, sizeof(value));
}

// The container's checksum: MD5 with the length at both ends of the last block instead of after the padding.
std::array<uint32_t, 4> checksum(const uint8_t *data, uint32_t size)
{
	static constexpr uint32_t K[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
		0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
		0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
		0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
		0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
		0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
		0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
		0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
	};
	static constexpr int SHIFT[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};

	std::array<uint32_t, 4> state = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
	auto block = [&](const uint8_t *bytes) {
		uint32_t words[16], a = state[0], b = state[1], c = state[2], d = state[3];
		memcpy(words, bytes, sizeof(words));
		for (int i = 0; i < 64; i++) {
			uint32_t f;
			int word;
			switch (i / 16) {
				case 0: f = (b & c) | (~b & d); word = i; break;
				case 1: f = (d & b) | (~d & c); word = (5 * i + 1) % 16; break;
				case 2: f = b ^ c ^ d; word = (3 * i + 5) % 16; break;
				default: f = c ^ (b | ~d); word = (7 * i) % 16; break;
			}
			f += a + K[i] + words[word];
			a = d;
			d = c;
			c = b;
			b += std::rotl(f, SHIFT[i / 16][i % 4]);
		}
		state[0] += a;
		state[1] += b;
		state[2] += c;
		state[3] += d;
	};

	uint32_t whole = size & ~63u;
	for (uint32_t at = 0; at < whole; at += 64)
		block(data + at);

	uint8_t last[64] = {};
	const uint32_t rest = size - whole, bits = size * 8, tail = size * 2 | 1;
	if (rest >= 56) {
		memcpy(last, data + whole, rest);
		last[rest] = 0x80;
		block(last);
		memset(last, 0, sizeof(last));
	} else {
		memcpy(last + 4, data + whole, rest);
		last[4 + rest] = 0x80;
	}
	memcpy(last, &bits, 4);
	memcpy(last + 60, &tail, 4);
	block(last);
	return state;
}

bool is_declaration(uint32_t opcode)
{
	return (opcode >= D3D10_SB_OPCODE_DCL_RESOURCE && opcode <= D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS)
		|| (opcode >= D3D11_SB_OPCODE_DCL_STREAM && opcode <= D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED)
		|| opcode == D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT || opcode == D3D10_SB_OPCODE_CUSTOMDATA;
}

// Declarations that begin with the register they declare.
bool declares_register(uint32_t opcode)
{
	switch (opcode) {
		case D3D10_SB_OPCODE_DCL_RESOURCE: case D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER: case D3D10_SB_OPCODE_DCL_SAMPLER:
		case D3D10_SB_OPCODE_DCL_INPUT: case D3D10_SB_OPCODE_DCL_INPUT_SGV: case D3D10_SB_OPCODE_DCL_INPUT_SIV:
		case D3D10_SB_OPCODE_DCL_INPUT_PS: case D3D10_SB_OPCODE_DCL_INPUT_PS_SGV: case D3D10_SB_OPCODE_DCL_INPUT_PS_SIV:
		case D3D10_SB_OPCODE_DCL_OUTPUT: case D3D10_SB_OPCODE_DCL_OUTPUT_SGV: case D3D10_SB_OPCODE_DCL_OUTPUT_SIV:
		case D3D11_SB_OPCODE_DCL_RESOURCE_RAW: case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
		case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED: case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
		case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
			return true;
	}
	return false;
}

} // namespace

bool Dxbc::Load(const void *code, size_t size)
{
	*this = Dxbc();
	if (!code || size < HEADER_SIZE || size > UINT32_MAX)
		return false;
	container.assign(static_cast<const uint8_t*>(code), static_cast<const uint8_t*>(code) + size);

	const uint32_t chunks = read_u32(container, 28);
	if (read_u32(container, 0) != fourcc("DXBC") || read_u32(container, 24) != size || chunks > (size - HEADER_SIZE) / 4)
		return false;

	for (uint32_t i = 0; i < chunks; i++) {
		const uint32_t offset = read_u32(container, HEADER_SIZE + i * 4);
		if (offset > size - 8 || read_u32(container, offset + 4) > size - 8 - offset)
			return false;

		const uint32_t type = read_u32(container, offset), length = read_u32(container, offset + 4);
		bool ok = true;
		if (type == fourcc("ISGN"))
			ok = ReadSignature(offset + 8, length, 24, false, &inputs, &input_places);
		else if (type == fourcc("ISG1"))
			ok = ReadSignature(offset + 8, length, 32, true, &inputs, &input_places);
		else if (type == fourcc("OSGN"))
			ok = ReadSignature(offset + 8, length, 24, false, &outputs, nullptr);
		else if (type == fourcc("OSG5"))
			ok = ReadSignature(offset + 8, length, 28, true, &outputs, nullptr);
		else if (type == fourcc("OSG1"))
			ok = ReadSignature(offset + 8, length, 32, true, &outputs, nullptr);
		else if (type == fourcc("SHDR") || type == fourcc("SHEX"))
			program_offset = offset;
		if (!ok)
			return false;
	}
	return program_offset && ReadProgram();
}

bool Dxbc::ReadSignature(uint32_t offset, uint32_t size, uint32_t stride, bool stream, std::vector<Parameter> *out, std::vector<uint32_t> *places)
{
	if (size < 8)
		return false;
	const uint32_t count = read_u32(container, offset);
	if (count > (size - 8) / stride)
		return false;

	for (uint32_t i = 0; i < count; i++) {
		const uint32_t at = offset + 8 + i * stride + (stream ? 4 : 0);
		const uint32_t name = read_u32(container, at);
		if (name >= size)
			return false;

		Parameter p;
		const char *text = reinterpret_cast<const char*>(&container[offset + name]);
		p.name.assign(text, strnlen(text, size - name));
		p.index = read_u32(container, at + 4);
		p.type = read_u32(container, at + 12);
		p.reg = read_u32(container, at + 16);
		p.mask = container[at + 20] & 15;
		p.used = container[at + 21] & 15;
		out->push_back(p);
		if (places)
			places->push_back(at + 20);
	}
	return true;
}

bool Dxbc::ReadOperand(uint32_t at, uint32_t end, Operand *out) const
{
	Operand o;
	uint32_t next = at;
	if (next >= end)
		return false;

	const uint32_t token = tokens[next++];
	o.at = at;
	o.type = DECODE_D3D10_SB_OPERAND_TYPE(token);
	o.dimensions = DECODE_D3D10_SB_OPERAND_INDEX_DIMENSION(token);

	uint32_t components = DECODE_D3D10_SB_OPERAND_NUM_COMPONENTS(token);
	if (components == D3D10_SB_OPERAND_4_COMPONENT) {
		switch (DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(token)) {
			case D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE:
				o.mask = (uint8_t)(DECODE_D3D10_SB_OPERAND_4_COMPONENT_MASK(token) >> D3D10_SB_OPERAND_4_COMPONENT_MASK_SHIFT);
				o.swizzle = {0, 1, 2, 3};
				break;
			case D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE:
				for (uint8_t c = 0; c < 4; c++)
					o.swizzle[c] = token >> (4 + c * 2) & 3;
				break;
			case D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE:
				o.swizzle.fill(token >> 4 & 3);
				break;
		}
	}

	for (uint32_t extended = token; DECODE_IS_D3D10_SB_OPERAND_EXTENDED(extended);) {
		if (next >= end)
			return false;
		extended = tokens[next++];
		if (DECODE_D3D10_SB_EXTENDED_OPERAND_TYPE(extended) == D3D10_SB_EXTENDED_OPERAND_MODIFIER) {
			const uint32_t modifier = DECODE_D3D10_SB_OPERAND_MODIFIER(extended);
			o.negate = modifier & D3D10_SB_OPERAND_MODIFIER_NEG;
			o.absolute = modifier & D3D10_SB_OPERAND_MODIFIER_ABS;
		}
	}

	if (o.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || o.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64) {
		const uint32_t values = components == D3D10_SB_OPERAND_4_COMPONENT ? 4 : 1;
		const uint32_t words = o.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64 ? 2 : 1;
		if (values * words > end - next)
			return false;
		for (uint32_t c = 0; c < 4; c++)
			o.immediate[c] = tokens[next + (values == 4 ? c : 0) * words];
		o.swizzle = {0, 1, 2, 3};
		next += values * words;
	}

	for (uint32_t d = 0; d < o.dimensions; d++) {
		const uint32_t representation = DECODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(d, token);
		if (representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32 || representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE) {
			if (next >= end)
				return false;
			o.index[d] = tokens[next++];
		} else if (representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE64 || representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE64_PLUS_RELATIVE) {
			next += 2;
		}
		if (representation >= D3D10_SB_OPERAND_INDEX_RELATIVE) {
			Operand relative;
			if (!ReadOperand(next, end, &relative))
				return false;
			o.relative[d] = true;
			next = relative.at + relative.size;
		}
	}
	if (next > end)
		return false;

	o.size = next - at;
	*out = o;
	return true;
}

bool Dxbc::ReadProgram()
{
	const uint32_t size = read_u32(container, program_offset + 4);
	if (size < 8)
		return false;
	const uint32_t length = read_u32(container, program_offset + 12);
	if (length < 2 || length > size / 4)
		return false;

	program_type = DECODE_D3D10_SB_TOKENIZED_PROGRAM_TYPE(read_u32(container, program_offset + 8));
	tokens.resize(length - 2);
	if (!tokens.empty())
		memcpy(tokens.data(), &container[program_offset + 16], tokens.size() * 4);

	for (uint32_t at = 0; at < tokens.size();) {
		Instruction i;
		i.at = at;
		i.opcode = DECODE_D3D10_SB_OPCODE_TYPE(tokens[at]);
		i.saturate = DECODE_IS_D3D10_SB_INSTRUCTION_SATURATE_ENABLED(tokens[at]);
		i.declaration = is_declaration(i.opcode);
		if (i.opcode == D3D10_SB_OPCODE_CUSTOMDATA)
			i.size = at + 1 < tokens.size() ? tokens[at + 1] : 0;
		else
			i.size = DECODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(tokens[at]);
		if (!i.size || i.size > tokens.size() - at)
			return false;

		uint32_t next = at + 1;
		const uint32_t end = at + i.size;
		if (i.opcode == D3D10_SB_OPCODE_DCL_TEMPS && i.size > 1)
			temps = tokens[next];
		if (i.declaration) {
			Operand declared;
			if (declares_register(i.opcode)) {
				if (!ReadOperand(next, end, &declared))
					return false;
				i.operands.push_back(declared);
			}
		} else {
			for (uint32_t extended = tokens[at]; DECODE_IS_D3D10_SB_OPCODE_EXTENDED(extended) && next < end;)
				extended = tokens[next++];
			// An interface call has a number before its operand, and is not understood any further:
			while (next < end && i.opcode != D3D11_SB_OPCODE_INTERFACE_CALL) {
				Operand operand;
				if (!ReadOperand(next, end, &operand))
					return false;
				next += operand.size;
				i.operands.push_back(operand);
			}
		}
		at = end;
		instructions.push_back(std::move(i));
	}
	return true;
}

const Dxbc::Parameter *Dxbc::Find(const std::vector<Parameter> &signature, std::string_view name, uint32_t index) const
{
	for (const Parameter &p : signature) {
		if (p.index == index && p.name.size() == name.size() && !_strnicmp(p.name.data(), name.data(), name.size()))
			return &p;
	}
	return nullptr;
}

uint32_t Dxbc::FirstExecutable() const
{
	uint32_t i = 0;
	while (i < instructions.size() && instructions[i].declaration)
		i++;
	return i;
}

void Dxbc::UseInput(const Parameter &input, uint8_t components)
{
	for (size_t i = 0; i < inputs.size(); i++) {
		if (&inputs[i] == &input)
			container[input_places[i] + 1] |= components;
	}
}

std::vector<uint8_t> Dxbc::Save(const std::vector<uint32_t> &replacement) const
{
	const uint32_t old_size = read_u32(container, program_offset + 4);
	const uint32_t new_size = 8 + (uint32_t)replacement.size() * 4;
	std::vector<uint8_t> out(container.begin(), container.begin() + program_offset + 16);

	const uint8_t *bytes = reinterpret_cast<const uint8_t*>(replacement.data());
	out.insert(out.end(), bytes, bytes + replacement.size() * 4);
	out.insert(out.end(), container.begin() + program_offset + 8 + old_size, container.end());

	write_u32(out, program_offset + 4, new_size);
	write_u32(out, program_offset + 12, (uint32_t)replacement.size() + 2);
	for (uint32_t i = 0; i < read_u32(out, 28); i++) {
		const uint32_t offset = read_u32(out, HEADER_SIZE + i * 4);
		if (offset > program_offset)
			write_u32(out, HEADER_SIZE + i * 4, offset + new_size - old_size);
	}
	write_u32(out, 24, (uint32_t)out.size());

	const auto sum = checksum(out.data() + 20, (uint32_t)out.size() - 20);
	memcpy(&out[4], sum.data(), 16);
	return out;
}

} // namespace Mira
