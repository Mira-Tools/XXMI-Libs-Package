// The picture of the game layer on a made-up engine: what they write, what they give back, and what they leave alone.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/ControlProtocol.cpp
// with: Mira/game/Look.cpp Mira/game/Held.cpp Mira/game/Find.cpp Mira/game/Picture.cpp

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





}

int main()
{
	Items();
	Effects();
	Contested();
	Fallbacks();
	RadialBlur();
	return Finish("game_picture");
}
