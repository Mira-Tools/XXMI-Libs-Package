// Effects, the interface, voices, close-ups and the ground of the game layer on a made-up engine, with things of a fight among them that must stay.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/ControlProtocol.cpp Mira/game/Look.cpp Mira/game/Held.cpp Mira/game/Find.cpp
// with: Mira/game/Effects.cpp

#include "fake_scene.h"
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
	effects->Stop(e.Engine(), false);
	Check(!hidden(many), "stopped_without_calls");
}







}

int main()
{
	Names();
	EffectsShown();
	return Finish("game_things");
}
