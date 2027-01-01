#pragma once

// What the features of Mira/game use of Unreal and of the game: objects, properties and functions by the names their
// reflection gives them. Everything here belongs to the game thread, survives an object that is gone, and answers with
// nothing or false instead of failing.
//
// The same interface as SPF's, src/ue/spf_ue54_engine.h (MIT License, Copyright (c) 2026 QAQ-Revival), so that one
// knowledge serves both. What is different here:
// - Unreal 4.26 has floats in its FVector and FRotator. UeVector still has doubles, and is converted where it goes in and out.
// - Nothing may take longer than a part of a frame. Class, DefaultObject, Find and System look through the objects of the
//   game in slices: null can mean that the search still goes on, so ask again in a later tick, as with LoadLater.
// - Calls to functions that go over the network are refused, as is every write and call before the layer has proven itself.
// - UpdateTexture, TexturesOf, Textures and GetWeakMap are missing until something needs them.

#include "Types.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetObject // wingdi.h makes GetObjectA of it

#include <cstring>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace Mira::Unreal {

class Bridge;
struct ReflectedFunction;

// An FVector in centimetres, or an FRotator in degrees as pitch, yaw and roll.
struct UeVector {
	double x = 0.0, y = 0.0, z = 0.0;
};
struct UeColor { // an FLinearColor
	float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
};

// One call of a reflected function. Arguments go by their names, in any case and order; those left out are zero.
//
//   engine.Call(widget, "SetRenderOpacity").Set("InOpacity", 0.0).Run();
//   auto call = engine.Call(manager, "GetCameraLocation");
//   const UeVector at = call.Run() ? call.Vector() : UeVector{};
class UeCall {
public:
	UeCall(Bridge &bridge, void *object, std::string_view function, std::string_view declared_in = {});

	UeCall &Set(std::string_view name, bool value) { return Add(name, Kind::Number, value ? 1.0 : 0.0); }
	UeCall &Set(std::string_view name, double value) { return Add(name, Kind::Number, value); }
	UeCall &Set(std::string_view name, int value) { return Add(name, Kind::Number, value); }
	UeCall &Set(std::string_view name, uint32_t value) { return Add(name, Kind::Number, value); }
	UeCall &Set(std::string_view name, void *object);
	UeCall &Set(std::string_view name, const UeVector &value);
	UeCall &Set(std::string_view name, UeFName value) { return Raw(name, &value, sizeof(value)); }
	UeCall &Set(std::string_view name, const UeColor &value) { return Raw(name, &value, sizeof(value)); }
	// An FString, or an FName when the function takes one.
	UeCall &Set(std::string_view name, std::string_view text);
	UeCall &Set(std::string_view name, const char *text) { return Set(name, std::string_view(text)); }
	// Bytes as they are, for structures the caller knows.
	UeCall &Raw(std::string_view name, const void *bytes, size_t size);

	bool Exists() const { return function_ != nullptr; }
	// False when the object, the function or an argument is missing, calls are not allowed, or the game faulted.
	bool Run();

	// What came back, by the name of an output; without one the return value.
	double Number(std::string_view name = {}) const;
	bool Flag(std::string_view name = {}) const { return Number(name) != 0.0; }
	void *Object(std::string_view name = {}) const;
	UeVector Vector(std::string_view name = {}) const;
	UeFName Name(std::string_view name = {}) const;
	// The FString is not freed: do not call such functions often.
	std::string Text(std::string_view name = {}) const;
	// As it lies in memory, for handing it to another call.
	std::vector<uint8_t> Bytes(std::string_view name = {}) const;
	template <class T> T As(std::string_view name = {}) const
	{
		static_assert(std::is_trivially_copyable_v<T>);
		T out{};
		const ReflectedParamInfo *p = Find(name);
		if (p && p->offset + sizeof(T) <= result_.size())
			std::memcpy(&out, result_.data() + p->offset, sizeof(T));
		return out;
	}

private:
	enum class Kind : uint8_t { Number, Pointer, Vector, Text, Raw };
	struct Argument {
		std::string name;
		Kind kind = Kind::Number;
		double number = 0.0;
		void *pointer = nullptr;
		UeVector vector;
		std::string text;
		std::vector<uint8_t> raw;
	};
	UeCall &Add(std::string_view name, Kind kind, double number);
	const ReflectedParamInfo *Find(std::string_view name) const;

	Bridge &bridge_;
	void *object_;
	std::shared_ptr<const ReflectedFunction> function_;
	std::vector<Argument> arguments_;
	std::vector<uint8_t> result_;
};

class UeEngine {
public:
	explicit UeEngine(Bridge &bridge) : bridge_(bridge) {}
	bool IsReady() const;
	// Forgets what belongs to a map that is gone.
	void ForgetMap();

	// Classes are named without their prefix: "CameraModifier", "BP_Role_C".
	void *DefaultObject(std::string_view class_name);
	void *Class(std::string_view class_name);
	// An object that is loaded, by its path or name. A path to something in a package is known at once, a bare name is
	// looked for among all objects, so keep what it finds.
	void *Find(std::string_view path_or_name);
	// An asset, or a class with `is_class`. Loads it now, which can take a while; a failure is remembered for 30 seconds.
	void *Load(std::string_view path, bool is_class = false);

	// An asset, loaded while the game goes on: null until it is there, so ask again. Pin what comes. `failed` says that
	// it will not come before ForgetLoads or the next map.
	void *LoadLater(const std::string &path, bool *failed = nullptr) { return LoadLater(path, failed, true); }
	// The same for what nobody needs soon: it never makes the game stand still, and fails when nothing came in a minute.
	void *LoadQuietly(const std::string &path, bool *failed = nullptr) { return LoadLater(path, failed, false); }
	void ForgetLoads() { loads_.clear(); }
	// Keeps an object from the garbage collector until it is unpinned as often as it was pinned: sets the flag RootSet in
	// the object's entry of the table, which is all that the engine's own AddToRoot does. One that had it keeps it.
	// For assets. What is in a world is refused, as it would keep that, and Unreal ends the game when it loads the next
	// one and the last is still there.
	bool Pin(void *object);
	void Unpin(const UeWeakObjectHandle &object);

	void *World();
	void *GameInstance();
	void *PlayerController();
	void *CameraManager();
	void *Pawn();
	// The character the player controls, which need not be the pawn: the first actor with a skeletal mesh among the pawn
	// and what is attached to it. The pawn when there is none.
	void *Character();
	// One of the game's own systems: the one object of this class or of one made from it, such as a subsystem.
	void *System(std::string_view class_name);

	UeWeakObjectHandle Weak(const void *object) const;
	void *Alive(const UeWeakObjectHandle &handle) const;
	bool IsAlive(const void *object) const;
	bool IsA(const void *object, std::string_view class_name);
	std::string NameOf(const void *object) const;
	std::string ClassOf(const void *object) const;
	// "/Game/Role/Body.Body", and "/Game/Maps/Town.Town:PersistentLevel.Actor_2" for what is inside of it.
	std::string PathOf(const void *object) const;
	UeFName Name(std::string_view text) const;
	std::string Text(UeFName name) const;

	UeCall Call(void *object, std::string_view function) { return UeCall(bridge_, object, function); }
	// A function that the object has through an interface, which is a class of its own. That it has it is for the caller to know.
	UeCall Call(void *object, std::string_view function, std::string_view interface_name) { return UeCall(bridge_, object, function, interface_name); }
	// Function libraries take the world as WorldContextObject; it is filled in.
	UeCall Library(std::string_view class_name, std::string_view function);

	// A property by its name, or by the names of the structures it is in: "ViewTarget.POV.FOV".
	struct Place {
		uint8_t *at = nullptr;
		const void *field = nullptr;
		int32_t size = 0;
		explicit operator bool() const { return at != nullptr; }
	};
	Place Property(void *object, std::string_view path);
	template <class T> bool Get(void *object, std::string_view path, T &out)
	{
		static_assert(std::is_trivially_copyable_v<T> && !std::is_same_v<T, bool>);
		const Place place = Property(object, path);
		return place && place.size >= int32_t(sizeof(T)) && Read(&out, place.at, sizeof(T));
	}
	template <class T> bool Put(void *object, std::string_view path, const T &value)
	{
		static_assert(std::is_trivially_copyable_v<T> && !std::is_same_v<T, bool>);
		const Place place = Property(object, path);
		return place && place.size >= int32_t(sizeof(T)) && Write(place.at, &value, sizeof(T));
	}
	// Booleans can share a byte with others.
	bool GetFlag(void *object, std::string_view path, bool &out);
	bool PutFlag(void *object, std::string_view path, bool value);
	void *GetObject(void *object, std::string_view path); // also of a weak pointer
	std::vector<void *> GetObjects(void *object, std::string_view path); // of an array of objects
	// An FVector or an FRotator.
	bool Get(void *object, std::string_view path, UeVector &out);
	bool Put(void *object, std::string_view path, const UeVector &value);
	// memcpy that stops at memory which is gone.
	static bool Copy(void *to, const void *from, size_t size);

	// A console variable. The release build ignores some of them, so read back what matters.
	double Variable(std::string_view name, double otherwise = 0.0);
	bool Console(const std::string &command);

	Bridge &GetBridge() { return bridge_; }

private:
	void *LoadLater(const std::string &path, bool *failed, bool blocks);
	bool Read(void *to, const void *from, size_t size) const;
	bool Write(void *to, const void *from, size_t size) const;
	// A soft reference to what the path names, empty when the engine has no way to make one, and the object if it is there.
	std::vector<uint8_t> Reference(const std::string &path);
	void *Referenced(const std::vector<uint8_t> &reference);

	Bridge &bridge_;
	UeWeakObjectHandle game_engine_;
	std::unordered_map<std::string, std::vector<uint8_t>> references_;
	std::unordered_map<std::string, uint64_t> missing_; // assets that did not load, and when that was
	struct AssetLoad {
		std::vector<uint8_t> reference; // a TSoftObjectPtr
		UeWeakObjectHandle object;
		uint64_t asked_ms = 0, look_ms = 0;
		bool failed = false;
	};
	std::unordered_map<std::string, AssetLoad> loads_;
};

}
