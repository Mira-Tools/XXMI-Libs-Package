#pragma once

// As much of the memory of an Unreal 4.26 game as Mira/unreal reads, so that features run without the game: names,
// objects, classes with their properties and functions, and a ProcessEvent in every object's virtual functions that calls
// what the test put in. Used as SPF's tests/features/fake_engine.h is (MIT License, Copyright (c) 2026 QAQ-Revival), with
// the same names, but laid out as 4.26 is, down to the class of a class, so that the search for the offsets is tested on it too.
//
//   FakeEngine e;
//   auto *widget_class = e.Class("UserWidget");
//   e.Property(widget_class, "RenderOpacity", "FloatProperty", 0x40, 4);
//   e.Function(widget_class, "SetRenderOpacity", {{"InOpacity", "FloatProperty", 4}}, [](FakeCall &c) {
//       FakeEngine::Put(c.object, 0x40, c.Get<float>("InOpacity"));
//   });
//   auto *widget = e.Object("Main", widget_class);
//   e.StartGame();                   // engine, world, player controller, camera manager and a pawn with a mesh
//   UeEngine &engine = e.Engine();   // what features get
//
// A test with this header names the sources it needs: "// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp".

#include "../../DirectX11/Mira/unreal/Bridge.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace unreal_test {

using namespace Mira::Unreal;

inline int g_failures = 0;
inline void Check(bool ok, const char *name, const std::string &detail = {})
{
	if (ok)
		return;
	++g_failures;
	std::printf("[FAIL] %s %s\n", name, detail.c_str());
}
inline int Finish(const char *suite)
{
	std::printf(g_failures ? "[FAILED] %s: %d checks\n" : "[OK] %s\n", suite, g_failures);
	return g_failures ? 1 : 0;
}

struct FakeParam {
	std::string name;
	std::string type; // the name of its FField class, such as "FloatProperty"
	uint32_t size = 4;
	enum Role { In, Out, Return } role = In;
	void *structure = nullptr; // of a StructProperty
};

struct FakeFunction;
struct FakeCall {
	uint8_t *object;
	uint8_t *params;
	const FakeFunction &function;
	template <class T> T Get(const std::string &name) const;
	template <class T> void Set(const std::string &name, const T &value) const; // an output; "" is the return value
	std::string Text(const std::string &name) const;                            // of an FString
};
struct FakeFunction {
	uint8_t *object = nullptr;
	std::string name;
	std::map<std::string, uint32_t> at;
	std::function<void(FakeCall &)> run;
	int calls = 0;
};
template <class T> T FakeCall::Get(const std::string &name) const
{
	T out{};
	const auto it = function.at.find(name);
	Check(it != function.at.end(), "fake_parameter_exists", function.name + "." + name);
	if (it != function.at.end())
		std::memcpy(&out, params + it->second, sizeof(T));
	return out;
}
template <class T> void FakeCall::Set(const std::string &name, const T &value) const
{
	const auto it = function.at.find(name);
	Check(it != function.at.end(), "fake_parameter_exists", function.name + "." + name);
	if (it != function.at.end())
		std::memcpy(params + it->second, &value, sizeof(T));
}
inline std::string FakeCall::Text(const std::string &name) const
{
	const auto text = Get<UeFString>(name);
	std::string out;
	for (int32_t i = 0; i + 1 < text.num; ++i)
		out += char(text.data[i]);
	return out;
}

struct Float3 { float x = 0, y = 0, z = 0; };

// The tables that the game has among its own variables.
struct FakeRoots {
	alignas(16) uint8_t names[0x10 + 8 * 8192 + 0x40]{};
	alignas(16) uint8_t objects[0x80]{};
};

// Offsets that the code of a made-up ProcessEvent contains, as the compiler puts them into the real one.
struct StockEvent { static constexpr uint32_t flags = 0xb0, size = 0xb6, result = 0xb8; };

class FakeEngine {
public:
	Layout layout;
	FakeRoots &roots;
	int32_t objects_pointer = 0x10; // where in roots.objects the pointer to the chunks is
	int32_t names_pointer = 0x10;

	// What StartGame made.
	uint8_t *engine = nullptr, *viewport = nullptr, *world = nullptr, *level = nullptr, *instance = nullptr, *player = nullptr, *controller = nullptr,
		*camera_manager = nullptr, *pawn = nullptr, *pawn_mesh = nullptr;
	uint8_t *controller_class = nullptr, *camera_manager_class = nullptr, *pawn_class = nullptr, *world_class = nullptr, *instance_class = nullptr;
	// Of the engine, there from the start.
	uint8_t *object_class = nullptr, *struct_class = nullptr, *class_class = nullptr, *function_class = nullptr, *script_struct_class = nullptr,
		*enum_class = nullptr, *package_class = nullptr, *actor_class = nullptr, *component_class = nullptr, *scene_component_class = nullptr,
		*mesh_component_class = nullptr, *skeletal_mesh_class = nullptr, *character_class = nullptr;
	uint8_t *vector = nullptr, *rotator = nullptr, *quat = nullptr, *transform = nullptr, *linear_color = nullptr;
	// What the made-up function libraries work on.
	std::map<std::string, double> variables;    // console variables, in lower case
	std::vector<std::string> commands;          // that went to the console
	std::map<std::string, uint8_t *> files;     // assets by path, which get loaded when they are asked for
	int loads = 0, latent_loads = 0;
	std::wstring version = L"4.26.2-0+++UE4+Release-4.26";

	explicit FakeEngine(const Layout &offsets = {}, FakeRoots *in = nullptr, ProcessEventFn event = &ProcessEvent<StockEvent>, int32_t objects_at = 0x10)
		: layout(offsets), roots(in ? *in : own_roots_), objects_pointer(objects_at)
	{
		Current() = this;
		for (auto &table : tables_)
			for (size_t i = 0; i < TableSize; ++i)
				table[i] = i == layout.process_event ? reinterpret_cast<void *>(event) : reinterpret_cast<void *>(i % 3 == 0 ? &OtherA : i % 3 == 1 ? &OtherB : &OtherC);
		Put(roots.names, names_pointer, NewBlock());
		// The engine registers these first, in this order:
		for (const char *name : {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty", "NameProperty", "DelegateProperty", "DoubleProperty",
				"ArrayProperty", "StructProperty", "VectorProperty", "RotatorProperty", "StrProperty", "TextProperty", "InterfaceProperty", "MulticastDelegateProperty",
				"LazyObjectProperty", "SoftObjectProperty", "UInt64Property", "UInt32Property", "UInt16Property", "Int64Property", "Int16Property", "Int8Property"})
			Name(name);
		chunks_ = reinterpret_cast<uint8_t **>(Blob(64 * sizeof(void *)));
		Put(roots.objects, objects_pointer, chunks_);
		PutCounts();
		MakeClasses();
	}
	~FakeEngine() { if (Current() == this) Current() = nullptr; }
	FakeEngine(const FakeEngine &) = delete;

	template <class T> static void Put(void *base, uint32_t at, const T &value) { std::memcpy(static_cast<uint8_t *>(base) + at, &value, sizeof(T)); }
	template <class T> static T Get(const void *base, uint32_t at)
	{
		T out{};
		std::memcpy(&out, static_cast<const uint8_t *>(base) + at, sizeof(T));
		return out;
	}
	uint8_t *Blob(size_t size)
	{
		blobs_.push_back(std::make_unique<uint8_t[]>(size));
		return blobs_.back().get();
	}

	UeFName Name(const std::string &text, int32_t number = 0) { return {Entry(text.data(), text.size(), false, text), number}; }
	UeFName Name(const std::wstring &text) { return {Entry(text.data(), text.size(), true, Narrow(text.data(), text.size())), 0}; }
	std::string TextOf(UeFName name) const
	{
		for (const auto &[text, known] : known_)
			if (known == name.comparison_index)
				return text;
		return {};
	}

	// With `at` in memory of the caller's, such as a page of its own.
	uint8_t *Object(const std::string &name, void *cls, void *outer = nullptr, uint32_t flags = 0, size_t size = 0x1000, uint8_t *at = nullptr)
	{
		return ObjectNamed(Name(name), cls, outer, flags, size, at);
	}
	uint8_t *ObjectNamed(UeFName name, void *cls, void *outer = nullptr, uint32_t flags = 0, size_t size = 0x1000, uint8_t *at = nullptr)
	{
		uint8_t *o = at ? at : Blob(size);
		Put(o, 0, static_cast<void *>(tables_[count_ % Tables]));
		Put(o, layout.object_flags, flags);
		Put(o, layout.object_index, count_);
		Put(o, layout.object_class, cls);
		Put(o, layout.object_name, name);
		Put(o, layout.object_outer, outer);
		if (count_ % int32_t(layout.chunk_items) == 0) {
			Check(count_ / layout.chunk_items < 63, "fake_objects_fit");
			chunks_[count_ / layout.chunk_items] = Blob(size_t(layout.chunk_items) * layout.item_size);
		}
		++count_;
		Put(Item(o), layout.item_object, o);
		Put(Item(o), layout.item_flags, native_ ? uint32_t(InternalNative) : 0u);
		PutCounts();
		return o;
	}
	uint8_t *Item(const void *object) const
	{
		const auto index = uint32_t(Get<int32_t>(object, layout.object_index));
		return chunks_[index / layout.chunk_items] + size_t(index % layout.chunk_items) * layout.item_size;
	}
	// As when somebody holds it weakly.
	int32_t Serial(uint8_t *object)
	{
		if (!Get<int32_t>(Item(object), layout.item_serial))
			Put(Item(object), layout.item_serial, ++serial_);
		return Get<int32_t>(Item(object), layout.item_serial);
	}
	// As when the garbage collector takes it: weak handles stop resolving.
	void Destroy(uint8_t *object)
	{
		Put(Item(object), layout.item_flags, uint32_t(InternalUnreachable | InternalPendingKill));
		Put(Item(object), layout.item_serial, 0);
		Put(Item(object), layout.item_object, static_cast<void *>(nullptr));
	}
	bool IsRoot(const void *object) const { return (Get<uint32_t>(Item(object), layout.item_flags) & InternalRootSet) != 0; }

	uint8_t *Package(const std::string &path)
	{
		if (const auto it = packages_.find(path); it != packages_.end())
			return it->second;
		return packages_[path] = Object(path, package_class, nullptr, 0, 0x100);
	}
	// A class with its default object, Default__<name>.
	uint8_t *Class(const std::string &name, void *super = nullptr, const std::string &package = "/Script/Engine")
	{
		uint8_t *cls = Object(name, class_class, Package(package));
		Put(cls, layout.struct_super, super ? super : object_class);
		Put(cls, layout.struct_size, 0x1000);
		Put(cls, layout.struct_align, 8);
		GiveDefault(cls, name, Package(package));
		return cls;
	}
	uint8_t *DefaultOf(void *cls) { return Get<uint8_t *>(cls, layout.class_default); }
	uint8_t *Struct(const std::string &name, uint32_t size = 0x800, uint32_t align = 8, const std::string &package = "/Script/CoreUObject")
	{
		uint8_t *s = Object(name, script_struct_class, Package(package), 0, 0x200);
		Put(s, layout.struct_size, size);
		Put(s, layout.struct_align, align);
		return s;
	}
	uint8_t *Enum(const std::string &name, const std::vector<std::string> &values, const std::string &package = "/Script/Engine")
	{
		uint8_t *e = Object(name, enum_class, Package(package), 0, 0x200);
		uint8_t *pairs = Blob(values.size() * 16 + 16);
		for (size_t i = 0; i < values.size(); ++i) {
			Put(pairs, uint32_t(i * 16), Name(name + "::" + values[i]));
			Put(pairs, uint32_t(i * 16 + 8), int64_t(i));
		}
		Put(e, layout.enum_names, pairs);
		Put(e, layout.enum_names + 8, int32_t(values.size()));
		Put(e, layout.enum_names + 12, int32_t(values.size()));
		return e;
	}

	// `payload` is the UScriptStruct of a StructProperty, the class of an ObjectProperty, the inner field of an ArrayProperty
	// or the enumeration of an EnumProperty or a ByteProperty.
	uint8_t *Property(void *owner, const std::string &name, const std::string &type, uint32_t offset, uint32_t size, void *payload = nullptr, uint64_t flags = 0, int32_t dim = 1)
	{
		uint8_t *field = Field(name, type, offset, size, payload, flags, dim);
		// In the order they were declared.
		uint32_t link = layout.struct_fields;
		auto *last = static_cast<uint8_t *>(owner);
		while (auto *next = Get<uint8_t *>(last, link)) {
			last = next;
			link = layout.ffield_next;
		}
		Put(last, link, field);
		return field;
	}
	// A property that belongs to another one.
	uint8_t *Field(const std::string &name, const std::string &type, uint32_t offset, uint32_t size, void *payload = nullptr, uint64_t flags = 0, int32_t dim = 1)
	{
		uint8_t *field = Blob(0xc0);
		Put(field, 0, static_cast<void *>(tables_[0]));
		Put(field, layout.ffield_class, FieldClass(type));
		Put(field, layout.ffield_name, Name(name));
		Put(field, layout.property_offset, offset);
		Put(field, layout.property_size, int32_t(size / uint32_t(dim)));
		Put(field, layout.property_dim, dim);
		Put(field, layout.property_flags, flags);
		if (type == "BoolProperty") Bits(field, 1, 0, 1, 0xff);
		else if (type == "StructProperty") Put(field, layout.property_struct, payload);
		else if (type == "ArrayProperty") Put(field, layout.property_inner, payload);
		else if (type == "ByteProperty") Put(field, layout.byte_enum, payload);
		else if (type == "EnumProperty") {
			Put(field, layout.enum_inner, Field("UnderlyingType", "ByteProperty", 0, 1));
			Put(field, layout.enum_enum, payload);
		} else if (payload) Put(field, layout.property_class, payload);
		return field;
	}
	// One of several booleans in a byte: Bits(field, 1, 0, mask, mask).
	void Bits(uint8_t *field, uint8_t size, uint8_t byte, uint8_t write, uint8_t own)
	{
		const uint8_t bits[4] = {size, byte, write, own};
		Put(field, layout.bool_bits, bits);
	}

	FakeFunction &Function(void *cls, const std::string &name, const std::vector<FakeParam> &params, std::function<void(FakeCall &)> run, uint32_t flags = FUNC_Native | FUNC_BlueprintCallable | 0x20000)
	{
		auto fn = std::make_unique<FakeFunction>();
		fn->name = name;
		fn->run = std::move(run);
		fn->object = Object(name, function_class, cls, 0, 0x200);
		uint32_t end = 0;
		uint16_t result = 0xffff;
		for (const auto &p : params) {
			const uint32_t align = AlignmentOf(p);
			end = (end + align - 1) / align * align;
			const uint64_t bits = CPF_Parm | (p.role != FakeParam::In ? CPF_OutParm : 0ull) | (p.role == FakeParam::Return ? CPF_ReturnParm : 0ull);
			Property(fn->object, p.role == FakeParam::Return ? "ReturnValue" : p.name, p.type, end, p.size, p.structure, bits);
			fn->at[p.role == FakeParam::Return ? "" : p.name] = end;
			if (p.role == FakeParam::Return)
				result = uint16_t(end);
			else if (p.role == FakeParam::Out)
				flags |= FUNC_HasOutParms;
			end += p.size;
		}
		Put(fn->object, layout.struct_size, end);
		Put(fn->object, layout.struct_align, 8);
		Put(fn->object, layout.function_flags, flags);
		Put(fn->object, layout.function_params, uint8_t(params.size()));
		Put(fn->object, layout.function_size, uint16_t(end));
		Put(fn->object, layout.function_return, result);
		Put(fn->object, layout.field_next, Get<void *>(cls, layout.struct_children));
		Put(cls, layout.struct_children, fn->object);
		FakeFunction &out = *fn;
		functions_[fn->object] = std::move(fn);
		return out;
	}
	// Shorthand for a function that only returns something.
	template <class T> FakeFunction &Getter(void *cls, const std::string &name, const std::string &type, std::function<T()> value)
	{
		return Function(cls, name, {{"", type, sizeof(T), FakeParam::Return}}, [value](FakeCall &c) { c.Set("", value()); });
	}
	// A class of the game and its one object, as UeEngine::System finds them.
	uint8_t *System(const std::string &name) { return Object(name + "_0", Class(name, nullptr, "/Script/Game")); }

	// An actor with a mesh, attached to another one.
	uint8_t *Actor(const std::string &name, void *cls, const std::string &mesh, uint8_t *parent = nullptr)
	{
		uint8_t *actor = Object(name, cls, level);
		uint8_t *root = Object("Root", scene_component_class, actor);
		Put(actor, 0x130, root);
		if (!mesh.empty()) {
			uint8_t *component = Object("CharacterMesh0", mesh_component_class, actor);
			Put(component, 0x480, Object(mesh, skeletal_mesh_class, Package("/Game/Role/" + mesh)));
			Attach(component, root);
			if (actor)
				Put(actor, 0x280, component);
		}
		if (parent)
			Attach(root, Get<uint8_t *>(parent, 0x130));
		return actor;
	}
	void Attach(uint8_t *component, uint8_t *to)
	{
		Put(component, 0xc0, to);
		const int32_t n = Get<int32_t>(to, 0xd8);
		uint8_t *list = Blob(size_t(n + 1) * 8);
		if (n)
			std::memcpy(list, Get<uint8_t *>(to, 0xd0), size_t(n) * 8);
		Put(list, uint32_t(n * 8), component);
		Put(to, 0xd0, list);
		Put(to, 0xd8, n + 1);
		Put(to, 0xdc, n + 1);
	}

	void StartGame()
	{
		world = Object("Town", world_class, Package("/Game/Maps/Town"));
		level = Object("PersistentLevel", Class("Level"), world);
		engine = Object("GameEngine_0", engine_class_, Package("/Engine/Transient"));
		instance = Object("GameInstance_0", instance_class = Class("BP_GameInstance_C", instance_base_, "/Game/Core/BP_GameInstance"), engine);
		camera_manager = Object("PlayerCameraManager_0", camera_manager_class = Class("BP_CameraManager_C", camera_base_, "/Game/Core/BP_CameraManager"), level);
		pawn_class = Class("BP_Hero_C", character_class, "/Game/Role/BP_Hero");
		pawn = Actor("BP_Hero_C_0", pawn_class, "SK_Hero");
		pawn_mesh = Get<uint8_t *>(pawn, 0x280);
		controller = Object("PlayerController_0", controller_class = Class("BP_PlayerController_C", controller_base_, "/Game/Core/BP_PlayerController"), level);
		player = Object("LocalPlayer_0", local_player_class_, engine);
		viewport = Object("GameViewportClient_0", viewport_class_, engine);
		Put(engine, 0x780, viewport);
		Put(engine, 0xd28, instance);
		Put(viewport, 0x78, world);
		Put(viewport, 0x80, instance);
		Put(world, 0x30, level);
		Put(world, 0x180, instance);
		uint8_t *players = Blob(8);
		Put(players, 0, player);
		Put(instance, 0x38, players);
		Put(instance, 0x40, 1);
		Put(instance, 0x44, 1);
		Put(player, 0x30, controller);
		Put(controller, 0x250, pawn);
		Put(controller, 0x298, player);
		Put(controller, 0x2b8, camera_manager);
	}

	Symbols Tables_() const
	{
		return {reinterpret_cast<uint8_t *const *>(roots.names + names_pointer), reinterpret_cast<uint8_t *const *const *>(roots.objects + objects_pointer)};
	}
	// What features get. The layer's own tests find the tables themselves.
	UeEngine &Engine()
	{
		if (!bridge_.IsReady())
			bridge_.Bind(layout, Tables_(), Tier::Full);
		return facade_;
	}
	Bridge &GetBridge() { Engine(); return bridge_; }
	FakeFunction *FunctionOf(void *object)
	{
		const auto it = functions_.find(object);
		return it == functions_.end() ? nullptr : it->second.get();
	}
	int32_t Count() const { return count_; }

	// Every test program has these in its own code, which is where the layer looks for them.
	template <class Event> __declspec(noinline) static void __fastcall ProcessEvent(void *object, void *function, void *params)
	{
		// What the real one reads of the function, so that it can be told by it.
		const auto *f = static_cast<const uint8_t *>(function);
		if (*reinterpret_cast<const volatile uint32_t *>(f + Event::flags) & FUNC_Native)
			OtherA();
		if (*reinterpret_cast<const volatile uint32_t *>(f + Event::flags) & FUNC_HasOutParms)
			OtherB();
		const uint32_t size = *reinterpret_cast<const volatile uint16_t *>(f + Event::size), result = *reinterpret_cast<const volatile uint16_t *>(f + Event::result);
		if (result != 0xffff && result > size)
			return;
		Run(object, function, params);
	}
	static inline std::function<void(void *function)> before; // every call

private:
	static constexpr size_t Tables = 12, TableSize = 96;
	static constexpr uint32_t BlockSize = 131072;
	__declspec(noinline) static void Run(void *object, void *function, void *params)
	{
		if (before)
			before(function);
		FakeFunction *const fn = Current() ? Current()->FunctionOf(function) : nullptr;
		if (!fn)
			return;
		++fn->calls;
		FakeCall call{static_cast<uint8_t *>(object), static_cast<uint8_t *>(params), *fn};
		if (fn->run)
			fn->run(call);
	}
	static inline volatile int other_;
	__declspec(noinline) static void OtherA() { other_ = other_ + 1; }
	__declspec(noinline) static void OtherB() { other_ = other_ * 3; }
	__declspec(noinline) static void OtherC() { other_ = 7; }

	static FakeEngine *&Current()
	{
		static FakeEngine *current = nullptr;
		return current;
	}

	uint8_t *NewBlock()
	{
		name_end_ = 0;
		return block_ = Blob(BlockSize);
	}
	int32_t Entry(const void *text, size_t length, bool wide, const std::string &key)
	{
		if (const auto it = known_.find(key); it != known_.end())
			return it->second;
		const uint32_t size = layout.name_text + uint32_t(length) * (wide ? 2 : 1);
		if (name_end_ + size + 8 > BlockSize) {
			++blocks_;
			Put(roots.names, names_pointer + 8 * blocks_, NewBlock());
		}
		const auto index = int32_t(blocks_ << 16 | name_end_ / layout.name_stride);
		const uint32_t probe = layout.name_length_shift > 1 ? uint32_t(std::hash<std::string>{}(key) & 31) << 1 : 0;
		Put(block_, name_end_ + layout.name_header, uint16_t(length << layout.name_length_shift | probe | (wide ? 1 : 0)));
		std::memcpy(block_ + name_end_ + layout.name_text, text, length * (wide ? 2 : 1));
		name_end_ = (name_end_ + size + layout.name_stride - 1) / layout.name_stride * layout.name_stride;
		Put(roots.names, 8, blocks_);
		Put(roots.names, 12, name_end_);
		return known_[key] = index;
	}
	void PutCounts()
	{
		const auto chunk = int32_t(layout.chunk_items);
		const int32_t at = objects_pointer + layout.objects_count;
		Put(roots.objects, uint32_t(at - 4), 4194304);                      // the most there can be
		Put(roots.objects, uint32_t(at), count_);
		Put(roots.objects, uint32_t(at + 4), 4194304 / chunk + 1);
		Put(roots.objects, uint32_t(at + 8), (count_ + chunk - 1) / chunk);
	}
	void GiveDefault(uint8_t *cls, const std::string &name, void *outer)
	{
		Put(cls, layout.class_default, Object("Default__" + name, cls, outer, RF_ClassDefaultObject));
	}
	uint8_t *FieldClass(const std::string &type)
	{
		uint8_t *&cls = field_classes_[type];
		if (!cls)
			Put(cls = Blob(0x60), layout.ffield_class_name, Name(type));
		return cls;
	}
	uint32_t AlignmentOf(const FakeParam &p) const
	{
		if (p.type == "StructProperty")
			return p.structure ? std::max(Get<uint32_t>(p.structure, layout.struct_align), 1u) : 4;
		return p.type == "NameProperty" ? 4 : p.size >= 8 ? 8 : p.size >= 4 ? 4 : p.size;
	}
	uint8_t *ObjectsOf(void *cls) { return Field("Inner", "ObjectProperty", 0, 8, cls); }

	void MakeClasses()
	{
		native_ = true;
		// A class needs the class of classes, which is one itself. The first ones are put right afterwards:
		object_class = Object("Object", nullptr);
		uint8_t *field = Object("Field", nullptr);
		struct_class = Object("Struct", nullptr);
		class_class = Object("Class", nullptr);
		package_class = Object("Package", nullptr);
		function_class = Object("Function", nullptr);
		script_struct_class = Object("ScriptStruct", nullptr);
		enum_class = Object("Enum", nullptr);
		const std::pair<uint8_t *, uint8_t *> supers[] = {{object_class, nullptr}, {field, object_class}, {struct_class, field}, {class_class, struct_class},
			{package_class, object_class}, {function_class, struct_class}, {script_struct_class, struct_class}, {enum_class, field}};
		for (const auto &[cls, super] : supers) {
			Put(cls, layout.object_class, class_class);
			Put(cls, layout.object_outer, Package("/Script/CoreUObject"));
			Put(cls, layout.struct_super, super);
			Put(cls, layout.struct_size, 0x28);
			Put(cls, layout.struct_align, 8);
		}
		for (const auto &[cls, super] : supers)
			GiveDefault(cls, TextOf(Get<UeFName>(cls, layout.object_name)), Package("/Script/CoreUObject"));

		const auto numbers = [&](const char *name, std::initializer_list<const char *> parts, const char *type, uint32_t each, uint32_t align) {
			uint8_t *s = Struct(name, uint32_t(parts.size()) * each, align);
			uint32_t at = 0;
			for (const char *part : parts)
				Property(s, part, type, std::exchange(at, at + each), each);
			return s;
		};
		vector = numbers("Vector", {"X", "Y", "Z"}, "FloatProperty", 4, 4);
		rotator = numbers("Rotator", {"Pitch", "Yaw", "Roll"}, "FloatProperty", 4, 4);
		quat = numbers("Quat", {"X", "Y", "Z", "W"}, "FloatProperty", 4, 16);
		linear_color = numbers("LinearColor", {"R", "G", "B", "A"}, "FloatProperty", 4, 4);
		numbers("Vector2D", {"X", "Y"}, "FloatProperty", 4, 4);
		numbers("Guid", {"A", "B", "C", "D"}, "IntProperty", 4, 4);
		numbers("Color", {"B", "G", "R", "A"}, "ByteProperty", 1, 4);
		transform = Struct("Transform", 48, 16);
		Property(transform, "Rotation", "StructProperty", 0, 16, quat);
		Property(transform, "Translation", "StructProperty", 16, 12, vector);
		Property(transform, "Scale3D", "StructProperty", 32, 12, vector);

		actor_class = Class("Actor");
		component_class = Class("ActorComponent");
		scene_component_class = Class("SceneComponent", component_class);
		uint8_t *primitive = Class("PrimitiveComponent", scene_component_class), *mesh = Class("MeshComponent", primitive), *skinned = Class("SkinnedMeshComponent", mesh);
		mesh_component_class = Class("SkeletalMeshComponent", skinned);
		skeletal_mesh_class = Class("SkeletalMesh");
		uint8_t *pawn_base = Class("Pawn", actor_class);
		character_class = Class("Character", pawn_base);
		uint8_t *controller_root = Class("Controller", actor_class);
		controller_base_ = Class("PlayerController", controller_root);
		camera_base_ = Class("PlayerCameraManager", actor_class);
		world_class = Class("World");
		instance_base_ = Class("GameInstance");
		uint8_t *player_base = Class("Player");
		local_player_class_ = Class("LocalPlayer", player_base);
		viewport_class_ = Class("GameViewportClient");
		uint8_t *engine_base = Class("Engine");
		engine_class_ = Class("GameEngine", engine_base);

		uint8_t bit = 1;
		for (const char *name : {"bNetTemporary", "bNetStartup", "bOnlyRelevantToOwner", "bAlwaysRelevant", "bReplicateMovement", "bHidden", "bTearOff"}) {
			Bits(Property(actor_class, name, "BoolProperty", 0x58, 1), 1, 0, bit, bit);
			bit = uint8_t(bit << 1);
		}
		uint8_t *collision = Enum("ESpawnActorCollisionHandlingMethod", {"Undefined", "AlwaysSpawn", "AdjustIfPossibleButAlwaysSpawn"});
		Property(actor_class, "SpawnCollisionHandlingMethod", "EnumProperty", 0x5c, 1, collision);
		Property(actor_class, "NetDormancy", "ByteProperty", 0x5d, 1, Enum("ENetDormancy", {"DORM_Never", "DORM_Awake"}));
		Property(actor_class, "CustomTimeDilation", "FloatProperty", 0x64, 4);
		Property(actor_class, "Owner", "ObjectProperty", 0xe0, 8, actor_class);
		Property(actor_class, "Children", "ArrayProperty", 0x110, 16, ObjectsOf(actor_class));
		Property(actor_class, "RootComponent", "ObjectProperty", 0x130, 8, scene_component_class);
		Property(actor_class, "Tags", "ArrayProperty", 0x200, 16, Field("Tags", "NameProperty", 0, 8));
		Property(scene_component_class, "AttachParent", "ObjectProperty", 0xc0, 8, scene_component_class);
		Property(scene_component_class, "AttachSocketName", "NameProperty", 0xc8, 8);
		Property(scene_component_class, "AttachChildren", "ArrayProperty", 0xd0, 16, ObjectsOf(scene_component_class));
		Property(scene_component_class, "RelativeLocation", "StructProperty", 0x11c, 12, vector);
		Property(scene_component_class, "RelativeRotation", "StructProperty", 0x128, 12, rotator);
		Property(scene_component_class, "RelativeScale3D", "StructProperty", 0x134, 12, vector);
		Bits(Property(scene_component_class, "bVisible", "BoolProperty", 0x14c, 1), 1, 0, 0x20, 0x20);
		Property(skinned, "SkeletalMesh", "ObjectProperty", 0x480, 8, skeletal_mesh_class);
		Property(pawn_base, "Controller", "ObjectProperty", 0x258, 8, controller_root);
		Property(character_class, "Mesh", "ObjectProperty", 0x280, 8, mesh_component_class);
		Property(controller_root, "Pawn", "ObjectProperty", 0x250, 8, pawn_base);
		Property(controller_root, "Character", "ObjectProperty", 0x260, 8, character_class);
		Property(controller_root, "ControlRotation", "StructProperty", 0x288, 12, rotator);
		Property(controller_base_, "Player", "ObjectProperty", 0x298, 8, player_base);
		Property(controller_base_, "PlayerCameraManager", "ObjectProperty", 0x2b8, 8, camera_base_);
		Property(world_class, "PersistentLevel", "ObjectProperty", 0x30, 8, object_class);
		Property(world_class, "OwningGameInstance", "ObjectProperty", 0x180, 8, instance_base_);
		Property(instance_base_, "LocalPlayers", "ArrayProperty", 0x38, 16, ObjectsOf(local_player_class_));
		Property(player_base, "PlayerController", "ObjectProperty", 0x30, 8, controller_base_);
		Property(viewport_class_, "World", "ObjectProperty", 0x78, 8, world_class);
		Property(viewport_class_, "GameInstance", "ObjectProperty", 0x80, 8, instance_base_);
		Property(engine_base, "GameViewport", "ObjectProperty", 0x780, 8, viewport_class_);
		Property(engine_class_, "GameInstance", "ObjectProperty", 0xd28, 8, instance_base_);

		// What their constructors write:
		Put(DefaultOf(actor_class), 0x64, 1.0f);
		Put(DefaultOf(scene_component_class), 0x134, Float3{1, 1, 1});

		Function(actor_class, "K2_GetActorLocation", {{"", "StructProperty", 12, FakeParam::Return, vector}}, [this](FakeCall &c) {
			uint8_t *root = Get<uint8_t *>(c.object, 0x130);
			c.Set("", root ? Get<Float3>(root, 0x11c) : Float3{});
		});
		Function(actor_class, "SetActorHiddenInGame", {{"bNewHidden", "BoolProperty", 1}}, [](FakeCall &c) {
			Put(c.object, 0x58, uint8_t((Get<uint8_t>(c.object, 0x58) & ~0x20) | (c.Get<bool>("bNewHidden") ? 0x20 : 0)));
		});
		Function(actor_class, "ReceiveTick", {{"DeltaSeconds", "FloatProperty", 4}}, nullptr, FUNC_Event | FUNC_BlueprintEvent | 0x20000);
		Function(actor_class, "ServerJump", {}, nullptr, FUNC_Net | FUNC_NetServer | FUNC_Native);
		MakeLibraries();
		native_ = false;
	}

	void MakeLibraries()
	{
		constexpr uint32_t flags = 1 | FUNC_Native | FUNC_Static | 0x20000 | FUNC_BlueprintCallable, pure = flags | FUNC_BlueprintPure;
		uint8_t *base = Class("BlueprintFunctionLibrary");
		uint8_t *system = Class("KismetSystemLibrary", base), *math = Class("KismetMathLibrary", base), *string = Class("KismetStringLibrary", base);
		uint8_t *path = Struct("SoftObjectPath", 0x18, 8);
		Property(path, "AssetPathName", "NameProperty", 0, 8);
		Property(path, "SubPathString", "StrProperty", 8, 16);
		uint8_t *latent = Struct("LatentActionInfo", 0x18, 8, "/Script/Engine");
		Property(latent, "Linkage", "IntProperty", 0, 4);
		Property(latent, "UUID", "IntProperty", 4, 4);
		Property(latent, "ExecutionFunction", "NameProperty", 8, 8);
		Property(latent, "CallbackTarget", "ObjectProperty", 16, 8, object_class);

		Function(math, "Add_IntInt", {{"A", "IntProperty", 4}, {"B", "IntProperty", 4}, {"", "IntProperty", 4, FakeParam::Return}}, [](FakeCall &c) {
			c.Set("", c.Get<int32_t>("A") + c.Get<int32_t>("B"));
		}, pure);
		Function(math, "Multiply_VectorFloat", {{"A", "StructProperty", 12, FakeParam::In, vector}, {"B", "FloatProperty", 4}, {"", "StructProperty", 12, FakeParam::Return, vector}}, [](FakeCall &c) {
			const auto a = c.Get<Float3>("A");
			const float b = c.Get<float>("B");
			c.Set("", Float3{a.x * b, a.y * b, a.z * b});
		}, pure);
		Function(system, "GetEngineVersion", {{"", "StrProperty", 16, FakeParam::Return}}, [this](FakeCall &c) { c.Set("", String(version)); }, pure);
		Function(string, "Conv_StringToName", {{"InString", "StrProperty", 16}, {"", "NameProperty", 8, FakeParam::Return}}, [this](FakeCall &c) {
			std::string text = c.Text("InString");
			int32_t number = 0;
			const size_t mark = text.rfind('_');
			if (mark != std::string::npos && mark && mark + 1 < text.size() && text.size() - mark < 10 && text[mark + 1] != '0' &&
					std::all_of(text.begin() + std::ptrdiff_t(mark) + 1, text.end(), [](char d) { return d >= '0' && d <= '9'; })) {
				number = std::stoi(text.substr(mark + 1)) + 1;
				text.resize(mark);
			}
			c.Set("", Name(text, number));
		}, pure);
		Function(system, "GetConsoleVariableFloatValue", {{"VariableName", "StrProperty", 16}, {"", "FloatProperty", 4, FakeParam::Return}}, [this](FakeCall &c) {
			c.Set("", float(variables[Lower(c.Text("VariableName"))]));
		}, pure);
		Function(system, "ExecuteConsoleCommand", {{"WorldContextObject", "ObjectProperty", 8}, {"Command", "StrProperty", 16}, {"SpecificPlayer", "ObjectProperty", 8}}, [this](FakeCall &c) {
			const std::string text = c.Text("Command");
			commands.push_back(text);
			if (const size_t blank = text.find(' '); blank != std::string::npos)
				variables[Lower(text.substr(0, blank))] = std::atof(text.c_str() + blank);
		}, flags);
		// A soft reference is a weak pointer, a tag and the path.
		Function(system, "MakeSoftObjectPath", {{"PathString", "StrProperty", 16}, {"", "StructProperty", 0x18, FakeParam::Return, path}}, [this](FakeCall &c) {
			c.Set("", Name(c.Text("PathString")));
		}, pure);
		Function(system, "Conv_SoftObjPathToSoftObjRef", {{"SoftObjectPath", "StructProperty", 0x18, FakeParam::In, path}, {"", "SoftObjectProperty", 0x28, FakeParam::Return}}, [](FakeCall &c) {
			const auto from = c.Get<std::array<uint8_t, 0x18>>("SoftObjectPath");
			std::array<uint8_t, 0x28> to{};
			std::memcpy(to.data() + 0x10, from.data(), from.size());
			c.Set("", to);
		}, pure);
		const auto known = [this](FakeCall &c, const char *name) {
			const auto reference = c.Get<std::array<uint8_t, 0x28>>(name);
			return TextOf(Get<UeFName>(reference.data(), 0x10));
		};
		Function(system, "Conv_SoftObjectReferenceToObject", {{"SoftObject", "SoftObjectProperty", 0x28}, {"", "ObjectProperty", 8, FakeParam::Return}}, [this, known](FakeCall &c) {
			c.Set("", Loaded(known(c, "SoftObject")));
		}, pure);
		const auto load = [this, known](FakeCall &c, const char *name) {
			const std::string wanted = known(c, name);
			const auto it = files.find(wanted);
			if (it != files.end())
				Arrive(it->first, it->second);
			++loads;
			c.Set("", Loaded(wanted));
		};
		Function(system, "LoadAsset_Blocking", {{"Asset", "SoftObjectProperty", 0x28}, {"", "ObjectProperty", 8, FakeParam::Return}}, [load](FakeCall &c) { load(c, "Asset"); }, flags);
		Function(system, "LoadClassAsset_Blocking", {{"AssetClass", "SoftClassProperty", 0x28}, {"", "ClassProperty", 8, FakeParam::Return}}, [load](FakeCall &c) { load(c, "AssetClass"); }, flags);
		// It is there once FinishLoads was called.
		Function(system, "LoadAsset", {{"WorldContextObject", "ObjectProperty", 8}, {"Asset", "SoftObjectProperty", 0x28}, {"OnLoaded", "DelegateProperty", 16}, {"LatentInfo", "StructProperty", 0x18, FakeParam::In, latent}},
			[this, known](FakeCall &c) {
				++latent_loads;
				waiting_.push_back(known(c, "Asset"));
			}, flags);
	}

public:
	void FinishLoads()
	{
		for (const auto &path : std::exchange(waiting_, {}))
			if (const auto it = files.find(path); it != files.end())
				Arrive(it->first, it->second);
	}
	// An FString that stays.
	UeFString String(const std::wstring &text)
	{
		auto *data = reinterpret_cast<wchar_t *>(Blob((text.size() + 1) * 2));
		std::memcpy(data, text.data(), text.size() * 2);
		return {data, int32_t(text.size() + 1), int32_t(text.size() + 1)};
	}

private:
	void Arrive(const std::string &path, uint8_t *object)
	{
		Put(object, layout.object_flags, 0u);
		loaded_[path] = object;
	}
	uint8_t *Loaded(const std::string &path)
	{
		if (const auto it = loaded_.find(path); it != loaded_.end())
			return it->second;
		for (int32_t i = 0; i < count_; ++i) {
			uint8_t *object = Get<uint8_t *>(chunks_[uint32_t(i) / layout.chunk_items] + size_t(uint32_t(i) % layout.chunk_items) * layout.item_size, layout.item_object);
			if (object && !files_hidden_.contains(object) && bridge_.IsReady() && bridge_.PathOf(object) == path)
				return object;
		}
		return nullptr;
	}

public:
	// An asset that is not loaded yet: nobody finds it before it is asked for.
	uint8_t *File(const std::string &path, void *cls)
	{
		const size_t dot = path.rfind('.');
		uint8_t *object = Object(path.substr(dot + 1), cls, Package(path.substr(0, dot)), RF_NeedLoad);
		files_hidden_[object] = true;
		return files[path] = object;
	}

private:
	std::vector<std::unique_ptr<uint8_t[]>> blobs_;
	FakeRoots own_roots_;
	static inline void *tables_[Tables][TableSize]; // in this program's data, and the functions in its code
	uint8_t *block_ = nullptr;
	uint32_t name_end_ = 0, blocks_ = 0;
	std::unordered_map<std::string, int32_t> known_;
	uint8_t **chunks_ = nullptr;
	int32_t count_ = 0, serial_ = 1000;
	bool native_ = false;
	uint8_t *controller_base_ = nullptr, *camera_base_ = nullptr, *instance_base_ = nullptr, *local_player_class_ = nullptr, *viewport_class_ = nullptr, *engine_class_ = nullptr;
	std::unordered_map<std::string, uint8_t *> packages_, field_classes_, loaded_;
	std::unordered_map<uint8_t *, bool> files_hidden_;
	std::vector<std::string> waiting_;
	std::unordered_map<void *, std::unique_ptr<FakeFunction>> functions_;
	Bridge bridge_;
	UeEngine facade_{bridge_};
};

}
