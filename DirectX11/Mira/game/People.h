#pragma once

// Who can be asked to stand beside the player: characters that are in the world
// or loaded, and those that the game's files list. Names are the game's own.

#include "Find.h"
#include "Person.h"
#include "Registry.h"

#include <functional>
#include <unordered_set>

namespace Mira::Game {

struct Candidate {
	std::string id;       // one word, the same in every run
	std::string name, path;
	const char *source;   // "player", "team", "scene", "loaded" or "files"
	UeWeakObjectHandle actor, mesh;
};

// The folder that a mesh of a character shares with those of other ones, such as
// "/Game/Character/Role" for "/Game/Character/Role/Anna/Model/Anna.Anna".
std::string FolderOf(std::string_view mesh_path);

class People {
public:
	// Goes on with looking, and begins again when that is some seconds ago. True
	// once everybody was looked at. `mine` are actors that are copies.
	bool Step(UeEngine &engine, const Scene &scene, const Person &player, const std::function<bool(const void *)> &mine);
	const std::vector<Candidate> &All() const { return known; }
	// By its id, or by its name or path in any case.
	const Candidate *Find(std::string_view who) const;
	bool Complete() const { return complete; }
	// Lets the next answer wait for a new look when the last one is old.
	void Renew(uint64_t now) { complete = complete && now < done_at + 10000; }
	// Nobody wants to know any more. Objects of some kinds are only looked for meanwhile.
	void Rest() { sweep.reset(); building = false; }
	void Forget();

	// Whether a skinned mesh has the bones of a person, as the player's character
	// names them. Nothing while those are not known.
	std::optional<bool> IsPerson(UeEngine &engine, void *component) const;
	// Reads the names, in slices. True when it is done.
	bool LearnBones(UeEngine &engine, const Scene &scene, void *body);
	const std::vector<std::string> &Bones() const { return bones; }

	// What somebody does who does nothing: an animation for this skeleton. Null
	// while it is being looked for, and when there is none, which `none` says.
	void *Idle(UeEngine &engine, const Scene &scene, void *mesh, bool &none);

	Registry files;
	size_t Listed() const { return listed.size(); } // meshes of characters in the game's files
	const std::string &Folder() const { return folder; }

private:
	void Consider(UeEngine &engine, void *component, const Person &player, const std::function<bool(const void *)> &mine);
	void Add(Candidate candidate);

	std::unique_ptr<Sweep> sweep, animations;
	std::vector<Candidate> known, next;
	std::unordered_set<std::string> taken;  // ids and paths in `next`
	std::vector<void *> components, meshes; // of the last sweep, and how far they were looked at
	std::unordered_set<const void *> worn;  // meshes that are a part of somebody
	size_t component_at = 0, mesh_at = 0, file_at = 0;
	uint64_t done_at = 0;
	bool building = false, complete = false;

	std::string folder;                     // whose files were asked for
	std::vector<Asset> listed;
	enum class List : uint8_t { Unknown, Reading, Sorting, Done } list = List::Unknown;
	size_t sorted = 0, kept = 0;

	std::vector<std::string> bones;
	uint8_t has = 0;                        // which parts of a body they are of, a bit each
	int bone_at = 0;
	bool bones_known = false;
	UeWeakObjectHandle bones_of;

	struct Search {
		UeWeakObjectHandle skeleton, animation;
		enum class Step : uint8_t { Loaded, Ask, Read, Load, None } step = Step::Loaded;
		size_t at = 0;
		int up = 0;
		uint64_t asked = 0;     // when somebody last wanted it
		std::string folder;
		std::vector<std::pair<int, std::string>> tries; // the best first
		std::vector<Asset> files;
	};
	std::vector<Search> searches;
	std::vector<void *> playable;
	const void *playable_for = nullptr;
};

}
