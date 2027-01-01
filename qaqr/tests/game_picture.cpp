// The picture and the weather of the game layer on a made-up engine: what they write, what they give back, and what they leave alone.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/ControlProtocol.cpp
// with: Mira/game/Look.cpp Mira/game/Held.cpp Mira/game/Find.cpp Mira/game/Picture.cpp Mira/game/Weather.cpp

#include "fake_scene.h"

using namespace unreal_test;
using namespace Mira::Game;

namespace {

void Items()
{
	FakeScene e;
	Fight fight(e);
	auto picture = MakePicture();
	Check(e.Apply(*picture, {{"bloom", "off"}, {"vignette", "0.25"}}).empty() && picture->At("bloom").Is("off") && picture->At("vignette").number == .25, "values_arrive");
	Check(e.Apply(*picture, {{"bloom", "0.5"}, {"vignette", "9"}}) == "line 4: vignette does not take 9", "a_mistake_has_its_line");
	Check(e.Apply(*picture, {{"blume", "off"}}) == "line 3: there is no blume", "an_unknown_name");
	Check(picture->At("bloom").Is("off") && picture->At("vignette").number == .25, "a_mistake_keeps_what_was");
	Check(e.Apply(*picture, {}).empty() && !picture->At("bloom").set, "left_out_is_the_games");
	for (const char *bad : {"", "on", "-1", "nan", "0.5x", "#ff0000"})
		Check(!picture->At("bloom").Read(bad), "not_a_value", bad);
}

void Values()
{
	auto weather = MakeWeather();
	Item &colour = weather->At("sun_colour");
	Check(colour.Read("#FF8000") && colour.tint.r == 1 && Near(colour.tint.g, 128 / 255.) && colour.Value() == "#ff8000" && !colour.Read("#ff80") && !colour.Read("1"), "colours");
	Check(Near(weather->At("fog").Or(1), 1) && weather->At("fog").Read("2.5") && weather->At("fog").Value() == "2.5" && weather->At("fog").Or(1) == 2.5, "numbers");
	Check(Ease(0) == 0 && Ease(1) == 1 && Ease(.5) == .5 && Ease(7) == 1, "easing");
}

void Effects()
{
	FakeScene e;
	Fight fight(e);
	e.LetAddComponents();
	auto picture = MakePicture();
	e.Run(*picture, 15000);
	Check(picture->IntervalMs() == 0 && e.spawned.empty() && e.commands.empty(), "nothing_happens_without_settings");

	e.Apply(*picture, {{"bloom", "off"}, {"motion_blur", "0.1"}, {"depth_of_field", "off"}});
	e.Run(*picture, 1200);
	uint8_t *mine = e.Mine(e.post_component);
	Check(mine != nullptr, "a_component_of_our_own");
	if (!mine)
		return;
	Check(e.PriorityWhenJoined(mine) == 1e6f && mine[FakeScene::Flags] == 3 && e.Get<float>(mine, FakeScene::Weight) == 1, "it_goes_before_everything_everywhere");
	Check(e.Says(mine, "BloomIntensity") && e.Field_(mine, "BloomIntensity") == 0 && e.Says(mine, "MotionBlurAmount") && e.Field_(mine, "MotionBlurAmount") == .1f &&
		e.Says(mine, "DepthOfFieldFocalDistance"), "what_was_asked_for");
	Check(e.Says(mine, "HeroBloomIntensity") && !e.Says(mine, "BloomThreshold") && !e.Says(mine, "VignetteIntensity"), "the_games_own_bloom_goes_too_and_nothing_else");
	Check(picture->At("bloom").state == State::Held && e.commands.empty() && e.spawned.size() == 1, "held_without_the_console");

	// The camera goes before every component, where it says something.
	e.Put(e.camera, FakeScene::Weight, 1.f);
	e.SetField(e.camera, "BloomIntensity", .8f);
	e.SetField(e.camera, "MotionBlurAmount", .7f, false);
	e.Run(*picture, 1200);
	Check(e.Field_(e.camera, "BloomIntensity") == 0 && e.Field_(e.camera, "MotionBlurAmount") == .7f, "the_camera_is_held_where_it_says_something");
	e.SetField(e.camera, "BloomIntensity", .6f); // once in a while is fine
	e.Run(*picture, 1200);
	Check(e.Field_(e.camera, "BloomIntensity") == 0, "set_again_after_the_game");

	// The garbage collector, or the game, takes ours.
	e.Destroy(mine);
	e.Run(*picture, 15000);
	mine = e.Mine(e.post_component);
	Check(mine && e.Field_(mine, "BloomIntensity") == 0 && e.Says(mine, "BloomIntensity"), "another_one_when_it_is_gone");

	e.ChangeMap(*picture);
	e.Run(*picture, 1500);
	mine = e.Mine(e.post_component);
	Check(mine && e.Says(mine, "BloomIntensity") && e.spawned.size() == 1, "in_the_next_map_as_well");

	std::string answer = e.Ask(*picture, {});
	Check(Has(answer, R"({"id":"bloom","value":"off","state":"held")") && Has(answer, R"({"id":"vignette","value":"game","state":"game","usable":true,"words":["off"],"range":[0,1]})") &&
		Has(answer, R"("way":"component")") && Has(answer, R"("own":["HeroBloomIntensity"])"), "the_status", answer);
	Mira::Control::Error error{};
	e.Ask(*picture, {"set", "vignette", "off"}, &error);
	e.Run(*picture, 1000);
	Check(error == Mira::Control::Error::None && e.Says(mine, "VignetteIntensity"), "set_over_the_pipe");
	e.Ask(*picture, {"set", "vignette", "5"}, &error);
	Check(error == Mira::Control::Error::Range, "out_of_range");
	e.Ask(*picture, {"set", "nothing", "5"}, &error);
	Check(error == Mira::Control::Error::NotFound, "no_such_item");
	e.Ask(*picture, {"restore", "bloom"}, &error);
	e.Run(*picture, 1000);
	Check(!e.Says(mine, "BloomIntensity") && !e.Says(mine, "HeroBloomIntensity") && e.Says(mine, "MotionBlurAmount") && e.Field_(e.camera, "BloomIntensity") == .6f, "one_of_them_given_back");
	picture->Stop(e.Engine(), false);
	Check(!e.Says(mine, "MotionBlurAmount") && e.spawned.size() == 1, "silent_where_nothing_may_be_called");
	e.Run(*picture, 1000);
	Check(e.Says(mine, "MotionBlurAmount"), "and_on_again");
	e.Ask(*picture, {"restore"}, &error);
	e.Run(*picture, 1000);
	Check(e.spawned.empty() && picture->IntervalMs() == 0, "nothing_is_left_of_ours");
	std::string report;
	picture->Describe(report);
	Check(Has(report, "found: ") && Has(report, "PostProcessSettings.BloomIntensity") && Has(report, "GameplayStatics.BeginDeferredActorSpawnFromClass"), "the_report", report);
}

void Contested()
{
	FakeScene e;
	Fight fight(e);
	e.LetAddComponents();
	auto picture = MakePicture();
	e.Apply(*picture, {{"bloom", "off"}});
	e.Put(e.camera, FakeScene::Weight, 1.f);
	int writes = 0;
	float last = .5f;
	e.Run(*picture, 20000, [&] {
		if (e.Field_(e.camera, "BloomIntensity") != last)
			++writes;
		e.SetField(e.camera, "BloomIntensity", last = last == .5f ? .6f : .5f);
	});
	Check(writes > 0 && writes <= 5, "a_game_that_insists_gets_its_way", std::to_string(writes));
	Check(picture->At("bloom").state == State::Contested, "and_it_says_so");
}

void Fallbacks()
{
	{ // An engine without AddComponentByClass: an actor of ours, which is put before those of the game only without a priority.
		FakeScene e;
		Fight fight(e);
		auto picture = MakePicture();
		e.Apply(*picture, {{"bloom", "off"}});
		e.Run(*picture, 1500);
		Check(e.spawned.size() == 1 && e.Get<uint8_t *>(e.spawned[0], e.layout.object_class) == e.post_volume && e.Says(e.spawned[0], "BloomIntensity") && e.spawned[0][FakeScene::Flags] == 3, "a_volume_of_ours");
		Check(Has(e.Ask(*picture, {}), R"("way":"volume")"), "and_it_says_so");
		picture->Stop(e.Engine(), true);
		Check(e.spawned.empty(), "stopped");
	}
	{ // One that makes nothing: the console.
		FakeScene e;
		Fight fight(e);
		e.can_spawn = false;
		e.variables = {{"r.bloomquality", 5}, {"r.motionblurquality", 4}, {"r.fog", 1}};
		auto picture = MakePicture();
		e.Apply(*picture, {{"bloom", "off"}, {"motion_blur", "0.3"}, {"fog", "off"}});
		e.Run(*picture, 1500);
		Check(e.variables["r.bloomquality"] == 0 && e.variables["r.motionblurquality"] == 4 && e.variables["r.fog"] == 0, "console_variables_for_off");
		Check(picture->At("bloom").state == State::Held && picture->At("motion_blur").state == State::Unsupported, "a_strength_needs_more");
		e.Apply(*picture, {});
		e.Run(*picture, 1000);
		Check(e.variables["r.bloomquality"] == 5 && e.variables["r.fog"] == 1, "variables_back");
	}
	{ // And one whose console is deaf.
		FakeScene e;
		Fight fight(e);
		e.can_spawn = false;
		auto *const console = e.FunctionOf(e.GetBridge().FindFunction(e.GetBridge().FindClass("KismetSystemLibrary"), "ExecuteConsoleCommand")
			? e.GetBridge().FindFunction(e.GetBridge().FindClass("KismetSystemLibrary"), "ExecuteConsoleCommand")->object : nullptr);
		for (int i = 0; i < 50; ++i)
			e.GetBridge().Search(Deadline(100000));
		auto found = e.GetBridge().FindFunction(e.GetBridge().FindClass("KismetSystemLibrary"), "ExecuteConsoleCommand");
		(void)console;
		e.FunctionOf(found->object)->run = [](FakeCall &) {};
		e.variables = {{"r.bloomquality", 5}};
		auto picture = MakePicture();
		e.Apply(*picture, {{"bloom", "off"}});
		e.Run(*picture, 5000);
		Check(picture->At("bloom").state == State::Unsupported && e.FunctionOf(found->object)->calls == 1, "asked_once_and_not_again", std::to_string(e.FunctionOf(found->object)->calls));
	}
}

void RadialBlur()
{
	FakeScene e;
	Fight fight(e);
	e.LetAddComponents();
	struct Blendable { float weight; uint32_t unused; void *object; };
	uint8_t *const material_class = e.Class("MaterialInstanceDynamic");
	e.Property(material_class, "Parent", "ObjectProperty", 0x40, 8);
	uint8_t *const blur = e.Object("MID_7", material_class), *const other = e.Object("M_Outline", material_class);
	e.Put(blur, 0x40, e.Object("M_PP_RadialBlur", material_class));
	uint8_t *const volume = e.Actor("Volume", e.post_volume, "");
	auto *list = reinterpret_cast<Blendable *>(e.Blob(64));
	list[0] = {.9f, 0, other};
	list[1] = {.5f, 0, blur};
	e.Put(volume, FakeScene::Settings + e.field.at("WeightedBlendables"), list);
	e.Put(volume, FakeScene::Settings + e.field.at("WeightedBlendables") + 8, 2);
	e.Put(volume, FakeScene::Settings + e.field.at("WeightedBlendables") + 12, 4);
	auto picture = MakePicture();
	e.Apply(*picture, {{"radial_blur", "0.5"}});
	e.Run(*picture, 1000);
	Check(list[0].weight == .9f && Near(list[1].weight, .25) && picture->At("radial_blur").state == State::Held, "the_blur_by_its_material");
	// The game makes the list anew.
	auto *next = reinterpret_cast<Blendable *>(e.Blob(64));
	next[0] = {.8f, 0, blur};
	e.Put(volume, FakeScene::Settings + e.field.at("WeightedBlendables"), next);
	e.Put(volume, FakeScene::Settings + e.field.at("WeightedBlendables") + 8, 1);
	e.Run(*picture, 400);
	Check(Near(next[0].weight, .4) && Near(list[1].weight, .25), "and_in_another_list");
	e.Apply(*picture, {});
	e.Run(*picture, 400);
	Check(Near(next[0].weight, .8), "its_weight_back");
}

struct Sky {
	uint8_t *sun, *moon, *sky, *fog, *air, *cloud;
	explicit Sky(FakeScene &e)
	{
		const auto actor = [&](const char *name) { return e.Object(name, e.actor_class, e.level); };
		sun = e.Component("Sun", e.sun_class, actor("BP_Sun"));
		moon = e.Component("Moon", e.sun_class, actor("BP_Moon"));
		sky = e.Component("SkyLight", e.sky_light_class, actor("Light"));
		fog = e.Component("Fog", e.fog_class, actor("Fog"));
		air = e.Component("Air", e.air_class, actor("Air"));
		cloud = e.Component("Cloud", e.cloud_class, actor("Cloud"));
		using S = FakeScene;
		e.Put(sun, S::Intensity, 8.f);
		e.Put(sun, S::Colour, 0xffffffffu);
		e.Put(sun, S::Turn, Float3{-50, 120, 0});
		e.Put(sun, S::Mobility, uint8_t(2));
		e.Put(moon, S::Intensity, .5f);
		e.Put(moon, S::Colour, 0xffffffffu);
		e.Put(moon, S::Turn, Float3{-20, 10, 0});
		e.Put(moon, S::Mobility, uint8_t(2));
		e.Put(sky, S::Intensity, 1.f);
		e.Put(fog, S::Density, .02f);
		e.Put(fog, S::Start, 500.f);
		e.Put(fog, 0x208, .2f);
		e.Put(fog, S::Inscattering, Mira::Unreal::UeColor{.2f, .4f, .8f, 1});
		e.Put(fog, 0x11c, Float3{10, 20, 300});
		fog[0x220] = 1;
		e.Put(air, S::Mie, .004f);
		e.Put(air, S::Luminance, Mira::Unreal::UeColor{1, 1, 1, 1});
	}
	std::vector<uint8_t> Copy() const
	{
		std::vector<uint8_t> out;
		for (const uint8_t *o : {sun, moon, sky, fog, air, cloud})
			out.insert(out.end(), o + 0x110, o + 0x230);
		return out;
	}
};

void Weathers()
{
	using S = FakeScene;
	FakeScene e;
	Fight fight(e);
	e.LetAddComponents();
	Sky sky(e);
	const auto before = sky.Copy();
	auto weather = MakeWeather();
	e.Run(*weather, 15000);
	Check(sky.Copy() == before && weather->IntervalMs() == 0, "the_sky_is_only_looked_at");
	std::string report;
	weather->Describe(report);
	Check(Has(report, "ExponentialHeightFogComponent in the world"), "the_report", report);

	e.Apply(*weather, {{"look", "dusk"}, {"blend", "2"}});
	e.Run(*weather, 700);
	const float half = e.Get<float>(sky.fog, S::Density);
	Check(half > .02f && half < .028f && weather->IntervalMs() == 33, "it_blends_in", std::to_string(half));
	e.Run(*weather, 2500);
	const auto colour = e.Get<std::array<uint8_t, 4>>(sky.sun, S::Colour);
	Check(Near(e.Get<float>(sky.sun, S::Intensity), 7.2) && Near(e.Get<float>(sky.moon, S::Intensity), .45) && colour[2] == 255 && colour[0] < 180 && colour[1] > colour[0], "a_low_orange_sun");
	Check(Near(e.Get<Float3>(sky.sun, S::Turn).x, -8) && Near(e.Get<Float3>(sky.sun, S::Turn).y, 120) && e.Get<Float3>(sky.moon, S::Turn).x == -20, "only_the_sun_moves");
	Check(Near(e.Get<float>(sky.fog, S::Density), .028) && Near(e.Get<float>(sky.air, S::Mie), .008) && Near(e.Get<float>(sky.sky, S::Intensity), .65), "fog_haze_and_sky");
	const auto fog = e.Get<Mira::Unreal::UeColor>(sky.fog, S::Inscattering);
	Check(fog.r > fog.b && Near(fog.r, .8 * .65), "a_fog_as_bright_as_it_was_but_warm", std::to_string(fog.r) + " " + std::to_string(fog.b));
	uint8_t *mine = e.Mine(e.post_component);
	Check(mine && e.Says(mine, "WhiteTemp") && Near(e.Field_(mine, "WhiteTemp"), 8300) && Near(e.Field_(mine, "SceneColorTint"), std::exp2(-.25)) && Near(e.Field_(mine, "ColorSaturation", 3), 1.05), "and_the_colours");
	Check(weather->At("look").state == State::Held && weather->IntervalMs() == 500, "held");

	// The game changes its own weather now and then: ours is made from that.
	e.Put(sky.fog, S::Density, .05f);
	e.Run(*weather, 1200);
	Check(Near(e.Get<float>(sky.fog, S::Density), .07), "on_top_of_the_games_own");

	// One number of it otherwise, then all of it back.
	e.Apply(*weather, {{"look", "dusk"}, {"blend", "0"}, {"fog", "3"}, {"clouds", "off"}});
	e.Run(*weather, 1200);
	Check(Near(e.Get<float>(sky.fog, S::Density), .15) && !S::Visible(sky.cloud), "a_number_of_its_own");
	e.Put(sky.fog, S::Density, .02f);
	e.Run(*weather, 1200);
	e.Apply(*weather, {});
	e.Run(*weather, 4000);
	Check(Near(e.Get<float>(sky.fog, S::Density), .02) && Near(e.Get<float>(sky.sun, S::Intensity), 8) && e.Get<uint32_t>(sky.sun, S::Colour) == 0xffffffffu &&
		Near(e.Get<Float3>(sky.sun, S::Turn).x, -50) && Near(e.Get<float>(sky.air, S::Mie), .004) && S::Visible(sky.cloud) && e.spawned.empty() && weather->IntervalMs() == 0, "everything_back");

	// It fades out as it came.
	e.Apply(*weather, {{"fog", "2"}, {"blend", "0"}});
	e.Run(*weather, 1000);
	e.Apply(*weather, {{"blend", "3"}});
	e.Run(*weather, 1000);
	const float out = e.Get<float>(sky.fog, S::Density);
	Check(out > .021f && out < .0399f, "it_blends_out", std::to_string(out));
	e.Run(*weather, 4000);
	Check(Near(e.Get<float>(sky.fog, S::Density), .02), "to_what_it_was");

	// Another map begins as it is to be.
	e.Apply(*weather, {{"sun", "0.5"}, {"blend", "10"}});
	e.Run(*weather, 11000);
	e.ChangeMap(*weather, [&] { for (uint8_t *o : {sky.sun, sky.moon, sky.sky, sky.fog, sky.air, sky.cloud}) e.Destroy(o); sky = Sky(e); });
	e.Run(*weather, 1000);
	Check(Near(e.Get<float>(sky.sun, S::Intensity), 4), "at_once_in_the_next_map", std::to_string(e.Get<float>(sky.sun, S::Intensity)));
	weather->Stop(e.Engine(), true);
	Check(Near(e.Get<float>(sky.sun, S::Intensity), 8), "stopped");

	// A static light cannot be turned and says so.
	e.Put(sky.sun, S::Mobility, uint8_t(0));
	e.Apply(*weather, {{"sun_height", "30"}, {"blend", "0"}});
	e.Run(*weather, 1500);
	Check(weather->At("sun_height").state == State::Unsupported && Near(e.Get<Float3>(sky.sun, S::Turn).x, -50), "a_light_that_stands_still");
}

void OwnFog()
{
	using S = FakeScene;
	FakeScene e;
	Fight fight(e);
	e.LetAddComponents();
	Sky sky(e);
	auto weather = MakeWeather();
	e.Apply(*weather, {{"fog", "4"}, {"blend", "0"}});
	float density = .02f;
	// The game's clock writes its fog and its sun in every frame.
	const auto clock = [&] {
		density = density >= .03f ? .02f : density + .0005f;
		e.Put(sky.fog, S::Density, density);
	};
	e.Run(*weather, 6000, clock);
	uint8_t *const mine = e.Mine(e.fog_class);
	Check(mine && !S::Visible(sky.fog), "a_fog_of_ours_in_its_place");
	if (!mine)
		return;
	Check(e.Get<float>(mine, S::Density) > .07f && e.Get<float>(mine, S::Density) < .13f && e.Get<float>(mine, S::Start) == 500 && e.Get<float>(mine, 0x208) == .2f && mine[0x220] == 1 &&
		Near(e.Get<Float3>(mine, 0x11c).z, 300), "like_the_games_but_thicker", std::to_string(e.Get<float>(mine, S::Density)));
	Check(weather->At("fog").state == State::Held && Has(e.Ask(*weather, {}), R"("fog_of_ours":true)"), "and_it_says_so");
	e.Apply(*weather, {{"blend", "0"}});
	e.Run(*weather, 1000, clock);
	Check(S::Visible(sky.fog) && e.spawned.empty(), "the_games_own_again");

	// The sun of such a game has no replacement: it is left to it.
	e.Apply(*weather, {{"sun_height", "5"}, {"blend", "0"}});
	float turn = -50;
	int writes = 0;
	e.Run(*weather, 20000, [&] {
		writes += e.Get<Float3>(sky.sun, S::Turn).x != turn;
		e.Put(sky.sun, S::Turn, Float3{turn = turn < -60 ? -50 : turn - .1f, 120, 0});
	});
	Check(weather->At("sun_height").state == State::Contested && writes <= 4, "a_sun_that_moves_stays_the_games", std::to_string(writes) + weather->At("sun_height").state);
}

void Rain()
{
	using S = FakeScene;
	FakeScene e;
	Fight fight(e);
	e.LetAddComponents();
	Sky sky(e);
	// A collection of numbers that materials share.
	uint8_t *const parameter = e.Struct("CollectionScalarParameter", 28, 4, "/Script/Engine");
	e.Property(parameter, "ParameterName", "NameProperty", 0, 8);
	e.Property(parameter, "DefaultValue", "FloatProperty", 24, 4);
	uint8_t *const collection_class = e.Class("MaterialParameterCollection"), *const instance_class = e.Class("MaterialParameterCollectionInstance");
	e.Property(collection_class, "ScalarParameters", "ArrayProperty", 0x40, 16, e.Field("ScalarParameters", "StructProperty", 0, 28, parameter));
	e.Property(instance_class, "Collection", "ObjectProperty", 0x30, 8, collection_class);
	e.Property(e.world_class, "ParameterCollectionInstances", "ArrayProperty", 0x500, 16, e.Field("ParameterCollectionInstances", "ObjectProperty", 0, 8, instance_class));
	uint8_t *const collection = e.Object("MPC_Weather", collection_class), *const instance = e.Object("Instance", instance_class);
	const char *names[] = {"RainIntensity", "RainDirection", "GlobalWetness", "SkillRainWarning", "WindSpeed"};
	std::map<std::string, float> numbers;
	uint8_t *const list = e.Blob(28 * 5), *const instances = e.Blob(8);
	for (int i = 0; i < 5; ++i) {
		e.Put(list, uint32_t(i * 28), e.Name(names[i]));
		numbers[names[i]] = .7f;
	}
	e.Put(collection, 0x40, list);
	e.Put(collection, 0x48, 5);
	e.Put(collection, 0x4c, 5);
	e.Put(instances, 0, instance);
	e.Put(instance, 0x30, collection);
	e.Put(e.world, 0x500, instances);
	e.Put(e.world, 0x508, 1);
	e.Put(e.world, 0x50c, 1);
	const std::vector<FakeParam> start{{"WorldContextObject", "ObjectProperty", 8}, {"Collection", "ObjectProperty", 8}, {"ParameterName", "NameProperty", 8}};
	auto get = start, set = start;
	get.push_back({"", "FloatProperty", 4, FakeParam::Return});
	set.push_back({"ParameterValue", "FloatProperty", 4});
	e.Function(e.materials, "GetScalarParameterValue", get, [&](FakeCall &c) { c.Set("", numbers.at(e.TextOf(c.Get<UeFName>("ParameterName")))); });
	e.Function(e.materials, "SetScalarParameterValue", set, [&](FakeCall &c) { numbers.at(e.TextOf(c.Get<UeFName>("ParameterName"))) = c.Get<float>("ParameterValue"); });

	uint8_t *const rain = e.Effect("/Game/Effect/Weather/NS_Rain", nullptr, nullptr), *const attack = e.Effect("/Game/Effect/Monster/NS_RainOfSwords", nullptr, nullptr),
		*const snow = e.Effect("/Game/Effect/Weather/NS_Snow", nullptr, nullptr), *const blades = e.Effect("/Game/Effect/Hero/NS_BladeRain", e.pawn, e.pawn_mesh),
		*const above = e.Effect("/Game/Effect/Weather/NS_RainAround", e.pawn, e.pawn_mesh);
	snow[S::Active] = 0;
	auto weather = MakeWeather();
	e.Run(*weather, 2000);
	std::string report;
	weather->Describe(report);
	Check(Has(report, "rain: number MPC_Weather.RainIntensity") && Has(report, "wetness: number MPC_Weather.GlobalWetness") && Has(report, "rain: effect /Game/Effect/Weather/NS_Rain") &&
		!Has(report, "RainDirection") && !Has(report, "Sword") && !Has(report, "Warning"), "what_there_is_for_rain", report);
	Check(numbers["RainIntensity"] == .7f && !S::Hidden(rain), "only_looked_at");
	e.Apply(*weather, {{"rain", "off"}, {"wetness", "0.2"}, {"snow", "1"}});
	e.Run(*weather, 1500);
	Check(numbers["RainIntensity"] == 0 && Near(numbers["GlobalWetness"], .2) && numbers["RainDirection"] == .7f && numbers["SkillRainWarning"] == .7f && numbers["WindSpeed"] == .7f, "the_numbers");
	Check(S::Hidden(above) && !S::Hidden(blades), "the_rain_around_the_player_and_not_what_he_throws");
	Check(S::Hidden(rain) && !S::Hidden(attack) && snow[S::Active] == 1, "the_effects");
	Check(weather->At("rain").state == State::Held && weather->At("snow").state == State::Held, "held");
	e.Apply(*weather, {});
	e.Run(*weather, 1500);
	Check(numbers["RainIntensity"] == .7f && numbers["GlobalWetness"] == .7f && !S::Hidden(rain) && snow[S::Active] == 0, "as_it_was");

	// In slices that are always used up it takes longer and finds the same.
	Slice::endless = false;
	auto slow = MakeWeather();
	e.Run(*slow, 60000);
	report.clear();
	slow->Describe(report);
	Check(Has(report, "rain: number MPC_Weather.RainIntensity") && Has(report, "rain: effect /Game/Effect/Weather/NS_Rain"), "little_by_little", report);
	FakeScene dry;
	dry.LetAddComponents();
	auto other = MakeWeather();
	dry.Apply(*other, {{"rain", "1"}, {"sky", "0.5"}});
	dry.Run(*other, 1500);
	Check(other->At("rain").state == State::Unsupported && other->At("sky").state == State::Unsupported, "a_game_without_weather_says_so");
}

}

int main()
{
	Items();
	Values();
	Effects();
	Contested();
	Fallbacks();
	RadialBlur();
	Weathers();
	OwnFog();
	Rain();
	return Finish("game_picture");
}
