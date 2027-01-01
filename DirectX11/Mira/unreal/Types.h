#pragma once

// The values of Unreal that the game layer passes around, and where the parts of its objects are. Value types and their
// names follow SPF, src/ue/spf_ue54_abi.h (MIT License, Copyright (c) 2026 QAQ-Revival).
//
// Nothing here trusts an offset: the numbers below are those of an unchanged Unreal 4.26 and serve the tests and as the
// place to look first. In the game every one of them is worked out from the memory itself (Derive.h).

#include <cstdint>
#include <string>
#include <string_view>

namespace Mira::Unreal {

struct UeFName {
	int32_t comparison_index = 0;
	int32_t number = 0; // one more than the number behind the text, zero without one

	bool IsNone() const { return comparison_index == 0 && number == 0; }
	bool operator==(const UeFName &) const = default;
};

template <class T> struct UeTArray {
	T *data = nullptr;
	int32_t num = 0, max = 0;
};

// UTF-16 with the terminating zero counted in num.
struct UeFString {
	wchar_t *data = nullptr;
	int32_t num = 0, max = 0;
};

// An FString for the length of a call, which only reads it.
struct OwnedUeFString {
	std::wstring storage;
	UeFString view{};

	explicit OwnedUeFString(std::string_view utf8);
	OwnedUeFString(OwnedUeFString &&) = delete;
	const UeFString &View() const { return view; }
};

// Who an object is, so that one that is gone is not taken for another at the same address. The engine only gives an object
// a serial number once somebody holds it weakly, hence the rest.
struct UeWeakObjectHandle {
	int32_t object_index = -1;
	int32_t serial_number = 0;
	void *expected_ptr = nullptr;
	void *expected_class = nullptr;
	void *expected_outer = nullptr;
	void *expected_vtable = nullptr;
	UeFName expected_name{};

	bool IsSet() const { return expected_ptr != nullptr; }
};

enum class ReflectedParamKind : uint8_t {
	Unknown, Bool, Int, Float, Double, String, Name, Text, Object, Struct, Array,
};

// A parameter of a UFunction.
struct ReflectedParamInfo {
	std::string name;
	uint32_t offset = 0;
	int32_t element_size = 0; // of all of a static array
	uint64_t property_flags = 0;
	ReflectedParamKind kind = ReflectedParamKind::Unknown;
	bool is_return_param = false;
	bool is_out_param = false;
	bool is_bool = false;
	uint8_t bool_byte_offset = 0; // within the property
	uint8_t bool_byte_mask = 0;   // what is written for true
	uint8_t bool_field_mask = 0;  // what belongs to it
};

enum ObjectFlags : uint32_t {
	RF_ClassDefaultObject = 0x10, RF_ArchetypeObject = 0x20, RF_NeedLoad = 0x400, RF_BeginDestroyed = 0x8000, RF_FinishDestroyed = 0x10000,
};
enum InternalFlags : uint32_t {
	InternalNative = 1u << 25, InternalAsyncLoading = 1u << 27, InternalUnreachable = 1u << 28, InternalPendingKill = 1u << 29, InternalRootSet = 1u << 30,
};
enum FunctionFlags : uint32_t {
	FUNC_Net = 0x40, FUNC_Native = 0x400, FUNC_Event = 0x800, FUNC_Static = 0x2000, FUNC_NetMulticast = 0x4000, FUNC_NetServer = 0x200000,
	FUNC_HasOutParms = 0x400000, FUNC_NetClient = 0x1000000, FUNC_BlueprintCallable = 0x4000000, FUNC_BlueprintEvent = 0x8000000,
	FUNC_BlueprintPure = 0x10000000,
};
enum PropertyFlags : uint64_t { CPF_Parm = 0x80, CPF_OutParm = 0x100, CPF_ReturnParm = 0x400 };

struct Layout {
	// A name: a header of two bytes with a bit for wide characters and the length, then the characters.
	uint32_t name_stride = 2;         // what the lower 16 bits of an index count
	uint32_t name_header = 0, name_text = 2;
	uint32_t name_length_shift = 6, name_length_mask = 0x3ff;

	// The table of all objects, seen from the pointer to its chunks.
	int32_t objects_count = 0x14;
	uint32_t chunk_items = 65536;
	uint32_t item_size = 0x18, item_object = 0, item_flags = 8, item_serial = 0x10;

	uint32_t object_flags = 8, object_index = 0xc, object_class = 0x10, object_name = 0x18, object_outer = 0x20;
	uint32_t field_next = 0x28;       // of a UField
	uint32_t struct_super = 0x40, struct_children = 0x48, struct_fields = 0x50, struct_size = 0x58, struct_align = 0x5c;
	uint32_t class_default = 0x118;
	uint32_t enum_names = 0x40;
	uint32_t function_flags = 0xb0, function_params = 0xb4, function_size = 0xb6, function_return = 0xb8;

	uint32_t ffield_class = 8, ffield_next = 0x20, ffield_name = 0x28, ffield_class_name = 0;
	uint32_t property_dim = 0x38, property_size = 0x3c, property_flags = 0x40, property_offset = 0x4c;
	// Behind what all properties have:
	uint32_t bool_bits = 0x78;        // size, byte, mask to write, mask that belongs to it
	uint32_t property_struct = 0x78, property_class = 0x78, property_inner = 0x78;
	uint32_t byte_enum = 0x78, enum_inner = 0x78, enum_enum = 0x80;

	uint32_t process_event = 68;      // its place among the virtual functions of an object
};

using ProcessEventFn = void(__fastcall *)(void *object, void *function, void *params);

// Where the two tables are that everything else hangs on.
struct Symbols {
	uint8_t *const *name_blocks = nullptr;  // the pointers to the blocks with the names
	uint8_t *const *const *objects = nullptr; // the pointer to the pointers to the chunks
};

}
