// Fewer of the effects that hang on the player's own character, and of those
// that decorate the scenery. Nothing else is ever hidden: an effect that could
// tell of an attack, an area or an enemy stays, whoever it hangs on, and so does
// everything that stands in the world without belonging to its decoration.

#include "Features.h"
#include "Find.h"
#include "Held.h"
#include "Words.h"

#include <algorithm>

namespace Mira::Game {
namespace {

// One number for a name that is the same in every run.
uint32_t Hash(std::string_view text)
{
	uint32_t h = 2166136261u;
	for (const char c : text)
		h = (h ^ uint8_t(c >= 'A' && c <= 'Z' ? c + 32 : c)) * 16777619u;
	return h ^ h >> 15;
}

// Not hidden on the player either, as they can tell something.
bool TellsSomething(const Words &words)
{
	if (IsCombat(words)) {
		// What a hero does is a skill, and that alone says nothing about others.
		for (const auto part : {"battle", "combat", "fight", "enemy", "enemies", "monster", "boss", "warning", "danger", "buff", "weakness"})
			if (words.Holds(part))
				return true;
		if (words.HasAny({"lock", "target", "aim", "mst", "mon", "warn", "alert", "alarm", "indicator", "range", "telegraph", "hp", "shield"}))
			return true;
	}
	return words.HasAny({"tip", "tips", "hint", "mark", "marker", "area", "guide", "trace", "interact", "interaction", "quest", "mission", "ui"});
}

bool IsDecoration(const Words &words)
{
	return !IsCombat(words) && !TellsSomething(words) &&
		!words.HasAny({"collect", "collection", "pickup", "drop", "chest", "box", "treasure", "puzzle", "gameplay", "trap", "mechanism", "switch", "role", "character", "npc", "player", "teleport"}) &&
		words.HasAny({"scene", "scenes", "environment", "env", "environments", "decoration", "decorate", "deco", "nature", "ambient", "atmosphere", "landscape", "foliage"});
}

class Effects final : public Look {
	// What was found out about a component. Games use one again for another effect.
	struct One {
		UeWeakObjectHandle component;
		bool effect = true;
		void *asset = nullptr;
		bool may = false;     // be hidden, by its name
		uint32_t hash = 0;
		bool ours = false;    // it is hidden, by us
		uint32_t met = 0;     // when it was last on the character
	};
	using Ones = std::unordered_map<void *, One>;
	Ones own, scenery;
	Sweep placed{{"niagaraactor", "emitter"}};
	std::vector<void *> round; // the components of the scenery that are still to be looked at
	uint64_t scenery_due = 0;
	uint64_t all_due = 0;
	uint32_t round_of_own = 0;
	bool refused = false;

	static bool Runs(UeEngine &engine, void *component)
	{
		bool active = true;
		return !engine.GetFlag(component, "bIsActive", active) || active;
	}

	One &Know(UeEngine &engine, void *component, Ones &list, bool decoration)
	{
		One &one = list[component];
		if (engine.Alive(one.component) != component) {
			one = {engine.Weak(component)};
			one.effect = decoration || engine.IsA(component, NewEffectClass) || engine.IsA(component, OldEffectClass);
			one.asset = component; // of nothing yet
		}
		if (!one.effect)
			return one;
		void *asset = engine.GetObject(component, "Asset");
		if (!asset)
			asset = engine.GetObject(component, "Template");
		if (one.asset != asset) {
			const std::string path = engine.PathOf(asset);
			const Words words(path);
			one.asset = asset;
			one.may = !path.empty() && (decoration ? IsDecoration(words) : !TellsSomething(words));
			one.hash = Hash(path);
		}
		return one;
	}
	// The same ones stay out whenever they come, and only while they run: a game
	// keeps those that ended for the next effect, whatever that is.
	static bool IsOut(UeEngine &engine, void *component, const One &one, double percent)
	{
		return one.effect && one.may && one.hash % 1000 >= percent * 10 && Runs(engine, component);
	}

	void Hide(UeEngine &engine, void *component, One &one, bool hide, bool calls = true)
	{
		bool hidden = false;
		if ((!hide && !one.ours) || !engine.GetFlag(component, "bHiddenInGame", hidden))
			return;
		// What is hidden and not by us stays the game's own doing.
		if (hidden != hide && (calls ? !engine.Call(component, "SetHiddenInGame").Set("NewHidden", hide).Set("bPropagateToChildren", false).Run() : !engine.PutFlag(component, "bHiddenInGame", hide)))
			refused = true;
		else if (hidden != hide || !hide)
			one.ours = hide;
	}
	void ShowAll(UeEngine &engine, Ones &list, bool calls = true)
	{
		for (auto &[component, one] : list)
			if (one.ours && engine.Alive(one.component) == component)
				Hide(engine, component, one, false, calls);
		list.clear();
	}

	void Character(UeEngine &engine, uint64_t now, Item &item)
	{
		void *const character = engine.Character();
		item.state = refused ? State::Unsupported : character ? State::Held : State::Waiting;
		const bool all = now >= all_due;
		if (all)
			all_due = now + 250;
		++round_of_own;
		for (void *const component : character ? ComponentsBelow(engine, character) : std::vector<void *>{}) {
			// What is hidden and what is new are looked at every time, the others now and then.
			const auto known = own.find(component);
			if (!all && known != own.end() && !known->second.ours) {
				known->second.met = round_of_own;
				continue;
			}
			One &one = Know(engine, component, own, false);
			one.met = round_of_own;
			Hide(engine, component, one, IsOut(engine, component, one, item.Or(100)));
		}
		// Those that hang elsewhere by now, or nowhere.
		for (auto at = own.begin(); at != own.end();) {
			if (at->second.met == round_of_own) {
				++at;
				continue;
			}
			if (at->second.ours && engine.Alive(at->second.component) == at->first)
				Hide(engine, at->first, at->second, false);
			at = own.erase(at);
		}
	}

	void Scenery(UeEngine &engine, const Scene &scene, Item &item)
	{
		item.state = refused ? State::Unsupported : placed.Complete() ? State::Held : State::Waiting;
		if (round.empty() && scene.now >= scenery_due) {
			scenery_due = scene.now + 2000;
			for (size_t which = 0; which < 2; ++which)
				for (void *const actor : placed.Of(engine, which))
					round.push_back(actor);
			std::erase_if(scenery, [&](const auto &one) { return engine.Alive(one.second.component) != one.first; });
		}
		for (; !round.empty() && !scene.slice.Used(); round.pop_back()) {
			void *const actor = round.back();
			void *const component = engine.IsAlive(actor) ? engine.GetObject(actor, engine.IsA(actor, "Emitter") ? "ParticleSystemComponent" : "NiagaraComponent") : nullptr;
			if (!component)
				continue;
			One &one = Know(engine, component, scenery, true);
			Hide(engine, component, one, IsOut(engine, component, one, item.Or(100)));
		}
		scene.more |= !round.empty();
	}

public:
	Effects() : Look("effects", {{"own", "off", 0, 100}, {"scenery", "off", 0, 100}}) {}

	// Short, as a component can be taken for something else the moment it is done.
	uint32_t Pace() const override { return items[0].set ? 33 : 500; }
	void Changed() override { scenery_due = all_due = 0; round.clear(); refused = false; }

	void Act(UeEngine &engine, const Scene &scene) override
	{
		if (Item &item = At("own"); item.set)
			Character(engine, scene.now, item);
		else if (!own.empty())
			ShowAll(engine, own);
		if (Item &item = At("scenery"); item.set) {
			placed.Step(engine, scene, 30000);
			Scenery(engine, scene, item);
		} else if (!scenery.empty()) {
			ShowAll(engine, scenery);
		}
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		ShowAll(engine, own, calls);
		ShowAll(engine, scenery, calls);
		round.clear();
	}

	void Forget(UeEngine &engine) override
	{
		for (Ones *const list : {&own, &scenery})
			std::erase_if(*list, [&](const auto &one) { return engine.Alive(one.second.component) != one.first; });
		round.clear();
		placed.Forget();
		scenery_due = 0;
	}

	bool Survey(UeEngine &engine, const Scene &scene) override
	{
		if (!placed.Complete() && !placed.Step(engine, scene, 30000))
			return false;
		NoteFunction("NiagaraComponent", "SetHiddenInGame");
		NoteFunction("ParticleSystemComponent", "SetHiddenInGame");
		Note("NiagaraActor in the world", !placed.Of(engine, 0).empty());
		Note("Emitter in the world", !placed.Of(engine, 1).empty());
		return true;
	}

	std::optional<bool> Usable(UeEngine &engine, const Item &) override
	{
		return engine.Class("NiagaraComponent") || engine.Class("ParticleSystemComponent") ? std::optional(true) : std::nullopt;
	}

	void More(UeEngine &, JsonWriter &out) override
	{
		const auto count = [](const Ones &list, auto passes) { return std::count_if(list.begin(), list.end(), [&](const auto &one) { return passes(one.second); }); };
		const auto hidden = [](const One &one) { return one.ours; };
		const auto stays = [](const One &one) { return one.effect && !one.may; };
		out.field("own_seen", count(own, [](const One &one) { return one.effect; })).field("own_hidden", count(own, hidden)).field("own_kept", count(own, stays)); // as their names could tell of something
		out.field("scenery_seen", scenery.size()).field("scenery_hidden", count(scenery, hidden)).field("scenery_kept", count(scenery, stays));
	}
};

}

std::unique_ptr<Look> MakeEffects() { return std::make_unique<Effects>(); }

}
