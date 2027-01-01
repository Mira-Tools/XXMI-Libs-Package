#pragma once

// Finding things in the world by what they are.

#include "Look.h"

namespace Mira::Game {

// All objects of some classes. Objects of classes made from them count too,
// default objects and templates do not. The game has hundreds of thousands of
// objects, so all sweeps share one pass over them, and that goes in slices.
class Sweep {
public:
	// In lower case, without the prefix.
	explicit Sweep(std::vector<std::string> classes);
	~Sweep();
	Sweep(const Sweep &) = delete;
	Sweep &operator=(const Sweep &) = delete;

	// Goes on with the pass, or begins one when the last is older than `every`
	// milliseconds. True when there is something new.
	bool Step(UeEngine &engine, const Scene &scene, uint64_t every);
	// Those of the last whole pass that are still there.
	std::vector<void *> Of(UeEngine &engine, size_t which) const;
	bool Complete() const { return complete; }
	void Forget();

private:
	friend class Census;
	const std::vector<std::string> classes;
	std::vector<std::vector<UeWeakObjectHandle>> passing, known;
	uint64_t due = 0;
	bool fresh = false, complete = false;
};

// Goes through the classes, structures and enumerations of the game in slices.
class TypeWalk {
	size_t next = 0;
public:
	// Names of types. True when all have been seen.
	bool Step(UeEngine &engine, const Scene &scene, const std::function<void(const std::string &name, void *type)> &visit);
};
// A class with its functions and properties, as a line for the report.
std::string DescribeType(UeEngine &engine, void *type);

// Every component below the actor's root and below what is attached to it, the
// root first.
std::vector<void *> ComponentsBelow(UeEngine &engine, void *actor, size_t most = 1024);
// The actor that a component is on.
void *OwnerOf(UeEngine &engine, void *component);
// The camera that the player looks through now, if its actor has one.
class Eye {
	UeWeakObjectHandle target, camera;
	uint64_t again = 0;
public:
	void *Camera(UeEngine &engine, uint64_t now);
};

// An FString that an object keeps.
std::string TextIn(UeEngine &engine, void *object, std::string_view property);
std::string TextOf(const Unreal::UeFString &text);

// The properties of this kind, such as "FloatProperty", that a class or
// structure and its parents declare. Empty while it is not found yet.
std::vector<std::string> Fields(UeEngine &engine, std::string_view type, std::string_view kind);
// The entries of an array of structures that begin with their name, and one
// number of each: {"ScalarParameters", "CollectionScalarParameter", "DefaultValue"}.
struct NamedNumber { std::string name; double number; };
std::vector<NamedNumber> NumbersIn(UeEngine &engine, void *object, std::string_view array, std::string_view structure, std::string_view number);
// Effects are of Niagara or the older Cascade. Lower-case class names for a Sweep:
inline constexpr const char *EffectClass = "fxsystemcomponent", *OldEffectClass = "particlesystemcomponent", *NewEffectClass = "niagaracomponent";
// The path of what an effect component plays.
std::string EffectOf(UeEngine &engine, void *component);

}
