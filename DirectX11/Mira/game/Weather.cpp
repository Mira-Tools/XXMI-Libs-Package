// How the weather and the time of day look, and only that: the lights, the fog,
// the sky, the colours of the picture, and what the game has for rain and snow.
// The game's own manager of these things goes on as it was and is never asked
// for anything. Whoever plays alongside sees nothing of it.

#include "Features.h"
#include "Find.h"
#include "Held.h"
#include "Words.h"

#include <algorithm>
#include <numeric>

namespace Mira::Game {
namespace {

// What a weather is made of. The first ones change what the game has, the
// others take the place of it, as far as `part` says.
enum Piece {
	Sun, Sky, Fog, Haze, TintRed, TintGreen, TintBlue, Saturation, // times as much
	Brightness, Warmth,                                            // stops and kelvin more
	Changes,
	Height = Changes, Turn, FogStart, SunRed, SunGreen, SunBlue, FogRed, FogGreen, FogBlue,
	Pieces
};

struct Mix {
	std::array<double, Pieces> value{1, 1, 1, 1, 1, 1, 1, 1};
	std::array<double, Pieces> part{};

	void Own(Piece piece, double v) { value[piece] = v; part[piece] = 1; }
	void Own(Piece first, const UeColor &c) { Own(first, c.r); Own(Piece(first + 1), c.g); Own(Piece(first + 2), c.b); }
	bool Neutral(Piece piece) const { return piece < Changes ? std::fabs(value[piece] - Mix().value[piece]) < 1e-6 : part[piece] < 1e-6; }
	bool Neutral() const
	{
		for (int i = 0; i < Pieces; ++i)
			if (!Neutral(Piece(i)))
				return false;
		return true;
	}
	// What the game has, changed.
	double Of(Piece piece, double own) const
	{
		return piece < Brightness ? own * value[piece] : piece < Changes ? own + value[piece] : std::lerp(own, value[piece], part[piece]);
	}
};

Mix Between(const Mix &a, const Mix &b, double t)
{
	Mix out;
	for (int i = 0; i < Pieces; ++i) {
		out.part[i] = std::lerp(a.part[i], b.part[i], t);
		// What begins or ends does not pass through nought on its way.
		const double from = i >= Changes && a.part[i] == 0 ? b.value[i] : a.value[i], to = i >= Changes && b.part[i] == 0 ? a.value[i] : b.value[i];
		out.value[i] = i == Turn ? from + std::remainder(to - from, 360.) * t : std::lerp(from, to, t);
	}
	return out;
}

Mix Preset(std::string_view name)
{
	Mix m;
	auto &v = m.value;
	if (name == "clear") {
		v[Sun] = 1.1; v[Sky] = 1.05; v[Fog] = .35; v[Haze] = .6; v[Brightness] = .1; v[Saturation] = 1.05;
	} else if (name == "dusk") {
		v[Sun] = .9; v[Sky] = .65; v[Fog] = 1.4; v[Haze] = 2; v[Brightness] = -.25; v[Warmth] = 1800; v[Saturation] = 1.05;
		m.Own(Height, 8);
		m.Own(SunRed, UeColor{1, .56f, .3f});
		m.Own(FogRed, UeColor{1, .58f, .36f});
	} else if (name == "night") {
		v[Sun] = .12; v[Sky] = .25; v[Fog] = 1.1; v[Brightness] = -1.3; v[Warmth] = -900; v[Saturation] = .85;
		v[TintRed] = .85; v[TintGreen] = .93; v[TintBlue] = 1.1;
		m.Own(SunRed, UeColor{.55f, .7f, 1});
		m.Own(FogRed, UeColor{.3f, .45f, 1});
	} else if (name == "overcast") {
		v[Sun] = .35; v[Sky] = .95; v[Fog] = 1.8; v[Brightness] = -.15; v[Warmth] = -200; v[Saturation] = .8;
		m.Own(FogRed, UeColor{.92f, .96f, 1});
	} else if (name == "mist") {
		v[Sun] = .6; v[Fog] = 8; v[Saturation] = .85;
		m.Own(FogStart, 0);
		m.Own(FogRed, UeColor{.95f, .98f, 1});
	}
	return m;
}

double Brightest(const Numbers &c) { return std::max({c[0], c[1], c[2]}); }

// What is wanted of rain, snow and wet ground, and the words for it.
struct Fall {
	const char *id;
	std::initializer_list<std::string_view> words;
};
const Fall Falls[] = {
	{"rain", {"rain", "raining", "rainy", "rainfall", "raindrop", "raindrops"}},
	{"snow", {"snow", "snowing", "snowy", "snowfall", "snowflake", "snowflakes", "blizzard"}},
	{"wetness", {"wet", "wetness", "puddle", "puddles"}},
};
// Of a number that says how much there is. Not of its looks.
bool IsAmount(const Words &words)
{
	return !IsCombat(words) && !words.HasAny({"direction", "dir", "speed", "time", "size", "tiling", "tile", "angle", "height", "normal", "scale", "offset",
		"distance", "noise", "color", "colour", "uv", "rotation", "frequency"});
}

class Weather final : public Look {
	enum Kind : size_t { DirectionalLight, SkyLight, HeightFog, Atmosphere, Clouds, Effects };
	Sweep things{{"directionallightcomponent", "skylightcomponent", "exponentialheightfogcomponent", "skyatmospherecomponent", "volumetriccloudcomponent", EffectClass}};
	HeldOnes held, fallen;
	OwnPicture colours;
	Eye eye;
	// A fog that the game keeps writing to is hidden, and one of ours shown with
	// what the game writes as its base.
	OwnThing fog;
	UeWeakObjectHandle hidden_fog;
	Mix from, goal, mix;
	double passed = 1; // of the way from the one to the other
	uint64_t due = 0;
	TypeWalk types;
	std::vector<std::string> managers; // of the game's own, for the report

	// What the game has for rain, snow and wet ground. Looked for among many
	// names, so in slices, and again after each pass over the objects.
	struct Drop {
		UeWeakObjectHandle thing; // a collection of numbers, or an effect
		std::string name;         // of the number, or the path of the effect
		bool number;
		size_t fall;
		std::string where;        // for the report
	};
	std::vector<Drop> drops, finding;
	std::vector<std::pair<UeWeakObjectHandle, bool>> search;
	bool searched = false;

	double Blend() { return At("blend").Or(3); }

	Mix Goal()
	{
		const Item &look = At("look");
		Mix m = look.set ? Between({}, Preset(look.word), std::clamp(At("amount").Or(1), 0., 1.)) : Mix();
		const auto change = [&](const char *id, Piece piece) { if (const Item &item = At(id); item.set) m.value[piece] = item.Or(1); };
		change("sun", Sun);
		change("sky", Sky);
		change("fog", Fog);
		change("haze", Haze);
		change("saturation", Saturation);
		change("brightness", Brightness);
		if (const Item &item = At("warmth"); item.set)
			m.value[Warmth] = item.number - 6500;
		if (const Item &item = At("sun_height"); item.set)
			m.Own(Height, item.number);
		if (const Item &item = At("sun_turn"); item.set)
			m.Own(Turn, item.number);
		if (const Item &item = At("fog_start"); item.set)
			m.Own(FogStart, item.number * 100);
		if (const Item &item = At("sun_colour"); item.set)
			m.Own(SunRed, item.tint);
		if (const Item &item = At("fog_colour"); item.set)
			m.Own(FogRed, item.tint);
		return m;
	}

	const char *Nothing() const { return things.Complete() ? State::Unsupported : State::Waiting; }

	// One number of a component, held as long as the weather changes it.
	const char *Number(UeEngine &engine, uint64_t now, void *on, Piece piece, const char *property, const char *function)
	{
		const std::string name = HeldOnes::Name(on, property);
		if (mix.Neutral(piece)) {
			held.GiveBack(engine, name);
			return State::Held;
		}
		return held.Keep(engine, now, name, on, [&] { return NumberWay(property, function); }, [&](const Numbers &own) { return From(mix.Of(piece, own[0])); });
	}

	void Lights(UeEngine &engine, uint64_t now, std::map<Piece, const char *> &states);
	void Mist(UeEngine &engine, uint64_t now, std::map<Piece, const char *> &states);
	const char *OwnFog(UeEngine &engine, uint64_t now, void *theirs);
	void Colours(UeEngine &engine, uint64_t now, std::map<Piece, const char *> &states);
	bool FindFalls(UeEngine &engine, const Scene &scene);
	void Falling(UeEngine &engine, uint64_t now);
	double GameHas(UeEngine &engine, uint64_t now, const std::string &field, double otherwise);

public:
	Weather() : Look("weather", {
		{"look", "clear dusk night overcast mist"}, {"amount", "", 0, 1}, {"blend", "", 0, 30},
		{"sun", "off", 0, 10}, {"sun_colour", "", 0, 0, true}, {"sun_height", "", -10, 90}, {"sun_turn", "", -360, 360},
		{"sky", "off", 0, 10}, {"fog", "off", 0, 50}, {"fog_colour", "", 0, 0, true}, {"fog_start", "", 0, 5000}, {"haze", "off", 0, 20},
		{"clouds", "off"}, {"brightness", "", -4, 4}, {"warmth", "", 1500, 15000}, {"saturation", "off", 0, 2},
		{"rain", "off", 0, 1}, {"snow", "off", 0, 1}, {"wetness", "off", 0, 1},
	}) {}

	uint32_t Pace() const override { return passed < 1 ? 33 : 500; }
	bool Lingers() const override { return !mix.Neutral(); }

	void Changed() override
	{
		const Mix next = Goal();
		if (next.value == goal.value && next.part == goal.part)
			return;
		from = mix;
		goal = next;
		passed = 0;
		due = 0;
	}

	void Act(UeEngine &engine, const Scene &scene) override
	{
		if (things.Step(engine, scene, 30000)) {
			held.Prune(engine);
			fallen.Prune(engine);
			searched = false;
			due = 0;
		}
		if (!things.Complete())
			return;
		FindFalls(engine, scene);
		if (passed < 1) {
			passed = Blend() > 0 ? std::min(1., passed + scene.elapsed / Blend()) : 1;
			mix = Between(from, goal, Ease(passed));
			if (passed >= 1)
				mix = goal;
		} else if (scene.now < due) {
			return;
		}
		due = scene.now + 500;

		std::map<Piece, const char *> states;
		Lights(engine, scene.now, states);
		Mist(engine, scene.now, states);
		Colours(engine, scene.now, states);
		const auto say = [&](const char *id, Piece piece) { if (Item &item = At(id); item.set) item.state = states.count(piece) ? states[piece] : Nothing(); };
		say("sun", Sun);
		say("sun_colour", SunRed);
		say("sun_height", Height);
		say("sun_turn", Turn);
		say("sky", Sky);
		say("fog", Fog);
		say("fog_colour", FogRed);
		say("fog_start", FogStart);
		say("haze", Haze);
		say("brightness", Brightness);
		say("warmth", Warmth);
		say("saturation", Saturation);
		if (Item &look = At("look"); look.set) {
			look.state = State::Unsupported;
			const Mix preset = Preset(look.word);
			for (const auto &[piece, state] : states)
				if (!preset.Neutral(piece))
					look.state = Better(look.state, state);
		}
		for (const char *const id : {"amount", "blend"})
			if (Item &item = At(id); item.set)
				item.state = State::Held;

		Item &clouds = At("clouds");
		if (clouds.set)
			clouds.state = Nothing();
		for (void *const one : things.Of(engine, Clouds)) {
			const std::string name = HeldOnes::Name(one, "clouds");
			if (clouds.set)
				clouds.state = Better(clouds.state, held.Keep(engine, scene.now, name, one, [] { return FlagWay("bVisible", "SetVisibility"); }, [](const Numbers &) { return From(0); }));
			else
				held.GiveBack(engine, name);
		}
		Falling(engine, scene.now);
		if (passed >= 1 && goal.Neutral())
			fog.Remove(engine), colours.Remove(engine);
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		// The rest goes through functions, and ends with its map anyway.
		if (!calls)
			return colours.Silence(engine);
		fog.Remove(engine);
		held.GiveBack(engine);
		fallen.GiveBack(engine);
		colours.Remove(engine);
		hidden_fog = {};
		from = mix = {};
		passed = goal.Neutral() ? 1 : 0;
	}

	void Forget(UeEngine &engine) override
	{
		things.Forget();
		drops.clear();
		search.clear();
		searched = false;
		held.Prune(engine);
		fallen.Prune(engine);
		colours.Forget(engine);
		fog.Forget(engine);
		// The next map begins as it is to be.
		from = mix = goal;
		passed = 1;
		due = 0;
	}

	bool Survey(UeEngine &engine, const Scene &scene) override
	{
		if (!things.Complete() && !things.Step(engine, scene, 30000))
			return false;
		const char *const names[] = {"DirectionalLightComponent", "SkyLightComponent", "ExponentialHeightFogComponent", "SkyAtmosphereComponent", "VolumetricCloudComponent"};
		for (size_t i = 0; i < std::size(names); ++i)
			Note(std::string(names[i]) + " in the world", !things.Of(engine, i).empty());
		NoteFunction("DirectionalLightComponent", "SetIntensity");
		NoteFunction("DirectionalLightComponent", "SetLightColor");
		NoteFunction("SkyLightComponent", "SetIntensity");
		NoteFunction("ExponentialHeightFogComponent", "SetFogDensity");
		NoteFunction("ExponentialHeightFogComponent", "SetFogInscatteringColor");
		NoteFunction("SkyAtmosphereComponent", "SetMieScatteringScale");
		NoteFunction("KismetMaterialLibrary", "SetScalarParameterValue");
		const bool named = types.Step(engine, scene, [&](const std::string &name, void *type) {
			const Words words(name);
			if (managers.size() < 40 && words.HasAny({"weather", "tod", "time of day", "day night", "climate", "atmosphere", "sky manager"}) &&
				!words.HasAny({"sky atmosphere", "component instance data"}))
				managers.push_back(DescribeType(engine, type));
		});
		return FindFalls(engine, scene) && named;
	}

	void DescribeMore(std::string &out) const override
	{
		for (const Drop &drop : drops)
			out += std::string("  ") + Falls[drop.fall].id + ": " + (drop.number ? "number " : "effect ") + drop.where + drop.name + "\n";
		for (const auto &line : managers)
			out += "  the game's own: " + line + "\n";
	}

	std::optional<bool> Usable(UeEngine &engine, const Item &item) override
	{
		const std::string_view id = item.id;
		if (id == "look" || id == "amount" || id == "blend")
			return true;
		if (id == "brightness" || id == "warmth" || id == "saturation")
			return engine.Class("PostProcessComponent") ? std::optional(true) : std::nullopt;
		Scene scene;
		scene.now = GetTickCount64();
		if (!things.Complete() && !things.Step(engine, scene, 30000))
			return {};
		if (id == "rain" || id == "snow" || id == "wetness") {
			if (!FindFalls(engine, scene))
				return {};
			return std::any_of(drops.begin(), drops.end(), [&](const Drop &drop) { return id == Falls[drop.fall].id; });
		}
		const size_t kind = id.starts_with("sun") ? DirectionalLight : id == "sky" ? SkyLight : id.starts_with("fog") ? HeightFog : id == "haze" ? Atmosphere : Clouds;
		return !things.Of(engine, kind).empty();
	}

	void More(UeEngine &engine, JsonWriter &out) override
	{
		out.key("looks").open('[').text("clear").text("dusk").text("night").text("overcast").text("mist").close(']');
		out.key("blending").number(passed, 2);
		out.field("fog_of_ours", fog.Now(engine) != nullptr);
		out.key("managers").open('[');
		for (const auto &line : managers)
			out.text(line.substr(0, line.find(':')));
		out.close(']');
	}
};

void Weather::Lights(UeEngine &engine, uint64_t now, std::map<Piece, const char *> &states)
{
	void *sun = nullptr;
	double strongest = -1;
	const auto lights = things.Of(engine, DirectionalLight);
	for (void *const light : lights) {
		float intensity = 0;
		bool shines = true, atmosphere = false;
		engine.Get(light, "Intensity", intensity);
		if (const Held *const ours = held.Find(HeldOnes::Name(light, "Intensity")))
			intensity = float(ours->Own()[0]);
		if (engine.GetFlag(light, "bVisible", shines) && !shines)
			continue;
		if (!engine.GetFlag(light, "bAtmosphereSunLight", atmosphere))
			engine.GetFlag(light, "bUsedAsAtmosphereSunLight", atmosphere);
		const double strength = intensity + (atmosphere ? 1e6 : 0);
		if (strength > strongest) {
			strongest = strength;
			sun = light;
		}
	}
	for (void *const light : lights) {
		const char *const state = Number(engine, now, light, Sun, "Intensity", "SetIntensity");
		states[Sun] = states.count(Sun) ? Better(states[Sun], state) : state;
	}
	if (sun) {
		const std::string colour = HeldOnes::Name(sun, "LightColor"), turn = HeldOnes::Name(sun, "turn");
		if (mix.Neutral(SunRed))
			held.GiveBack(engine, colour);
		else
			states[SunRed] = held.Keep(engine, now, colour, sun, [] { return ByteColourWay("LightColor", "SetLightColor"); }, [&](const Numbers &own) {
				return Numbers{mix.Of(SunRed, own[0]), mix.Of(SunGreen, own[1]), mix.Of(SunBlue, own[2]), own[3]};
			});
		if (mix.Neutral(Height) && mix.Neutral(Turn)) {
			held.GiveBack(engine, turn);
		} else {
			constexpr uint8_t Movable = 2;
			uint8_t mobility = 0;
			engine.Get(sun, "Mobility", mobility);
			// It points down by as much as it stands high.
			const char *const state = mobility != Movable ? State::Unsupported : held.Keep(engine, now, turn, sun, TurnWay, [&](const Numbers &own) {
				return Numbers{-mix.Of(Height, -own[0]), own[1] + std::remainder(mix.value[Turn] - own[1], 360.) * mix.part[Turn], own[2], 0};
			});
			states[Height] = states[Turn] = state;
		}
	}
	for (void *const light : things.Of(engine, SkyLight)) {
		const char *const state = Number(engine, now, light, Sky, "Intensity", "SetIntensity");
		states[Sky] = states.count(Sky) ? Better(states[Sky], state) : state;
	}
	for (void *const air : things.Of(engine, Atmosphere)) {
		states[Haze] = Number(engine, now, air, Haze, "MieScatteringScale", "SetMieScatteringScale");
		const std::string name = HeldOnes::Name(air, "SkyLuminanceFactor");
		if (mix.Neutral(Sky)) {
			held.GiveBack(engine, name);
			continue;
		}
		const char *const state = held.Keep(engine, now, name, air, [] { return ColourWay("SkyLuminanceFactor", "SetSkyLuminanceFactor"); }, [&](const Numbers &own) {
			return Numbers{own[0] * mix.value[Sky], own[1] * mix.value[Sky], own[2] * mix.value[Sky], own[3]};
		});
		states[Sky] = states.count(Sky) ? Better(states[Sky], state) : state;
	}
}

// A colour for the fog as bright as the one it had: nobody knows in which
// measure this game has its light.
static Numbers FogColour(const Mix &mix, const Numbers &own)
{
	const double tint = std::max({mix.value[FogRed], mix.value[FogGreen], mix.value[FogBlue], 1e-3}), bright = Brightest(own) / tint;
	Numbers out = own;
	for (int i = 0; i < 3; ++i)
		out[size_t(i)] = std::lerp(own[size_t(i)], mix.value[FogRed + i] * bright, mix.part[FogRed]) * mix.value[Sky];
	return out;
}

void Weather::Mist(UeEngine &engine, uint64_t now, std::map<Piece, const char *> &states)
{
	void *theirs = engine.Alive(hidden_fog);
	if (theirs) {
		const char *const state = mix.Neutral(Fog) && mix.Neutral(FogRed) && mix.Neutral(FogStart) ? nullptr : OwnFog(engine, now, theirs);
		if (state) {
			states[Fog] = states[FogRed] = states[FogStart] = state;
			return;
		}
		fog.Remove(engine);
		held.GiveBack(engine, HeldOnes::Name(theirs, "bVisible"));
		hidden_fog = {};
	}
	for (void *const one : things.Of(engine, HeightFog)) {
		bool shown = true;
		if (one == fog.Now(engine) || (engine.GetFlag(one, "bVisible", shown) && !shown))
			continue;
		states[Fog] = Number(engine, now, one, Fog, "FogDensity", "SetFogDensity");
		states[FogStart] = Number(engine, now, one, FogStart, "StartDistance", "SetStartDistance");
		const std::string colour = HeldOnes::Name(one, "FogInscatteringColor");
		if (mix.Neutral(FogRed) && mix.Neutral(Sky))
			held.GiveBack(engine, colour);
		else
			states[FogRed] = held.Keep(engine, now, colour, one, [] { return ColourWay("FogInscatteringColor", "SetFogInscatteringColor"); },
				[&](const Numbers &own) { return FogColour(mix, own); });
		if (states[Fog] != State::Contested && (!states.count(FogRed) || states[FogRed] != State::Contested))
			continue;
		for (const char *const what : {"FogDensity", "StartDistance", "FogInscatteringColor"})
			held.GiveBack(engine, HeldOnes::Name(one, what));
		if (const char *const state = OwnFog(engine, now, one)) {
			states[Fog] = states[FogRed] = states[FogStart] = state;
			Tell(engine, "the game keeps writing to its fog, so one of ours takes its place");
		}
		return;
	}
}

// Only the first fog of a world is drawn. Null when there can be none of ours.
const char *Weather::OwnFog(UeEngine &engine, uint64_t now, void *theirs)
{
	const auto place = [&](void *mine) {
		UeCall at = engine.Call(theirs, "K2_GetComponentLocation");
		if (at.Run())
			engine.Call(mine, "K2_SetWorldLocation").Set("NewLocation", at.Vector()).Set("bTeleport", true).Run();
	};
	const bool fresh = !fog.Now(engine);
	void *const mine = fog.Get(engine, now, {"ExponentialHeightFogComponent", "ExponentialHeightFog", "Component"}, [&](void *made) {
		for (const char *const kind : {"FloatProperty", "BoolProperty", "StructProperty"})
			for (const auto &field : Fields(engine, "ExponentialHeightFogComponent", kind)) {
				if (!Words(field).HasAny({"fog", "inscattering", "start distance"}))
					continue;
				bool flag = false;
				uint8_t bytes[16];
				const auto from = engine.Property(theirs, field);
				if (kind[0] == 'B') {
					if (engine.GetFlag(theirs, field, flag))
						engine.PutFlag(made, field, flag);
				} else if (from && from.size > 0 && from.size <= int32_t(sizeof(bytes)) && UeEngine::Copy(bytes, from.at, size_t(from.size))) {
					Store(engine, engine.Property(made, field).at, bytes, size_t(from.size));
				}
			}
	});
	if (!mine)
		return fog.Failed() ? nullptr : State::Waiting;
	if (fresh)
		place(mine);
	hidden_fog = engine.Weak(theirs);
	const char *const hidden = held.Keep(engine, now, HeldOnes::Name(theirs, "bVisible"), theirs, [] { return FlagWay("bVisible", "SetVisibility"); }, [](const Numbers &) { return From(0); });
	if (hidden != State::Held)
		return hidden == State::Contested ? State::Contested : nullptr;
	// What the game goes on writing is what ours is made from.
	const Way density = NumberWay("FogDensity", "SetFogDensity"), start = NumberWay("StartDistance", "SetStartDistance"),
		colour = ColourWay("FogInscatteringColor", "SetFogInscatteringColor");
	const auto follow = [&](const Way &way, const auto &change) {
		Numbers own{}, is{};
		if (!way.read(engine, theirs, own) || !way.read(engine, mine, is))
			return;
		const Numbers want = change(own);
		if (!Same(want, is))
			way.write(engine, mine, want);
	};
	follow(density, [&](const Numbers &own) { return From(mix.Of(Fog, own[0])); });
	follow(start, [&](const Numbers &own) { return From(mix.Of(FogStart, own[0])); });
	follow(colour, [&](const Numbers &own) { return FogColour(mix, own); });
	return State::Held;
}

// What the game's camera or a place for the whole world says, as ours goes before it.
double Weather::GameHas(UeEngine &engine, uint64_t now, const std::string &field, double otherwise)
{
	void *const view = eye.Camera(engine, now);
	float weight = 0, value = 0;
	bool says = false;
	if (view && engine.Get(view, "PostProcessBlendWeight", weight) && weight > 0 &&
		engine.GetFlag(view, "PostProcessSettings.bOverride_" + field, says) && says && engine.Get(view, "PostProcessSettings." + field, value))
		return value;
	return otherwise;
}

void Weather::Colours(UeEngine &engine, uint64_t now, std::map<Piece, const char *> &states)
{
	if (mix.Neutral(Brightness) && mix.Neutral(TintRed) && mix.Neutral(TintGreen) && mix.Neutral(TintBlue)) {
		colours.Unset(engine, "SceneColorTint");
	} else {
		const float stops = float(std::exp2(mix.value[Brightness]));
		states[Brightness] = states[TintRed] = colours.Set(engine, now, "SceneColorTint",
			UeColor{float(mix.value[TintRed]) * stops, float(mix.value[TintGreen]) * stops, float(mix.value[TintBlue]) * stops, 1});
	}
	if (mix.Neutral(Warmth))
		colours.Unset(engine, "WhiteTemp");
	else
		states[Warmth] = colours.Set(engine, now, "WhiteTemp", std::clamp(mix.Of(Warmth, GameHas(engine, now, "WhiteTemp", 6500)), 1500., 15000.));
	if (mix.Neutral(Saturation))
		colours.Unset(engine, "ColorSaturation");
	else
		states[Saturation] = colours.Set(engine, now, "ColorSaturation", UeColor{1, 1, 1, float(mix.value[Saturation])}); // the last is for all of them
}

// Numbers that the game's materials share, and the effects it has in the world.
// True once all of them were looked at.
bool Weather::FindFalls(UeEngine &engine, const Scene &scene)
{
	if (searched)
		return true;
	if (!things.Complete())
		return false;
	if (search.empty()) {
		finding.clear();
		for (void *const effect : things.Of(engine, Effects))
			search.emplace_back(engine.Weak(effect), false);
		for (void *const instance : engine.GetObjects(engine.World(), "ParameterCollectionInstances"))
			if (void *const collection = engine.GetObject(instance, "Collection"))
				search.emplace_back(engine.Weak(collection), true);
	}
	for (; !search.empty(); search.pop_back()) {
		if (scene.slice.Used()) {
			scene.more = true;
			return false;
		}
		const auto &[handle, number] = search.back();
		void *const thing = engine.Alive(handle);
		if (!thing || finding.size() >= 200)
			continue;
		if (number) {
			for (const auto &[name, unused] : NumbersIn(engine, thing, "ScalarParameters", "CollectionScalarParameter", "DefaultValue"))
				if (const Words words(name); IsAmount(words))
					for (size_t i = 0; i < std::size(Falls); ++i)
						if (words.HasAny(Falls[i].words)) {
							finding.push_back({handle, name, true, i, engine.NameOf(thing) + "."});
							break;
						}
			continue;
		}
		const std::string path = EffectOf(engine, thing);
		const Words words(path), file(path.substr(path.rfind('/') + 1));
		// A rain of blades is somebody's, and no weather.
		const bool weather = !IsCombat(words) && (words.HasAny({"weather", "environment", "env", "scene", "sky", "nature", "climate"}) || !engine.IsA(OwnerOf(engine, thing), "Pawn"));
		for (size_t i = 0; i < 2; ++i) // ground is no effect
			if (weather && file.HasAny(Falls[i].words))
				finding.push_back({handle, path, false, i, {}});
	}
	drops.swap(finding);
	searched = true;
	return true;
}

void Weather::Falling(UeEngine &engine, uint64_t now)
{
	std::array<const char *, std::size(Falls)> state;
	state.fill(searched ? State::Unsupported : State::Waiting);
	for (const Drop &drop : drops) {
		void *const thing = engine.Alive(drop.thing);
		if (!thing)
			continue;
		const Item &item = At(Falls[drop.fall].id);
		if (drop.number && !engine.DefaultObject("KismetMaterialLibrary")) {
			state[drop.fall] = Better(state[drop.fall], State::Waiting);
			continue;
		}
		if (drop.number) {
			const std::string key = HeldOnes::Name(thing, drop.name);
			if (!item.set) {
				fallen.GiveBack(engine, key);
				continue;
			}
			const auto way = [name = drop.name] {
				return Way{
					[name](UeEngine &engine, void *collection, Numbers &out) {
						UeCall call = engine.Library("KismetMaterialLibrary", "GetScalarParameterValue");
						if (!call.Set("Collection", collection).Set("ParameterName", engine.Name(name)).Run())
							return false;
						out = From(call.Number());
						return true;
					},
					[name](UeEngine &engine, void *collection, const Numbers &value) {
						return engine.Library("KismetMaterialLibrary", "SetScalarParameterValue").Set("Collection", collection).Set("ParameterName", engine.Name(name))
							.Set("ParameterValue", value[0]).Run();
					},
				};
			};
			state[drop.fall] = Better(state[drop.fall], fallen.Keep(engine, now, key, thing, way, [&](const Numbers &) { return From(item.Or(0)); }));
			continue;
		}
		const std::string hide = HeldOnes::Name(thing, "hidden"), run = HeldOnes::Name(thing, "active");
		// A component can play something else by now.
		if (!item.set || EffectOf(engine, thing) != drop.name) {
			fallen.GiveBack(engine, hide);
			fallen.GiveBack(engine, run);
			continue;
		}
		const bool wanted = item.Or(0) > 0;
		state[drop.fall] = Better(state[drop.fall], fallen.Keep(engine, now, hide, thing, [] { return FlagWay("bHiddenInGame", "SetHiddenInGame"); },
			[&](const Numbers &) { return From(wanted ? 0 : 1); }));
		if (wanted)
			fallen.Keep(engine, now, run, thing, [] {
				return Way{FlagWay("bIsActive").read, [](UeEngine &engine, void *effect, const Numbers &value) {
					return engine.Call(effect, "SetActive").Set("bNewActive", value[0] != 0).Set("bReset", false).Run();
				}};
			}, [](const Numbers &) { return From(1); });
		else
			fallen.GiveBack(engine, run);
	}
	for (size_t i = 0; i < std::size(Falls); ++i)
		if (Item &item = At(Falls[i].id); item.set)
			item.state = state[i];
}

}

std::unique_ptr<Look> MakeWeather() { return std::make_unique<Weather>(); }

}
