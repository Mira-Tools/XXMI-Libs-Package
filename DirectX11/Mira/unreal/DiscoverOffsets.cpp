// The second step: what is where in an object, a class, a function and a property. Each offset is the one place where
// what is known of the engine's own classes is found, such as that the class of every object leads to "Class".

#include "Discover.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace Mira::Unreal {
namespace {

class Offsets {
public:
	Offsets(Memory &memory, const Image &image, const Rest &rest, Findings &say, Discovery &out) : memory(memory), image(image), rest(rest), say(say), out(out), at(out.layout) {}

	bool Run()
	{
		return Objects() && Structures() && Fields() && Functions() && Payloads();
	}

private:
	using Range = std::pair<uint32_t, uint32_t>;

	// The one offset in a range where `fits` holds. Several that do are only settled by the one that an unchanged engine
	// has, as the others then are something that happens to look the same.
	template <class Fits> bool Find(const char *what, uint32_t &offset, Range range, uint32_t step, Fits &&fits, bool needed = true)
	{
		Breathe();
		std::vector<uint32_t> found;
		for (uint32_t o = range.first; o < range.second; o += step)
			if (fits(o))
				found.push_back(o);
		const uint32_t stock = offset;
		const bool usual = std::find(found.begin(), found.end(), stock) != found.end();
		if (found.empty() || (found.size() > 1 && !usual)) {
			say.Say("%s: %s", what, found.empty() ? "nothing fits" : "several fit, and not where 4.26 has it");
			return needed ? say.Stop(what) : false;
		}
		offset = usual ? stock : found.front();
		say.Say("%s: %#x%s%s", what, offset, usual ? "" : ", which is not where 4.26 has it", found.size() > 1 ? ", others fit too" : "");
		return true;
	}

	void Breathe()
	{
		rest();
		memory.Renew();
		names.memory.Renew();
	}
	void *Pointer(const void *base, uint32_t offset) const
	{
		void *const p = base ? memory.At<void *>(base, offset) : nullptr;
		return IsPointer(p) ? p : nullptr;
	}
	uint32_t Number(const void *base, uint32_t offset) const { return base ? memory.At<uint32_t>(base, offset) : 0; }
	std::string Text(const void *base, uint32_t offset) const { return base ? names.Text(memory.At<UeFName>(base, offset)) : std::string(); }
	std::string Name(const void *object) const { return object ? Text(object, at.object_name) : std::string(); }
	bool IsObject(const void *p) const { return p && names.ObjectAt(memory.At<int32_t>(p, at.object_index)) == p; }
	void Rebind() { names.Bind(at, out.symbols, Tier::Read); }

	// ---- UObject

	bool Objects()
	{
		Rebind();
		const int32_t count = names.ObjectCount();
		std::vector<void *> sample;
		for (int32_t i = 0; i < count && sample.size() < 300; ++i)
			if (void *const object = names.ObjectAt(i))
				sample.push_back(object);
		if (sample.size() < 50)
			return say.Stop("objects");

		// Class of class of class ... ends at the one that is its own.
		void *root = nullptr;
		if (!Find("class of an object", at.object_class, {8, 0x60}, 8, [&](uint32_t o) {
				void *end = nullptr;
				for (void *const object : sample) {
					void *p = object;
					for (int i = 0; i < 4 && p; ++i) {
						p = Pointer(p, o);
						if (!IsObject(p))
							return false;
					}
					if (Pointer(p, o) != p || (end && end != p))
						return false;
					end = p;
				}
				root = end;
				return true;
			}))
			return false;
		// The search may have gone on to others that did not fit:
		root = sample.front();
		for (int i = 0; i < 4; ++i)
			root = Pointer(root, at.object_class);
		const auto apart = [&](uint32_t o, uint32_t size) { return (o + size <= at.object_class || o >= at.object_class + 8) && (o + size <= at.object_index || o >= at.object_index + 4); };
		if (!Find("name of an object", at.object_name, {8, 0x60}, 4, [&](uint32_t o) {
				if (!apart(o, 8) || memory.At<UeFName>(root, o).number || Text(root, o) != "Class")
					return false;
				return size_t(std::count_if(sample.begin(), sample.end(), [&](void *object) { return !Text(object, o).empty(); })) >= sample.size() - sample.size() / 50;
			}))
			return false;
		if (!Find("outer of an object", at.object_outer, {8, 0x60}, 8, [&](uint32_t o) {
				if (!apart(o, 8) || Name(Pointer(root, o)) != "/Script/CoreUObject")
					return false;
				// Some may be about to go, and what they were in is gone already.
				const auto packed = [&](void *object) {
					for (int depth = 0; void *const next = Pointer(object, o); ++depth, object = next)
						if (!IsObject(next) || depth > 16)
							return false;
					return Name(Pointer(object, at.object_class)) == "Package";
				};
				return size_t(std::count_if(sample.begin(), sample.end(), packed)) * 10 >= sample.size() * 9;
			}))
			return false;
		Rebind();

		// By name and by what they are in. Whatever is found here is checked again when it is used.
		for (int32_t i = 0; i < count; ++i) {
			if (!(i & 255))
				Breathe();
			void *const object = names.ObjectAt(i), *const cls = object ? Pointer(object, at.object_class) : nullptr;
			if (!cls)
				continue;
			const auto [known, fresh] = kinds.try_emplace(cls);
			if (fresh)
				known->second = Name(cls);
			const std::string &kind = known->second;
			if (kind == "Function" || kind == "DelegateFunction" || kind == "SparseDelegateFunction")
				functions[Pointer(object, at.object_outer)].push_back(object);
			else if (kind == "Class" || kind == "ScriptStruct" || kind == "Enum" || kind == "UserDefinedStruct" || kind == "UserDefinedEnum" || kind.ends_with("GeneratedClass")) {
				out.types.push_back(object);
				// The engine's own come first, and are the ones that are asked for by name here.
				types.try_emplace(Name(object), object);
			} else if (defaults.size() < 4000) {
				if (const std::string name = Name(object); name.starts_with("Default__"))
					defaults.push_back(object);
				else if (plain.size() < 4000)
					plain.push_back(object);
			}
		}
		say.Say("types: %zu of them, functions in %zu classes", out.types.size(), functions.size());
		if (!Find("flags of an object", at.object_flags, {8, 0x60}, 4, [&](uint32_t o) {
				if (!apart(o, 4) || (o + 4 > at.object_name && o < at.object_name + 8) || (o + 4 > at.object_outer && o < at.object_outer + 8))
					return false;
				const auto marked = [&](void *object) { return (Number(object, o) & RF_ClassDefaultObject) != 0; };
				return !defaults.empty() && !plain.empty() && std::count_if(defaults.begin(), defaults.end(), marked) * 100 >= std::ptrdiff_t(defaults.size()) * 99 &&
					std::count_if(plain.begin(), plain.end(), marked) * 100 <= std::ptrdiff_t(plain.size());
			}))
			return false;
		return Entries(count);
	}

	bool Entries(int32_t count)
	{
		const auto *chunks = memory.At<uint8_t *const *>(out.symbols.objects);
		const auto item = [&](int32_t i) { return memory.At<const uint8_t *>(chunks + uint32_t(i) / at.chunk_items) + size_t(uint32_t(i) % at.chunk_items) * at.item_size; };
		const auto apart = [&](uint32_t o) { return o + 4 <= at.item_object || o >= at.item_object + 8; };
		// Types that come from code are marked as that, and some as roots. The first ones all do.
		if (!Find("flags of an entry", at.item_flags, {0, at.item_size}, 4, [&](uint32_t o) {
				int good = 0, all = 0;
				for (size_t i = 0; apart(o) && i < std::min<size_t>(out.types.size(), 500); ++i) {
					const uint32_t flags = Number(item(memory.At<int32_t>(out.types[i], at.object_index)), o);
					++all;
					good += (flags & (InternalNative | InternalRootSet)) && !(flags & 0x1fffff);
				}
				return all && good * 5 >= all * 4;
			}))
			return false;
		// Numbers that no two have. Nobody may have one yet, and nothing is lost then.
		Find("serial number of an entry", at.item_serial, {0, at.item_size}, 4, [&](uint32_t o) {
			if (!apart(o) || o == at.item_flags)
				return false;
			std::set<uint32_t> seen;
			for (int32_t i = 0; i < count && seen.size() < 5000; ++i) {
				if (!(i & 1023))
					Breathe();
				if (const uint32_t serial = names.ObjectAt(i) ? Number(item(i), o) : 0; serial && (serial > 0x7fffffff || !seen.insert(serial).second))
					return false;
			}
			return seen.size() > 1;
		}, false);
		Rebind();
		return true;
	}

	// ---- UStruct

	void *Type(const char *name) const
	{
		const auto it = types.find(name);
		return it == types.end() ? nullptr : it->second;
	}

	bool Structures()
	{
		for (const char *name : {"Object", "Field", "Struct", "Class", "Actor", "Pawn", "Controller", "Character", "Vector", "Color", "Guid", "Transform", "KismetMathLibrary", "KismetSystemLibrary"})
			if (!Type(name))
				return say.Stop(std::string("the type ") + name);
		const auto leads = [&](uint32_t o, const char *from, std::initializer_list<const char *> to) {
			void *p = Type(from);
			for (const char *name : to) {
				p = Pointer(p, o);
				if (p != Type(name))
					return false;
			}
			return !Pointer(p, o);
		};
		if (!Find("parent of a class", at.struct_super, {0x28, 0x100}, 8, [&](uint32_t o) {
				return leads(o, "Class", {"Struct", "Field", "Object"}) && leads(o, "Character", {"Pawn", "Actor", "Object"});
			}))
			return false;

		// The list of the functions of a class goes through all of them.
		void *const actor = Type("Actor");
		const auto &own = functions[actor];
		const std::set<void *> members(own.begin(), own.end());
		size_t longest = 0;
		std::vector<Range> lists;
		for (uint32_t first = 0x28; first < 0x100; first += 8)
			for (uint32_t next = 0x18; next < 0x80; next += 8) {
				size_t length = 0;
				void *p = Pointer(actor, first);
				for (; p && members.contains(p) && length <= members.size(); p = Pointer(p, next))
					++length;
				if (p || length < 3 || length < longest)
					continue;
				if (length > longest)
					lists.clear();
				longest = length;
				lists.push_back({first, next});
			}
		if (lists.empty() || longest * 2 < members.size())
			return say.Stop("functions of a class");
		uint32_t next = at.field_next;
		if (!Find("functions of a class", at.struct_children, {0x28, 0x100}, 8, [&](uint32_t o) { return std::any_of(lists.begin(), lists.end(), [&](const Range &l) { return l.first == o; }); }) ||
				!Find("next function of a class", next, {0x18, 0x80}, 8, [&](uint32_t o) { return std::any_of(lists.begin(), lists.end(), [&](const Range &l) { return l.first == at.struct_children && l.second == o; }); }))
			return false;
		at.field_next = next;
		say.Say("functions of Actor: %zu of %zu in the list", longest, members.size());

		const auto sizes = [&](uint32_t o, std::initializer_list<std::pair<const char *, uint32_t>> known) {
			return std::all_of(known.begin(), known.end(), [&](const auto &k) { return Number(Type(k.first), o) == k.second; });
		};
		return Find("size of a structure", at.struct_size, {0x28, 0x100}, 4, [&](uint32_t o) { return sizes(o, {{"Vector", 12}, {"Guid", 16}, {"Color", 4}, {"Transform", 48}}); }) &&
			Find("alignment of a structure", at.struct_align, {0x28, 0x100}, 4, [&](uint32_t o) { return sizes(o, {{"Vector", 4}, {"Guid", 4}, {"Color", 4}, {"Transform", 16}}); }, false) &&
			Find("default object of a class", at.class_default, {0x28, 0x400}, 8, [&](uint32_t o) {
				return Name(Pointer(actor, o)) == "Default__Actor" && Name(Pointer(Type("Pawn"), o)) == "Default__Pawn";
			});
	}

	// ---- FField and FProperty

	bool Fields()
	{
		void *const vector = Type("Vector");
		// X leads to Y, and that to Z. There are two such lists in every structure: the one of its own fields, and one that goes
		// on with those of its parent.
		struct List { uint32_t first, next; };
		std::vector<List> lists;
		for (uint32_t name = 8; name < 0x60 && lists.empty(); name += 4)
			for (uint32_t first = 0x28; first < 0x100; first += 8) {
				void *const x = Pointer(vector, first);
				if (!x || IsObject(x) || Text(x, name) != "X")
					continue;
				for (uint32_t next = 8; next < 0x90; next += 8) {
					void *const y = Pointer(x, next), *const z = Pointer(y, next);
					if (z && Text(y, name) == "Y" && Text(z, name) == "Z" && !Pointer(z, next)) {
						lists.push_back({first, next});
						field_name = name;
					}
				}
			}
		if (lists.empty())
			return say.Stop("fields of a structure");
		const auto names_from = [&](const void *cls, const List &l) {
			std::set<std::string> found;
			int n = 0;
			for (const void *f = Pointer(cls, l.first); f && n < 2000; f = Pointer(f, l.next), ++n)
				found.insert(Text(f, field_name));
			return found;
		};
		// A pawn has a controller of its own, and its root comes from the actor:
		const auto own_only = [&](const List &l) {
			const auto found = names_from(Type("Pawn"), l);
			return found.contains("Controller") && !found.contains("RootComponent");
		};
		// Classes without fields of their own only have none in one of the two:
		std::map<uint32_t, size_t> empty;
		for (const List &l : lists)
			if (!empty.contains(l.first)) {
				Breathe();
				for (size_t i = 0; i < std::min<size_t>(out.types.size(), 5000); ++i)
					if (Name(Pointer(out.types[i], at.object_class)) == "Class")
						empty[l.first] += !Pointer(out.types[i], l.first);
			}
		size_t most = 0;
		for (const auto &[first, n] : empty)
			most = std::max(most, n);
		at.ffield_name = field_name;
		say.Say("name of a field: %#x", field_name);
		if (!Find("fields of a structure", at.struct_fields, {0x28, 0x100}, 8, [&](uint32_t o) {
				return empty.contains(o) && empty[o] == most && std::any_of(lists.begin(), lists.end(), [&](const List &l) { return l.first == o && own_only(l); });
			}) ||
				!Find("next field of a structure", at.ffield_next, {8, 0x90}, 8, [&](uint32_t o) {
					return std::any_of(lists.begin(), lists.end(), [&](const List &l) { return l.first == at.struct_fields && l.next == o && own_only(l); });
				}))
			return false;

		struct Known { const char *type; std::vector<const char *> kinds; std::vector<uint32_t> offsets, sizes; };
		const Known known[] = {
			{"Vector", {"FloatProperty", "FloatProperty", "FloatProperty"}, {0, 4, 8}, {4, 4, 4}},
			{"Guid", {"IntProperty", "IntProperty", "IntProperty", "IntProperty"}, {0, 4, 8, 12}, {4, 4, 4, 4}},
			{"Color", {"ByteProperty", "ByteProperty", "ByteProperty", "ByteProperty"}, {0, 1, 2, 3}, {1, 1, 1, 1}},
			{"Transform", {"StructProperty", "StructProperty", "StructProperty"}, {0, 16, 32}, {16, 12, 12}},
		};
		// Every field of these with what is known of it:
		const auto all = [&](auto &&holds) {
			for (const Known &k : known) {
				const void *f = Pointer(Type(k.type), at.struct_fields);
				for (size_t i = 0; i < k.kinds.size(); ++i, f = Pointer(f, at.ffield_next))
					if (!f || !holds(f, k, i))
						return false;
				if (f)
					return false;
			}
			return true;
		};
		std::vector<Range> classes;
		for (uint32_t cls = 8; cls < 0x60; cls += 8)
			for (uint32_t name = 0; name < 0x40; name += 4)
				if (all([&](const void *f, const Known &k, size_t i) { return Text(Pointer(f, cls), name) == k.kinds[i]; }))
					classes.push_back({cls, name});
		const auto has_class = [&](uint32_t cls, uint32_t name) { return std::find(classes.begin(), classes.end(), Range{cls, name}) != classes.end(); };
		if (!Find("class of a field", at.ffield_class, {8, 0x60}, 8, [&](uint32_t o) { return std::any_of(classes.begin(), classes.end(), [&](const Range &c) { return c.first == o; }); }) ||
				!Find("name of the class of a field", at.ffield_class_name, {0, 0x40}, 4, [&](uint32_t o) { return has_class(at.ffield_class, o); }) ||
				!Find("offset of a property", at.property_offset, {0x20, 0xa0}, 4, [&](uint32_t o) { return all([&](const void *f, const Known &k, size_t i) { return Number(f, o) == k.offsets[i]; }); }) ||
				!Find("size of a property", at.property_size, {0x20, 0xa0}, 4, [&](uint32_t o) { return all([&](const void *f, const Known &k, size_t i) { return Number(f, o) == k.sizes[i]; }); }))
			return false;
		// A parameter is marked as one, the result as that too, and a field of a structure as neither.
		add = Function("KismetMathLibrary", "Add_IntInt");
		if (!add)
			return say.Stop("the function Add_IntInt");
		return Find("flags of a property", at.property_flags, {0x20, 0xa0}, 4, [&](uint32_t o) {
			const void *const a = Pointer(add, at.struct_fields), *const b = Pointer(a, at.ffield_next), *const result = Pointer(b, at.ffield_next);
			const auto flags = [&](const void *f) { return memory.At<uint64_t>(f, o); };
			// The upper half says what the engine worked out, and is never without anything in both halves:
			return result && flags(a) & CPF_Parm && flags(b) & CPF_Parm && flags(result) & CPF_Parm && !(flags(a) & CPF_ReturnParm) && !(flags(b) & CPF_ReturnParm) && flags(result) & CPF_ReturnParm &&
				flags(result) & CPF_OutParm && !(flags(a) & CPF_OutParm) && all([&](const void *f, const Known &, size_t) { return !(flags(f) & (CPF_Parm | CPF_ReturnParm | CPF_OutParm)); });
		}) && Find("number of a property", at.property_dim, {0x20, 0xa0}, 4, [&](uint32_t o) {
			if (o == at.property_size || o == at.property_offset || (o + 4 > at.property_flags && o < at.property_flags + 8) || !all([&](const void *f, const Known &, size_t) { return Number(f, o) == 1; }))
				return false;
			// As many as there are have to fit into the class they are in.
			for (const char *name : {"Actor", "Pawn", "Controller", "SceneComponent", "PlayerController", "World"})
				for (const void *f = Pointer(Type(name), at.struct_fields); f; f = Pointer(f, at.ffield_next))
					if (const uint64_t n = Number(f, o); !n || n > 65536 || Number(f, at.property_offset) + n * Number(f, at.property_size) > Number(Type(name), at.struct_size))
						return false;
			return true;
		});
	}

	void *Function(const char *cls, const char *name)
	{
		for (void *const function : functions[Type(cls)])
			if (Name(function) == name)
				return function;
		return nullptr;
	}

	// ---- UFunction

	bool Functions()
	{
		// What the parameters say about a function, which the function says too.
		struct Sample { void *function; uint32_t count = 0, size = 0, result = 0xffff; };
		std::vector<Sample> samples;
		for (const char *cls : {"KismetMathLibrary", "KismetSystemLibrary", "Actor", "GameplayStatics", "SceneComponent", "PlayerController"})
			for (void *const function : functions[Type(cls)]) {
				if (samples.size() >= 400 || Name(Pointer(function, at.object_class)) != "Function")
					continue;
				Sample s{function};
				for (const void *f = Pointer(function, at.struct_fields); f; f = Pointer(f, at.ffield_next)) {
					const auto flags = memory.At<uint64_t>(f, at.property_flags);
					if (!(flags & CPF_Parm))
						break;
					++s.count;
					s.size = std::max(s.size, Number(f, at.property_offset) + Number(f, at.property_dim) * Number(f, at.property_size));
					if (flags & CPF_ReturnParm)
						s.result = Number(f, at.property_offset);
				}
				samples.push_back(s);
			}
		std::set<uint32_t> different;
		for (const Sample &s : samples)
			different.insert(s.count << 16 | s.size);
		if (samples.size() < 8 || different.size() < 4)
			return say.Stop("functions to compare");
		// A few may have been changed by hand.
		const auto all = [&](auto &&holds) { return size_t(std::count_if(samples.begin(), samples.end(), holds)) * 50 >= samples.size() * 49; };
		const Range range{at.struct_size + 4, 0x180};
		// What these say when a function is called: Native and Static for a library, Native for what an actor does, and neither for an event.
		void *const location = Function("Actor", "K2_GetActorLocation"), *const tick = Function("Actor", "ReceiveTick");
		if (!location || !tick)
			return say.Stop("functions of Actor");
		say.Say("functions compared: %zu", samples.size());
		return Find("number of parameters", at.function_params, range, 1, [&](uint32_t o) { return all([&](const Sample &s) { return memory.At<uint8_t>(s.function, o) == s.count; }); }) &&
			Find("size of parameters", at.function_size, range, 2, [&](uint32_t o) { return all([&](const Sample &s) { return memory.At<uint16_t>(s.function, o) == s.size; }); }) &&
			Find("offset of the result", at.function_return, range, 2, [&](uint32_t o) { return all([&](const Sample &s) { return memory.At<uint16_t>(s.function, o) == s.result; }); }) &&
			Find("flags of a function", at.function_flags, range, 4, [&](uint32_t o) {
				const uint32_t a = Number(add, o), b = Number(location, o), c = Number(tick, o);
				return (a & (FUNC_Native | FUNC_Static | FUNC_BlueprintCallable | FUNC_BlueprintPure | FUNC_Event)) == (FUNC_Native | FUNC_Static | FUNC_BlueprintCallable | FUNC_BlueprintPure) &&
					(b & (FUNC_Native | FUNC_Static | FUNC_BlueprintCallable)) == (FUNC_Native | FUNC_BlueprintCallable) && (c & (FUNC_Native | FUNC_Event | FUNC_BlueprintEvent)) == (FUNC_Event | FUNC_BlueprintEvent);
			});
	}

	// ---- What the kinds of properties have beyond that

	const void *Field(const char *cls, const char *name) const
	{
		for (const void *f = Pointer(Type(cls), at.struct_fields); f; f = Pointer(f, at.ffield_next))
			if (Text(f, at.ffield_name) == name)
				return f;
		return nullptr;
	}
	std::string Kind(const void *field) const { return Text(Pointer(field, at.ffield_class), at.ffield_class_name); }

	bool Payloads()
	{
		const uint32_t end = (std::max({at.property_offset, at.property_size, at.property_dim, at.property_flags + 4}) + 4 + 7) & ~7u;
		const Range range{end, end + 0x48};
		const void *const rotation = Pointer(Type("Transform"), at.struct_fields), *const place = Pointer(rotation, at.ffield_next);
		const void *const root = Field("Actor", "RootComponent"), *const pawn = Field("Controller", "Pawn"), *const tags = Field("Actor", "Tags"), *const attached = Field("SceneComponent", "AttachChildren");
		if (!root || !pawn || !tags || !attached)
			return say.Stop("properties of Actor");
		if (!Find("structure of a property", at.property_struct, range, 8, [&](uint32_t o) { return Pointer(rotation, o) == Type("Quat") && Type("Quat") && Pointer(place, o) == Type("Vector"); }) ||
				!Find("class of a property", at.property_class, range, 8, [&](uint32_t o) { return Pointer(root, o) == Type("SceneComponent") && Pointer(pawn, o) == Type("Pawn"); }) ||
				!Find("inside of an array property", at.property_inner, range, 8, [&](uint32_t o) { return Kind(Pointer(tags, o)) == "NameProperty" && Kind(Pointer(attached, o)) == "ObjectProperty"; }))
			return false;

		// Booleans that share a byte have a bit each, and the others a whole one.
		std::vector<const void *> flags, enums, bytes;
		for (const char *cls : {"Actor", "SceneComponent", "PrimitiveComponent", "PlayerController", "Pawn", "World"})
			for (const void *f = Pointer(Type(cls), at.struct_fields); f; f = Pointer(f, at.ffield_next)) {
				const std::string kind = Kind(f);
				if (kind == "BoolProperty") flags.push_back(f);
				else if (kind == "EnumProperty") enums.push_back(f);
				else if (kind == "ByteProperty") bytes.push_back(f);
			}
		if (!Find("bits of a boolean property", at.bool_bits, range, 1, [&](uint32_t o) {
				int shared = 0;
				for (const void *const f : flags) {
					const auto b = memory.At<std::array<uint8_t, 4>>(f, o);
					const bool whole = b[2] == 1 && b[3] == 0xff, one = b[2] && !(b[2] & (b[2] - 1)) && b[3] == b[2];
					if (!b[0] || b[0] > 8 || b[1] >= b[0] || (!whole && !one))
						return false;
					shared += one && b[2] > 1;
				}
				return shared > 2;
			}))
			return false;

		const auto is_enum = [&](const void *p) { return p && IsObject(p) && Name(Pointer(p, at.object_class)) == "Enum"; };
		void *some = nullptr;
		Find("enumeration of a byte property", at.byte_enum, range, 8, [&](uint32_t o) {
			int found = 0;
			for (const void *const f : bytes) {
				void *const p = Pointer(f, o);
				if (p && !is_enum(p))
					return false;
				found += p != nullptr;
				some = p ? p : some;
			}
			return found > 0;
		}, false);
		const auto all = [&](auto &&holds) { return !enums.empty() && std::all_of(enums.begin(), enums.end(), holds); };
		Find("enumeration of an enum property", at.enum_enum, range, 8, [&](uint32_t o) { return all([&](const void *f) { return is_enum(Pointer(f, o)); }); }, false);
		Find("number of an enum property", at.enum_inner, range, 8, [&](uint32_t o) { return all([&](const void *f) { const void *p = Pointer(f, o); return p && !IsObject(p) && Kind(p).ends_with("Property"); }); }, false);
		if (!some && !enums.empty())
			some = Pointer(enums.front(), at.enum_enum);
		Find("names of an enumeration", at.enum_names, {0x28, 0x100}, 8, [&](uint32_t o) {
			const auto list = some ? memory.At<UeTArray<uint8_t>>(some, o) : UeTArray<uint8_t>{};
			if (list.num < 2 || list.num > list.max || list.num > 4096 || !IsPointer(list.data))
				return false;
			for (int32_t i = 0; i < list.num; ++i)
				if (Text(list.data + i * 16, 0).empty() || memory.At<uint64_t>(list.data + i * 16, 8) > 0xffffffff)
					return false;
			return true;
		}, false);

		Rebind();
		for (bool searching = true; searching; Breathe()) {
			out.engine = names.FindInstance("GameEngine", &searching);
			names.Search(Deadline(1000));
		}
		return true;
	}

	Memory &memory;
	const Image &image;
	const Rest &rest;
	Findings &say;
	Discovery &out;
	Layout &at;
	Bridge names; // reads with what is known so far

	void *add = nullptr;
	uint32_t field_name = 0;
	std::unordered_map<const void *, std::string> kinds;
	std::unordered_map<std::string, void *> types;
	std::unordered_map<void *, std::vector<void *>> functions;
	std::vector<void *> defaults, plain;
};

}

bool FindOffsets(Memory &memory, const Image &image, const Rest &rest, Findings &say, Discovery &out) { return Offsets(memory, image, rest, say, out).Run(); }

}
