// Motion blur, bloom and the like, one by one. Unreal mixes the picture settings
// of the world and its camera once a frame, so ours are in a component of their
// own that goes before those of the game, and nothing of the game's is written
// for that. A camera that sets one of them itself goes before ours and is held
// at ours. Where no component can be made, the console variables do it.

#include "Features.h"
#include "Find.h"
#include "Held.h"
#include "Words.h"

#include <algorithm>

namespace Mira::Game {
namespace {

struct Effect {
	const char *id;
	// Of FPostProcessSettings, in the versions of Unreal. Zero is without it.
	std::array<const char *, 2> fields;
	const char *variable; // of the console, only for `off`
	double off;
	// A game can have its own beside Unreal's: words of a field for how much.
	const char *word;
};
constexpr Effect Effects[] = {
	{"motion_blur", {"MotionBlurAmount"}, "r.MotionBlurQuality", 0, "motion blur"},
	{"radial_blur", {}, nullptr, 0, "radial blur"},
	// Quality 1 leaves out the vignette, and the grain with it.
	{"vignette", {"VignetteIntensity"}, "r.Tonemapper.Quality", 1, "vignette"},
	{"chromatic_aberration", {"SceneFringeIntensity"}, "r.SceneColorFringeQuality", 0, "fringe"},
	{"lens_flare", {"LensFlareIntensity"}, "r.LensFlareQuality", 0, "lens flare"},
	{"bloom", {"BloomIntensity"}, "r.BloomQuality", 0, "bloom"},
	// Without a distance nothing is out of focus.
	{"depth_of_field", {"DepthOfFieldFocalDistance"}, "r.DepthOfFieldQuality", 0, nullptr},
	{"film_grain", {"GrainIntensity", "FilmGrainIntensity"}, "r.Tonemapper.Quality", 1, "grain"},
	// How thick it is belongs to the weather.
	{"fog", {}, "r.Fog", 0, nullptr},
};

class Picture final : public Look {
	OwnPicture mine;
	HeldOnes camera, console, materials;
	Eye eye;
	Sweep volumes{{"postprocessvolume", "postprocesscomponent"}};
	std::unordered_map<const void *, bool> blurs; // materials, by their names, until the next pass
	bool looked = false;
	struct Known {
		std::string field;               // of FPostProcessSettings, empty without one
		std::vector<std::string> others; // fields of the game's own for the same, which are about how much of it
	};
	std::array<Known, std::size(Effects)> known;

	bool Learn(UeEngine &engine)
	{
		if (looked)
			return true;
		const auto floats = Fields(engine, "PostProcessSettings", "FloatProperty");
		if (floats.empty())
			return false;
		looked = true;
		for (size_t i = 0; i < known.size(); ++i) {
			const Effect &effect = Effects[i];
			for (const auto &field : floats) {
				if (std::any_of(effect.fields.begin(), effect.fields.end(), [&](const char *one) { return one && field == one; })) {
					if (known[i].field.empty())
						known[i].field = field;
				} else if (const Words words(field); effect.word && words.Has(effect.word) && words.HasAny({"intensity", "amount", "strength", "weight"})) {
					known[i].others.push_back(field);
					Note("PostProcessSettings." + field, true);
				}
			}
			if (effect.fields[0])
				Note("PostProcessSettings." + (known[i].field.empty() ? std::string(effect.fields[0]) : known[i].field), !known[i].field.empty());
		}
		NoteFunction("Actor", "AddComponentByClass");
		NoteFunction("Actor", "FinishAddComponent");
		NoteFunction("GameplayStatics", "BeginDeferredActorSpawnFromClass");
		NoteFunction("KismetSystemLibrary", "ExecuteConsoleCommand");
		NoteFunction("KismetSystemLibrary", "GetConsoleVariableFloatValue");
		return true;
	}

	// The game's camera goes before all components, where it says something.
	const char *Camera(UeEngine &engine, uint64_t now, void *view, const std::string &field, double value)
	{
		const std::string place = "PostProcessSettings." + field;
		float weight = 0;
		bool says = false;
		if (view && engine.Get(view, "PostProcessBlendWeight", weight) && weight > 0 &&
			engine.GetFlag(view, "PostProcessSettings.bOverride_" + field, says) && says)
			return camera.Keep(engine, now, field, view, [&] { return NumberWay(place); }, [&](const Numbers &) { return From(value); });
		camera.GiveBack(engine, field);
		return State::Held;
	}

	const char *Blur(UeEngine &engine, const Scene &scene, void *view, double share);

public:
	Picture() : Look("picture", {
		{"motion_blur", "off", 0, 1}, {"radial_blur", "off", 0, 1}, {"vignette", "off", 0, 1}, {"chromatic_aberration", "off", 0, 5},
		{"lens_flare", "off", 0, 8}, {"bloom", "off", 0, 8}, {"depth_of_field", "off"}, {"film_grain", "off", 0, 1}, {"fog", "off"},
		{"by", "console"},
	}) {}

	uint32_t Pace() const override { return items[1].set ? 100 : 500; } // the blur of a sprint is soon there

	void Act(UeEngine &engine, const Scene &scene) override
	{
		if (!Learn(engine))
			return;
		const bool by_console = At("by").set;
		if (by_console)
			At("by").state = State::Held;
		void *const view = eye.Camera(engine, scene.now);
		for (size_t i = 0; i < known.size(); ++i) {
			const Effect &effect = Effects[i];
			const auto &[field, others] = known[i];
			Item &item = At(effect.id);
			const std::string variable = effect.variable ? effect.variable : "";
			if (!item.set) {
				if (!field.empty()) {
					mine.Unset(engine, field);
					camera.GiveBack(engine, field);
				}
				for (const auto &other : others) {
					mine.Unset(engine, other);
					camera.GiveBack(engine, other);
				}
				console.GiveBack(engine, effect.id);
				if (effect.id == std::string_view("radial_blur"))
					materials.GiveBack(engine);
				continue;
			}
			const double value = item.Or(0);
			const char *state = State::Unsupported;
			if (!field.empty() && !by_console) {
				state = mine.Set(engine, scene.now, field, value);
				if (state == State::Held)
					state = Camera(engine, scene.now, view, field, value);
			}
			// Nobody knows what else the numbers of the game's own fields mean.
			if (value == 0 && !by_console)
				for (const auto &other : others)
					if (const char *const more = mine.Set(engine, scene.now, other, 0); more == State::Held) {
						Camera(engine, scene.now, view, other, 0);
						if (state == State::Unsupported)
							state = more;
					}
			if (effect.id == std::string_view("radial_blur")) {
				const char *const more = Blur(engine, scene, view, value);
				if (state != State::Held)
					state = more;
			}
			if (state == State::Unsupported && effect.variable && value == 0) {
				state = console.Keep(engine, scene.now, effect.id, engine.DefaultObject("KismetSystemLibrary"),
					[&] { return ConsoleWay(variable); }, [&](const Numbers &own) { return From(std::min(own[0], effect.off)); });
			} else {
				console.GiveBack(engine, effect.id);
			}
			item.state = state;
		}
		if (mine.Any() && mine.IsBelow())
			Tell(engine, "this engine cannot put a component on an actor, so places of the game that set an effect themselves go before mira-game.ini");
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		if (!calls) {
			mine.Silence(engine);
			camera.GiveBack(engine);
			materials.GiveBack(engine);
			return;
		}
		mine.Remove(engine);
		camera.GiveBack(engine);
		materials.GiveBack(engine);
		console.GiveBack(engine);
	}

	void Forget(UeEngine &engine) override
	{
		mine.Forget(engine);
		camera.Prune(engine);
		materials.Prune(engine);
		volumes.Forget();
		blurs.clear();
	}

	bool Survey(UeEngine &engine, const Scene &) override { return Learn(engine); }

	std::optional<bool> Usable(UeEngine &engine, const Item &item) override
	{
		if (!Learn(engine))
			return {};
		const auto at = std::find_if(std::begin(Effects), std::end(Effects), [&](const Effect &effect) { return item.id == std::string_view(effect.id); });
		if (at == std::end(Effects))
			return true;
		// The blur comes and goes with its material, and a console variable says nothing before it is tried.
		const Known &one = known[size_t(at - std::begin(Effects))];
		return !one.field.empty() || !one.others.empty() ? std::optional(true) : std::nullopt;
	}

	void More(UeEngine &engine, JsonWriter &out) override
	{
		out.field("way", mine.Any() ? mine.IsBelow() ? "volume" : "component" : console.Any() ? "console" : "none");
		out.field("camera", camera.Any());
		out.key("own").open('[');
		if (Learn(engine))
			for (const Known &one : known)
				for (const auto &field : one.others)
					out.text(field);
		out.close(']');
	}
};

// Most games blur towards the edges with a material among the picture settings
// of a place or of the camera, each with a weight.
const char *Picture::Blur(UeEngine &engine, const Scene &scene, void *view, double share)
{
	struct Blendable { float weight; uint32_t unused; void *object; };
	struct Array { uint8_t *data; int32_t num, max; };
	if (volumes.Step(engine, scene, 30000) || blurs.size() > 1000)
		blurs.clear();
	std::vector<std::pair<void *, std::string>> places;
	if (view)
		places.emplace_back(view, "PostProcessSettings.WeightedBlendables.Array");
	for (size_t which = 0; which < 2; ++which)
		for (void *const place : volumes.Of(engine, which))
			places.emplace_back(place, "Settings.WeightedBlendables.Array");
	const auto each = [](UeEngine &engine, void *holder, const std::string &path, const auto &visit) {
		Array list{};
		if (!engine.Get(holder, path, list) || list.num <= 0 || list.num > 64)
			return;
		for (int32_t i = 0; i < list.num; ++i) {
			Blendable one{};
			uint8_t *const at = list.data + size_t(i) * sizeof(one);
			if (UeEngine::Copy(&one, at, sizeof(one)) && visit(one, at))
				return;
		}
	};
	const char *state = State::Waiting;
	std::vector<std::string> seen;
	for (const auto &[holder, path] : places)
		each(engine, holder, path, [&](const Blendable &one, uint8_t *) {
			if (!engine.IsAlive(one.object))
				return false;
			const auto [known, fresh] = blurs.try_emplace(one.object, false);
			if (fresh)
				for (void *const named : {one.object, engine.GetObject(one.object, "Parent")})
					known->second |= Words(engine.NameOf(named)).HasAny({"radial blur", "zoom blur", "speed line", "speed lines"});
			if (!known->second)
				return false;
			// The array can be made anew at any time, so it is gone through each time.
			const auto find = [each, path, material = engine.Weak(one.object)](UeEngine &engine, void *holder, float *out, const float *in) {
				bool found = false;
				void *const wanted = engine.Alive(material);
				each(engine, holder, path, [&](const Blendable &one, uint8_t *at) {
					if (!wanted || one.object != wanted)
						return false;
					if (out)
						*out = one.weight;
					found = !in || Store(engine, at, in, sizeof(*in));
					return true;
				});
				return found;
			};
			const Way way{
				[find](UeEngine &engine, void *holder, Numbers &out) { float v = 0; const bool ok = find(engine, holder, &v, nullptr); out = From(v); return ok; },
				[find](UeEngine &engine, void *holder, const Numbers &value) { const float v = float(value[0]); return find(engine, holder, nullptr, &v); },
			};
			seen.push_back(HeldOnes::Name(holder, HeldOnes::Name(one.object, "blur")));
			state = materials.Keep(engine, scene.now, seen.back(), holder, [&] { return way; }, [&](const Numbers &own) { return From(own[0] * share); });
			Note("blur material " + engine.NameOf(one.object), true);
			return false;
		});
	materials.Keep(engine, [&](const std::string &name) { return std::find(seen.begin(), seen.end(), name) != seen.end(); });
	return state;
}

}

std::unique_ptr<Look> MakePicture() { return std::make_unique<Picture>(); }

}
