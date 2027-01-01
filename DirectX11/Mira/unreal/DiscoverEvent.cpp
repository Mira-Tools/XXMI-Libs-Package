// The last step: which of the virtual functions of an object is ProcessEvent. The code is only looked at. Of all the
// functions there this is the one that runs a UFunction, so it alone reads the function's flags, asks whether it is
// native and whether it has outputs, and reads how long the parameters are and where the result is.

#include "Discover.h"

#include <algorithm>
#include <map>
#include <set>

namespace Mira::Unreal {
namespace {

constexpr size_t MostCode = 0x1000, MostFunctions = 120;

// Where the function ends, as far as Windows knows it from the program's own tables, and else at the padding behind it.
size_t length_of(Bridge &bridge, const uint8_t *code)
{
	DWORD64 base = 0;
	const auto *first = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(code), &base, nullptr);
	if (first && first->EndAddress > first->BeginAddress) {
		size_t size = size_t(base + first->EndAddress - reinterpret_cast<DWORD64>(code));
		// A long one is described in pieces, and those after the first say that they go on with it.
		while (size < MostCode) {
			DWORD64 next_base = 0;
			const auto *next = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(code) + size, &next_base, nullptr);
			if (!next || next_base != base || base + next->BeginAddress != reinterpret_cast<DWORD64>(code) + size ||
					!(bridge.memory.At<uint8_t>(reinterpret_cast<const uint8_t *>(base) + next->UnwindData) >> 3 & UNW_FLAG_CHAININFO))
				break;
			size += next->EndAddress - next->BeginAddress;
		}
		return std::min(size, MostCode);
	}
	uint8_t bytes[MostCode];
	size_t size = MostCode;
	while (size >= 0x40 && !bridge.memory.Copy(bytes, code, size))
		size /= 2;
	for (size_t i = 0; i + 4 <= size; ++i)
		if (bytes[i] == 0xc3 && bytes[i + 1] == 0xcc && bytes[i + 2] == 0xcc)
			return i + 1;
	return size >= 0x40 ? size : 0;
}

EventReads reads_at(Bridge &bridge, const Image &image, const uint8_t *code)
{
	// A build may go to its functions by way of a jump.
	for (int hops = 0; hops < 3 && bridge.memory.At<uint8_t>(code) == 0xe9; ++hops)
		code += 5 + bridge.memory.At<int32_t>(code, 1);
	if (!image.Has(code) || !bridge.memory.Readable(code, 16))
		return {};
	std::vector<uint8_t> bytes(length_of(bridge, code));
	return bytes.size() >= 16 && bridge.memory.Copy(bytes.data(), code, bytes.size()) ? ReadsOf(bytes, bridge.Offsets()) : EventReads{};
}

}

EventReads ReadsOf(std::span<const uint8_t> code, const Layout &layout)
{
	EventReads out;
	const auto at = [&](size_t i) { return i < code.size() ? code[i] : uint8_t(0); };
	const auto number = [&](size_t i) { return uint32_t(at(i) | at(i + 1) << 8 | at(i + 2) << 16 | uint32_t(at(i + 3)) << 24); };
	// An operand in memory with four bytes of offset: the byte with the registers says so, perhaps with one more between.
	// `opcode` is then where the instruction's own bytes end.
	for (size_t i = 2; i + 4 <= code.size(); ++i) {
		const uint32_t offset = number(i);
		if ((offset < layout.function_flags || offset >= layout.function_flags + 4) && offset != layout.function_size && offset != layout.function_return)
			continue;
		size_t registers;
		if ((code[i - 1] & 0xc7) != 0x84 && (code[i - 1] & 0xc0) == 0x80) registers = i - 1;
		else if (i >= 3 && (code[i - 2] & 0xc7) == 0x84) registers = i - 2;
		else continue;
		const uint8_t opcode = code[registers - 1], before = registers >= 2 ? code[registers - 2] : uint8_t(0), extension = code[registers] >> 3 & 7;
		if (const uint32_t byte = offset - layout.function_flags; byte < 4) {
			if (opcode == 0xf7 && !extension && !byte) { // test dword ptr [..], n
				out.native |= number(i + 4) == FUNC_Native;
				out.outs |= number(i + 4) == FUNC_HasOutParms;
			} else if (opcode == 0xf6 && !extension) { // test byte ptr [..], n
				out.native |= uint32_t(at(i + 4)) << byte * 8 == FUNC_Native;
				out.outs |= uint32_t(at(i + 4)) << byte * 8 == FUNC_HasOutParms;
			} else if (opcode == 0x8b && !byte) { // mov r32, [..], and something tests the register soon
				const uint8_t into = uint8_t(extension);
				for (size_t k = i + 4; k < i + 4 + 96 && k < code.size(); ++k) {
					uint32_t tested = 0;
					if (code[k] == 0xa9 || code[k] == 0x25) tested = number(k + 1);                                                       // test or and eax, n
					else if ((code[k] == 0xf7 || code[k] == 0x81) && (at(k + 1) & 0xc0) == 0xc0 && (code[k] == 0xf7 ? !(at(k + 1) >> 3 & 7) : (at(k + 1) >> 3 & 7) == 4)) tested = number(k + 2);
					else if (code[k] == 0x0f && at(k + 1) == 0xba && (at(k + 2) & 0xf8) == 0xe0) tested = at(k + 3) < 32 ? 1u << at(k + 3) : 0; // bt r32, n
					else if (code[k] == 0xc1 && (at(k + 1) & 0xf8) == 0xe8) tested = at(k + 2) < 32 ? 1u << at(k + 2) : 0;                       // shr r32, n
					else if (code[k] == 0xf6 && at(k + 1) == (0xc4 | into)) tested = uint32_t(at(k + 2)) << 8;                            // test ah, n and its like
					out.native |= tested == FUNC_Native;
					out.outs |= tested == FUNC_HasOutParms;
				}
			}
		}
		const bool word = (opcode == 0xb7 && before == 0x0f)                                       // movzx r32, word ptr [..]
			|| ((opcode == 0x83 || opcode == 0x81 || opcode == 0x39 || opcode == 0x3b || opcode == 0x8b) && (before == 0x66 || (registers >= 3 && code[registers - 3] == 0x66 && (before & 0xf0) == 0x40)));
		out.size |= word && offset == layout.function_size;
		out.result |= word && offset == layout.function_return;
	}
	return out;
}

bool FindEvent(Bridge &bridge, const Image &image, const std::vector<void *> &types, const Rest &rest, Findings &say)
{
	Memory &memory = bridge.memory;
	// The virtual functions of many classes, by their default objects. Actors have a ProcessEvent of their own, which goes
	// on to this one.
	std::set<const void *const *> tables, actors;
	for (void *const type : types) {
		if (const void *const object = bridge.DefaultOf(type))
			if (const auto *table = memory.At<const void *const *>(object); image.Has(table))
				(bridge.ClassIs(type, "actor") ? actors : tables).insert(table);
		if (tables.size() >= 48)
			break;
		rest();
	}
	const auto *first = memory.At<const void *const *>(bridge.DefaultOf(bridge.FindClass("Object")));
	if (!image.Has(first))
		return say.Stop("virtual functions");

	std::map<const void *, EventReads> known;
	// The virtual functions of the next class can follow without a gap, and then it is there a second time.
	std::map<const void *, uint32_t> found;
	size_t functions = 0;
	for (uint32_t i = 0; i < MostFunctions; ++i) {
		const auto *code = memory.At<const uint8_t *>(first + i);
		if (!image.Has(code) || !memory.Executable(code, 1))
			break;
		++functions;
		const auto [it, fresh] = known.try_emplace(code);
		if (fresh) {
			rest();
			memory.Renew();
			it->second = reads_at(bridge, image, code);
		}
		if (it->second.All())
			found.try_emplace(code, i);
	}
	if (found.size() != 1) {
		say.Say("ProcessEvent: %zu of %zu virtual functions read a function as it does", found.size(), functions);
		return say.Stop("ProcessEvent");
	}
	const auto [event, place] = *found.begin();
	size_t same = 0;
	for (const auto *table : tables)
		same += memory.At<const void *>(table + place) == event;
	say.Say("ProcessEvent: virtual function %u, the same in %zu of %zu classes that are no actors%s", place, same, tables.size(),
		place == bridge.Offsets().process_event ? "" : ", which is not where 4.26 has it");
	// The classes of a few may have their own:
	if (tables.size() < 4 || same * 10 < tables.size() * 9)
		return say.Stop("the same ProcessEvent in all classes");
	bridge.SetEvent(place);
	return true;
}

}
