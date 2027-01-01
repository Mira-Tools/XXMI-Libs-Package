#pragma once

// Values of the game that have another one for a while, and things of our own
// in its world. Whatever is done here can be taken back.

#include "Look.h"

#include <functional>
#include <map>

namespace Mira::Game {

// Up to four numbers that belong together: a number, a colour, a rotation.
using Numbers = std::array<double, 4>;
inline Numbers From(double v) { return {v, 0, 0, 0}; }
inline Numbers From(const UeColor &c) { return {c.r, c.g, c.b, c.a}; }

// How to read a value of an object and how to set it, for the game to notice.
struct Way {
	std::function<bool(UeEngine &, void *, Numbers &)> read;
	std::function<bool(UeEngine &, void *, const Numbers &)> write;
};
// A property that is read from memory and set by a function of one argument, or
// written straight when no function is named. "Settings.BloomIntensity".
Way NumberWay(std::string property, std::string function = {});
Way FlagWay(std::string property, std::string function = {});
Way ColourWay(std::string property, std::string function);      // four floats
Way ByteColourWay(std::string property, std::string function);  // as the lights have it, four bytes
Way TurnWay(); // of a component in the world: pitch, yaw, roll
// A console variable. The object is anything alive.
Way ConsoleWay(std::string name);

// Calls a function with its first argument, whatever that is called. Every other
// one gets zero.
bool SetBy(UeEngine &engine, void *object, std::string_view function, const Numbers &value, bool colour = false);

// Memory that no property reaches, such as what is in an array.
bool Store(UeEngine &engine, void *to, const void *from, size_t size);

// One value of one object. What it has when that is not what was written last
// is the game's own, and the value to give back. A game that keeps writing
// gets its way for half a minute, then longer, as two that take turns flicker.
class Held {
public:
	Held() = default;
	Held(UeEngine &engine, void *object, Way way) : object(engine.Weak(object)), way(std::move(way)) {}

	using Wish = std::function<Numbers(const Numbers &own)>;
	// Call it again and again. Returns a State.
	const char *Keep(UeEngine &engine, uint64_t now, const Wish &wish);
	void GiveBack(UeEngine &engine);
	void *Object(UeEngine &engine) const { return engine.Alive(object); }
	bool IsHeld() const { return held; }
	const Numbers &Own() const { return own; }

	// A game that fades things in and out is not meant to be fought over, just
	// waited for: how often it may change a value, and the first rest.
	double patience = 2;
	uint32_t rest = 30000;

private:
	UeWeakObjectHandle object;
	Way way;
	bool held = false, refused = false;
	Numbers own{}, written{};
	double taken = 0;        // how often of late the game had changed it
	uint32_t tired = 0;
	uint64_t rest_until = 0;
};
bool Same(const Numbers &a, const Numbers &b);

// The best of two: one light that is held is enough for "held".
const char *Better(const char *a, const char *b);

// Values by any name, for a feature that holds several.
class HeldOnes {
	std::map<std::string, Held> all;
	double patience;
	uint32_t rest;
public:
	explicit HeldOnes(double patience = 2, uint32_t rest = 30000) : patience(patience), rest(rest) {}
	static std::string Name(const void *object, std::string_view what);
	// Of this object; one that is there for another object is given back first.
	const char *Keep(UeEngine &engine, uint64_t now, const std::string &name, void *object, const std::function<Way()> &way, const Held::Wish &wish);
	void GiveBack(UeEngine &engine, const std::string &name);
	// Those whose names do not pass.
	void Keep(UeEngine &engine, const std::function<bool(const std::string &)> &passes);
	void GiveBack(UeEngine &engine);
	void Forget() { all.clear(); }
	// Leaves out objects that are gone.
	void Prune(UeEngine &engine) { std::erase_if(all, [&](const auto &one) { return !one.second.Object(engine); }); }
	bool Any() const { return !all.empty(); }
	const Held *Find(const std::string &name) const;
};

// A component on an actor of its own, made for us. The game does not know it.
class OwnThing {
public:
	struct Kind {
		std::string_view component;
		// For an engine that cannot put a component on an actor: the actor that
		// has one, and the property it is in, none for the actor itself.
		std::string_view actor, property;
	};
	// `prepare` runs before it joins the world. Null when the engine cannot,
	// or while there is no world.
	void *Get(UeEngine &engine, uint64_t now, const Kind &kind, const std::function<void(void *)> &prepare = {});
	void *Now(UeEngine &engine) const { return engine.Alive(component); }
	bool Failed() const { return failed; }
	// It is the actor's, which joined the world before it was prepared.
	bool ByActor() const { return by_actor; }
	void Remove(UeEngine &engine);
	// In another map it may be made again. One that is still there stays.
	void Forget(UeEngine &engine);

private:
	UeWeakObjectHandle actor, component;
	uint64_t again = 0;
	uint32_t tries = 0;
	bool failed = false, by_actor = false;
};

// Unreal's picture settings for the whole world, in a component of our own that
// goes before all of the game's. Only a camera that brings its own goes before it.
class OwnPicture {
public:
	// The names of FPostProcessSettings. Returns a State.
	const char *Set(UeEngine &engine, uint64_t now, std::string_view field, double value);
	const char *Set(UeEngine &engine, uint64_t now, std::string_view field, const UeColor &value); // also of a vector of four
	void Unset(UeEngine &engine, std::string_view field);
	bool Any() const { return !fields.empty(); }
	void *Component(UeEngine &engine) const { return thing.Now(engine); }
	// The game's own settings with a priority go before it.
	bool IsBelow() const { return thing.ByActor(); }
	void Remove(UeEngine &engine);
	// All of them without a call, for when none may be made any more.
	void Silence(UeEngine &engine);
	void Forget(UeEngine &engine) { thing.Forget(engine); }

private:
	const char *Put(UeEngine &engine, uint64_t now, std::string_view field, const void *bytes, int32_t size);

	OwnThing thing;
	std::vector<std::string> fields;
};

// FTransform of Unreal 4: rotation, place and size with three floats in four.
struct alignas(16) Transform {
	float rotation[4] = {0, 0, 0, 1}, place[4] = {}, size[4] = {1, 1, 1, 0};
};

}
