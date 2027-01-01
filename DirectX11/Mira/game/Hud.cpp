// The interface in pieces. Nobody knows the names this game gave its pieces, so
// they are listed, sorted into groups by the words in their names, and the
// player can say otherwise for each of them. What belongs to a fight, such as
// health, stamina and the time until a skill is ready, has no switch of its own.
//
// Two kinds of interface are understood: Unreal's own widgets (UMG), and items
// that stand in the world on a canvas, as the LGUI plugin has them.

#include "Features.h"
#include "Find.h"
#include "Held.h"
#include "Words.h"

#include <algorithm>
#include <set>

namespace Mira::Game {
namespace {

struct Group {
	const char *id;
	std::initializer_list<std::string_view> words;
};
const Group Groups[] = {
	// Before anything else, as it is about a fight and may go all the same.
	{"damage", {"damage text", "damage number", "damage numbers", "damage num", "damage pop", "damage view", "damage float", "damage tip", "damage item", "damage ui", "damage",
		"float text", "floating text", "hit number", "hit text", "number pop", "pop number"}},
	{"minimap", {"mini map", "small map", "radar", "compass"}},
	{"quests", {"quest", "quests", "mission", "missions", "task track", "task tracking", "task tracker", "task guide", "track", "tracker", "tracking", "objective", "objectives"}},
	{"chat", {"chat", "chatting", "chat room"}},
	{"team", {"formation", "team", "party", "role head", "role heads", "role list", "role state", "role bar", "head list", "hero list", "character list", "character bar"}},
	{"hints", {"tip", "tips", "hint", "hints", "notice", "toast", "prompt", "key tip", "key tips", "remind", "reminder"}},
};

const char *GroupOf(const Words &words)
{
	for (const Group &group : Groups)
		if (words.HasAny(group.words))
			return &group == Groups || !IsCombat(words) ? group.id : nullptr;
	return nullptr;
}

// The player needs these in a fight, so whatever holds one is not hidden either.
// A map may well show enemies.
bool IsVital(const Words &words)
{
	return words.Holds("stamina") || words.Holds("skill") || words.Holds("cooldown") || words.Holds("health") ||
		words.HasAny({"hp", "blood", "strength", "endurance", "cd", "ultimate", "energy", "tough", "toughness", "boss"});
}

// Seen even when everything is hidden.
bool AlwaysStays(const Words &words)
{
	return words.HasAny({"loading", "login", "dialog", "dialogue", "plot", "story", "subtitle", "subtitles", "cutscene", "cg", "video", "movie", "message box", "confirm", "popup",
		"reconnect", "network", "disconnect", "menu", "setting", "settings", "esc", "mouse", "cursor", "black screen", "fade"});
}

// As an id of a rule: lower case, one word.
std::string Plain(std::string_view text)
{
	std::string out;
	for (const char c : text)
		out += c >= 'A' && c <= 'Z' ? char(c + 32) : c == ' ' || c == '=' || c == ';' ? '_' : c;
	return out;
}

constexpr int Deepest = 5;
constexpr size_t MostParts = 400; // of one widget

class Hud final : public Look {
	struct Part {
		UeWeakObjectHandle object;
		std::string id, cls, name;
		const char *group = nullptr;
		int depth = 0, parent = -1;
		bool fight = false; // it is of a fight, or has something vital in it
		bool vital = false;
	};
	struct Branch {
		UeWeakObjectHandle top;
		bool world = false;      // items of a canvas
		bool there = true;
		uint64_t due = 0;        // when to look into it again
		std::vector<Part> parts, scanning;
		size_t next = 0;
	};
	std::vector<Branch> branches;
	std::map<std::string, double> rules; // id and opacity, negative for the game's own
	HeldOnes held{5, 3000};
	Sweep canvases{{"lguicanvas", "uicanvas"}};
	Unreal::UeTArray<void *> found{}; // the engine empties and fills the one it gets
	uint64_t due = 0;
	std::set<std::string> pieces;  // what was on the screen when `all` was asked for
	uint64_t knows_all_at = 0;
	bool all_before = false;
	bool lists = false, asks = false; // somebody asked for the widgets lately, and just now
	uint64_t asked = 0;
	bool looked = false;              // at all there is, in this map
	bool pointer = false;

	static std::vector<void *> Below(UeEngine &engine, void *object, bool world)
	{
		std::vector<void *> out;
		if (world) {
			for (void *const child : engine.GetObjects(object, "AttachChildren"))
				if (engine.IsA(child, "UIItem"))
					out.push_back(child);
		} else if (void *const tree = engine.GetObject(object, "WidgetTree")) {
			if (void *const root = engine.GetObject(tree, "RootWidget"))
				out.push_back(root);
		} else {
			for (void *const slot : engine.GetObjects(object, "Slots"))
				if (void *const content = engine.GetObject(slot, "Content"))
					out.push_back(content);
		}
		return out;
	}

	static Part Describe_(UeEngine &engine, void *object, bool world, const Part *parent, int index)
	{
		Part part;
		part.object = engine.Weak(object);
		part.cls = engine.ClassOf(object);
		if (world) {
			part.name = TextIn(engine, object, "displayName");
			if (part.name.empty())
				part.name = engine.NameOf(OwnerOf(engine, object));
		} else {
			part.name = engine.NameOf(object);
		}
		part.depth = parent ? parent->depth + 1 : 0;
		part.parent = index;
		// An instance of a widget at the top has a number that changes.
		const bool has_class = !world && (!parent || part.cls.ends_with("_C"));
		const std::string own = Plain(has_class ? part.cls : part.name);
		part.id = parent ? parent->id.substr(0, parent->id.find('|')) + "|" + (has_class ? own : Plain(part.name)) : own;
		const Words words(has_class && parent ? part.cls + " " + part.name : has_class ? part.cls : part.name);
		part.group = GroupOf(words);
		part.fight = IsCombat(words) && !part.group;
		part.vital = IsVital(words);
		return part;
	}

	// The widgets at the top of the screen, and the canvases.
	void Tops(UeEngine &engine, const Scene &scene)
	{
		canvases.Step(engine, scene, 20000);
		std::vector<std::pair<void *, bool>> tops;
		if (void *const cls = engine.Class("UserWidget")) {
			UeCall call = engine.Library("WidgetBlueprintLibrary", "GetAllWidgetsOfClass");
			if (call.Raw("FoundWidgets", &found, sizeof(found)).Set("WidgetClass", cls).Set("TopLevelOnly", true).Run()) {
				found = call.As<Unreal::UeTArray<void *>>("FoundWidgets");
				if (found.num > 0 && found.num <= found.max && found.num < 1024) {
					std::vector<void *> list(size_t(found.num));
					if (UeEngine::Copy(list.data(), found.data, list.size() * sizeof(void *)))
						for (void *const widget : list)
							if (engine.IsAlive(widget))
								tops.emplace_back(widget, false);
				}
			} else {
				found = {};
			}
		}
		for (size_t which = 0; which < 2; ++which)
			for (void *const canvas : canvases.Of(engine, which)) {
				void *const root = engine.GetObject(OwnerOf(engine, canvas), "RootComponent");
				if (root && engine.IsA(root, "UIItem") && std::none_of(tops.begin(), tops.end(), [&](const auto &top) { return top.first == root; }))
					tops.emplace_back(root, true);
			}
		for (Branch &branch : branches)
			branch.there = false;
		for (const auto &[top, world] : tops) {
			auto at = std::find_if(branches.begin(), branches.end(), [&, top = top](const Branch &branch) { return engine.Alive(branch.top) == top; });
			if (at == branches.end()) {
				branches.emplace_back();
				at = branches.end() - 1;
				at->top = engine.Weak(top);
				at->world = world;
			}
			at->there = true;
		}
		std::erase_if(branches, [&](const Branch &branch) { return !engine.Alive(branch.top); });
	}

	void Scan(UeEngine &engine, const Scene &scene)
	{
		for (Branch &branch : branches) {
			if (!branch.there || (branch.scanning.empty() && scene.now < branch.due))
				continue;
			if (branch.scanning.empty()) {
				branch.scanning.push_back(Describe_(engine, engine.Alive(branch.top), branch.world, nullptr, -1));
				branch.next = 0;
			}
			while (branch.next < branch.scanning.size()) {
				if (scene.slice.Used()) {
					scene.more = true;
					return;
				}
				const size_t at = branch.next++;
				void *const object = engine.Alive(branch.scanning[at].object);
				if (!object || branch.scanning[at].depth >= Deepest)
					continue;
				for (void *const child : Below(engine, object, branch.world))
					if (branch.scanning.size() < MostParts)
						branch.scanning.push_back(Describe_(engine, child, branch.world, &branch.scanning[at], int(at)));
			}
			// What holds something of a fight is part of it, but for the row of the team, which is asked for as a whole.
			for (size_t i = branch.scanning.size(); i--;)
				if (const Part &part = branch.scanning[i]; part.vital && part.parent >= 0)
					branch.scanning[size_t(part.parent)].vital = true;
			for (Part &part : branch.scanning)
				part.fight |= part.vital && !(part.group && (part.group == std::string_view("team") || part.group == std::string_view("damage")));
			branch.parts = std::move(branch.scanning);
			branch.scanning.clear();
			branch.due = scene.now + 4000;
		}
	}

	// What `all` covers piece by piece: whole widgets, and of a canvas, which
	// can hold everything there is, the items two levels down.
	static bool IsPiece(const Branch &branch, const Part &part)
	{
		if (!branch.world)
			return !part.depth;
		const size_t at = size_t(&part - branch.parts.data());
		return part.depth == 2 || (part.depth < 2 && std::none_of(branch.parts.begin(), branch.parts.end(), [&](const Part &other) { return other.parent == int(at); }));
	}
	// A menu may open without the pointer, for somebody with a controller. So
	// what was not there when all of it was hidden stays, unless its name says
	// that it belongs to what one sees while playing.
	bool IsHud(const Part &part) const
	{
		const Words words(part.cls + " " + part.name);
		return !AlwaysStays(words) && (pieces.contains(part.id) || part.group || part.fight || words.HasAny({"hud", "main view", "battle"}));
	}

	// In percent, negative for the game's own.
	double Wanted(const Part &part) const
	{
		if (const auto rule = rules.find(part.id); rule != rules.end())
			return part.fight ? -1 : rule->second;
		if (part.fight || !part.group)
			return -1;
		const auto item = std::find_if(items.begin(), items.end(), [&](const Item &one) { return one.id == std::string_view(part.group); });
		return item->set ? item->Or(100) : -1;
	}

	static Way Opacity(UeEngine &engine, void *object)
	{
		for (const auto &[get, set] : {std::pair("GetRenderOpacity", "SetRenderOpacity"), std::pair("GetAlpha", "SetAlpha")})
			if (engine.Call(object, get).Exists() && engine.Call(object, set).Exists())
				return {
					[get = get](UeEngine &engine, void *object, Numbers &out) {
						UeCall call = engine.Call(object, get);
						const bool ok = call.Run();
						out = From(call.Number());
						return ok;
					},
					[set = set](UeEngine &engine, void *object, const Numbers &value) { return SetBy(engine, object, set, value); },
				};
		return NumberWay("RenderOpacity", "SetRenderOpacity");
	}

	const char *Cover(UeEngine &engine, uint64_t now, void *object, double percent)
	{
		return held.Keep(engine, now, HeldOnes::Name(object, "opacity"), object, [&] { return Opacity(engine, object); },
			[&](const Numbers &own) { return From(own[0] * percent / 100); });
	}

	void Apply(UeEngine &engine, const Scene &scene)
	{
		std::vector<std::string> names;
		for (Item &item : items)
			if (item.set)
				item.state = State::Waiting;
		const Item &all = At("all");
		for (Branch &branch : branches) {
			void *const top = branch.there ? engine.Alive(branch.top) : nullptr;
			if (!top || branch.parts.empty())
				continue;
			std::vector<char> covered(branch.parts.size());
			if (all.set && scene.now < knows_all_at)
				for (const Part &part : branch.parts)
					if (IsPiece(branch, part))
						pieces.insert(part.id);
			for (size_t i = 0; i < branch.parts.size(); ++i) {
				const Part &part = branch.parts[i];
				covered[i] = part.parent >= 0 && covered[size_t(part.parent)];
				const double percent = covered[i] ? -1 : all.set && IsPiece(branch, part) && IsHud(part) ? all.Or(100) : Wanted(part);
				void *const object = percent >= 0 ? engine.Alive(part.object) : nullptr;
				if (!object)
					continue;
				covered[i] = true;
				const char *const state = Cover(engine, scene.now, object, percent);
				names.push_back(HeldOnes::Name(object, "opacity"));
				if (all.set && IsPiece(branch, part))
					At("all").state = Better(all.state, state);
				else if (Item *const item = part.group && !rules.contains(part.id) ? Find(part.group) : nullptr)
					item->state = Better(item->state, state);
			}
		}
		held.Keep(engine, [&](const std::string &name) { return std::find(names.begin(), names.end(), name) != names.end(); });
	}

public:
	Hud() : Look("hud", {
		{"all", "off", 0, 100}, {"minimap", "off", 0, 100}, {"quests", "off", 0, 100}, {"chat", "off", 0, 100}, {"team", "off", 0, 100}, {"hints", "off", 0, 100},
		{"damage", "off", 0, 100},
	}) {}

	uint32_t Pace() const override { return 100; }
	bool SetMore() const override { return lists || std::any_of(rules.begin(), rules.end(), [](const auto &rule) { return rule.second >= 0; }); }
	void Reset() override { rules.clear(); }
	std::shared_ptr<void> Keepsake() override { return std::make_shared<std::map<std::string, double>>(rules); }
	void Recall(const std::shared_ptr<void> &kept) override { rules = *std::static_pointer_cast<std::map<std::string, double>>(kept); }

	// "widget:wbp_map_c|frame = off", with what `game hud widgets` has as id.
	bool ReadMore(std::string_view id, std::string_view value) override
	{
		constexpr std::string_view before = "widget:";
		if (!id.starts_with(before) || id.size() == before.size() || rules.size() >= 200)
			return false;
		Item item{"", "off show", 0, 100};
		if (!item.Read(value))
			return false;
		const std::string name = Plain(id.substr(before.size()));
		// "game" takes the rule away, "show" keeps it out of its group.
		if (!item.set)
			rules.erase(name);
		else
			rules[name] = item.word == "show" ? -1 : item.Or(100);
		return true;
	}

	void Act(UeEngine &engine, const Scene &scene) override
	{
		if (std::exchange(asks, false))
			asked = scene.now;
		else if (lists && scene.now > asked + 15000)
			lists = false;
		if (const bool all = At("all").set; std::exchange(all_before, all) != all) {
			pieces.clear();
			knows_all_at = scene.now + 3000;
		}
		if (scene.now >= due) {
			due = scene.now + 500;
			Tops(engine, scene);
			looked = canvases.Complete();
		}
		Scan(engine, scene);
		// Nobody is to be left in a menu that cannot be seen.
		pointer = scene.pointer;
		if (pointer) {
			held.GiveBack(engine);
			for (Item &item : items)
				if (item.set)
					item.state = State::Waiting;
			return;
		}
		Apply(engine, scene);
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		if (calls)
			held.GiveBack(engine);
		else
			held.Forget(); // the widgets go down with the game
	}

	void Forget(UeEngine &engine) override
	{
		held.Prune(engine);
		canvases.Forget();
		branches.clear();
		looked = false;
		due = 0;
	}

	bool Survey(UeEngine &engine, const Scene &scene) override
	{
		if (!canvases.Complete() && !canvases.Step(engine, scene, 20000))
			return false;
		NoteFunction("WidgetBlueprintLibrary", "GetAllWidgetsOfClass");
		NoteFunction("UserWidget", "SetRenderOpacity");
		Note("LGUICanvas in the world", !canvases.Of(engine, 0).empty() || !canvases.Of(engine, 1).empty());
		NoteFunction("UIItem", "SetAlpha");
		return true;
	}

	std::optional<bool> Usable(UeEngine &engine, const Item &) override
	{
		return engine.Class("UserWidget") || engine.Class("UIItem") ? std::optional(true) : std::nullopt;
	}

	std::optional<Control::Error> Command(UeEngine &engine, std::span<const std::string> words, JsonWriter &out) override
	{
		if (words[0] != "widgets")
			return Control::Error::NotFound;
		uint32_t offset = 0;
		if (words.size() > 2 || (words.size() == 2 && !Control::whole(words[1], offset)))
			return Control::Error::Malformed;
		asks = true;
		if (!std::exchange(lists, true))
			due = 0;
		// The first answer waits until all of them were looked into.
		if (!looked || std::any_of(branches.begin(), branches.end(), [](const Branch &branch) { return branch.there && branch.parts.empty(); }))
			return {};
		out.key("widgets").open('[');
		size_t at = 0, told = 0;
		bool more = false;
		for (const Branch &branch : branches)
			for (const Part &part : branch.parts) {
				if (!branch.there || at++ < offset)
					continue;
				if (more || ++told > 400) {
					more = true;
					--at;
					break;
				}
				out.open('{').field("id", std::string_view(part.id)).field("name", std::string_view(part.name)).field("class", std::string_view(part.cls)).field("depth", part.depth);
				out.key("group");
				if (part.group) out.text(part.group);
				else out.null();
				out.field("combat", part.fight);
				const auto rule = rules.find(part.id);
				out.key("rule");
				if (rule == rules.end()) out.null();
				else if (rule->second < 0) out.text("show");
				else out.number(float(rule->second));
				void *const object = engine.Alive(part.object);
				out.field("hidden", object && held.Find(HeldOnes::Name(object, "opacity")) != nullptr).close('}');
			}
		out.close(']').key("next");
		if (more) out.integer(int64_t(at));
		else out.null();
		return Control::Error::None;
	}

	void More(UeEngine &, JsonWriter &out) override
	{
		out.key("found").open('{');
		for (const Group &group : Groups) {
			size_t count = 0;
			for (const Branch &branch : branches)
				count += size_t(std::count_if(branch.parts.begin(), branch.parts.end(), [&](const Part &part) { return part.group == group.id && !part.fight; }));
			out.field(group.id, count);
		}
		out.close('}');
		out.field("menu", pointer);
		out.key("rules").open('{');
		for (const auto &[id, percent] : rules) {
			out.key(id);
			if (percent < 0) out.text("show");
			else out.number(float(percent));
		}
		out.close('}');
	}

	void DescribeMore(std::string &out) const override
	{
		for (const Branch &branch : branches)
			for (const Part &part : branch.parts)
				if (part.group)
					out += "  " + std::string(part.group) + ": " + part.id + (part.fight ? " (part of a fight, stays)" : "") + "\n";
	}
};

}

std::unique_ptr<Look> MakeHud() { return std::make_unique<Hud>(); }

}
