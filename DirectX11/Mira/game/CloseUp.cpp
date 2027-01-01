// Games let a character fade or turn into a pattern of dots when the camera
// comes close, with a number of the character's materials. While the player
// looks from somewhere else, those numbers stay as they are at a distance.
// Another way to the same end is to change the shaders; this one leaves them
// alone and finds the numbers by their names, so it is a switch of its own.

#include "Features.h"
#include "Find.h"
#include "Held.h"
#include "Words.h"

#include <algorithm>

namespace Mira::Game {
namespace {

// A distance below which something happens: with none, nothing does.
bool IsLimit(const Words &words)
{
	return words.HasAny({"camera", "cam", "near", "close", "view", "pixel", "eye"}) && words.HasAny({"distance", "dist", "start", "end", "range", "min", "max", "radius", "length"}) &&
		words.HasAny({"fade", "fading", "dither", "dithering", "dissolve", "transparent", "transparency", "hide", "clip", "opacity", "alpha"});
}
// How much there is of it: what the game has without the free camera is right.
bool IsAmount(const Words &words)
{
	if (IsLimit(words) || words.HasAny({"fresnel", "rim", "tex", "texture", "uv", "tiling", "scale", "size", "noise", "edge", "color", "colour"}))
		return false;
	return words.HasAny({"dither", "dithering", "dither alpha", "dither opacity", "fade", "fading", "camera fade", "fade out", "near fade", "dither fade"});
}

class CloseUp final : public Look {
	struct Number { UeWeakObjectHandle material; std::string name; bool limit; double usual; };
	std::vector<Number> numbers;
	HeldOnes held;
	std::vector<std::pair<void *, int>> slots; // components and materials still to be looked at
	uint64_t due = 0;
	size_t changeable = 0, fixed = 0;
	bool any = false;

	static Way ScalarWay(const std::string &name)
	{
		return {
			[name](UeEngine &engine, void *material, Numbers &out) {
				UeCall call = engine.Call(material, "K2_GetScalarParameterValue");
				if (!call.Set("ParameterName", engine.Name(name)).Run())
					return false;
				out = From(call.Number());
				return true;
			},
			[name](UeEngine &engine, void *material, const Numbers &value) {
				return engine.Call(material, "SetScalarParameterValue").Set("ParameterName", engine.Name(name)).Set("Value", value[0]).Run();
			},
		};
	}

	void Learn(UeEngine &engine, const Scene &scene)
	{
		if (slots.empty()) {
			if (scene.now < due)
				return;
			due = scene.now + 2000;
			changeable = fixed = 0;
			std::erase_if(numbers, [&](const Number &one) { return !engine.Alive(one.material); });
			for (void *const component : ComponentsBelow(engine, engine.Character())) {
				if (!engine.IsA(component, "SkinnedMeshComponent"))
					continue;
				UeCall count = engine.Call(component, "GetNumMaterials");
				for (int i = 0; count.Run() && i < std::min(int(count.Number()), 64); ++i)
					slots.emplace_back(component, i);
			}
		}
		while (!slots.empty() && !scene.slice.Used()) {
			const auto [component, index] = slots.back();
			slots.pop_back();
			UeCall get = engine.Call(component, "GetMaterial");
			void *const material = engine.IsAlive(component) && get.Set("ElementIndex", index).Run() ? get.Object() : nullptr;
			if (!material)
				continue;
			// Only one that was made for this character can be changed.
			if (!engine.IsA(material, "MaterialInstanceDynamic")) {
				++fixed;
				continue;
			}
			++changeable;
			int depth = 0;
			for (void *at = material; at && depth < 8; at = engine.GetObject(at, "Parent"), ++depth)
				for (const auto &[name, unused] : NumbersIn(engine, at, "ScalarParameterValues", "ScalarParameterValue", "ParameterValue")) {
					const Words words(name);
					const bool limit = IsLimit(words);
					if ((!limit && !IsAmount(words)) || numbers.size() >= 200 ||
						std::any_of(numbers.begin(), numbers.end(), [&, name = name](const Number &one) { return one.name == name && engine.Alive(one.material) == material; }))
						continue;
					Numbers now{};
					if (!ScalarWay(name).read(engine, material, now))
						continue;
					any = true;
					Note("material number " + name + (limit ? " (distance)" : " (amount)"), true);
					numbers.push_back({engine.Weak(material), name, limit, now[0]});
				}
		}
	}

public:
	CloseUp() : Look("closeup", {{"fade", "off always"}}) {}

	uint32_t Pace() const override { return held.Any() ? 100 : 250; }

	void Act(UeEngine &engine, const Scene &scene) override
	{
		Learn(engine, scene);
		Item &fade = At("fade");
		const bool now = fade.Is("always") || (camera_is_free && camera_is_free());
		if (!now) {
			held.GiveBack(engine);
			// What an amount is without the free camera is what it goes back to.
			for (Number &one : numbers) {
				Numbers is{};
				void *const material = one.limit || scene.slice.Used() ? nullptr : engine.Alive(one.material);
				if (material && ScalarWay(one.name).read(engine, material, is))
					one.usual = is[0];
			}
			fade.state = State::Waiting;
			return;
		}
		fade.state = any ? State::Waiting : changeable || fixed ? State::Unsupported : State::Waiting;
		for (const Number &one : numbers)
			if (void *const material = engine.Alive(one.material))
				fade.state = Better(fade.state, held.Keep(engine, scene.now, HeldOnes::Name(material, one.name), material, [&] { return ScalarWay(one.name); },
					[&](const Numbers &) { return From(one.limit ? 0 : one.usual); }));
		held.Prune(engine);
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		if (calls)
			held.GiveBack(engine);
		else
			held.Forget();
		slots.clear();
	}

	void Forget(UeEngine &engine) override
	{
		held.Prune(engine);
		numbers.clear();
		slots.clear();
		due = 0;
		any = false;
	}

	bool Survey(UeEngine &engine, const Scene &scene) override
	{
		Learn(engine, scene);
		if (!slots.empty() || changeable + fixed == 0)
			return false;
		NoteFunction("MaterialInstanceDynamic", "SetScalarParameterValue");
		return true;
	}

	std::optional<bool> Usable(UeEngine &, const Item &) override { return any ? std::optional(true) : std::nullopt; }

	void More(UeEngine &engine, JsonWriter &out) override
	{
		out.field("free_camera", camera_is_free && camera_is_free()).field("materials", changeable).field("fixed_materials", fixed);
		out.key("numbers").open('[');
		std::vector<std::string> told;
		for (const Number &one : numbers)
			if (engine.Alive(one.material) && std::find(told.begin(), told.end(), one.name) == told.end()) {
				told.push_back(one.name);
				out.open('{').field("name", std::string_view(one.name)).field("kind", one.limit ? "distance" : "amount").field("usual", float(one.usual)).close('}');
			}
		out.close(']');
	}
};

}

std::unique_ptr<Look> MakeCloseUp() { return std::make_unique<CloseUp>(); }

}
