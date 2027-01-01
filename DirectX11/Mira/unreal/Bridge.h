#pragma once

// Reads the objects of Unreal by the offsets that were found, finds classes, functions and properties by their names, and
// calls functions. The layer binds it once it knows where things are. UeEngine is what features use of it.
//
// Belongs to one thread: the game's, or the one that looks for the offsets before anybody else has it.

#include "Engine.h"
#include "Memory.h"

#include <functional>
#include <list>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Mira::Unreal {

enum class Tier : uint8_t {
	None, // nothing is known
	Read, // objects can be read, and nothing else is done to them
	Full, // everything proved right: properties may be written and functions called
};

struct ReflectedFunction {
	void *object = nullptr; // the UFunction
	UeWeakObjectHandle weak;
	std::string name;
	uint32_t flags = 0;
	uint16_t size = 0; // of the parameters
	std::vector<ReflectedParamInfo> params;
	mutable int faults = 0;
};

// A property as it was declared. What it points at is an object or null.
struct PropertyInfo {
	const void *field = nullptr;
	UeFName name;
	std::string kind;        // the class of the field: "FloatProperty"
	uint32_t offset = 0;
	int32_t size = 0, dim = 1;
	uint64_t flags = 0;
};

// The end of a slice of work.
class Deadline {
	LARGE_INTEGER until_;
public:
	explicit Deadline(int microseconds);
	bool Over() const;
};

class Bridge {
public:
	Bridge() = default;
	Bridge(const Bridge &) = delete;

	void Bind(const Layout &layout, const Symbols &symbols, Tier tier);
	void Unbind();
	void SetEvent(uint32_t place) { layout_.process_event = place; }
	// Once everything proved right. Limit only goes down.
	void Allow() { if (tier_ == Tier::Read) tier_ = Tier::Full; }
	void Limit(Tier tier);
	// Too many calls faulted: nothing is called any more, but what was written can still be put back.
	bool CallsEnded() const { return call_faults_ >= CallFaults; }
	Tier Allows() const { return tier_; }
	bool IsReady() const { return tier_ != Tier::None; }
	const Layout &Offsets() const { return layout_; }
	const Symbols &Tables() const { return symbols_; }
	// Lines for the log, such as a function that faulted.
	void OnLog(std::function<void(const std::string &)> log) { log_ = std::move(log); }
	void Log(const std::string &line) const { if (log_) log_(line); }

	mutable Memory memory; // Renew() it before every slice of work

	// ---- Names
	std::string Text(UeFName name) const;
	// The same letters in any case. `lower` is in lower case; the number has to be there too.
	bool NameIs(UeFName name, std::string_view lower) const;
	UeFName MakeName(std::string_view text);

	// ---- Objects
	int32_t ObjectCount() const;
	void *ObjectAt(int32_t index, uint32_t *flags = nullptr, int32_t *serial = nullptr) const;
	bool IsAlive(const void *object) const;
	UeWeakObjectHandle MakeWeak(const void *object) const;
	void *ResolveWeak(const UeWeakObjectHandle &handle) const;
	void *ResolveWeak(int32_t index, int32_t serial) const; // of a TWeakObjectPtr
	void *ClassOf(const void *object) const { return Pointer(object, layout_.object_class); }
	void *OuterOf(const void *object) const { return Pointer(object, layout_.object_outer); }
	UeFName NameOf(const void *object) const { return memory.At<UeFName>(object, layout_.object_name); }
	std::string ObjectName(const void *object) const { return Text(NameOf(object)); }
	std::string PathOf(const void *object) const;
	bool IsDefault(const void *object) const; // a default object, a template, or a part of one
	// `lower` in lower case.
	bool ClassIs(const void *cls, std::string_view lower) const;
	bool IsA(const void *object, std::string_view lower) const { return ClassIs(ClassOf(object), lower); }
	// Sets or clears the flag that keeps an object from the garbage collector. False when nothing was changed.
	bool SetRoot(void *object, bool root);

	// ---- Classes, by names without their prefix and in any case
	// Null while the search goes on or when there is none. `searching` tells the two apart. Structures and enumerations
	// are found too where no class has the name.
	void *FindClass(std::string_view name, bool *searching = nullptr);
	void *DefaultOf(const void *cls) const;
	void *FindObject(std::string_view path_or_name, bool *searching = nullptr);
	void *FindInstance(std::string_view class_name, bool *searching = nullptr);
	// What another thread has found already.
	void Know(void *cls);
	// All classes, structures and enumerations known so far, by index in the table. They may be gone. FindTypes looks for
	// them, and returns false while it is not done.
	bool FindTypes();
	const std::vector<int32_t> &Types() const { return type_list_; }
	// Goes on with what is being looked for. True while there is more.
	bool Search(const Deadline &deadline);
	bool Searching() const { return searching_ > 0; }
	void ForgetMap();

	// ---- Members
	// Those a structure declares itself, in order. Stops when `each` returns false.
	void EachProperty(const void *structure, const std::function<bool(const PropertyInfo &)> &each) const;
	void EachFunction(const void *structure, const std::function<bool(void *)> &each) const;
	void *SuperOf(const void *structure) const { return Pointer(structure, layout_.struct_super); }
	bool Describe(const void *field, PropertyInfo &out) const;
	// "Float", "Struct<Vector>", "Array<Object<Actor>>".
	std::string TypeOf(const PropertyInfo &property, int depth = 0) const;
	std::shared_ptr<const ReflectedFunction> FindFunction(const void *cls, std::string_view name);
	std::shared_ptr<const ReflectedFunction> ReadFunction(void *function) const;
	struct Member {
		UeWeakObjectHandle cls; // a class can be unloaded, and another take its address
		const void *field = nullptr;
		uint32_t offset = 0;
		int32_t size = 0;
		bool weak = false; // a TWeakObjectPtr
	};
	// Across structures: "ViewTarget.POV.FOV".
	const Member *FindMember(const void *cls, std::string_view path);
	struct Bits { uint8_t byte, write, own; };
	std::optional<Bits> BitsOf(const void *field) const;

	// ---- Changing things, which only Tier::Full allows
	bool Write(void *to, const void *from, size_t size);
	// `params` are as long as the function says and aligned to 16.
	bool Invoke(void *object, const ReflectedFunction &function, void *params);
	// Roots this has set and how often each was asked for, by address.
	struct Pinned { UeWeakObjectHandle object; int count = 0; bool was_root = false; };
	std::unordered_map<const void *, Pinned> pinned;

private:
	// What is looked for, all in one pass over the table that begins anywhere.
	struct Wanted {
		enum Kind : uint8_t { Types, Named, Instance } kind{};
		std::string name, path; // lower case; the path only where one was given
		int32_t left = 0;       // objects to look at until all were
		UeWeakObjectHandle found;
		uint64_t ended_ms = 0, rest_ms = 0; // when, and how long until it is worth another look
		std::unordered_map<const void *, bool> classes; // for instances
	};
	struct Letters { // of a name as it is stored
		size_t count = 0;
		bool wide = false;
		char at[2048];
	};
	void *Pointer(const void *object, uint32_t offset) const;
	bool Read(UeFName name, Letters &out) const;
	void *Look(Wanted::Kind kind, std::string_view name, std::string_view path, bool *searching);
	void Visit(void *object, const void *cls, UeFName name, int32_t index);
	void AddType(UeFName name, int32_t index);
	bool IsType(const void *cls);
	void End(Wanted &wanted);

	Layout layout_;
	Symbols symbols_;
	Tier tier_ = Tier::None;
	std::function<void(const std::string &)> log_;
	static constexpr int CallFaults = 3;
	int call_faults_ = 0;

	std::list<Wanted> wanted_; // what is kept stays in place
	int searching_ = 0;
	int32_t cursor_ = 0;
	std::unordered_multimap<uint64_t, int32_t> types_; // hash of the name in lower case to the index
	std::unordered_map<int32_t, int32_t> type_known_;  // index to name, as both are used again
	std::vector<int32_t> type_list_;
	std::unordered_map<const void *, bool> type_classes_; // classes whose objects are types

	struct Key {
		const void *cls;
		std::string name;
		bool operator==(const Key &) const = default;
	};
	struct KeyHash { size_t operator()(const Key &key) const { return std::hash<std::string>{}(key.name) ^ std::hash<const void *>{}(key.cls) * 31; } };
	struct KnownFunction { UeWeakObjectHandle cls; std::shared_ptr<const ReflectedFunction> function; };
	std::unordered_map<Key, KnownFunction, KeyHash> functions_;
	std::unordered_map<Key, Member, KeyHash> members_;
	std::unordered_map<std::string, UeFName> names_;
};

std::string Lower(std::string_view text);
std::string Narrow(const wchar_t *text, size_t length); // UTF-8

}
