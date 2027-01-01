#include "People.h"

#include "Words.h"

#include "../unreal/Bridge.h"

#include <algorithm>

namespace Mira::Game {
namespace {

constexpr uint64_t Every = 5000;

std::string Low(std::string_view text) { return Unreal::Lower(text); }

// Which part of a body a bone is, as a bit. Helpers of it have more words.
uint8_t PartOf(const std::string &name)
{
	const Words words(name);
	if (words.HasAny({"twist", "ik", "weapon", "prop", "socket", "helper", "finger", "toe", "end", "nub", "hair", "ear", "eye"}))
		return 0;
	return words.Has("head") ? 1 : words.HasAny({"pelvis", "hips", "hip"}) ? 2 : words.Has("hand") ? 4 : words.Has("foot") ? 8 : 0;
}

// The lower the better, negative for an animation that is something else.
int RankOf(const std::string &name)
{
	const Words words(name);
	if (IsCombat(words) || words.HasAny({"start", "begin", "end", "stop", "turn", "walk", "run", "sprint", "jump", "fall", "land", "swim", "climb", "fly", "glide", "sit", "sleep", "add", "additive", "face",
		"facial", "mouth", "eye", "lip", "hand", "look at", "look", "trans", "transition", "blend", "pose", "ui", "show"}))
		return -1;
	const int kind = words.HasAny({"idle", "stand by", "standby"}) ? 0 : words.Has("stand") ? 1 : words.HasAny({"wait", "breath", "breathe", "rest"}) ? 2 : -1;
	return kind < 0 ? -1 : kind * 1000 + int(name.size());
}

bool Plays(UeEngine &engine, void *animation, void *skeleton)
{
	float length = 0;
	uint8_t additive = 0;
	return animation && engine.IsA(animation, "AnimSequence") && engine.GetObject(animation, "Skeleton") == skeleton && (!engine.Get(animation, "AdditiveAnimType", additive) || !additive) &&
		engine.Get(animation, "SequenceLength", length) && length > .5f;
}

}

std::string FolderOf(std::string_view path)
{
	// The package is the last part.
	path = path.substr(0, path.rfind('/') == path.npos ? 0 : path.rfind('/'));
	size_t named = 0, like = 0;
	for (size_t at = 1; at < path.size();) {
		const size_t end = std::min(path.find('/', at), path.size());
		const std::string part = Low(path.substr(at, end - at));
		for (const std::string_view word : {"role", "roles", "character", "characters", "hero", "heroes", "player", "players", "avatar", "avatars"}) {
			if (part == word)
				named = end;
			else if (!like && Words(path.substr(at, end - at)).Has(word))
				like = end;
		}
		at = end + 1;
	}
	if (!named)
		named = like;
	if (!named && path.rfind('/') != path.npos) // the one above its own
		named = path.rfind('/');
	return std::string(path.substr(0, named ? named : path.size()));
}

void People::Forget()
{
	Rest();
	animations.reset();
	known.clear();
	next.clear();
	components.clear();
	meshes.clear();
	playable.clear();
	building = complete = false;
	searches.clear();
	bones_of = {};
}

const Candidate *People::Find(std::string_view who) const
{
	const std::string wanted = Low(who);
	for (const auto &one : known)
		if (one.id == wanted || (one.path.size() == wanted.size() && !_stricmp(one.path.c_str(), wanted.c_str())))
			return &one;
	return nullptr;
}

void People::Add(Candidate candidate)
{
	const std::string path = Low(candidate.path);
	if (next.size() >= 20000 || !taken.insert(path).second)
		return;
	candidate.id = Low(candidate.name);
	if (!taken.insert(candidate.id).second)
		candidate.id = path;
	next.push_back(std::move(candidate));
}

bool People::LearnBones(UeEngine &engine, const Scene &scene, void *body)
{
	if (engine.Alive(bones_of) != body) {
		bones_of = engine.Weak(body);
		bone_at = 0;
		has = 0;
		bones_known = false;
		bones.clear();
	}
	if (bones_known || !body)
		return bones_known;
	UeCall count = engine.Call(body, "GetNumBones");
	const int many = count.Run() ? std::min(int(count.Number()), 2048) : 0;
	for (; bone_at < many && !scene.slice.Used(); ++bone_at) {
		UeCall call = engine.Call(body, "GetBoneName");
		if (!call.Set("BoneIndex", bone_at).Run())
			continue;
		const std::string name = engine.Text(call.Name());
		const uint8_t part = PartOf(name);
		if (part && std::count_if(bones.begin(), bones.end(), [&](const std::string &one) { return PartOf(one) == part; }) < 2) {
			bones.push_back(name);
			has |= part;
		}
	}
	if (bone_at < many) {
		scene.more = true;
		return false;
	}
	return bones_known = true;
}

std::optional<bool> People::IsPerson(UeEngine &engine, void *component) const
{
	if (!bones_known)
		return {};
	// Names that say nothing about a body say nothing about anybody else either.
	if (has != 15)
		return engine.IsA(OwnerOf(engine, component), "Character");
	for (const auto &bone : bones) {
		UeCall call = engine.Call(component, "GetBoneIndex");
		if (!call.Set("BoneName", std::string_view(bone)).Run() || call.Number() < 0)
			return false;
	}
	return true;
}

void People::Consider(UeEngine &engine, void *component, const Person &player, const std::function<bool(const void *)> &mine)
{
	void *const actor = engine.IsAlive(component) ? OwnerOf(engine, component) : nullptr;
	void *const mesh = actor && !mine(actor) ? engine.GetObject(component, "SkeletalMesh") : nullptr;
	if (!mesh)
		return;
	if (BodyOf(engine, actor) != component) {
		worn.insert(mesh);
		return;
	}
	const std::string path = engine.PathOf(mesh);
	// Nothing that is fought is told or shown.
	if (IsCombat(Words(path)) || IsCombat(Words(engine.ClassOf(actor))) || IsCarried(engine.NameOf(mesh)))
		return;
	bool hidden = false;
	engine.GetFlag(actor, "bHidden", hidden);
	UeCall seen = engine.Call(actor, "WasRecentlyRendered");
	const bool visible = !hidden && IsShown(engine, component) && (!seen.Set("Tolerance", 1.0).Run() || seen.Flag());
	// The others of the team wait somewhere without being seen.
	const bool own = actor == engine.Alive(player.actor);
	const bool team = !visible && engine.IsA(actor, "Pawn") && Low(path).starts_with(Low(FolderOf(engine.PathOf(engine.Alive(player.pieces[0].mesh)))));
	if (own || ((visible || team) && IsPerson(engine, component).value_or(false)))
		Add({{}, engine.NameOf(mesh), path, own ? "player" : team ? "team" : "scene", engine.Weak(actor), engine.Weak(mesh)});
}

bool People::Step(UeEngine &engine, const Scene &scene, const Person &player, const std::function<bool(const void *)> &mine)
{
	void *const own = player.pieces.empty() ? nullptr : engine.Alive(player.pieces[0].mesh);
	void *const body = player.pieces.empty() ? nullptr : engine.Alive(player.pieces[0].from);
	if (!own || !LearnBones(engine, scene, body))
		return complete;

	if (list == List::Unknown) {
		const auto is = files.Look(engine);
		if (is == Registry::Is::Searching)
			return complete;
		folder = FolderOf(engine.PathOf(own));
		// Once in a session: it is a list of its own each time.
		list = is == Registry::Is::There && files.Ask(engine, "SkeletalMesh", folder) ? List::Reading : List::Done;
		if (is == Registry::Is::There)
			return complete; // that was enough for one frame
	}
	if (list == List::Reading) {
		if (!files.Read(engine, scene, listed))
			return complete;
		list = List::Sorting;
		sorted = kept = 0;
	}
	if (list == List::Sorting) {
		for (; sorted < listed.size(); ++sorted) {
			if (scene.slice.Used()) {
				scene.more = true;
				return complete;
			}
			const Asset &one = listed[sorted];
			if (!IsCombat(Words(one.path)) && !IsCarried(one.name) && !Words(one.name).HasAny({"shadow", "proxy", "physics", "lod", "low"}))
				std::swap(listed[kept++], listed[sorted]);
		}
		listed.resize(kept);
		list = List::Done;
	}

	if (!building) {
		if (!sweep)
			sweep = std::make_unique<Sweep>(std::vector<std::string>{"skeletalmeshcomponent", "skeletalmesh"});
		if (!sweep->Step(engine, scene, Every))
			return complete;
		building = true;
		component_at = mesh_at = file_at = 0;
		components = sweep->Of(engine, 0);
		meshes = sweep->Of(engine, 1);
		next.clear();
		taken.clear();
		worn.clear();
	}
	while (!scene.slice.Used()) {
		if (component_at < components.size()) {
			Consider(engine, components[component_at++], player, mine);
		} else if (mesh_at < meshes.size()) {
			void *const mesh = meshes[mesh_at++];
			if (mesh == own || worn.contains(mesh) || !engine.IsA(mesh, "SkeletalMesh"))
				continue;
			const std::string path = engine.PathOf(mesh), name = engine.NameOf(mesh);
			if (path.size() > folder.size() && path[folder.size()] == '/' && path.starts_with(folder) && !IsCombat(Words(path)) && !IsCarried(name))
				Add({{}, name, path, "loaded", {}, engine.Weak(mesh)});
		} else if (file_at < listed.size()) {
			const Asset &file = listed[file_at++];
			Add({{}, file.name, file.path, "files", {}, {}});
		} else {
			building = false;
			known.swap(next);
			next.clear();
			components.clear();
			meshes.clear();
			done_at = scene.now;
			return complete = true;
		}
	}
	scene.more = true;
	return complete;
}

void *People::Idle(UeEngine &engine, const Scene &scene, void *mesh, bool &none)
{
	none = false;
	void *const skeleton = engine.GetObject(mesh, "Skeleton");
	if (!skeleton) {
		none = true;
		return nullptr;
	}
	auto rest = std::find_if(searches.begin(), searches.end(), [&](const Search &one) { return engine.Alive(one.skeleton) == skeleton; });
	if (rest == searches.end()) {
		rest = searches.emplace(searches.end());
		rest->skeleton = engine.Weak(skeleton);
	}
	if (void *const known = engine.Alive(rest->animation))
		return known;
	// One after the other, of those that are still wanted.
	rest->asked = scene.now;
	if (std::any_of(searches.begin(), rest, [&](const Search &one) { return one.step != Search::Step::None && one.asked + 1000 > scene.now && !engine.Alive(one.animation); }))
		return nullptr;
	const auto take = [&](const std::string &name, std::string what) {
		if (const int rank = RankOf(name); rank >= 0) {
			rest->tries.emplace_back(rank, std::move(what));
			std::sort(rest->tries.begin(), rest->tries.end());
			rest->tries.resize(std::min<size_t>(rest->tries.size(), 4));
		}
	};
	const std::string path = engine.PathOf(mesh);
	using Step = Search::Step;
	switch (rest->step) {
	case Step::Loaded: {
		// Those that are there already, which most of a character's are while it is in the world.
		if (playable.empty() || playable_for != skeleton) {
			if (!animations)
				animations = std::make_unique<Sweep>(std::vector<std::string>{"animsequence"});
			if (!animations->Step(engine, scene, Every))
				return nullptr;
			playable = animations->Of(engine, 0);
			animations.reset();
			playable_for = skeleton;
			rest->at = 0;
		}
		for (; rest->at < playable.size() && !scene.slice.Used(); ++rest->at)
			if (void *const one = playable[rest->at]; engine.IsAlive(one) && engine.GetObject(one, "Skeleton") == skeleton && Plays(engine, one, skeleton))
				take(engine.NameOf(one), engine.PathOf(one));
		if (rest->at < playable.size()) {
			scene.more = true;
			return nullptr;
		}
		playable.clear();
		rest->step = rest->tries.empty() ? Step::Ask : Step::Load;
		break;
	}
	case Step::Ask: {
		const auto is = files.Look(engine);
		if (is == Registry::Is::Searching)
			return nullptr;
		// Beside her mesh, but not in the folder that is everybody's.
		const size_t shared = FolderOf(path).size();
		std::string above = path.substr(0, path.rfind('/'));
		++rest->up;
		for (int i = 0; i < rest->up && above.rfind('/') != above.npos && above.rfind('/') > shared; ++i)
			above.resize(above.rfind('/'));
		rest->step = is == Registry::Is::There && rest->up < 3 && above.size() > shared && above != rest->folder && files.Ask(engine, "AnimSequence", above) ? Step::Read : Step::None;
		rest->folder = above;
		rest->files.clear();
		rest->at = 0;
		break;
	}
	case Step::Read:
		if (!files.Read(engine, scene, rest->files))
			return nullptr;
		for (; rest->at < rest->files.size(); ++rest->at) {
			if (scene.slice.Used()) {
				scene.more = true;
				return nullptr;
			}
			take(rest->files[rest->at].name, rest->files[rest->at].path);
		}
		rest->files.clear();
		rest->at = 0;
		rest->step = rest->tries.empty() ? Step::Ask : Step::Load;
		break;
	case Step::Load: {
		if (rest->tries.empty()) {
			rest->step = Step::Ask;
			return nullptr;
		}
		bool failed = false;
		void *const animation = engine.LoadQuietly(rest->tries.front().second, &failed);
		if (animation && Plays(engine, animation, skeleton)) {
			rest->animation = engine.Weak(animation);
			rest->step = Step::Loaded; // from the start, should it ever be gone
			rest->tries.clear();
			rest->up = 0;
			return animation;
		}
		if (animation || failed)
			rest->tries.erase(rest->tries.begin());
		break;
	}
	case Step::None:
		none = true;
		break;
	}
	if (rest->step != Step::None)
		scene.more = true;
	return nullptr;
}

}
