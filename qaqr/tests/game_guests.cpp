// Doubles of the player's character and other ones beside it, on a made-up engine, with things of a fight among them that must stay.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/ControlProtocol.cpp Mira/game/Look.cpp Mira/game/Held.cpp Mira/game/Find.cpp
// with: Mira/game/Ground.cpp Mira/game/Registry.cpp Mira/game/Person.cpp Mira/game/People.cpp Mira/game/Guests.cpp

#include "fake_people.h"
#include "../../DirectX11/Mira/game/People.h"
#include "../../DirectX11/Mira/stage/company.h"
#pragma comment(lib, "user32.lib")

using namespace unreal_test;
using namespace Mira::Game;

namespace {

using F = FakePeople;

bool At(const Transform &t, double x, double y, double z) { return std::fabs(t.place[0] - x) < .1 && std::fabs(t.place[1] - y) < .1 && std::fabs(t.place[2] - z) < .1; }
bool Turned(const Transform &a, const Transform &b)
{
	double dot = 0;
	for (int i = 0; i < 4; ++i)
		dot += double(a.rotation[i]) * b.rotation[i];
	return std::fabs(dot) > .9999;
}
std::string Say(const Transform &t) { return std::to_string(t.place[0]) + " " + std::to_string(t.place[1]) + " " + std::to_string(t.place[2]); }

// The feature, and that no tick does more than its share.
struct Show {
	F &e;
	std::unique_ptr<Look> guests = MakeGuests();
	int most = 0;
	explicit Show(F &e) : e(e) { mira::stage::company().leave(); mira::stage::company().dancing = false; }
	void Run(int milliseconds)
	{
		int before = e.calls;
		e.Run(*guests, milliseconds, [&] { most = std::max(most, e.calls - std::exchange(before, e.calls)); });
		most = std::max(most, e.calls - before);
	}
	std::string Ask(std::initializer_list<const char *> words, Mira::Control::Error *error = nullptr) { return e.Ask(*guests, words, error); }
	void Apply(std::initializer_list<std::pair<const char *, const char *>> lines) { const std::string problem = e.Apply(*guests, lines); Check(problem.empty(), "settings", problem); }
};

void Turns()
{
	const Transform a = Then(Facing(30), {{0, 0, 0, 1}, {5, 6, 7, 0}, {2, 2, 2, 0}}), b = {{.5f, .5f, .5f, .5f}, {1, 2, 3, 0}, {1, 1, 1, 0}};
	const Transform back = Then(Then(b, a), Inverse(a));
	Check(At(back, 1, 2, 3) && Turned(back, b) && Near(back.size[0], 1), "there_and_back", Say(back));
	Check(At(Then({{0, 0, 0, 1}, {1, 0, 0, 0}, {1, 1, 1, 0}}, Facing(90)), 0, 1, 0), "to_the_right_of_x_is_y");
}

void Doubles()
{
	F e;
	e.LetAddPieces();
	Fight fight(e);
	e.floor = [](float, float y) { return y > 2050 ? 20.f : 0.f; };
	Show show(e);
	show.Run(8000);
	Check(!e.made && show.guests->IntervalMs() == 0 && !e.registry_calls, "nothing_without_settings");
	std::string report;
	show.guests->Describe(report);
	for (const char *const part : {"character: CharacterMesh0, mesh SK_Hero, skeleton SKEL_Hero, 2 materials", "part: Hair0, mesh SK_HeroHair, skeleton SKEL_SK_HeroHair, 1 materials of its own, on CharacterMesh0 at Bip001Head",
			"part: Coat, mesh SK_HeroCoat, skeleton SKEL_SK_HeroCoat, 1 materials of its own, on CharacterMesh0, with the bones of CharacterMesh0", "left out: Weapon0, Tassel", "not on copies: bVendorFaceShadow",
			"bones to know a person by: Bip001Pelvis, Bip001Head, Bip001LHand, Bip001RHand, Bip001LFoot, Bip001RFoot\n", "asset registry: there, but empty", "Actor.AddComponentByClass", "SkeletalMeshComponent.OverrideMaterials"})
		Check(Has(report, part), "the_report", part + ("\n" + report));
	Check(!Has(report, "missing"), "nothing_is_missing", report);
	Check(Has(show.Ask({}), R"("usable":true)"), "it_can_be_used");

	show.Apply({{"count", "2"}});
	show.Run(1000);
	const auto here = e.Here();
	Check(here.size() == 2 && e.made == 2, "two_doubles", std::to_string(here.size()) + " of " + std::to_string(e.made));
	for (size_t i = 0; i < here.size(); ++i) {
		uint8_t *const body = e.PartOf(here[i], "SK_Hero"), *const hair = e.PartOf(here[i], "SK_HeroHair"), *const coat = e.PartOf(here[i], "SK_HeroCoat");
		Check(e.ours[here[i]].size() == 3 && body && hair && coat, "its_parts_without_the_sword");
		if (!body || !hair || !coat)
			continue;
		Check(e.Painted(body) == e.Painted(e.pawn_mesh) && e.Painted(hair) == e.Painted(e.hair), "the_same_materials");
		Check(e.LeaderOf(body) == e.pawn_mesh && e.LeaderOf(hair) == e.hair && e.LeaderOf(coat) == e.pawn_mesh, "the_same_bones");
		Check(F::Get<int>(body, F::Stencil) == 7 && body[F::Draw] == (1 | 2) && F::Get<float>(body, F::Bounds) == 2, "drawn_alike");
		// To the right and to the left of where she looks, on the ground there.
		const Transform at = e.WorldOf(body);
		Check(i ? At(at, 1000, 1880, 0) : At(at, 1000, 2120, 20), "beside_her", Say(at));
		Check(Turned(at, e.WorldOf(e.pawn_mesh)), "looking_where_she_looks");
		const Transform one = Then(e.WorldOf(hair), Inverse(at)), other = Then(e.WorldOf(e.hair), Inverse(e.WorldOf(e.pawn_mesh)));
		Check(At(one, other.place[0], other.place[1], other.place[2]) && Turned(one, other) && e.RootOf(here[i]) == body, "the_hair_is_where_it_belongs", Say(one) + " for " + Say(other));
	}
	float leader[3]{};
	Check(mira::stage::company().leader(leader) && leader[0] == 1000 && leader[1] == 2000, "the_stage_knows_who_is_who");
	std::string answer = show.Ask({});
	Check(Has(answer, R"("id":"count","value":"2","state":"held")") && Has(answer, R"("hidden":false,"most":3,"key":null,"guests":[{"slot":1,"double":true,"who":null,"name":"SK_Hero","state":"here","pose":"player","parts":3},)"), "the_answer", answer);
	Check(show.most < 60, "a_little_in_each_frame", std::to_string(show.most));

	// The game repaints her and takes a part away from view.
	uint8_t *const paint = e.Object("MID_Other", e.material_class, e.pawn_mesh);
	e.Paint(e.pawn_mesh, {nullptr, paint, paint});
	e.hair[0x14c] = 0;
	show.Run(1300);
	uint8_t *const first = e.PartOf(here[0], "SK_Hero");
	Check(e.made == 2 && e.Painted(first) == std::vector<uint8_t *>({nullptr, paint, paint}) && !(e.PartOf(here[0], "SK_HeroHair")[0x14c] & 0x20), "what_changes_on_her_changes_on_them");
	e.hair[0x14c] = 0x20;

	// She walks. They stay until she stands somewhere else, or is far ahead.
	const auto walk = [&](float x, int milliseconds) { e.Put(e.RootOf(e.pawn), 0x11c, Float3{x, 2000, 90}); show.Run(milliseconds); };
	walk(1200, 300);
	Check(At(e.WorldOf(first), 1000, 2120, 20), "two_metres_are_near");
	for (float x = 1250; x < 1700; x += 50)
		walk(x, 100);
	Check(At(e.WorldOf(first), 1000, 2120, 20), "nobody_hops_after_her");
	mira::stage::company().dancing = true;
	show.Run(500);
	Check(At(e.WorldOf(first), 1000, 2120, 20), "nobody_is_moved_in_a_dance");
	mira::stage::company().dancing = false;
	show.Run(300);
	Check(At(e.WorldOf(first), 1650, 2120, 20), "but_afterwards", Say(e.WorldOf(first)));
	e.has_floor = false; // a jump
	walk(2500, 400);
	Check(At(e.WorldOf(first), 1650, 2120, 20), "not_into_the_air");
	e.has_floor = true;
	e.Put(e.RootOf(e.pawn), 0x128, Float3{0, 90, 0});
	show.Run(300);
	Check(At(e.WorldOf(first), 2380, 2000, 0) && Turned(e.WorldOf(first), e.WorldOf(e.pawn_mesh)), "beside_her_again", Say(e.WorldOf(first)));
	e.Put(e.RootOf(e.pawn), 0x128, Float3{});

	// Other places, and a third one.
	Check(Has(show.Ask({"set", "distance", "0.3"}), "{"), "asked");
	Mira::Control::Error error{};
	show.Ask({"set", "distance", "0.3"}, &error);
	Check(error == Mira::Control::Error::Range, "not_into_her");
	show.Apply({{"count", "3"}, {"formation", "behind"}, {"distance", "2"}});
	show.Run(600);
	const auto three = e.Here();
	Check(three.size() == 3 && At(e.WorldOf(e.PartOf(three[0], "SK_Hero")), 2300, 2000, 0) && At(e.WorldOf(e.PartOf(three[1], "SK_Hero")), 2300, 2200, 20) && At(e.WorldOf(e.PartOf(three[2], "SK_Hero")), 2300, 1800, 0), "a_row_behind_her");
	show.Apply({{"count", "3"}, {"formation", "arc"}, {"distance", "1"}});
	show.Run(600);
	Check(At(e.WorldOf(e.PartOf(three[0], "SK_Hero")), 2450, 2087, 20) && At(e.WorldOf(e.PartOf(three[2], "SK_Hero")), 2400, 2000, 0), "around_her");

	// Sent off and called back.
	Check(show.Ask({"hide"}) == "{}", "hide");
	show.Run(150);
	Check(e.Here().empty() && e.spawned.size() == 3 && Has(show.Ask({}), R"("hidden":true)") && Has(show.Ask({}), R"("state":"hidden")"), "sent_off");
	show.Ask({"show"});
	show.Run(300);
	Check(e.Here().size() == 3 && e.made == 3, "and_back");
	e.pawn[0x58] |= 0x20; // a scene in which she is not seen
	show.Run(200);
	Check(e.Here().empty(), "gone_with_her");
	e.pawn[0x58] &= uint8_t(~0x20);
	show.Run(200);
	Check(e.Here().size() == 3, "back_with_her");

	show.Apply({{"count", "1"}});
	show.Run(300);
	Check(e.Here().size() == 1 && e.destroyed == 2, "fewer");
	show.Apply({});
	show.Run(300);
	Check(e.spawned.empty() && e.destroyed == 3 && show.guests->IntervalMs() == 0 && !mira::stage::company().there(), "all_gone");
	Check(!e.IsRoot(F::Get<uint8_t *>(e.pawn_mesh, 0x480)), "nothing_is_kept");
}

void OneAfterTheOther()
{
	F e;
	e.LetAddPieces();
	Fight fight(e);
	Show show(e);
	show.Apply({{"count", "2"}});
	show.Run(3000);
	Check(e.Here().size() == 2, "there");

	// The player switches to another character, and the old one waits out of sight.
	uint8_t *const other = e.Somebody("BP_Anna_C_0", "SK_Anna", "SKEL_Anna", F::Human("Braid")), *const hero = e.pawn;
	e.Put(e.RootOf(other), 0x11c, Float3{1000, 2000, 90});
	e.Put(e.controller, 0x250, other);
	e.pawn = other;
	hero[0x58] |= 0x20;
	e.Put(other, 0x64, 1.f);
	show.Run(1500);
	auto here = e.Here();
	Check(here.size() == 2 && e.PartOf(here[0], "SK_Anna") && e.ours[here[0]].size() == 1 && e.destroyed == 2, "doubles_of_the_new_one");
	// Her mesh changes, as with another outfit.
	e.Dress(F::Get<uint8_t *>(other, 0x280), "SK_AnnaSummer", "SKEL_Anna", F::Human("Braid"), 1);
	show.Run(1500);
	here = e.Here();
	Check(here.size() == 2 && e.PartOf(here[1], "SK_AnnaSummer"), "in_the_new_outfit");

	// Something takes one of them away, again and again.
	e.Leave(here[0]);
	show.Run(4000);
	Check(e.Here().size() == 2, "it_comes_back");
	for (int i = 0; i < 3; ++i) {
		const auto all = e.Here();
		if (all.size() == 2)
			e.Leave(all[1]); // the new one comes last
		show.Run(9000);
	}
	Check(e.Here().size() == 1 && Has(show.Ask({}), R"("state":"failed")"), "until_it_is_enough", show.Ask({}));
	// One part is gone with the actor still there.
	show.Ask({"set", "count", "1"});
	show.Run(3000);
	here = e.Here();
	Check(here.size() == 1, "tried_again_when_asked");
	e.Destroy(e.PartOf(here[0], "SK_AnnaSummer"));
	show.Run(3500);
	Check(e.Here().size() == 1 && e.Here()[0] != here[0], "made_anew");

	// Another map takes all of them along, with the character.
	const int destroyed = e.destroyed;
	e.ChangeMap(*show.guests, [&] {
		for (const auto &[actor, parts] : std::map(e.ours))
			e.Leave(actor);
		e.Put(e.controller, 0x250, static_cast<uint8_t *>(nullptr));
	});
	show.Run(2000);
	Check(e.spawned.empty() && e.destroyed == destroyed && !mira::stage::company().there(), "nobody_without_a_character");
	e.Put(e.controller, 0x250, other);
	show.Run(2000);
	Check(e.Here().size() == 1, "in_the_next_map_as_well");

	// The layer stops. With calls everything goes, without nothing is called.
	show.guests->Stop(e.Engine(), true);
	Check(e.spawned.empty(), "stopped");
	show.Run(2000);
	Check(e.Here().size() == 1, "goes_on");
	const int calls = e.calls;
	show.guests->Stop(e.Engine(), false);
	Check(e.calls == calls, "nothing_is_called_any_more");
}

void Lacking()
{
	{
		F e; // neither way to make one
		Show show(e);
		show.Apply({{"count", "2"}});
		show.Run(4000);
		Check(!e.Here().size() && Has(show.Ask({}), R"("state":"waiting")"), "no_class_for_it", show.Ask({}));
	}
	{
		F e;
		e.LetSpawnMeshes();
		Fight fight(e);
		Show show(e);
		show.Apply({{"count", "1"}});
		show.Run(4000);
		// Each part is an actor of its own.
		uint8_t *body = nullptr, *hair = nullptr;
		for (uint8_t *const actor : e.Here()) {
			body = e.PartOf(actor, "SK_Hero") ? e.PartOf(actor, "SK_Hero") : body;
			hair = e.PartOf(actor, "SK_HeroHair") ? e.PartOf(actor, "SK_HeroHair") : hair;
		}
		Check(e.Here().size() == 3 && body && hair, "an_actor_for_each_part");
		if (body && hair) {
			const Transform one = Then(e.WorldOf(hair), Inverse(e.WorldOf(body))), other = Then(e.WorldOf(e.hair), Inverse(e.WorldOf(e.pawn_mesh)));
			Check(At(one, other.place[0], other.place[1], other.place[2]) && Turned(one, other) && e.collision[body] == 0, "put_together", Say(one));
		}
		show.Apply({});
		show.Run(200);
		Check(e.spawned.empty() && e.destroyed == 3, "all_of_them_go");
	}
	{
		F e;
		e.LetAddPieces();
		e.can_spawn = false;
		Show show(e);
		show.Apply({{"count", "1"}});
		show.Run(20000);
		Check(!e.made && Has(show.Ask({}), R"("id":"count","value":"1","state":"unsupported")") && Has(show.Ask({}), R"("state":"failed")"), "it_gives_up", show.Ask({}));
	}
	{
		F e;
		e.LetAddPieces();
		e.pieces_refused = 1;
		Show show(e);
		show.Apply({{"count", "1"}});
		show.Run(8000);
		Check(e.Here().size() == 1 && e.made == 2 && e.destroyed == 1, "half_of_one_is_taken_back");
	}
}

void Others()
{
	F e;
	e.LetAddPieces();
	Fight fight(e);
	const std::string role = "/Game/Character/Role/";
	uint8_t *const anna = e.Somebody("BP_Anna_C_0", "SK_Anna", "SKEL_Anna", F::Human("Braid"), role, false); // of the team
	uint8_t *const smith = e.Somebody("BP_Smith_C_0", "SK_Smith", "SKEL_Smith", F::Human("Beard"), "/Game/Character/NPC/");
	e.Somebody("BP_Twin_C_0", "SK_Twin", "SKEL_Hero", F::Human(), "/Game/Character/NPC/");
	e.Somebody("BP_Cat_C_0", "SK_Cat", "SKEL_Cat", {"Root", "Head", "Tail"}, "/Game/Character/NPC/");
	e.Somebody("BP_Bandit_C_0", "SK_Bandit", "SKEL_Bandit", F::Human("Mask"), "/Game/Character/Monster/");
	e.Somebody("BP_Far_C_0", "SK_Far", "SKEL_Far", F::Human("Hat"), "/Game/Character/NPC/", false);
	e.Mesh(role + "Bella/Model/SK_Bella.SK_Bella", "SKEL_Bella", F::Human("Bun")); // loaded, nobody wears it
	uint8_t *const clara = e.Mesh(role + "Clara/Model/SK_Clara.SK_Clara", "SKEL_Clara", F::Human("Tail"), true);
	e.Mesh(role + "Clara/Model/SK_ClaraRobot.SK_ClaraRobot", "SKEL_Robot", {"Root", "Arm"}, true);
	for (const char *const name : {"Clara/Model/SK_Clara", "Clara/Model/SK_ClaraRobot", "Dora/Model/SK_Dora", "Dora/Weapon/SK_DoraSword", "SK_Anna/Model/SK_Anna", "Boss/Model/SK_Boss"}) {
		const std::string path = role + name;
		e.listing.emplace_back("SkeletalMesh", path + "." + path.substr(path.rfind('/') + 1));
	}
	e.listing.emplace_back("SkeletalMesh", "/Game/Scene/SK_Flag.SK_Flag");
	// What she does at rest is among other things, and the loaded ones are of others.
	e.Animation("/Game/Character/NPC/Smith/AM_Smith_Hit.AM_Smith_Hit", "SKEL_Smith");
	e.Animation(role + "Anna/Anim/Anna_Run.Anna_Run", "SKEL_Anna");
	e.Animation(role + "Anna/Anim/Anna_Stand_Add.Anna_Stand_Add", "SKEL_Anna", 2, true);
	e.Animation(role + "Anna/Anim/Anna_Breath.Anna_Breath", "SKEL_Anna", 2, true);
	uint8_t *const anna_idle = e.Animation(role + "Anna/Anim/Anna_Idle01.Anna_Idle01", "SKEL_Anna");
	e.Animation(role + "Clara/Anim/Clara_Idle.Clara_Idle", "SKEL_Anna", 2, false, true); // says idle, but is of somebody else
	uint8_t *const clara_idle = e.Animation(role + "Clara/Anim/Clara_StandLoop.Clara_StandLoop", "SKEL_Clara", 3, false, true);
	for (const char *const name : {"Clara_Idle", "Clara_StandLoop", "Clara_Walk", "Clara_Attack_Idle"})
		e.listing.emplace_back("AnimSequence", role + "Clara/Anim/" + name + "." + name);

	Show show(e);
	show.Run(8000);
	Check(!e.registry_calls && !e.made, "nothing_is_asked_for_by_itself");
	const std::string list = show.Ask({"list"});
	Check(Has(list, R"("people":[{"id":"sk_hero","name":"SK_Hero","source":"player","loaded":true},{"id":"sk_anna","name":"SK_Anna","source":"team","loaded":true},{"id":"sk_smith","name":"SK_Smith","source":"scene","loaded":true},{"id":"sk_twin","name":"SK_Twin","source":"scene","loaded":true},)") &&
		Has(list, R"({"id":"sk_bella","name":"SK_Bella","source":"loaded","loaded":true})") && Has(list, R"({"id":"sk_clara","name":"SK_Clara","source":"files","loaded":false})") && Has(list, R"("total":8,"registry":"there, and knows the game's files","next":null)"), "who_can_come", list);
	for (const char *const no : {"cat", "bandit", "far", "wolf", "boss", "sword", "flag", "herohair"})
		Check(!Has(list, std::string("\"sk_") + no), "who_cannot", no + (" " + list));
	Check(e.registry_calls == 1 && !e.made, "asked_once");
	Check(Has(show.Ask({"list", "7"}), R"("people":[{"id":"sk_dora")"), "from_there_on", show.Ask({"list", "7"}));
	Mira::Control::Error error{};
	show.Ask({"list", "x"}, &error);
	Check(error == Mira::Control::Error::Malformed, "a_number");

	// One of the team, one who stands there, and a double in what is left.
	show.Apply({{"guest1", "SK_Anna"}, {"guest3", "sk_smith"}, {"count", "3"}});
	show.Run(4000);
	auto here = e.Here();
	Check(here.size() == 3, "three_came", show.Ask({}));
	const auto find = [&](const char *mesh) -> uint8_t * {
		for (uint8_t *const actor : e.Here())
			if (uint8_t *const part = e.PartOf(actor, mesh))
				return part;
		Check(false, "she_is_there", mesh + (" " + show.Ask({})));
		return e.pawn_mesh;
	};
	uint8_t *body = find("SK_Anna");
	Check(At(e.WorldOf(body), 1000, 2120, 0) && e.Painted(body).empty() && e.playing[body] == anna_idle && !e.LeaderOf(body), "one_of_the_team");
	body = find("SK_Smith");
	Check(At(e.WorldOf(body), 1000, 2240, 0) && e.Painted(body).size() == 2 && e.LeaderOf(body) == F::Get<uint8_t *>(smith, 0x280), "as_he_stands_there");
	Check(At(e.WorldOf(find("SK_Hero")), 1000, 1880, 0), "a_double_between_them");
	const std::string answer = show.Ask({});
	Check(Has(answer, R"({"slot":1,"double":false,"who":"SK_Anna","name":"SK_Anna","state":"here","pose":"animation","parts":1},{"slot":2,"double":true,)") && Has(answer, R"("who":"sk_smith","name":"SK_Smith","state":"here","pose":"original")"), "how_they_stand", answer);
	Check(e.IsRoot(F::Get<uint8_t *>(F::Get<uint8_t *>(anna, 0x280), 0x480)) && e.IsRoot(anna_idle) && !e.IsRoot(here[0]), "only_files_are_kept");
	// He leaves, and she stays without him.
	e.Destroy(F::Get<uint8_t *>(smith, 0x280));
	e.Destroy(smith);
	show.Run(300);
	Check(e.Here().size() == 3 && Has(show.Ask({}), R"("who":"sk_smith","name":"SK_Smith","state":"here","pose":"reference")") && !e.LeaderOf(find("SK_Smith")) && e.Painted(find("SK_Smith")) == std::vector<uint8_t *>({nullptr, nullptr}), "the_original_left", show.Ask({}));

	// Somebody whose files have to be loaded, by her path, and one with the bones of the player's character.
	show.Apply({{"guest1", "/Game/Character/Role/Clara/Model/SK_Clara"}, {"guest2", "sk_twin"}});
	show.Run(600);
	Check(Has(show.Ask({}), R"("state":"loading")") && e.latent_loads == 1 && !e.loads, "it_waits_without_standing_still", show.Ask({}));
	e.FinishLoads();
	const auto wait = [&] {
		for (int i = 0; i < 12; ++i) {
			show.Run(500);
			Sleep(60); // loads are looked for by the real clock
			e.FinishLoads();
		}
	};
	wait();
	body = find("SK_Clara");
	Check(F::Get<uint8_t *>(body, 0x480) == clara && e.playing[body] == clara_idle && !e.loads, "from_the_files", show.Ask({}));
	Check(e.LeaderOf(find("SK_Twin")) == e.pawn_mesh && Has(show.Ask({}), R"("who":"sk_twin","name":"SK_Twin","state":"here","pose":"player")"), "the_same_bones_the_same_pose");
	Check(!e.IsRoot(anna_idle) && e.IsRoot(clara), "what_is_not_needed_goes");

	show.Apply({{"guest1", "sk_clararobot"}, {"guest2", "sk_nobody"}, {"guest3", "sk_dora"}});
	wait();
	// Dora never comes, which is known after a minute.
	Check(Has(show.Ask({}), R"("who":"sk_clararobot","name":null,"state":"not_a_person")") && Has(show.Ask({}), R"("who":"sk_nobody","name":null,"state":"not_found")") && Has(show.Ask({}), R"("state":"loading")") && e.Here().empty(), "who_does_not_come", show.Ask({}));
	std::string report;
	show.guests->Describe(report);
	Check(Has(report, "meshes of characters in the files: 4 below /Game/Character/Role") && Has(report, "1: sk_clararobot, not_a_person"), "the_report", report);
	Check(show.most < 60, "a_little_in_each_frame", std::to_string(show.most));
	Check(!e.Apply(*show.guests, {{"guest1", "two words"}}).empty() && !e.Apply(*show.guests, {{"guest4", "sk_anna"}}).empty() && !e.Apply(*show.guests, {{"key", "F99"}}).empty(), "mistakes");
	key_named = [](std::string_view name) { return name == "F9" ? 0x78 : 0; };
	show.Apply({{"count", "1"}, {"key", "F9"}});
	show.Run(3000);
	Check(Has(show.Ask({}), R"("key":"F9")") && show.guests->IntervalMs() == 16, "a_key");
	// The player's own, by name. She wears what the player wears until the player is somebody else.
	show.Apply({{"guest1", "sk_hero"}});
	show.Run(3000);
	body = find("SK_Hero");
	Check(e.Painted(body) == e.Painted(e.pawn_mesh) && e.LeaderOf(body) == e.pawn_mesh, "the_player_by_name");
	e.pawn[0x58] |= 0x20;
	anna[0x58] &= uint8_t(~0x20);
	e.Put(anna, 0x64, 1.f);
	e.Put(e.controller, 0x250, std::exchange(e.pawn, anna));
	e.Put(e.controller, 0x250, anna);
	show.Run(2000);
	Check(e.Painted(find("SK_Hero")) == std::vector<uint8_t *>({nullptr, nullptr}) && e.Here().size() == 1, "she_does_not_fade_away_with_her", show.Ask({}));
	show.guests->Stop(e.Engine(), true);
	Check(e.spawned.empty() && !e.IsRoot(clara), "stopped");
}

// A game with thousands of files, and work that ends with its share of the frame.
void Crowd()
{
	F e;
	e.LetAddPieces();
	for (int i = 0; i < 3000; ++i) {
		const std::string name = "SK_Role" + std::string(1, char('A' + i % 26)) + std::string(1, char('a' + i / 26 % 26)) + std::string(1, char('a' + i / 676)) + (i % 10 ? "" : "Weapon");
		e.listing.emplace_back("SkeletalMesh", "/Game/Character/Role/" + name + "/Model/" + name + "." + name);
	}
	for (int i = 0; i < 20000; ++i)
		e.Object("Thing", e.material_class, e.level, 0, 0x100);
	Show show(e);
	show.Run(8000);
	Slice::endless = false;
	show.Apply({{"count", "1"}, {"guest1", "sk_rolebaa"}});
	std::vector<double> costs;
	LARGE_INTEGER from, to, each;
	QueryPerformanceFrequency(&each);
	for (int i = 0; i < 4000 && !Has(show.Ask({}), R"("state":"loading")"); ++i) {
		e.GetBridge().memory.Renew();
		QueryPerformanceCounter(&from);
		show.guests->Tick(e.Engine(), {e.now += 16, .016, false});
		QueryPerformanceCounter(&to);
		costs.push_back(double(to.QuadPart - from.QuadPart) * 1e6 / double(each.QuadPart));
	}
	Slice::endless = true;
	Check(costs.size() > 20 && Has(show.Ask({}), R"("state":"loading")"), "found_among_thousands", show.Ask({}));
	std::sort(costs.begin(), costs.end());
	std::printf("%zu ticks, half of them within %.0f and nineteen of twenty within %.0f microseconds\n", costs.size(), costs[costs.size() / 2], costs[costs.size() * 19 / 20]);
	Check(costs[costs.size() * 19 / 20] < 500, "no_frame_waits");
	// Without a tenth of them, which are weapons, and SK_RoleLod. With the one of the player.
	Check(Has(show.Ask({"list"}), "\"total\":2700,"), "all_but_the_weapons");
}

void Folders()
{
	Check(FolderOf("/Game/Aa/Character/Role/FemaleM/Xx/Model/Body.Body") == "/Game/Aa/Character/Role" && FolderOf("/Game/Role/RoleModel/Body.Body") == "/Game/Role" && FolderOf("/Game/BaseRoles/Xx/Body.Body") == "/Game/BaseRoles" &&
		FolderOf("/Game/Stuff/Xx/Body.Body") == "/Game/Stuff", "the_folder_of_all");
}

}

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	Turns();
	Folders();
	Doubles();
	OneAfterTheOther();
	Lacking();
	Others();
	Crowd();
	return Finish("game_guests");
}
