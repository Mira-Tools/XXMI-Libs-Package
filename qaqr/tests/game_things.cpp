// Effects, the interface, voices, close-ups and the ground of the game layer on a made-up engine, with things of a fight among them that must stay.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/ControlProtocol.cpp Mira/game/Look.cpp Mira/game/Held.cpp Mira/game/Find.cpp
// with: Mira/game/Effects.cpp Mira/game/Hud.cpp Mira/game/Voice.cpp Mira/game/CloseUp.cpp Mira/game/Ground.cpp

#include "fake_scene.h"
#include "../../DirectX11/Mira/game/Ground.h"
#include "../../DirectX11/Mira/game/Words.h"

using namespace unreal_test;
using namespace Mira::Game;

namespace {

void Names()
{
	const Words map("WBP_MiniMapView_C"), bar("HPBarItem"), number("DamageText2"), sharp("SharpEdge");
	Check(map.Has("mini map") && map.Has("view") && !map.Has("map view c x") && !map.Has("min") && Words("Minimap").Has("mini map") && !Words("WorldMap").Has("mini map"), "words");
	Check(bar.Has("hp") && bar.Has("bar") && bar.Has("item") && number.Has("damage text") && !sharp.Has("hp"), "capitals");
	Check(IsCombat(bar) && IsCombat(Words("NS_boss_warning")) && IsCombat(Words("LockOnMark")) && !IsCombat(sharp) && !IsCombat(map) && IsCombat(Words("fx_BattleArea")), "fights");
}

struct Fx {
	std::vector<uint8_t *> own, never;
	uint8_t *torch, *chest, *leaves, *warning;
	explicit Fx(FakeScene &e)
	{
		uint8_t *const root = e.RootOf(e.pawn);
		for (const char *const path : {"/Game/Fx/Role/Hero/NS_Hero_Skill01_Trail", "/Game/Fx/Role/Hero/NS_Hero_Aura", "/Game/Fx/Role/Hero/NS_Hero_Hand", "/Game/Fx/Role/Hero/NS_Hero_Foot"})
			own.push_back(e.Effect(path, e.pawn, e.pawn_mesh));
		for (const char *const path : {"/Game/Fx/Monster/Wolf/NS_Wolf_Bite", "/Game/Fx/Common/NS_Warning_Circle", "/Game/Fx/Role/Common/NS_LockTarget", "/Game/Fx/Common/NS_Debuff_Fire", "/Game/Fx/UI/NS_QuestTrace"})
			never.push_back(e.Effect(path, e.pawn, root));
		// Somewhere in the world, by nobody in particular:
		never.push_back(e.Effect("/Game/Fx/Role/Hero/NS_Hero_Explosion", nullptr, nullptr));
		const auto place = [&](const char *path) {
			uint8_t *const actor = e.Object("Placed", e.niagara_actor, e.level);
			uint8_t *const component = e.Effect(path, actor, nullptr);
			e.Put(actor, 0x130, component);
			e.Put(actor, 0x300, component);
			return component;
		};
		torch = place("/Game/Scene/Fx/NS_Torch");
		leaves = place("/Game/Fx/Environment/NS_Leaves");
		chest = place("/Game/Scene/Gameplay/NS_ChestGlow");
		warning = place("/Game/Scene/Boss/NS_Env_Warning");
	}
};

void EffectsShown()
{
	using S = FakeScene;
	FakeScene e;
	Fight fight(e);
	Fx fx(e);
	auto effects = MakeEffects();
	e.Run(*effects, 15000);
	const auto hidden = [&](const std::vector<uint8_t *> &list) { return std::count_if(list.begin(), list.end(), S::Hidden); };
	Check(effects->IntervalMs() == 0 && !hidden(fx.own), "nothing_without_settings");
	e.Apply(*effects, {{"own", "off"}, {"scenery", "off"}});
	e.Run(*effects, 2500);
	Check(hidden(fx.own) == 4 && hidden(fx.never) == 0, "the_players_own", std::to_string(hidden(fx.own)) + " " + std::to_string(hidden(fx.never)));
	Check(S::Hidden(fx.torch) && S::Hidden(fx.leaves) && !S::Hidden(fx.chest) && !S::Hidden(fx.warning), "only_decoration");
	Check(Has(e.Ask(*effects, {}), R"("own_seen":9,"own_hidden":4,"own_kept":5,"scenery_seen":4,"scenery_hidden":2,"scenery_kept":2)"), "counted", e.Ask(*effects, {}));

	// The game shows one of them again.
	fx.own[0][S::SceneBits] = 0;
	fx.torch[S::SceneBits] = 0;
	e.Run(*effects, 2500);
	Check(S::Hidden(fx.own[0]) && S::Hidden(fx.torch), "hidden_again");

	// A component is used again for something that tells of an attack, or ends, or hangs elsewhere.
	e.Put(fx.own[0], S::Asset, e.Get<uint8_t *>(fx.never[1], S::Asset));
	fx.own[1][S::Active] = 0;
	e.Put(e.pawn_mesh, 0xd8, 3); // the last one is off the character
	e.Run(*effects, 120);
	Check(!S::Hidden(fx.own[0]) && !S::Hidden(fx.own[1]) && S::Hidden(fx.own[2]) && !S::Hidden(fx.own[3]), "shown_the_moment_it_is_something_else");
	e.Put(e.pawn_mesh, 0xd8, 4);
	// One that goes away in the middle.
	e.Destroy(fx.own[2]);
	e.Run(*effects, 200);
	Check(S::Hidden(fx.own[3]), "one_less");
	fx.own.erase(fx.own.begin() + 2);

	// A share of them: always the same ones.
	e.Apply(*effects, {{"own", "50"}});
	std::vector<uint8_t *> many;
	for (int i = 0; i < 40; ++i)
		many.push_back(e.Effect("/Game/Fx/Role/Hero/NS_Hero_Part" + std::string(1, char('a' + i % 26)) + std::string(1, char('a' + i / 2)), e.pawn, e.pawn_mesh));
	e.Run(*effects, 300);
	const auto some = hidden(many);
	std::vector<uint8_t> which;
	for (uint8_t *one : many) which.push_back(S::Hidden(one));
	Check(some > 8 && some < 32 && !S::Hidden(fx.torch), "about_half", std::to_string(some));
	e.Apply(*effects, {});
	e.Run(*effects, 300);
	Check(!hidden(many) && !hidden(fx.own) && effects->IntervalMs() == 0, "all_back");
	e.Apply(*effects, {{"own", "50"}});
	e.Run(*effects, 300);
	std::vector<uint8_t> again;
	for (uint8_t *one : many) again.push_back(S::Hidden(one));
	Check(which == again, "the_same_ones_again");

	// Another map: some things go with the old one, the character comes along.
	uint8_t *const old_torch = fx.torch;
	e.Apply(*effects, {{"own", "off"}, {"scenery", "off"}});
	e.Run(*effects, 500);
	uint8_t *light = nullptr;
	e.ChangeMap(*effects, [&] {
		for (uint8_t *const one : {fx.torch, fx.leaves, many[0]})
			e.Destroy(one);
		uint8_t *const lamp = e.Object("Placed", e.niagara_actor, e.level);
		e.Put(lamp, 0x300, light = e.Effect("/Game/Scene/Fx/NS_Lamp", lamp, nullptr));
	});
	many.erase(many.begin());
	e.Run(*effects, 1000);
	Check(S::Hidden(old_torch) && S::Hidden(light) && hidden(many) == int(many.size()), "in_the_next_map_as_well");
	effects->Stop(e.Engine(), false);
	Check(!hidden(many) && !S::Hidden(light), "stopped_without_calls");
}

// Widgets as UMG has them.
struct Umg {
	FakeScene &e;
	uint8_t *widget, *user, *panel, *slot, *tree;
	std::vector<uint8_t *> top;
	explicit Umg(FakeScene &e) : e(e)
	{
		widget = e.Class("Widget", nullptr, "/Script/UMG");
		e.Property(widget, "RenderOpacity", "FloatProperty", 0x40, 4);
		e.Function(widget, "GetRenderOpacity", {{"", "FloatProperty", 4, FakeParam::Return}}, [](FakeCall &c) { c.Set("", FakeEngine::Get<float>(c.object, 0x40)); });
		e.Function(widget, "SetRenderOpacity", {{"InOpacity", "FloatProperty", 4}}, [](FakeCall &c) { FakeEngine::Put(c.object, 0x40, c.Get<float>("InOpacity")); });
		user = e.Class("UserWidget", widget, "/Script/UMG");
		tree = e.Class("WidgetTree", nullptr, "/Script/UMG");
		panel = e.Class("CanvasPanel", widget, "/Script/UMG");
		slot = e.Class("CanvasPanelSlot", nullptr, "/Script/UMG");
		e.Property(user, "WidgetTree", "ObjectProperty", 0x80, 8, tree);
		e.Property(tree, "RootWidget", "ObjectProperty", 0x40, 8, widget);
		e.Property(panel, "Slots", "ArrayProperty", 0x80, 16, e.Field("Slots", "ObjectProperty", 0, 8, slot));
		e.Property(slot, "Content", "ObjectProperty", 0x40, 8, widget);
		uint8_t *const library = e.Class("WidgetBlueprintLibrary", nullptr, "/Script/UMG");
		e.Function(library, "GetAllWidgetsOfClass", {{"WorldContextObject", "ObjectProperty", 8}, {"FoundWidgets", "ArrayProperty", 16, FakeParam::Out}, {"WidgetClass", "ClassProperty", 8}, {"TopLevelOnly", "BoolProperty", 1}},
			[this](FakeCall &c) {
				Check(c.Get<bool>("TopLevelOnly") && c.Get<uint8_t *>("WidgetClass") == user, "only_the_top_is_asked_for");
				Mira::Unreal::UeTArray<uint8_t *> out{top.data(), int32_t(top.size()), int32_t(top.size())};
				c.Set("FoundWidgets", out);
			});
	}
	uint8_t *Plain(const std::string &name, uint8_t *cls)
	{
		uint8_t *const one = e.Object(name, cls);
		e.Put(one, 0x40, 1.f);
		return one;
	}
	// A widget of a class of its own whose tree begins with a panel.
	uint8_t *User(const std::string &cls, const std::string &name, const std::vector<uint8_t *> &children = {})
	{
		uint8_t *const one = Plain(name, e.Class(cls, user, "/Game/UI/" + cls)), *const branch = e.Object("WidgetTree", tree), *const root = Plain("CanvasPanel_0", panel);
		e.Put(one, 0x80, branch);
		e.Put(branch, 0x40, root);
		uint8_t *const list = e.Blob(children.size() * 8 + 8);
		for (size_t i = 0; i < children.size(); ++i) {
			uint8_t *const at = e.Object("Slot", slot);
			e.Put(at, 0x40, children[i]);
			e.Put(list, uint32_t(i * 8), at);
		}
		e.Put(root, 0x80, list);
		e.Put(root, 0x88, int32_t(children.size()));
		e.Put(root, 0x8c, int32_t(children.size()));
		return one;
	}
	float Opacity(const uint8_t *one) const { return e.Get<float>(one, 0x40); }
};

void Interface()
{
	FakeScene e;
	Fight fight(e);
	Umg umg(e);
	uint8_t *const map = umg.User("WBP_MiniMap_C", "MiniMap", {umg.Plain("EnemyIcon", umg.widget)}), *const chat = umg.User("WBP_ChatEntry_C", "Chat"),
		*const task = umg.Plain("TaskTrackPanel", umg.panel), *const health = umg.Plain("PlayerHpBar", umg.widget), *const team = umg.User("WBP_TeamList_C", "Team", {umg.Plain("HpBar", umg.widget)}),
		*const tip = umg.Plain("SkillTip", umg.widget), *const quests = umg.Plain("QuestAndSkills", umg.panel);
	uint8_t *const hud = umg.User("WBP_BattleMain_C", "WBP_BattleMain_C_21", {map, chat, task, health, team, tip, quests}), *const damage = umg.User("WBP_DamageText_C", "WBP_DamageText_C_3"),
		*const boss = umg.User("WBP_BossHp_C", "WBP_BossHp_C_4"), *const loading = umg.User("WBP_Loading_C", "WBP_Loading_C_5"), *const clock = umg.User("WBP_Clock_C", "WBP_Clock_C_6");
	umg.top = {hud, damage, boss, loading, clock};
	auto ui = MakeHud();
	e.Run(*ui, 15000);
	Check(ui->IntervalMs() == 0, "nothing_without_settings");
	e.Apply(*ui, {{"minimap", "off"}, {"quests", "40"}, {"team", "off"}, {"hints", "off"}, {"damage", "off"}});
	e.Run(*ui, 1500);
	Check(umg.Opacity(map) == 0 && Near(umg.Opacity(task), .4) && umg.Opacity(team) == 0 && umg.Opacity(damage) == 0, "groups_by_their_names");
	Check(umg.Opacity(chat) == 1 && umg.Opacity(hud) == 1 && umg.Opacity(health) == 1 && umg.Opacity(boss) == 1 && umg.Opacity(tip) == 1 && umg.Opacity(quests) == 1, "nothing_of_a_fight");

	// The pointer shows: a menu. Everything is there until it goes.
	e.controller[0x700] = 1;
	e.Run(*ui, 200);
	Check(umg.Opacity(map) == 1 && umg.Opacity(task) == 1 && umg.Opacity(damage) == 1, "a_menu_makes_way");
	e.controller[0x700] = 0;
	e.Run(*ui, 200);
	Check(umg.Opacity(map) == 0, "and_back");

	// The game makes its map anew.
	uint8_t *const other = umg.User("WBP_MiniMap_C", "MiniMap_2"), *const second = umg.User("WBP_Second_C", "WBP_Second_C_1", {other});
	umg.top.push_back(second);
	e.Run(*ui, 1000);
	Check(umg.Opacity(other) == 0, "a_new_one");

	const std::string list = e.Ask(*ui, {"widgets"});
	Check(Has(list, R"({"id":"wbp_battlemain_c|wbp_minimap_c","name":"MiniMap","class":"WBP_MiniMap_C","depth":2,"group":"minimap","combat":false,"rule":null,"hidden":true})") &&
		Has(list, R"("id":"wbp_battlemain_c|playerhpbar","name":"PlayerHpBar","class":"Widget","depth":2,"group":null,"combat":true)") && Has(list, R"("id":"wbp_battlemain_c|questandskills")") &&
		Has(list, R"("id":"wbp_clock_c")") && Has(list, R"("next":null)"), "the_list", list);

	// The player knows better.
	Check(e.Apply(*ui, {{"minimap", "off"}, {"widget:wbp_clock_c", "off"}, {"widget:WBP_BattleMain_C|WBP_ChatEntry_C", "25"}, {"widget:wbp_battlemain_c|wbp_minimap_c", "show"},
		{"widget:wbp_battlemain_c|playerhpbar", "off"}, {"widget:wbp_bosshp_c", "off"}}).empty(), "rules_are_read");
	e.Run(*ui, 800);
	Check(umg.Opacity(clock) == 0 && Near(umg.Opacity(chat), .25) && umg.Opacity(map) == 1 && umg.Opacity(other) == 0, "rules");
	Check(umg.Opacity(health) == 1 && umg.Opacity(boss) == 1, "no_rule_for_a_fight");
	Check(umg.Opacity(task) == 1 && umg.Opacity(team) == 1 && umg.Opacity(damage) == 1, "what_is_not_set_any_more_is_back");
	Check(!e.Apply(*ui, {{"widget:x", "perhaps"}}).empty() && Has(e.Ask(*ui, {}), R"("wbp_clock_c":0)"), "a_mistake_keeps_the_rules");

	// Another map with an interface of its own, while the rest outlives the old one.
	e.ChangeMap(*ui, [&] { e.Destroy(second); });
	uint8_t *const third = umg.User("WBP_MiniMap_C", "WBP_MiniMap_C_7");
	umg.top.back() = third;
	e.Apply(*ui, {{"minimap", "off"}, {"damage", "off"}});
	e.Run(*ui, 1000);
	Check(umg.Opacity(third) == 0 && umg.Opacity(map) == 0 && umg.Opacity(clock) == 1 && Near(umg.Opacity(chat), 1), "the_next_map");
	umg.top.pop_back();

	// All of it, but for what would leave the player helpless.
	e.Apply(*ui, {{"all", "off"}});
	e.Run(*ui, 3500);
	Check(umg.Opacity(hud) == 0 && umg.Opacity(boss) == 0 && umg.Opacity(loading) == 1, "everything");
	uint8_t *const menu = umg.User("WBP_Bag_C", "WBP_Bag_C_8"), *const buffs = umg.User("WBP_BuffBar_C", "WBP_BuffBar_C_9");
	umg.top.push_back(menu);
	umg.top.push_back(buffs);
	e.Run(*ui, 5000);
	Check(umg.Opacity(menu) == 1 && umg.Opacity(buffs) == 0 && umg.Opacity(hud) == 0, "a_menu_without_a_pointer_is_seen");
	e.controller[0x700] = 1;
	e.Run(*ui, 1500);
	Check(umg.Opacity(menu) == 1 && umg.Opacity(hud) == 1 && Has(e.Ask(*ui, {}), R"("menu":true)"), "and_with_one_everything");
	e.controller[0x700] = 0;
	e.Destroy(boss);
	e.Run(*ui, 300);
	// One that the game fades itself keeps its own value.
	e.Apply(*ui, {});
	e.Run(*ui, 300);
	Check(umg.Opacity(hud) == 1 && umg.Opacity(clock) == 1, "all_back", std::to_string(umg.Opacity(hud)) + " " + std::to_string(umg.Opacity(clock)));
	e.Run(*ui, 20000);
	Check(ui->IntervalMs() == 0, "and_nobody_lists_any_more");
}

// Items on a canvas in the world, as LGUI has them.
void WorldInterface()
{
	FakeScene e;
	Fight fight(e);
	uint8_t *const item = e.Class("UIItem", e.scene_component_class, "/Script/LGUI"), *const canvas = e.Class("LGUICanvas", e.component_class, "/Script/LGUI");
	e.Property(item, "displayName", "StrProperty", 0x300, 16);
	e.Property(item, "Alpha", "FloatProperty", 0x310, 4);
	e.Function(item, "GetAlpha", {{"", "FloatProperty", 4, FakeParam::Return}}, [](FakeCall &c) { c.Set("", FakeEngine::Get<float>(c.object, 0x310)); });
	e.Function(item, "SetAlpha", {{"newAlpha", "FloatProperty", 4}}, [](FakeCall &c) { FakeEngine::Put(c.object, 0x310, c.Get<float>("newAlpha")); });
	const auto make = [&](const wchar_t *name, uint8_t *parent) {
		uint8_t *const actor = e.Object("UIActor", e.actor_class, e.level), *const root = e.Component("Item", item, actor);
		e.Put(root, 0x300, e.String(name));
		e.Put(root, 0x310, 1.f);
		if (parent)
			e.Attach(root, parent);
		return root;
	};
	uint8_t *const view = make(L"MainView", nullptr), *const map = make(L"MiniMapRoot", view), *const bar = make(L"StaminaBar", view);
	e.Object("Canvas", canvas, e.GetBridge().OuterOf(view));
	auto ui = MakeHud();
	e.Apply(*ui, {{"minimap", "30"}});
	e.Run(*ui, 2000);
	Check(Near(e.Get<float>(map, 0x310), .3) && e.Get<float>(view, 0x310) == 1 && e.Get<float>(bar, 0x310) == 1, "items_by_their_names");
	Check(Has(e.Ask(*ui, {"widgets"}), R"({"id":"mainview|minimaproot","name":"MiniMapRoot")"), "in_the_list");
	ui->Stop(e.Engine(), true);
	Check(e.Get<float>(map, 0x310) == 1, "stopped");
}

void Voices()
{
	FakeScene e;
	Fight fight(e);
	std::wstring culture = L"Chinese";
	std::vector<std::string> asked;
	bool deaf = false;
	int lines = 0;
	uint8_t *const ak = e.Class("AkGameplayStatics", nullptr, "/Script/AkAudio");
	e.Function(ak, "GetCurrentAudioCulture", {{"", "StrProperty", 16, FakeParam::Return}}, [&](FakeCall &c) { c.Set("", e.String(culture)); });
	e.Function(ak, "GetAvailableAudioCultures", {{"", "ArrayProperty", 16, FakeParam::Return}}, [&](FakeCall &c) {
		auto *list = reinterpret_cast<UeFString *>(e.Blob(48));
		list[0] = e.String(L"Chinese");
		list[1] = e.String(L"English(US)");
		list[2] = e.String(L"Japanese");
		c.Set("", UeTArray<UeFString>{list, 3, 3});
	});
	e.Function(ak, "SetCurrentAudioCulture", {{"AudioCulture", "StrProperty", 16}, {"LatentInfo", "StructProperty", 0x18}, {"WorldContextObject", "ObjectProperty", 8}}, [&](FakeCall &c) {
		asked.push_back(c.Text("AudioCulture"));
		Check(c.Get<int32_t>("LatentInfo") == -1 && c.Get<uint8_t *>("WorldContextObject") == e.world, "nobody_is_told");
		if (!deaf)
			culture.assign(asked.back().begin(), asked.back().end());
	});
	uint8_t *const event = e.Class("AkAudioEvent", nullptr, "/Script/AkAudio");
	e.Object("Play_Bgm_Town", event);
	e.Object("Stop_Vo_All", event);
	uint8_t *const line = e.Object("Play_Vo_Greeting", event);
	e.Function(ak, "PostEvent", {{"AkEvent", "ObjectProperty", 8}, {"Actor", "ObjectProperty", 8}, {"CallbackMask", "IntProperty", 4}, {"", "IntProperty", 4, FakeParam::Return}}, [&](FakeCall &c) {
		Check(c.Get<uint8_t *>("AkEvent") == line && c.Get<uint8_t *>("Actor") == e.pawn, "one_line_of_a_voice");
		++lines;
	});
	auto voice = MakeVoice();
	e.Run(*voice, 15000);
	Check(asked.empty() && voice->IntervalMs() == 0, "nothing_without_settings");
	const std::string status = e.Ask(*voice, {});
	Check(Has(status, R"("function":"AkGameplayStatics.SetCurrentAudioCulture","current":"zh","culture":"Chinese")") && Has(status, R"_({"id":"en","culture":"English(US)"})_"), "what_there_is", status);
	e.Apply(*voice, {{"language", "ja"}});
	e.Run(*voice, 5000);
	Check(culture == L"Japanese" && asked.size() == 1 && lines == 1 && voice->At("language").state == State::Held, "another_language");
	e.Apply(*voice, {{"language", "ko"}});
	e.Run(*voice, 3000);
	Check(asked.size() == 1 && voice->At("language").state == std::string("missing_pack"), "a_language_that_is_not_there");
	e.Apply(*voice, {{"language", "en"}, {"confirm", "off"}});
	e.Run(*voice, 3000);
	Check(culture == L"English(US)" && lines == 1, "without_a_word");
	e.Apply(*voice, {});
	e.Run(*voice, 1000);
	Check(culture == L"Chinese" && voice->IntervalMs() == 0, "its_own_again");
	e.Ask(*voice, {"test"});
	Check(lines == 2, "a_try");
	deaf = true;
	asked.clear();
	e.Apply(*voice, {{"language", "ja"}});
	e.Run(*voice, 60000);
	Check(asked.size() == 3 && voice->At("language").state == State::Contested, "it_does_not_ask_for_ever", std::to_string(asked.size()));

	FakeScene silent;
	auto nothing = MakeHud();
	Check(silent.Ask(*nothing, {"widgets"}) == R"({"widgets":[],"next":null})", "a_screen_without_anything");
	auto other = MakeVoice();
	silent.Apply(*other, {{"language", "ja"}});
	silent.Run(*other, 30000);
	Check(other->At("language").state == State::Unsupported, "a_game_without_the_function");
}

void CloseUps()
{
	FakeScene e;
	Fight fight(e);
	uint8_t *const info = e.Struct("ScalarParameterValue", 36, 4, "/Script/Engine");
	e.Property(info, "ParameterInfo", "StructProperty", 0, 16, e.Struct("MaterialParameterInfo", 16, 4, "/Script/Engine"));
	e.Property(info, "ParameterValue", "FloatProperty", 16, 4);
	uint8_t *const instance = e.Class("MaterialInstance"), *const dynamic = e.Class("MaterialInstanceDynamic", instance);
	e.Property(instance, "Parent", "ObjectProperty", 0x40, 8);
	e.Property(instance, "ScalarParameterValues", "ArrayProperty", 0x48, 16, e.Field("ScalarParameterValues", "StructProperty", 0, 36, info));
	std::map<std::string, float> numbers{{"DitherAlpha", 1.f}, {"CameraFadeDistance", 80.f}, {"Roughness", .5f}, {"DitherTexScale", 4.f}};
	uint8_t *const parent = e.Object("MI_Body", instance), *const own = e.Object("MID_Body", dynamic), *const fixed = e.Object("MI_Face", instance);
	uint8_t *const list = e.Blob(36 * 4);
	uint32_t at = 0;
	for (const auto &[name, value] : numbers) {
		e.Put(list, at, e.Name(name));
		e.Put(list, at + 16, value);
		at += 36;
	}
	e.Put(parent, 0x48, list);
	e.Put(parent, 0x50, 4);
	e.Put(parent, 0x54, 4);
	e.Put(own, 0x40, parent);
	e.Function(instance, "K2_GetScalarParameterValue", {{"ParameterName", "NameProperty", 8}, {"", "FloatProperty", 4, FakeParam::Return}}, [&](FakeCall &c) { c.Set("", numbers.at(e.TextOf(c.Get<UeFName>("ParameterName")))); });
	e.Function(dynamic, "SetScalarParameterValue", {{"ParameterName", "NameProperty", 8}, {"Value", "FloatProperty", 4}}, [&](FakeCall &c) {
		Check(c.object == own, "only_its_own_material");
		numbers.at(e.TextOf(c.Get<UeFName>("ParameterName"))) = c.Get<float>("Value");
	});
	e.Function(e.mesh_component_class, "GetNumMaterials", {{"", "IntProperty", 4, FakeParam::Return}}, [](FakeCall &c) { c.Set("", 2); });
	e.Function(e.mesh_component_class, "GetMaterial", {{"ElementIndex", "IntProperty", 4}, {"", "ObjectProperty", 8, FakeParam::Return}}, [&](FakeCall &c) { c.Set("", c.Get<int>("ElementIndex") ? fixed : own); });
	static bool away;
	away = false;
	camera_is_free = [] { return away; };
	auto close = MakeCloseUp();
	e.Apply(*close, {{"fade", "off"}});
	e.Run(*close, 1500);
	Check(numbers["DitherAlpha"] == 1 && numbers["CameraFadeDistance"] == 80, "as_long_as_the_game_looks");
	away = true;
	e.Run(*close, 300);
	numbers["DitherAlpha"] = .2f; // the camera came close
	e.Run(*close, 300);
	Check(numbers["DitherAlpha"] == 1 && numbers["CameraFadeDistance"] == 0 && numbers["Roughness"] == .5f && numbers["DitherTexScale"] == 4, "as_from_a_distance");
	Check(close->At("fade").state == State::Held && Has(e.Ask(*close, {}), R"({"name":"DitherAlpha","kind":"amount","usual":1})"), "and_it_says_so", e.Ask(*close, {}));
	away = false;
	e.Run(*close, 600);
	Check(numbers["CameraFadeDistance"] == 80, "given_back");
	camera_is_free = nullptr;
}

void Feet()
{
	FakeScene e;
	Fight fight(e);
	uint8_t *const hit = e.Struct("HitResult", 0x88, 4, "/Script/Engine");
	int traces = 0;
	float floor = 12;
	e.Function(e.GetBridge().ClassOf(e.DefaultOf(e.Class("Unused"))), "Nothing", {}, nullptr);
	for (int i = 0; i < 50; ++i) e.GetBridge().Search(Deadline(100000)), e.GetBridge().FindClass("KismetSystemLibrary");
	auto *const system = static_cast<uint8_t *>(e.GetBridge().FindClass("KismetSystemLibrary"));
	e.Function(system, "LineTraceSingle", {{"WorldContextObject", "ObjectProperty", 8}, {"Start", "StructProperty", 12, FakeParam::In, e.vector}, {"End", "StructProperty", 12, FakeParam::In, e.vector},
			{"TraceChannel", "ByteProperty", 1}, {"bTraceComplex", "BoolProperty", 1}, {"ActorsToIgnore", "ArrayProperty", 16}, {"DrawDebugType", "ByteProperty", 1}, {"OutHit", "StructProperty", 0x88, FakeParam::Out, hit},
			{"bIgnoreSelf", "BoolProperty", 1}, {"", "BoolProperty", 1, FakeParam::Return}}, [&](FakeCall &c) {
		++traces;
		const auto from = c.Get<Float3>("Start"), to = c.Get<Float3>("End");
		Check(c.Get<uint8_t *>("WorldContextObject") == e.pawn && c.Get<bool>("bIgnoreSelf"), "not_the_character_itself");
		std::array<uint8_t, 0x88> out{};
		const bool there = from.z >= floor && to.z <= floor;
		FakeEngine::Put(out.data(), 0x1c, Float3{from.x, from.y, floor});
		FakeEngine::Put(out.data(), 0x34, from.x > 50 ? Float3{1, 0, 0} : Float3{0, .1f, .99f});
		c.Set("OutHit", out);
		c.Set("", there);
	});
	e.Function(e.statics, "BreakHitResult", {{"Hit", "StructProperty", 0x88, FakeParam::In, hit}, {"bInitialOverlap", "BoolProperty", 1, FakeParam::Out}, {"ImpactPoint", "StructProperty", 12, FakeParam::Out, e.vector},
			{"ImpactNormal", "StructProperty", 12, FakeParam::Out, e.vector}}, [](FakeCall &c) {
		const auto in = c.Get<std::array<uint8_t, 0x88>>("Hit");
		c.Set("ImpactPoint", FakeEngine::Get<Float3>(in.data(), 0x1c));
		c.Set("ImpactNormal", FakeEngine::Get<Float3>(in.data(), 0x34));
	});
	auto ground = MakeGround();
	e.Run(*ground, 1500);
	Check(GroundWorks() && !traces && ground->IntervalMs() == 0, "it_waits_for_questions");
	const GroundPoint points[] = {{0, 0, 20}, {10, 5, 500}, {100, 0, 20}, {1, 2, 15}, {3, 4, 25}};
	AskGround(points);
	Check(ground->IntervalMs() == 1, "every_frame_now");
	e.Run(*ground, 100);
	const auto a = ReadGround(0), b = ReadGround(1), c = ReadGround(2), d = ReadGround(4);
	Check(a.hit && a.height == 12 && Near(a.normal.z, .99) && !b.hit && b.time && !c.hit && d.hit && d.asked.x == 3, "the_ground");
	Check(!ReadGround(5).time && !ReadGround(99).hit, "no_such_point");
	const std::string answer = e.Ask(*ground, {"test"});
	Check(Has(answer, R"("works":true)"), "a_try", answer);
	ground->Stop(e.Engine(), true);
	Check(!GroundWorks(), "stopped");
}

}

int main()
{
	Names();
	EffectsShown();
	Interface();
	WorldInterface();
	Voices();
	CloseUps();
	Feet();
	return Finish("game_things");
}
