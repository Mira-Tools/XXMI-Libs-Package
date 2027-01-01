// Follows SPF, src/ue/spf_ue54_engine.cpp (MIT License, Copyright (c) 2026 QAQ-Revival).

#include "Bridge.h"

#include <algorithm>

namespace Mira::Unreal {
namespace {

constexpr uint64_t LoadAgainMs = 30000, LookForLoadMs = 50, LongestLoadMs = 8000, LongestQuietLoadMs = 60000;
constexpr size_t MostReferences = 1024, MostArray = 65536;

// "SkeletalMesh'/Game/Role/Body.Body'", "/Game/Role/Body" and "\Game\Role\Body" all name "/Game/Role/Body.Body".
std::string FullPath(std::string_view text, bool is_class = false)
{
	if (const size_t quote = text.find('\''); quote != text.npos && text.back() == '\'' && quote + 1 < text.size())
		text = text.substr(quote + 1, text.size() - quote - 2);
	while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
	while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
	std::string out(text);
	std::replace(out.begin(), out.end(), '\\', '/');
	const size_t slash = out.rfind('/');
	if (slash != out.npos && slash + 1 < out.size() && out.find('.', slash) == out.npos)
		out += '.' + out.substr(slash + 1);
	// A blueprint and its class are two things.
	if (is_class && !out.empty() && !out.starts_with("/Script/") && !out.ends_with("_C"))
		out += "_C";
	return out;
}

int64_t WholeNumber(double value) { return value >= 9.2e18 ? INT64_MAX : value <= -9.2e18 ? INT64_MIN : int64_t(value); }

}

// ---- UeCall

UeCall::UeCall(Bridge &bridge, void *object, std::string_view function, std::string_view declared_in) : bridge_(bridge), object_(object)
{
	if (!object || !bridge.IsReady() || !bridge.IsAlive(object))
		return;
	function_ = bridge.FindFunction(declared_in.empty() ? bridge.ClassOf(object) : bridge.FindClass(declared_in), function);
	// What goes to the server is not ours to send. One that faulted twice is as good as missing.
	if (function_ && (function_->flags & FUNC_Net || function_->faults >= 2))
		function_ = nullptr;
}

UeCall &UeCall::Add(std::string_view name, Kind kind, double number)
{
	Argument argument;
	argument.name = name;
	argument.kind = kind;
	argument.number = number;
	arguments_.push_back(std::move(argument));
	return *this;
}

UeCall &UeCall::Set(std::string_view name, void *object)
{
	Add(name, Kind::Pointer, 0.0).arguments_.back().pointer = object;
	return *this;
}

UeCall &UeCall::Set(std::string_view name, const UeVector &value)
{
	Add(name, Kind::Vector, 0.0).arguments_.back().vector = value;
	return *this;
}

UeCall &UeCall::Set(std::string_view name, std::string_view text)
{
	Add(name, Kind::Text, 0.0).arguments_.back().text = text;
	return *this;
}

UeCall &UeCall::Raw(std::string_view name, const void *bytes, size_t size)
{
	const auto *from = static_cast<const uint8_t *>(bytes);
	Add(name, Kind::Raw, 0.0).arguments_.back().raw.assign(from, from + size);
	return *this;
}

const ReflectedParamInfo *UeCall::Find(std::string_view name) const
{
	if (!function_)
		return nullptr;
	for (const auto &p : function_->params)
		if (name.empty() ? p.is_return_param : p.name.size() == name.size() && Lower(p.name) == Lower(name))
			return &p;
	return nullptr;
}

static void StoreVector(uint8_t *at, size_t room, const UeVector &v)
{
	if (room >= 24) {
		std::memcpy(at, &v, 24);
	} else if (room >= 12) {
		const float f[3] = {float(v.x), float(v.y), float(v.z)};
		std::memcpy(at, f, 12);
	}
}

static UeVector LoadVector(const uint8_t *at, size_t size)
{
	UeVector out;
	if (size >= 24) {
		std::memcpy(&out, at, 24);
	} else if (size >= 12) {
		float f[3];
		std::memcpy(f, at, 12);
		out = {f[0], f[1], f[2]};
	}
	return out;
}

static void StoreNumber(uint8_t *at, const ReflectedParamInfo &p, double number)
{
	const auto size = size_t(std::max(p.element_size, 0));
	if (p.is_bool) {
		uint8_t &byte = at[p.bool_byte_offset];
		byte = uint8_t((byte & ~p.bool_field_mask) | (number != 0.0 ? p.bool_byte_mask : 0));
	} else if (p.kind == ReflectedParamKind::Float) {
		const auto f = float(number);
		std::memcpy(at, &f, 4);
	} else if (p.kind == ReflectedParamKind::Double) {
		std::memcpy(at, &number, 8);
	} else {
		const int64_t n = WholeNumber(number);
		std::memcpy(at, &n, std::min<size_t>(size, 8));
	}
}

bool UeCall::Run()
{
	result_.clear();
	if (!function_ || bridge_.Allows() != Tier::Full)
		return false;
	for (const auto &argument : arguments_)
		if (!Find(argument.name)) {
			bridge_.Log("Game layer: " + function_->name + " has no argument " + argument.name);
			return false;
		}
	// An FTransform wants 16. The margin is for a function that writes a little more than it says.
	alignas(16) uint8_t on_stack[1024];
	std::vector<uint8_t> on_heap;
	uint8_t *params = on_stack;
	const size_t room = size_t(function_->size) + 64;
	if (room > sizeof(on_stack)) {
		on_heap.resize(room + 16);
		params = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(on_heap.data()) + 15) & ~uintptr_t(15));
	}
	std::memset(params, 0, room);

	std::list<OwnedUeFString> texts;
	for (const auto &argument : arguments_) {
		const ReflectedParamInfo &p = *Find(argument.name);
		uint8_t *const at = params + p.offset;
		const auto size = size_t(std::max(p.element_size, 0));
		switch (argument.kind) {
		case Kind::Number: StoreNumber(at, p, argument.number); break;
		case Kind::Pointer: std::memcpy(at, &argument.pointer, std::min(size, sizeof(void *))); break;
		case Kind::Vector: StoreVector(at, size, argument.vector); break;
		case Kind::Raw: std::memcpy(at, argument.raw.data(), std::min(size, argument.raw.size())); break;
		case Kind::Text:
			if (p.kind == ReflectedParamKind::Name) {
				const UeFName name = bridge_.MakeName(argument.text);
				std::memcpy(at, &name, std::min(size, sizeof(name)));
			} else if (size >= sizeof(UeFString)) {
				std::memcpy(at, &texts.emplace_back(argument.text).View(), sizeof(UeFString));
			}
			break;
		}
	}
	if (!bridge_.Invoke(object_, *function_, params))
		return false;
	result_.assign(params, params + function_->size);
	return true;
}

double UeCall::Number(std::string_view name) const
{
	const ReflectedParamInfo *p = Find(name);
	if (!p || p->element_size <= 0 || p->offset + size_t(p->element_size) > result_.size())
		return 0.0;
	const uint8_t *at = result_.data() + p->offset;
	if (p->is_bool)
		return at[p->bool_byte_offset] & p->bool_field_mask ? 1.0 : 0.0;
	if (p->kind == ReflectedParamKind::Float)
		return double(As<float>(name));
	if (p->kind == ReflectedParamKind::Double)
		return As<double>(name);
	switch (p->element_size) {
	case 1: return double(*at); // bytes and enumerations
	case 2: return double(As<int16_t>(name));
	case 4: return double(As<int32_t>(name));
	case 8: return double(As<int64_t>(name));
	}
	return 0.0;
}

void *UeCall::Object(std::string_view name) const
{
	void *const object = As<void *>(name);
	return object && bridge_.IsAlive(object) ? object : nullptr;
}

UeVector UeCall::Vector(std::string_view name) const
{
	const ReflectedParamInfo *p = Find(name);
	return p && p->element_size > 0 && p->offset + size_t(p->element_size) <= result_.size() ? LoadVector(result_.data() + p->offset, size_t(p->element_size)) : UeVector{};
}

std::vector<uint8_t> UeCall::Bytes(std::string_view name) const
{
	const ReflectedParamInfo *p = Find(name);
	const size_t size = p ? size_t(std::max(p->element_size, 0)) : 0;
	if (!size || p->offset + size > result_.size())
		return {};
	return {result_.begin() + std::ptrdiff_t(p->offset), result_.begin() + std::ptrdiff_t(p->offset + size)};
}

UeFName UeCall::Name(std::string_view name) const { return As<UeFName>(name); }

std::string UeCall::Text(std::string_view name) const
{
	const ReflectedParamInfo *p = Find(name);
	if (!p || result_.empty())
		return {};
	if (p->kind == ReflectedParamKind::Name)
		return bridge_.Text(Name(name));
	if (p->kind == ReflectedParamKind::Text) {
		// What an FText shows is behind functions of its own.
		const auto bytes = Bytes(name);
		UeCall convert(bridge_, bridge_.DefaultOf(bridge_.FindClass("KismetTextLibrary")), "Conv_TextToString");
		return convert.Raw("InText", bytes.data(), bytes.size()).Run() ? convert.Text() : std::string();
	}
	const auto string = As<UeFString>(name);
	if (p->kind != ReflectedParamKind::String || string.num <= 1 || string.num > string.max || string.num > 0x10000)
		return {};
	std::wstring wide(size_t(string.num - 1), L'\0');
	return bridge_.memory.Copy(wide.data(), string.data, wide.size() * sizeof(wchar_t)) ? Narrow(wide.data(), wide.size()) : std::string();
}

// ---- UeEngine

bool UeEngine::IsReady() const { return bridge_.IsReady(); }

void UeEngine::ForgetMap()
{
	bridge_.ForgetMap();
	missing_.clear();
	loads_.clear();
}

void *UeEngine::Class(std::string_view class_name) { return bridge_.FindClass(class_name); }
void *UeEngine::DefaultObject(std::string_view class_name) { return bridge_.DefaultOf(bridge_.FindClass(class_name)); }
void *UeEngine::System(std::string_view class_name) { return bridge_.FindInstance(class_name); }

std::vector<uint8_t> UeEngine::Reference(const std::string &path)
{
	const std::string key = Lower(path);
	if (const auto it = references_.find(key); it != references_.end())
		return it->second;
	std::vector<uint8_t> out;
	void *const library = DefaultObject("KismetSystemLibrary");
	UeCall make = Call(library, "MakeSoftObjectPath"), convert = Call(library, "Conv_SoftObjPathToSoftObjRef");
	if (make.Set("PathString", std::string_view(path)).Run()) {
		const auto soft = make.Bytes();
		if (convert.Raw("SoftObjectPath", soft.data(), soft.size()).Run())
			out = convert.Bytes();
	}
	if (out.empty()) {
		// By hand: a weak pointer to nothing, a tag, and the path as a name with an empty FString for what is inside.
		const UeFName name = bridge_.MakeName(path);
		if (!name.IsNone()) {
			out.resize(0x28);
			const int32_t nobody = -1;
			std::memcpy(out.data(), &nobody, sizeof(nobody));
			std::memcpy(out.data() + 0x10, &name, sizeof(name));
		}
	}
	if (references_.size() >= MostReferences)
		references_.clear();
	return out.empty() ? out : references_[key] = out;
}

void *UeEngine::Referenced(const std::vector<uint8_t> &reference)
{
	UeCall look = Call(DefaultObject("KismetSystemLibrary"), "Conv_SoftObjectReferenceToObject");
	return !reference.empty() && look.Raw("SoftObject", reference.data(), reference.size()).Run() ? look.Object() : nullptr;
}

void *UeEngine::Find(std::string_view path_or_name)
{
	if (!IsReady() || path_or_name.empty())
		return nullptr;
	// The engine finds what has a path by itself, from a table it keeps.
	if (path_or_name.find_first_of("/\\") != path_or_name.npos) {
		const std::string path = FullPath(path_or_name);
		if (bridge_.Allows() == Tier::Full && Call(DefaultObject("KismetSystemLibrary"), "Conv_SoftObjectReferenceToObject").Exists())
			return Referenced(Reference(path));
		return bridge_.FindObject(path);
	}
	return bridge_.FindObject(path_or_name);
}

void *UeEngine::Load(std::string_view path, bool is_class)
{
	if (!IsReady() || path.empty())
		return nullptr;
	const std::string full = FullPath(path, is_class), key = Lower(full);
	if (const auto it = missing_.find(key); it != missing_.end()) {
		if (GetTickCount64() - it->second < LoadAgainMs)
			return nullptr;
		missing_.erase(it);
	}
	const auto reference = Reference(full);
	if (reference.empty())
		return nullptr; // not a word about the asset, the engine is not ready
	if (void *const there = Referenced(reference))
		return there;
	UeCall load = Call(DefaultObject("KismetSystemLibrary"), is_class ? "LoadClassAsset_Blocking" : "LoadAsset_Blocking");
	void *const found = load.Raw(is_class ? "AssetClass" : "Asset", reference.data(), reference.size()).Run() ? load.Object() : nullptr;
	if (!found)
		missing_[key] = GetTickCount64();
	return found;
}

void *UeEngine::LoadLater(const std::string &path, bool *failed, bool blocks)
{
	if (failed)
		*failed = false;
	if (!IsReady() || path.empty())
		return nullptr;
	const std::string full = FullPath(path);
	AssetLoad &load = loads_[Lower(full)];
	if (void *const known = Alive(load.object))
		return known;
	if (failed)
		*failed = load.failed;
	const uint64_t now = GetTickCount64();
	// The engine loads for somebody who is in a world.
	void *const world = World();
	if (load.failed || !world || now < load.look_ms)
		return nullptr;
	load.look_ms = now + LookForLoadMs;
	if (load.reference.empty())
		load.reference = Reference(full);
	if (load.reference.empty())
		return nullptr;
	void *found = Referenced(load.reference);
	bool waits = false;
	if (!found && !load.asked_ms) {
		// The engine tells an object of the caller's when it is done; linkage -1 is nobody.
		struct {
			int32_t linkage = -1, id = 0;
			UeFName function;
			void *target = nullptr;
		} latent;
		latent.id = int32_t(std::hash<std::string>{}(full));
		latent.target = world;
		waits = Call(DefaultObject("KismetSystemLibrary"), "LoadAsset").Set("WorldContextObject", world).Raw("Asset", load.reference.data(), load.reference.size())
			.Raw("LatentInfo", &latent, sizeof(latent)).Run();
		load.asked_ms = now;
	} else {
		waits = !found && now - load.asked_ms < (blocks ? LongestLoadMs : LongestQuietLoadMs);
	}
	if (!found && !waits && blocks)
		found = Load(full);
	if (found)
		load.object = Weak(found);
	else if (!waits)
		load.failed = true;
	if (failed)
		*failed = load.failed;
	return found;
}

bool UeEngine::Pin(void *object)
{
	if (!IsAlive(object))
		return false;
	for (const void *at = object; at; at = bridge_.OuterOf(at))
		if (bridge_.IsA(at, "world"))
			return false;
	auto &pins = bridge_.pinned;
	auto it = pins.find(object);
	// One that is gone in spite of it, as when its package was unloaded by force:
	if (it != pins.end() && bridge_.ResolveWeak(it->second.object) != object) {
		pins.erase(it);
		it = pins.end();
	}
	if (it == pins.end()) {
		uint32_t flags = 0;
		bridge_.ObjectAt(Weak(object).object_index, &flags);
		const bool was_root = (flags & InternalRootSet) != 0;
		if (!was_root && !bridge_.SetRoot(object, true))
			return false;
		it = pins.emplace(object, Bridge::Pinned{Weak(object), 0, was_root}).first;
	}
	++it->second.count;
	return true;
}

void UeEngine::Unpin(const UeWeakObjectHandle &object)
{
	auto &pins = bridge_.pinned;
	const auto it = pins.find(object.expected_ptr);
	if (!object.IsSet() || it == pins.end() || it->second.object.object_index != object.object_index || --it->second.count > 0)
		return;
	if (void *const alive = bridge_.ResolveWeak(it->second.object); alive && !it->second.was_root)
		bridge_.SetRoot(alive, false);
	pins.erase(it);
}

// The engine has the viewport, and that the world it shows.
void *UeEngine::World()
{
	if (!IsReady())
		return nullptr;
	void *engine = Alive(game_engine_);
	if (!engine) {
		engine = bridge_.FindInstance("GameEngine");
		game_engine_ = Weak(engine);
	}
	if (void *const world = GetObject(GetObject(engine, "GameViewport"), "World"))
		return world;
	for (void *at = PlayerController(); at; at = bridge_.OuterOf(at))
		if (IsA(at, "World"))
			return at;
	return nullptr;
}

void *UeEngine::GameInstance()
{
	if (!IsReady())
		return nullptr;
	if (!Alive(game_engine_))
		game_engine_ = Weak(bridge_.FindInstance("GameEngine"));
	return GetObject(Alive(game_engine_), "GameInstance");
}

void *UeEngine::PlayerController()
{
	const auto players = GetObjects(GameInstance(), "LocalPlayers");
	return players.empty() ? nullptr : GetObject(players.front(), "PlayerController");
}

void *UeEngine::CameraManager() { return GetObject(PlayerController(), "PlayerCameraManager"); }
void *UeEngine::Pawn() { return GetObject(PlayerController(), "Pawn"); }

void *UeEngine::Character()
{
	void *const pawn = Pawn();
	if (!pawn)
		return nullptr;
	// Its own components come before those of what is attached to it, as the search goes level by level.
	std::vector<void *> parts{GetObject(pawn, "RootComponent")};
	void *attached = nullptr;
	for (size_t i = 0; i < parts.size() && i < 256; ++i) {
		void *const part = parts[i];
		if (!part)
			continue;
		if (IsA(part, "SkeletalMeshComponent") && GetObject(part, "SkeletalMesh")) {
			void *const actor = bridge_.OuterOf(part);
			if (actor == pawn)
				return pawn;
			if (!attached && IsA(actor, "Actor"))
				attached = actor;
		}
		for (void *const child : GetObjects(part, "AttachChildren"))
			if (std::find(parts.begin(), parts.end(), child) == parts.end())
				parts.push_back(child);
	}
	return attached ? attached : pawn;
}

UeWeakObjectHandle UeEngine::Weak(const void *object) const { return bridge_.MakeWeak(object); }
void *UeEngine::Alive(const UeWeakObjectHandle &handle) const { return bridge_.ResolveWeak(handle); }
bool UeEngine::IsAlive(const void *object) const { return bridge_.IsAlive(object); }
bool UeEngine::IsA(const void *object, std::string_view class_name) { return IsAlive(object) && bridge_.IsA(object, Lower(class_name)); }
std::string UeEngine::NameOf(const void *object) const { return IsAlive(object) ? bridge_.ObjectName(object) : std::string(); }
std::string UeEngine::ClassOf(const void *object) const { return IsAlive(object) ? bridge_.ObjectName(bridge_.ClassOf(object)) : std::string(); }
std::string UeEngine::PathOf(const void *object) const { return IsAlive(object) ? bridge_.PathOf(object) : std::string(); }
UeFName UeEngine::Name(std::string_view text) const { return bridge_.MakeName(text); }
std::string UeEngine::Text(UeFName name) const { return bridge_.Text(name); }

UeCall UeEngine::Library(std::string_view class_name, std::string_view function)
{
	void *const library = DefaultObject(class_name);
	UeCall call(bridge_, library, function);
	if (call.Exists())
		for (const auto &p : bridge_.FindFunction(bridge_.ClassOf(library), function)->params)
			if (Lower(p.name) == "worldcontextobject")
				call.Set(p.name, World());
	return call;
}

UeEngine::Place UeEngine::Property(void *object, std::string_view path)
{
	if (!IsReady() || !IsAlive(object))
		return {};
	const auto *member = bridge_.FindMember(bridge_.ClassOf(object), path);
	return member ? Place{static_cast<uint8_t *>(object) + member->offset, member->field, member->size} : Place{};
}

bool UeEngine::GetFlag(void *object, std::string_view path, bool &out)
{
	const Place place = Property(object, path);
	const auto bits = place ? bridge_.BitsOf(place.field) : std::nullopt;
	uint8_t byte = 0;
	if (!bits || !Read(&byte, place.at + bits->byte, 1))
		return false;
	out = (byte & bits->own) != 0;
	return true;
}

bool UeEngine::PutFlag(void *object, std::string_view path, bool value)
{
	const Place place = Property(object, path);
	const auto bits = place ? bridge_.BitsOf(place.field) : std::nullopt;
	uint8_t byte = 0;
	if (!bits || !Read(&byte, place.at + bits->byte, 1))
		return false;
	byte = uint8_t((byte & ~bits->own) | (value ? bits->write : 0));
	return Write(place.at + bits->byte, &byte, 1);
}

void *UeEngine::GetObject(void *object, std::string_view path)
{
	if (!IsReady() || !IsAlive(object))
		return nullptr;
	const auto *member = bridge_.FindMember(bridge_.ClassOf(object), path);
	if (!member || member->size < int32_t(sizeof(void *)))
		return nullptr;
	if (member->weak) {
		struct { int32_t index, serial; } weak{};
		return bridge_.memory.Get(object, member->offset, weak) ? bridge_.ResolveWeak(weak.index, weak.serial) : nullptr;
	}
	void *const out = bridge_.memory.At<void *>(object, member->offset);
	return IsAlive(out) ? out : nullptr;
}

std::vector<void *> UeEngine::GetObjects(void *object, std::string_view path)
{
	UeTArray<void *> array;
	std::vector<void *> out;
	if (!Get(object, path, array) || array.num <= 0 || array.num > array.max || size_t(array.num) > MostArray)
		return out;
	out.resize(size_t(array.num));
	if (!Read(out.data(), array.data, out.size() * sizeof(void *)))
		return {};
	std::erase_if(out, [&](void *item) { return !IsAlive(item); });
	return out;
}

bool UeEngine::Get(void *object, std::string_view path, UeVector &out)
{
	const Place place = Property(object, path);
	uint8_t bytes[24];
	const size_t size = place.size >= 24 ? 24 : 12;
	if (!place || place.size < 12 || !Read(bytes, place.at, size))
		return false;
	out = LoadVector(bytes, size);
	return true;
}

bool UeEngine::Put(void *object, std::string_view path, const UeVector &value)
{
	const Place place = Property(object, path);
	uint8_t bytes[24];
	const size_t size = place.size >= 24 ? 24 : 12;
	if (!place || place.size < 12)
		return false;
	StoreVector(bytes, size, value);
	return Write(place.at, bytes, size);
}

bool UeEngine::Read(void *to, const void *from, size_t size) const { return bridge_.memory.Copy(to, from, size); }
bool UeEngine::Write(void *to, const void *from, size_t size) const { return bridge_.Write(to, from, size); }
bool UeEngine::Copy(void *to, const void *from, size_t size) { return to && from && CopyGuarded(to, from, size); }

double UeEngine::Variable(std::string_view name, double otherwise)
{
	UeCall call = Call(DefaultObject("KismetSystemLibrary"), "GetConsoleVariableFloatValue");
	return call.Set("VariableName", name).Run() ? call.Number() : otherwise;
}

bool UeEngine::Console(const std::string &command)
{
	void *const world = World();
	return world && Call(DefaultObject("KismetSystemLibrary"), "ExecuteConsoleCommand").Set("WorldContextObject", world).Set("Command", std::string_view(command))
		.Set("SpecificPlayer", PlayerController()).Run();
}

}
