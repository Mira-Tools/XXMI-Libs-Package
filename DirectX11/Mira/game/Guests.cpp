// Others beside the player's character, for dances of two, three and four. The
// game has one character in the scene; here are copies of it, or of somebody
// else whose mesh the game has, as actors that only this computer knows. They
// have no collision, nothing of the game's own hears of them, and nothing of a
// fight is read or changed. The stage (Mira/stage) has them dance, as it does
// everybody whom it sees drawn. Here they only come, stand and go.

#include "Features.h"
#include "Ground.h"
#include "People.h"
#include "Words.h"

#include "../Keys.h"
#include "../stage/company.h"
#include "../unreal/Bridge.h"

#include <algorithm>

namespace Mira::Game {
namespace {

constexpr size_t Most = 3;            // the stage has four parts, and the player dances one
constexpr const char *Double = "*";   // in place of a name

class Guests final : public Look {
	enum class Pose : uint8_t { None, Player, Animation, Original, Reference };
	struct Slot {
		std::string who;              // empty for nobody
		uint32_t version = 0;         // of the player's character that it is a copy of
		Person person;
		Copy copy;
		const char *state = "waiting";
		Pose pose = Pose::None;
		std::vector<UeWeakObjectHandle> pinned;
		UeWeakObjectHandle plays;
		bool dressed = false, placed = false, looked = false;
		int failures = 0;
		uint64_t again = 0;
	};
	struct Extra {                    // the lines that are no numbers
		std::array<std::string, Most> names;
		int key = 0;
		std::string key_name;
		bool Any() const { return std::any_of(names.begin(), names.end(), [](const std::string &name) { return !name.empty(); }); }
	} extra;

	std::array<Slot, Most> slots;
	People people;
	Person player;                    // what the player's character wears
	uint32_t version = 1;
	uint64_t look_at = 0, next = 0;
	bool away = false;                // sent off with the key
	bool key_down = false;
	bool quiet = false;               // no calls any more
	std::optional<bool> possible;
	std::vector<std::string> peculiar;
	std::string seen;                 // the player's character, for the report
	const char *registry = "not looked for yet";

	// Where the player stood when everybody was placed.
	struct { bool set = false; double x = 0, y = 0, z = 0, yaw = 0, floor = 0, lift = 0; } anchor;
	uint64_t afloat = 0;              // since when there is no ground below her
	double last[3]{};

	// --- What is wanted

	int Doubles() const { const double n = items[0].Or(0); return n > 0 ? int(n) : 0; }
	std::string Wanted(size_t slot) const
	{
		if (!extra.names[slot].empty())
			return extra.names[slot];
		// Doubles fill what is left over.
		size_t before = 0;
		for (size_t i = 0; i < slot; ++i)
			before += extra.names[i].empty();
		return int(before) < Doubles() ? Double : std::string();
	}
	bool Anybody() const { return Doubles() > 0 || extra.Any(); }

	// --- One of them

	void Clear(UeEngine &engine, Slot &slot)
	{
		// The actor first, as it uses what is kept.
		if (quiet) slot.copy.Drop();
		else slot.copy.Remove(engine);
		for (const auto &one : slot.pinned)
			engine.Unpin(one);
		slot.pinned.clear();
		slot.person = {};
		slot.pose = Pose::None;
		slot.plays = {};
		slot.dressed = slot.placed = slot.looked = false;
		slot.version = 0;
	}
	void Keep(UeEngine &engine, Slot &slot, void *asset)
	{
		if (std::none_of(slot.pinned.begin(), slot.pinned.end(), [&](const auto &one) { return engine.Alive(one) == asset; }) && engine.Pin(asset))
			slot.pinned.push_back(engine.Weak(asset));
	}
	void Fail(UeEngine &engine, const Scene &scene, Slot &slot, const char *what)
	{
		Clear(engine, slot);
		slot.again = scene.now + 2000ull * uint64_t(++slot.failures);
		slot.state = slot.failures < 3 ? "waiting" : "failed";
		Tell(engine, std::string(what) + (slot.failures < 3 ? ", tried again" : ", given up in this map"));
	}

	// Who it is a copy of, for one that has a name. False while there is nobody.
	bool Invite(UeEngine &engine, const Scene &scene, Slot &slot)
	{
		void *mesh = nullptr;
		std::string path;
		if (slot.who.front() == '/') {
			path = slot.who;
			if (IsCombat(Words(path))) {
				slot.state = "not_found";
				return false;
			}
		} else {
			const Candidate *const one = people.Find(slot.who);
			if (!one) {
				slot.state = people.Complete() ? "not_found" : "searching";
				return false;
			}
			path = one->path;
			mesh = engine.Alive(one->mesh);
			if (void *const actor = engine.Alive(one->actor)) {
				// What somebody wears who is out of sight can have been faded away.
				bool hidden = false;
				engine.GetFlag(actor, "bHidden", hidden);
				slot.person = Study(engine, actor, !hidden);
			}
		}
		if (slot.person.pieces.empty()) {
			bool failed = false;
			if (!mesh)
				mesh = engine.LoadQuietly(path, &failed);
			if (!mesh) {
				slot.state = failed ? "not_found" : "loading";
				return false;
			}
			slot.person = FromMesh(engine, mesh);
			if (slot.person.pieces.empty()) {
				slot.state = "not_found";
				return false;
			}
		}
		for (const auto &piece : slot.person.pieces)
			Keep(engine, slot, engine.Alive(piece.mesh));
		return true;
	}

	// Brings one of them a step further. True when it worked at something, which
	// was enough for this frame.
	bool Work(UeEngine &engine, const Scene &scene, size_t index)
	{
		Slot &slot = slots[index];
		if (const std::string who = Wanted(index); who != slot.who) {
			Clear(engine, slot);
			slot.who = who;
			slot.failures = 0;
			slot.again = 0;
			slot.state = "waiting";
		}
		if (slot.who.empty() || slot.failures >= 3 || scene.now < slot.again)
			return false;
		if (slot.copy.Any() && slot.copy.Broken(engine)) {
			Fail(engine, scene, slot, "one of them was taken out of the scene");
			return true;
		}
		const bool twin = slot.who == Double;
		if (twin && slot.version != version) {
			if (!slot.copy.Any() || !slot.person.Like(player))
				Clear(engine, slot);
			slot.person = player;
			slot.version = version;
			slot.dressed = false;
		}
		if (slot.person.pieces.empty() && !Invite(engine, scene, slot))
			return false;
		if (!slot.copy.Done()) {
			slot.state = "building";
			if (slot.copy.Build(engine, slot.person) == Copy::Step::Refused)
				Fail(engine, scene, slot, "the engine would not make a copy");
			scene.more = true;
			return true;
		}
		if (!twin && !slot.looked) {
			const auto person = people.IsPerson(engine, slot.copy.Part(engine, 0));
			if (!person)
				return false;
			slot.looked = true;
			if (!*person) {
				Clear(engine, slot);
				slot.failures = 3;
				slot.state = "not_a_person";
				return true;
			}
		}
		if (!std::exchange(slot.dressed, true)) {
			slot.copy.Dress(engine, slot.person);
			scene.more = true;
			return true;
		}
		Hold(engine, scene, slot);
		return false;
	}

	// The pose while she does not dance. She moves as somebody does, since the
	// stage only knows a skeleton that it has seen moving.
	void Hold(UeEngine &engine, const Scene &scene, Slot &slot)
	{
		Copy &copy = slot.copy;
		if (slot.who != Double)
			for (Piece &piece : slot.person.pieces)
				if (void *const from = engine.Alive(piece.from); !piece.materials.empty() && (!from || !IsSeen(engine, from))) {
					// What the original wears is faded away with it, and would keep it from going.
					piece.materials.clear();
					copy.Dress(engine, slot.person);
				}
		if (slot.who == Double) {
			bool all = true;
			for (size_t i = 0; i < copy.Size(); ++i) {
				void *const like = engine.Alive(slot.person.pieces[i].from);
				if (!like)
					continue; // until the player's character was looked at again
				all &= copy.Follow(engine, i, LeaderOf(engine, like));
				copy.ShowPiece(engine, i, IsShown(engine, like));
			}
			slot.pose = all ? Pose::Player : Pose::Reference;
			return;
		}
		void *const body = copy.Part(engine, 0), *const mesh = engine.GetObject(body, "SkeletalMesh"), *const skeleton = engine.GetObject(mesh, "Skeleton");
		void *const own = player.pieces.empty() ? nullptr : engine.Alive(player.pieces[0].from);
		void *const original = engine.Alive(slot.person.pieces[0].from);
		void *leader = nullptr;
		Pose pose = Pose::Reference;
		if (own && skeleton && engine.GetObject(engine.GetObject(own, "SkeletalMesh"), "Skeleton") == skeleton) {
			leader = LeaderOf(engine, own);
			pose = Pose::Player;
		} else {
			bool none = false;
			void *const animation = people.Idle(engine, scene, mesh, none);
			if (animation) {
				pose = Pose::Animation;
				if (slot.pose != pose || engine.Alive(slot.plays) != animation) {
					copy.Follow(engine, 0, nullptr);
					Keep(engine, slot, animation);
					if (engine.Call(body, "PlayAnimation").Set("NewAnimToPlay", animation).Set("bLooping", true).Run())
						slot.plays = engine.Weak(animation);
					else
						pose = Pose::Reference;
				}
			} else if (original && IsSeen(engine, original)) {
				leader = LeaderOf(engine, original);
				pose = Pose::Original;
			} else if (!none && slot.pose == Pose::None) {
				slot.state = "searching"; // and not seen before it is known how she stands
				return;
			}
		}
		for (size_t i = 0; i < copy.Size(); ++i)
			copy.Follow(engine, i, leader ? leader : i ? body : nullptr);
		if (leader)
			slot.plays = {};
		slot.pose = pose;
	}

	// --- Where they stand

	struct Spot { double right, ahead; };
	Spot SpotOf(size_t slot) const
	{
		static constexpr Spot line[Most] = {{1, 0}, {-1, 0}, {2, 0}}, arc[Most] = {{.87, -.5}, {-.87, -.5}, {0, -1}}, behind[Most] = {{0, -1}, {1, -1}, {-1, -1}};
		const Item &formation = items[1];
		const Spot &spot = (formation.Is("arc") ? arc : formation.Is("behind") ? behind : line)[slot];
		const double apart = items[2].Or(1.2) * 100;
		return {spot.right * apart, spot.ahead * apart};
	}

	void Place(UeEngine &engine, const Scene &scene, void *character)
	{
		UeCall where = engine.Call(engine.Alive(player.pieces[0].from), "K2_GetComponentToWorld"), turn = engine.Call(character, "K2_GetActorRotation");
		if (!where.Run() || !turn.Run())
			return;
		const auto at = where.As<Transform>();
		const double now[3] = {at.place[0], at.place[1], at.place[2]};
		const auto apart = [&](double x, double y, double z) { return std::sqrt((now[0] - x) * (now[0] - x) + (now[1] - y) * (now[1] - y) + (now[2] - z) * (now[2] - z)); };
		const bool rests = apart(last[0], last[1], last[2]) < 10;
		std::copy_n(now, 3, last);

		// They come after her once she stands still somewhere else, or is far ahead. A dance is built on where they are.
		const bool dancing = mira::stage::company().dancing;
		const double behind = anchor.set ? apart(anchor.x, anchor.y, anchor.z) : 0;
		if (!anchor.set || (!dancing && behind > 300 && (rests || behind > 1000))) {
			GroundAnswer floor;
			const bool knows = GroundBelow(engine, character, {now[0], now[1], now[2]}, 60, 120, floor);
			// In the air or in water there is nothing to stand on.
			if (!knows || floor.hit)
				afloat = 0;
			else if (!afloat)
				afloat = scene.now;
			if (afloat && (anchor.set ? behind < 3000 : scene.now < afloat + 3000))
				return;
			const bool stands = knows && floor.hit;
			anchor = {true, now[0], now[1], now[2], turn.Vector().y, stands ? floor.height : now[2], stands ? std::clamp(now[2] - floor.height, -30., 30.) : 0};
			for (Slot &slot : slots)
				slot.placed = false;
		}
		const double angle = anchor.yaw / 57.29577951308232, c = std::cos(angle), s = std::sin(angle);
		for (size_t i = 0; i < Most; ++i) {
			Slot &slot = slots[i];
			if (slot.placed || !slot.copy.Done() || !slot.dressed || slot.pose == Pose::None)
				continue;
			const Spot spot = SpotOf(i);
			const double x = anchor.x + c * spot.ahead - s * spot.right, y = anchor.y + s * spot.ahead + c * spot.right;
			GroundAnswer floor;
			const bool hit = GroundBelow(engine, character, {x, y, anchor.floor}, 150, 300, floor) && floor.hit;
			Transform to = Then(slot.person.actor.IsSet() ? slot.person.stance : player.stance, Facing(anchor.yaw));
			to.place[0] = float(x);
			to.place[1] = float(y);
			to.place[2] = float((hit ? floor.height : anchor.floor) + anchor.lift);
			slot.placed = slot.copy.Stand(engine, to);
			if (!slot.placed)
				Tell(engine, "one of them cannot be put anywhere");
		}
	}

	void Curtain(UeEngine &engine, bool open)
	{
		for (Slot &slot : slots) {
			const bool ready = slot.copy.Done() && slot.dressed && slot.placed;
			if (slot.copy.Any())
				slot.copy.Show(engine, open && ready);
			if (ready)
				slot.state = slot.copy.Shown() ? "here" : "hidden";
		}
		if (std::any_of(slots.begin(), slots.end(), [](const Slot &slot) { return slot.copy.Shown(); }))
			mira::stage::company().gather(float(last[0]), float(last[1]), float(last[2]));
		else
			mira::stage::company().leave();
	}

	void WatchKey()
	{
		if (!extra.key)
			return;
		DWORD owner = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &owner);
		const bool down = owner == GetCurrentProcessId() && KeyDown(extra.key);
		if (down && !std::exchange(key_down, down))
			Send(!away);
		key_down = down;
	}
	void Send(bool off)
	{
		away = off;
		next = 0;
		if (!off)
			anchor.set = false; // beside the player, wherever that is now
	}

	// What the player's character is made of. Another one is noticed at once, and other clothes in a second.
	void Watch(UeEngine &engine, const Scene &scene, void *character)
	{
		if (character == engine.Alive(player.actor) && scene.now < look_at)
			return;
		look_at = scene.now + 1000;
		if (character == engine.Alive(player.actor) && MarkOf(engine, character) == player.mark)
			return;
		player = Study(engine, character, true);
		player.actor = engine.Weak(character); // also of one without a mesh, which need not be looked at all the time
		++version;
		if (!player.pieces.empty() && seen.empty()) {
			void *const body = engine.Alive(player.pieces[0].from);
			peculiar = Peculiar(engine, body);
		}
		seen.clear();
		for (const Piece &piece : player.pieces) {
			void *const mesh = engine.Alive(piece.mesh);
			seen += (seen.empty() ? "  character: " : "\n  part: ") + piece.name + ", mesh " + engine.NameOf(mesh) + ", skeleton " + engine.NameOf(engine.GetObject(mesh, "Skeleton")) + ", " +
				std::to_string(std::count_if(piece.materials.begin(), piece.materials.end(), [](const auto &one) { return one.IsSet(); })) + " materials of its own";
			if (piece.on >= 0)
				seen += ", on " + player.pieces[size_t(piece.on)].name + (piece.socket.IsNone() ? "" : " at " + engine.Text(piece.socket));
			if (void *const leader = LeaderOf(engine, engine.Alive(piece.from)); leader != engine.Alive(piece.from))
				seen += ", with the bones of " + engine.NameOf(leader);
		}
		if (!player.left.empty()) {
			seen += "\n  left out: ";
			for (size_t i = 0; i < player.left.size(); ++i)
				seen += (i ? ", " : "") + player.left[i];
		}
	}

	bool IsMine(const void *actor) const
	{
		return std::any_of(slots.begin(), slots.end(), [&](const Slot &slot) { return slot.copy.IsMine(actor); });
	}
	bool Look_(UeEngine &engine, const Scene &scene)
	{
		return people.Step(engine, scene, player, [this](const void *actor) { return IsMine(actor); });
	}

	void ClearAll(UeEngine &engine)
	{
		for (Slot &slot : slots) {
			Clear(engine, slot);
			slot.who.clear();
			slot.state = "waiting";
			slot.failures = 0;
			slot.again = 0;
		}
		anchor.set = false;
		mira::stage::company().leave();
	}

public:
	Guests() : Look("guests", {{"count", "off", 0, double(Most)}, {"formation", "line arc behind"}, {"distance", "", .6, 5}}) {}

	uint32_t Pace() const override { return !Anybody() ? 500 : extra.key ? 16 : 100; }
	bool SetMore() const override { return extra.Any(); }

	void Act(UeEngine &engine, const Scene &scene) override
	{
		quiet = false;
		if (!Anybody()) {
			if (std::any_of(slots.begin(), slots.end(), [](const Slot &slot) { return !slot.who.empty(); }))
				ClearAll(engine);
			people.Rest();
			for (Item &item : items)
				if (item.set)
					item.state = State::Held;
			return;
		}
		if (possible == false) {
			for (Item &item : items)
				if (item.set)
					item.state = State::Unsupported;
			return;
		}
		if (!possible) {
			possible = Copy::Possible(engine);
			if (possible == false)
				Tell(engine, "the engine lacks a function that it takes, see the report");
			return;
		}
		WatchKey();
		// The key has to be looked at more often than the rest.
		if (scene.now < next)
			return;
		next = scene.now + 80;
		void *const character = engine.Character();
		if (character)
			Watch(engine, scene, character);
		if (!character || player.pieces.empty()) {
			// A moment without anybody to stand beside, as between two maps.
			Curtain(engine, false);
			items[0].state = State::Waiting;
			return;
		}
		bool worked = false;
		for (size_t i = 0; i < Most && !worked && !scene.slice.Used(); ++i)
			worked = Work(engine, scene, i);
		if (!worked)
			Place(engine, scene, character);
		bool hidden = false;
		engine.GetFlag(character, "bHidden", hidden);
		Curtain(engine, !away && !hidden);
		// Everybody is only looked at while somebody who was asked for is not known.
		if (!std::any_of(slots.begin(), slots.end(), [](const Slot &slot) { return !slot.who.empty() && slot.who != Double && slot.failures < 3 && (slot.person.pieces.empty() || !slot.looked); }))
			people.Rest();
		else if (!scene.slice.Used())
			Look_(engine, scene);

		const auto here = [](const Slot &slot) { return slot.who == Double && slot.copy.Done(); };
		const auto given_up = [](const Slot &slot) { return slot.who == Double && slot.failures >= 3; };
		if (items[0].set)
			items[0].state = std::any_of(slots.begin(), slots.end(), given_up) ? State::Unsupported : int(std::count_if(slots.begin(), slots.end(), here)) >= std::min(Doubles(), int(Most)) ? State::Held : State::Waiting;
		for (Item *const item : {&items[1], &items[2]})
			if (item->set)
				item->state = anchor.set ? State::Held : State::Waiting;
		if (scene.more)
			next = 0;
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		quiet = !calls;
		ClearAll(engine);
		people.Rest();
		away = false;
	}

	void Forget(UeEngine &engine) override
	{
		ClearAll(engine);
		people.Forget();
		player = {};
		++version;
		look_at = next = 0;
		seen.clear();
	}

	void Reset() override { extra = {}; }
	bool ReadMore(std::string_view id, std::string_view value) override
	{
		const bool game = Unreal::Lower(value) == "game" || Unreal::Lower(value) == "off";
		if (id == "key") {
			const int key = game ? 0 : key_named ? key_named(value) : 0;
			if (!game && !key)
				return false;
			extra.key = key;
			extra.key_name = game ? "" : std::string(value);
			key_down = true; // until it was seen up
			return true;
		}
		for (size_t i = 0; i < Most; ++i)
			if (id == "guest" + std::to_string(i + 1)) {
				if (value.empty() || value.size() > 400 || value.find_first_of(" \t*") != value.npos)
					return false;
				extra.names[i] = game ? "" : std::string(value);
				return true;
			}
		return false;
	}
	std::shared_ptr<void> Keepsake() override { return std::make_shared<Extra>(extra); }
	void Recall(const std::shared_ptr<void> &was) override { extra = *std::static_pointer_cast<Extra>(was); }
	void Changed() override
	{
		anchor.set = false;
		next = 0;
		for (Slot &slot : slots) {
			slot.failures = 0;
			slot.again = 0;
		}
	}

	bool Survey(UeEngine &engine, const Scene &scene) override
	{
		static constexpr struct { const char *cls, *functions; } Needs[] = {
			{"GameplayStatics", "BeginDeferredActorSpawnFromClass FinishSpawningActor BreakHitResult"},
			{"Actor", "AddComponentByClass FinishAddComponent K2_DestroyActor SetActorHiddenInGame SetActorEnableCollision K2_GetActorRotation WasRecentlyRendered"},
			{"SkeletalMeshComponent", "SetSkeletalMesh SetMasterPoseComponent SetMaterial SetCollisionEnabled GetCollisionEnabled GetNumBones GetBoneName GetBoneIndex PlayAnimation GetSocketTransform "
				"K2_GetComponentToWorld K2_SetWorldTransform K2_AttachToComponent SetVisibility SetCustomPrimitiveDataFloat"},
			{"KismetSystemLibrary", "LineTraceSingle LoadAsset"}};
		for (const auto &[cls, functions] : Needs)
			for (std::string_view rest = functions; !rest.empty();) {
				const size_t end = std::min(rest.find(' '), rest.size());
				NoteFunction(cls, rest.substr(0, end));
				rest.remove_prefix(std::min(end + 1, rest.size()));
			}
		if (!possible)
			possible = Copy::Possible(engine);
		const auto is = people.files.Look(engine);
		registry = is == Registry::Is::Searching ? "being looked for" : is == Registry::Is::Missing ? "not there, so only who is loaded can come" :
			people.files.Knows(engine, "/Game") ? "there, and knows the game's files" : "there, but empty, so only who is loaded can come";
		void *const character = engine.Character();
		if (!character || !possible || is == Registry::Is::Searching)
			return false;
		Watch(engine, scene, character);
		if (player.pieces.empty())
			return false;
		void *const body = engine.Alive(player.pieces[0].from);
		for (const char *const property : {"OverrideMaterials", "MasterPoseComponent", "BoundsScale", "CustomDepthStencilValue", "LightingChannels"})
			Note(std::string("SkeletalMeshComponent.") + property, bool(engine.Property(body, property)));
		Note("SkeletalMesh.Skeleton", bool(engine.Property(engine.Alive(player.pieces[0].mesh), "Skeleton")));
		return people.LearnBones(engine, scene, body);
	}

	std::optional<bool> Usable(UeEngine &, const Item &) override { return possible; }

	void DescribeMore(std::string &out) const override
	{
		const auto list = [&](const char *what, const std::vector<std::string> &names) {
			out += what;
			for (size_t i = 0; i < names.size(); ++i)
				out += (i ? ", " : "") + names[i];
			out += names.empty() ? "none\n" : "\n";
		};
		out += seen.empty() ? "  character: none seen yet\n" : seen + "\n";
		list("  set on the body by the game, and not on copies: ", peculiar);
		list("  bones to know a person by: ", people.Bones());
		out += std::string("  asset registry: ") + registry + "\n";
		if (!people.Folder().empty())
			out += "  meshes of characters in the files: " + std::to_string(people.Listed()) + " below " + people.Folder() + "\n";
		if (people.Complete())
			out += "  can be asked: " + std::to_string(people.All().size()) + "\n";
		for (size_t i = 0; i < Most; ++i)
			if (!slots[i].who.empty())
				out += "  " + std::to_string(i + 1) + ": " + (slots[i].who == Double ? "a double" : slots[i].who) + ", " + slots[i].state + ", pose " + NameOf(slots[i].pose) + "\n";
	}

	static const char *NameOf(Pose pose)
	{
		static constexpr const char *names[] = {"none", "player", "animation", "original", "reference"};
		return names[size_t(pose)];
	}

	void More(UeEngine &engine, JsonWriter &out) override
	{
		out.field("hidden", away).field("most", Most).key("key");
		if (extra.key) out.text(extra.key_name);
		else out.null();
		out.key("guests").open('[');
		for (size_t i = 0; i < Most; ++i) {
			const Slot &slot = slots[i];
			const std::string who = Wanted(i);
			if (who.empty())
				continue;
			out.open('{').field("slot", i + 1).field("double", who == Double).key("who");
			if (who == Double) out.null();
			else out.text(who);
			out.key("name");
			if (slot.person.pieces.empty()) out.null();
			else out.text(engine.NameOf(engine.Alive(slot.person.pieces[0].mesh)));
			out.field("state", who == slot.who ? slot.state : "waiting").field("pose", NameOf(slot.pose)).field("parts", slot.copy.Size()).close('}');
		}
		out.close(']');
	}

	std::optional<Control::Error> Command(UeEngine &engine, std::span<const std::string> words, JsonWriter &out) override
	{
		using Control::Error;
		if (words[0] == "hide" || words[0] == "show") {
			if (words.size() != 1)
				return Error::Malformed;
			Send(words[0] == "hide");
			return Error::None;
		}
		if (words[0] != "list")
			return Error::NotFound;
		uint32_t offset = 0;
		if (words.size() > 2 || (words.size() == 2 && !Control::whole(words[1], offset)))
			return Error::Malformed;
		// The first answer waits until everybody was looked at.
		Scene scene;
		scene.now = GetTickCount64();
		if (void *const character = engine.Character())
			Watch(engine, scene, character);
		if (player.pieces.empty())
			return Error::Unavailable;
		if (!offset)
			people.Renew(scene.now);
		if (!Look_(engine, scene))
			return {};
		if (!extra.Any())
			people.Rest();
		const auto &all = people.All();
		out.key("people").open('[');
		size_t at = offset;
		for (; at < all.size() && at < size_t(offset) + 200; ++at)
			out.open('{').field("id", std::string_view(all[at].id)).field("name", std::string_view(all[at].name)).field("source", all[at].source)
				.field("loaded", all[at].mesh.IsSet()).close('}');
		out.close(']').field("total", all.size()).field("registry", registry).key("next");
		if (at < all.size()) out.integer(int64_t(at));
		else out.null();
		return Error::None;
	}
};

}

std::unique_ptr<Look> MakeGuests() { return std::make_unique<Guests>(); }

}
