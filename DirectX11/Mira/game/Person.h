#pragma once

// What a character of the game is made of, and copies of one that only this
// computer knows: plain actors with meshes, without collision, physics, a
// controller or anything of the game's own on them.

#include "Held.h"

namespace Mira::Game {

// First one way, then the other.
Transform Then(const Transform &first, const Transform &second);
Transform Inverse(const Transform &t);
// The turn around the vertical axis that a rotation of Unreal has, in degrees.
Transform Facing(double yaw);

// One skinned mesh of a character.
struct Piece {
	std::string name;             // of the component
	UeWeakObjectHandle from;      // the component it is like, none where only the mesh is known
	UeWeakObjectHandle mesh;
	// In place of those that the mesh brings along, which a hole stands for.
	std::vector<UeWeakObjectHandle> materials;
	int on = -1;                  // the piece it hangs on. The body comes first and hangs on none
	UeFName socket;
	Transform place;              // from there

	// Made of the same mesh in the same place, whatever it is painted with.
	bool Like(const Piece &other) const;
};

struct Person {
	UeWeakObjectHandle actor;     // none where only a mesh is known
	std::vector<Piece> pieces;
	std::vector<std::string> left; // what hangs on it and is no part of it: weapons, effects
	Transform stance;             // of the body, for an actor that looks along X
	uint64_t mark = 0;            // another one after it changed clothes

	bool Like(const Person &other) const;
};

// The name of a thing that a character carries or that is shown around it, such
// as a weapon or an effect.
bool IsCarried(std::string_view name);
// The skinned mesh that the others hang on. Null for an actor without one.
void *BodyOf(UeEngine &engine, void *actor);
// The component whose bones one shows: itself, or the one it follows.
void *LeaderOf(UeEngine &engine, void *component);
bool IsShown(UeEngine &engine, void *component);
bool IsSeen(UeEngine &engine, void *component); // and its actor
// Changes when any piece does, or its materials. Reads memory only.
uint64_t MarkOf(UeEngine &engine, void *actor);
// `worn`: with the materials it has now, which are shared, so what the game does
// to them shows on both. Else with those of the meshes.
Person Study(UeEngine &engine, void *actor, bool worn);
Person FromMesh(UeEngine &engine, void *mesh);

// Names of numbers and switches of a component that differ from what its class
// has and are not taken along.
std::vector<std::string> Peculiar(UeEngine &engine, void *component);

class Copy {
public:
	enum class Step : uint8_t { More, Done, Refused };
	// The engine has what it takes. Nothing while its classes are being looked for.
	static std::optional<bool> Possible(UeEngine &engine);

	// A part of the work, a fraction of a millisecond as a rule. Hidden until Show.
	Step Build(UeEngine &engine, const Person &person);
	bool Any() const { return !actors.empty(); }
	bool Done() const { return done; }
	// Something took it away.
	bool Broken(UeEngine &engine) const;
	void Dress(UeEngine &engine, const Person &person);
	// The bones of somebody else for a piece, or its own again with null.
	bool Follow(UeEngine &engine, size_t piece, void *leader);
	void *Part(UeEngine &engine, size_t index) const { return index < pieces.size() ? engine.Alive(pieces[index]) : nullptr; }
	size_t Size() const { return pieces.size(); }
	bool Stand(UeEngine &engine, const Transform &at);
	void Show(UeEngine &engine, bool shown);
	bool Shown() const { return shown; }
	void ShowPiece(UeEngine &engine, size_t index, bool shown);
	bool IsMine(const void *actor) const;

	// Takes all of it out of the world.
	void Remove(UeEngine &engine);
	// For when nothing may be called any more.
	void Drop() { *this = {}; }

private:
	void *NewActor(UeEngine &engine, void *cls);
	bool Prepare(UeEngine &engine, void *component, const Piece &like);

	std::vector<UeWeakObjectHandle> actors, pieces;
	std::vector<bool> hidden;
	bool done = false, shown = false;
};

}
