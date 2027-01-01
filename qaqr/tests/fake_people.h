#pragma once

// Characters with skinned meshes, skeletons, materials and clothes on the made-up engine, actors that a feature makes of
// its own, and the list of the game's files. What the functions do is what Unreal 4.26 does, as far as it can be asked.

#include "fake_scene.h"
#include "../../DirectX11/Mira/game/Ground.h"
#include "../../DirectX11/Mira/game/Held.h"
#include "../../DirectX11/Mira/game/Person.h"

#include <set>

namespace unreal_test {

using Mira::Game::Transform;

class FakePeople : public FakeScene {
public:
	static constexpr uint32_t Leader = 0x4a0, Materials = 0x4b0, Draw = 0x4c0, Stencil = 0x4c4, Bounds = 0x4c8, Channels = 0x4cc, Data = 0x4d0, Skeleton_ = 0x40, Length = 0x50, Additive = 0x54, Socket = 0xc8;
	uint8_t *skinned = nullptr, *mesh_base = nullptr, *primitive = nullptr, *skeleton_class = nullptr, *material_class = nullptr, *animation_class = nullptr, *registry = nullptr, *system = nullptr;
	std::map<const uint8_t *, std::vector<std::string>> bones;       // of a mesh
	std::map<const uint8_t *, Transform> at;                         // from its parent, for what is not at 0x11c
	std::map<std::pair<const uint8_t *, std::string>, Transform> sockets; // of a mesh
	std::map<const uint8_t *, int> collision;                        // 3 until it is switched off
	std::map<const uint8_t *, uint8_t *> playing;
	std::map<uint8_t *, std::vector<uint8_t *>> ours;                // actors that were made, and their components
	std::set<const uint8_t *> joined, unseen;
	std::vector<std::pair<std::string, std::string>> listing;        // class and path of the files the registry knows
	int registry_calls = 0, made = 0, calls = 0, pieces_refused = 0;
	std::function<float(float x, float y)> floor = [](float, float) { return 0.f; };
	bool has_floor = true;

	static std::vector<std::string> Human(const std::string &hair = "Hair")
	{
		return {"Root", "Bip001", "Bip001Pelvis", "Bip001Spine", "Bip001Head", hair + "_1", "Bip001LHand", "Bip001LHandTwist", "Bip001RHand", "Bip001LFoot", "Bip001RFoot", "WeaponProp01"};
	}

	FakePeople()
	{
		const auto super = [&](uint8_t *cls) { return Get<uint8_t *>(cls, layout.struct_super); };
		skinned = super(mesh_component_class);
		mesh_base = super(skinned);
		primitive = super(mesh_base);
		skeleton_class = Class("Skeleton");
		material_class = Class("MaterialInstanceDynamic");
		animation_class = Class("AnimSequence");
		for (int32_t i = 0; i < Count(); ++i)
			if (void *const object = GetBridge().ObjectAt(i); object && GetBridge().ObjectName(object) == "KismetSystemLibrary")
				system = static_cast<uint8_t *>(object);
		MakeProperties();
		MakeComponents();
		MakeActors();
		MakeFloor();
		MakeRegistry();
		// The hero: a body, hair on the head, a coat with the bones of the body, a sword in the hand and its tassel.
		Dress(pawn_mesh, "SK_Hero", "SKEL_Hero", Human(), 2);
		hair = Wear(pawn, pawn_mesh, "Hair0", "SK_HeroHair", "Bip001Head", 1);
		coat = Wear(pawn, pawn_mesh, "Coat", "SK_HeroCoat", "", 1);
		Lead(coat, pawn_mesh);
		sword = Wear(pawn, pawn_mesh, "Weapon0", "SK_Sword", "WeaponProp01", 1);
		tassel = Wear(pawn, sword, "Tassel", "SK_Tassel", "", 1);
		at[hair] = {{0, 0, 0, 1}, {1, 2, 3, 0}, {1, 1, 1, 0}};
		sockets[{Get<uint8_t *>(pawn_mesh, 0x480), "Bip001Head"}] = {{0, 0, .70710678f, .70710678f}, {0, 0, 150, 0}, {1, 1, 1, 0}};
		at[pawn_mesh] = {{0, 0, -.70710678f, .70710678f}, {0, 0, -90, 0}, {1, 1, 1, 0}}; // as the game's are
		Put(pawn_mesh, Stencil, 7);
		pawn_mesh[Draw] = 1 | 2 | 8; // a shadow, custom depth, and something of the vendor's
		Put(RootOf(pawn), 0x11c, Float3{1000, 2000, 90});
	}
	uint8_t *hair, *coat, *sword, *tassel;

	// A mesh, its skeleton and materials of its own for a component.
	void Dress(uint8_t *component, const std::string &mesh, const std::string &skeleton, std::vector<std::string> names, int materials, const std::string &folder = "/Game/Character/Role/")
	{
		Put(component, 0x480, Mesh(folder + mesh + "/Model/" + mesh + "." + mesh, skeleton, std::move(names)));
		component[0x14c] = 0x20;
		std::vector<uint8_t *> list;
		for (int i = 0; i < materials; ++i)
			list.push_back(Object("MID_" + mesh, material_class, component));
		Paint(component, list);
	}
	void Paint(uint8_t *component, const std::vector<uint8_t *> &list)
	{
		uint8_t *const data = Blob(list.size() * 8 + 8);
		std::memcpy(data, list.data(), list.size() * 8);
		Put(component, Materials, data);
		Put(component, Materials + 8, int32_t(list.size()));
		Put(component, Materials + 12, int32_t(list.size()));
	}
	std::vector<uint8_t *> Painted(const uint8_t *component) const
	{
		std::vector<uint8_t *> out(size_t(Get<int32_t>(component, Materials + 8)));
		if (!out.empty())
			std::memcpy(out.data(), Get<uint8_t *>(component, Materials), out.size() * 8);
		return out;
	}
	uint8_t *Mesh(const std::string &path, const std::string &skeleton, std::vector<std::string> names, bool file = false)
	{
		const size_t dot = path.rfind('.');
		uint8_t *const mesh = file ? File(path, skeletal_mesh_class) : Object(path.substr(dot + 1), skeletal_mesh_class, Package(path.substr(0, dot)));
		if (!skeleton.empty()) {
			uint8_t *&bones_of = skeletons[skeleton];
			if (!bones_of)
				bones_of = Object(skeleton, skeleton_class, Package("/Game/Character/Skeletons/" + skeleton));
			Put(mesh, Skeleton_, bones_of);
		}
		bones[mesh] = std::move(names);
		return mesh;
	}
	uint8_t *Animation(const std::string &path, const std::string &skeleton, float length = 2, bool additive = false, bool file = false)
	{
		const size_t dot = path.rfind('.');
		uint8_t *const one = file ? File(path, animation_class) : Object(path.substr(dot + 1), animation_class, Package(path.substr(0, dot)));
		Put(one, Skeleton_, skeletons[skeleton]);
		Put(one, Length, length);
		one[Additive] = additive;
		return one;
	}
	uint8_t *Wear(uint8_t *actor, uint8_t *parent, const std::string &name, const std::string &mesh, const std::string &socket, int materials)
	{
		uint8_t *const component = Component(name, mesh_component_class, actor, parent);
		Dress(component, mesh, "SKEL_" + mesh, {"Root"}, materials);
		if (!socket.empty())
			Put(component, Socket, Name(socket));
		return component;
	}
	void Lead(uint8_t *component, uint8_t *leader)
	{
		Put(component, Leader, leader ? Get<int32_t>(leader, layout.object_index) : -1);
		Put(component, Leader + 4, leader ? Serial(leader) : 0);
	}
	uint8_t *LeaderOf(const uint8_t *component)
	{
		return static_cast<uint8_t *>(GetBridge().ResolveWeak(Get<int32_t>(component, Leader), Get<int32_t>(component, Leader + 4)));
	}
	// Somebody else in the world.
	uint8_t *Somebody(const std::string &name, const std::string &mesh, const std::string &skeleton, std::vector<std::string> names, const std::string &folder = "/Game/Character/Role/", bool seen = true)
	{
		uint8_t *const actor = Actor(name, character_class, mesh + "_unused");
		uint8_t *const component = Get<uint8_t *>(actor, 0x280);
		Dress(component, mesh, skeleton, std::move(names), 2, folder);
		if (!seen) {
			actor[0x58] |= 0x20;
			unseen.insert(actor);
		}
		return actor;
	}

	Transform WorldOf(uint8_t *component)
	{
		Transform own;
		if (const auto known = at.find(component); known != at.end()) {
			own = known->second;
		} else {
			own = Mira::Game::Facing(Get<Float3>(component, 0x128).y);
			const auto place = Get<Float3>(component, 0x11c);
			own.place[0] = place.x, own.place[1] = place.y, own.place[2] = place.z;
		}
		uint8_t *const parent = Get<uint8_t *>(component, 0xc0);
		if (!parent)
			return own;
		Transform from = WorldOf(parent);
		if (const auto socket = sockets.find({Get<uint8_t *>(parent, 0x480), TextOf(Get<UeFName>(component, Socket))}); socket != sockets.end())
			from = Mira::Game::Then(socket->second, from);
		return Mira::Game::Then(own, from);
	}

	// Those of ours that can be seen now.
	std::vector<uint8_t *> Here() const
	{
		std::vector<uint8_t *> out;
		for (uint8_t *const actor : spawned)
			if (!(actor[0x58] & 0x20))
				out.push_back(actor);
		return out;
	}
	uint8_t *PartOf(uint8_t *actor, const std::string &mesh)
	{
		for (uint8_t *const component : ours[actor])
			if (GetBridge().ObjectName(Get<uint8_t *>(component, 0x480)) == mesh)
				return component;
		return nullptr;
	}
	// As when the game leaves with everything that was in the map.
	void Leave(uint8_t *actor)
	{
		for (uint8_t *const component : ours[actor])
			Destroy(component);
		ours.erase(actor);
		Destroy(actor);
		std::erase(spawned, actor);
	}
	bool Ours(const uint8_t *component) const
	{
		return std::any_of(ours.begin(), ours.end(), [&](const auto &one) { return std::find(one.second.begin(), one.second.end(), component) != one.second.end(); });
	}

private:
	std::map<std::string, uint8_t *> skeletons;

	void MakeProperties()
	{
		Property(skinned, "MasterPoseComponent", "WeakObjectProperty", Leader, 8, skinned);
		Property(mesh_base, "OverrideMaterials", "ArrayProperty", Materials, 16, Field("Inner", "ObjectProperty", 0, 8, material_class));
		uint8_t bit = 1;
		for (const char *const name : {"CastShadow", "bRenderCustomDepth", "bGenerateOverlapEvents", "bVendorFaceShadow"}) {
			Bits(Property(primitive, name, "BoolProperty", Draw, 1), 1, 0, bit, bit);
			bit = uint8_t(bit << 1);
		}
		Property(primitive, "CustomDepthStencilValue", "IntProperty", Stencil, 4);
		Property(primitive, "BoundsScale", "FloatProperty", Bounds, 4);
		Property(primitive, "LightingChannels", "StructProperty", Channels, 4, Struct("LightingChannels", 4, 1, "/Script/Engine"));
		uint8_t *const data = Struct("CustomPrimitiveData", 16, 8, "/Script/Engine");
		Property(data, "Data", "ArrayProperty", 0, 16, Field("Inner", "FloatProperty", 0, 4));
		Property(primitive, "CustomPrimitiveDataInternal", "StructProperty", Data, 16, data);
		Property(skeletal_mesh_class, "Skeleton", "ObjectProperty", Skeleton_, 8, skeleton_class);
		Property(animation_class, "Skeleton", "ObjectProperty", Skeleton_, 8, skeleton_class);
		Property(animation_class, "SequenceLength", "FloatProperty", Length, 4);
		Property(animation_class, "AdditiveAnimType", "ByteProperty", Additive, 1);
		DefaultOf(mesh_component_class)[Draw] = 1 | 4;
		Put(DefaultOf(mesh_component_class), Bounds, 1.f);
	}

	FakeFunction &Does(void *cls, const std::string &name, std::vector<FakeParam> params, std::function<void(FakeCall &)> run)
	{
		return Function(cls, name, params, [this, run = std::move(run)](FakeCall &c) {
			++calls;
			run(c);
		});
	}

	void MakeComponents()
	{
		uint8_t *const scene = scene_component_class;
		const FakeParam sweep{"bSweep", "BoolProperty", 1}, hit{"SweepHitResult", "StructProperty", 0x88, FakeParam::Out}, teleport{"bTeleport", "BoolProperty", 1};
		Does(scene, "K2_GetComponentToWorld", {{"", "StructProperty", 48, FakeParam::Return, transform}}, [this](FakeCall &c) { c.Set("", WorldOf(c.object)); });
		Does(scene, "K2_SetWorldTransform", {{"NewTransform", "StructProperty", 48, FakeParam::In, transform}, sweep, hit, teleport}, [this](FakeCall &c) {
			Check(!Get<uint8_t *>(c.object, 0xc0) && !c.Get<bool>("bSweep"), "only_the_body_is_put_somewhere");
			at[c.object] = c.Get<Transform>("NewTransform");
		});
		Does(scene, "K2_SetRelativeTransform", {{"NewRelativeTransform", "StructProperty", 48, FakeParam::In, transform}, sweep, hit, teleport}, [this](FakeCall &c) { at[c.object] = c.Get<Transform>("NewRelativeTransform"); });
		Does(scene, "GetSocketTransform", {{"InSocketName", "NameProperty", 8}, {"TransformSpace", "ByteProperty", 1}, {"", "StructProperty", 48, FakeParam::Return, transform}}, [this](FakeCall &c) {
			Transform out = WorldOf(c.object);
			if (const auto socket = sockets.find({Get<uint8_t *>(c.object, 0x480), TextOf(c.Get<UeFName>("InSocketName"))}); socket != sockets.end())
				out = Mira::Game::Then(socket->second, out);
			c.Set("", out);
		});
		Does(scene, "K2_AttachToComponent", {{"Parent", "ObjectProperty", 8}, {"SocketName", "NameProperty", 8}, {"LocationRule", "ByteProperty", 1}, {"RotationRule", "ByteProperty", 1}, {"ScaleRule", "ByteProperty", 1},
				{"bWeldSimulatedBodies", "BoolProperty", 1}, {"", "BoolProperty", 1, FakeParam::Return}}, [this](FakeCall &c) {
			Check(Ours(c.object) && Ours(c.Get<uint8_t *>("Parent")) && !c.Get<bool>("bWeldSimulatedBodies"), "ours_hang_on_ours");
			if (c.Get<uint8_t>("LocationRule") == 2)
				at[c.object] = {};
			Put(c.object, Socket, c.Get<UeFName>("SocketName"));
			Attach(c.object, c.Get<uint8_t *>("Parent"));
			c.Set("", true);
		});
		Does(scene, "SetVisibility", {{"bNewVisibility", "BoolProperty", 1}, {"bPropagateToChildren", "BoolProperty", 1}}, [](FakeCall &c) {
			c.object[0x14c] = uint8_t((c.object[0x14c] & ~0x20) | (c.Get<bool>("bNewVisibility") ? 0x20 : 0));
		});
		Does(primitive, "SetCollisionEnabled", {{"NewType", "ByteProperty", 1}}, [this](FakeCall &c) { collision[c.object] = c.Get<uint8_t>("NewType"); });
		Does(primitive, "GetCollisionEnabled", {{"", "ByteProperty", 1, FakeParam::Return}}, [this](FakeCall &c) { c.Set("", uint8_t(collision.contains(c.object) ? collision[c.object] : 3)); });
		Does(primitive, "SetMaterial", {{"ElementIndex", "IntProperty", 4}, {"Material", "ObjectProperty", 8}}, [this](FakeCall &c) {
			Check(Ours(c.object), "only_copies_are_painted");
			auto list = Painted(c.object);
			const auto index = size_t(c.Get<int32_t>("ElementIndex"));
			list.resize(std::max(list.size(), index + 1));
			list[index] = c.Get<uint8_t *>("Material");
			Paint(c.object, list);
		});
		Does(primitive, "SetCustomPrimitiveDataFloat", {{"DataIndex", "IntProperty", 4}, {"Value", "FloatProperty", 4}}, [this](FakeCall &c) { Check(Ours(c.object), "only_copies_get_numbers"); });
		Does(skinned, "SetSkeletalMesh", {{"NewMesh", "ObjectProperty", 8}, {"bReinitPose", "BoolProperty", 1}}, [this](FakeCall &c) {
			Check(Ours(c.object), "only_copies_get_a_mesh");
			Put(c.object, 0x480, c.Get<uint8_t *>("NewMesh"));
		});
		Does(skinned, "SetMasterPoseComponent", {{"NewMasterBoneComponent", "ObjectProperty", 8}, {"bForceUpdate", "BoolProperty", 1}}, [this](FakeCall &c) {
			Check(Ours(c.object), "only_copies_follow");
			uint8_t *const leader = c.Get<uint8_t *>("NewMasterBoneComponent");
			Check(!leader || !LeaderOf(leader), "one_that_follows_has_no_bones_of_its_own");
			Lead(c.object, leader);
		});
		Does(skinned, "GetNumBones", {{"", "IntProperty", 4, FakeParam::Return}}, [this](FakeCall &c) { c.Set("", int32_t(bones[Get<uint8_t *>(c.object, 0x480)].size())); });
		Does(skinned, "GetBoneName", {{"BoneIndex", "IntProperty", 4}, {"", "NameProperty", 8, FakeParam::Return}}, [this](FakeCall &c) { c.Set("", Name(bones[Get<uint8_t *>(c.object, 0x480)][size_t(c.Get<int32_t>("BoneIndex"))])); });
		Does(skinned, "GetBoneIndex", {{"BoneName", "NameProperty", 8}, {"", "IntProperty", 4, FakeParam::Return}}, [this](FakeCall &c) {
			const auto &all = bones[Get<uint8_t *>(c.object, 0x480)];
			const auto known = std::find(all.begin(), all.end(), TextOf(c.Get<UeFName>("BoneName")));
			c.Set("", known == all.end() ? -1 : int32_t(known - all.begin()));
		});
		Does(mesh_component_class, "PlayAnimation", {{"NewAnimToPlay", "ObjectProperty", 8}, {"bLooping", "BoolProperty", 1}}, [this](FakeCall &c) {
			uint8_t *const one = c.Get<uint8_t *>("NewAnimToPlay");
			Check(Ours(c.object) && c.Get<bool>("bLooping") && Get<uint8_t *>(one, Skeleton_) == Get<uint8_t *>(Get<uint8_t *>(c.object, 0x480), Skeleton_) && !LeaderOf(c.object), "an_animation_for_these_bones");
			playing[c.object] = one;
		});
	}

	void MakeActors()
	{
		Does(actor_class, "K2_GetActorRotation", {{"", "StructProperty", 12, FakeParam::Return, rotator}}, [this](FakeCall &c) { c.Set("", Get<Float3>(RootOf(c.object), 0x128)); });
		Does(actor_class, "WasRecentlyRendered", {{"Tolerance", "FloatProperty", 4}, {"", "BoolProperty", 1, FakeParam::Return}}, [this](FakeCall &c) { c.Set("", !unseen.contains(c.object)); });
		Does(actor_class, "SetActorEnableCollision", {{"bNewActorEnableCollision", "BoolProperty", 1}}, [this](FakeCall &c) { collision[c.object] = c.Get<bool>("bNewActorEnableCollision"); });
		Does(statics, "BeginDeferredActorSpawnFromClass", {{"WorldContextObject", "ObjectProperty", 8}, {"ActorClass", "ClassProperty", 8}, {"SpawnTransform", "StructProperty", 48, FakeParam::In, transform},
				{"CollisionHandlingOverride", "ByteProperty", 1}, {"Owner", "ObjectProperty", 8}, {"", "ObjectProperty", 8, FakeParam::Return}}, [this](FakeCall &c) {
			Check(c.Get<uint8_t *>("WorldContextObject") == world, "things_are_made_in_the_world");
			uint8_t *const cls = c.Get<uint8_t *>("ActorClass");
			Check(cls == actor_class || GetBridge().ObjectName(cls) == "SkeletalMeshActor", "no_pawn_is_made");
			if (!can_spawn)
				return;
			++made;
			uint8_t *const actor = Object("Ours", cls, level);
			ours[actor];
			if (cls != actor_class) {
				uint8_t *const component = Object("SkeletalMeshComponent0", mesh_component_class, actor);
				component[0x14c] = 0x20;
				component[Draw] = 1 | 4;
				ours[actor].push_back(component);
				Put(actor, 0x130, component);
				Put(actor, 0x300, component);
			}
			spawned.push_back(actor);
			c.Set("", actor);
		});
		Does(statics, "FinishSpawningActor", {{"Actor", "ObjectProperty", 8}, {"SpawnTransform", "StructProperty", 48, FakeParam::In, transform}, {"", "ObjectProperty", 8, FakeParam::Return}}, [this](FakeCall &c) {
			uint8_t *const actor = c.Get<uint8_t *>("Actor");
			Check((actor[0x58] & 0x20) && collision.contains(actor) && !collision[actor], "nobody_sees_or_touches_it_when_it_comes");
			c.Set("", actor);
		});
		Does(actor_class, "K2_DestroyActor", {}, [this](FakeCall &c) {
			Check(ours.contains(c.object), "only_our_own_actors_go");
			Leave(c.object);
			++destroyed;
		});
	}

public:
	// Of Unreal 4.26. Without, every mesh gets an actor of its own.
	void LetAddPieces()
	{
		Does(actor_class, "AddComponentByClass", {{"Class", "ClassProperty", 8}, {"bManualAttachment", "BoolProperty", 1}, {"RelativeTransform", "StructProperty", 48, FakeParam::In, transform},
				{"bDeferredFinish", "BoolProperty", 1}, {"", "ObjectProperty", 8, FakeParam::Return}}, [this](FakeCall &c) {
			Check(c.Get<bool>("bDeferredFinish") && ours.contains(c.object), "a_component_is_prepared_before_it_joins");
			if (pieces_refused > 0 && pieces_refused--)
				return;
			uint8_t *const component = Object("OurMesh", c.Get<uint8_t *>("Class"), c.object);
			component[0x14c] = 0x20;
			component[Draw] = 1 | 4;
			ours[c.object].push_back(component);
			c.Set("", component);
		});
		Does(actor_class, "FinishAddComponent", {{"Component", "ObjectProperty", 8}, {"bManualAttachment", "BoolProperty", 1}, {"RelativeTransform", "StructProperty", 48, FakeParam::In, transform}}, [this](FakeCall &c) {
			uint8_t *const component = c.Get<uint8_t *>("Component");
			Check(collision.contains(component) && !collision[component] && !(component[Draw] & 4), "it_joins_without_collision");
			Check(Get<uint8_t *>(component, 0x480) != nullptr, "it_joins_with_its_mesh");
			at[component] = c.Get<Transform>("RelativeTransform");
			if (!c.Get<bool>("bManualAttachment"))
				Put(c.object, 0x130, component);
			joined.insert(component);
		});
	}
	void LetSpawnMeshes()
	{
		uint8_t *const cls = Class("SkeletalMeshActor", actor_class);
		Property(cls, "SkeletalMeshComponent", "ObjectProperty", 0x300, 8, mesh_component_class);
	}

private:
	void MakeFloor()
	{
		uint8_t *const hit = Struct("HitResult", 0x88, 4, "/Script/Engine");
		Does(system, "LineTraceSingle", {{"WorldContextObject", "ObjectProperty", 8}, {"Start", "StructProperty", 12, FakeParam::In, vector}, {"End", "StructProperty", 12, FakeParam::In, vector}, {"TraceChannel", "ByteProperty", 1},
				{"bTraceComplex", "BoolProperty", 1}, {"OutHit", "StructProperty", 0x88, FakeParam::Out, hit}, {"bIgnoreSelf", "BoolProperty", 1}, {"", "BoolProperty", 1, FakeParam::Return}}, [this](FakeCall &c) {
			Check(c.Get<bool>("bIgnoreSelf"), "not_the_character_itself");
			const auto from = c.Get<Float3>("Start"), to = c.Get<Float3>("End");
			const float height = floor(from.x, from.y);
			std::array<uint8_t, 0x88> out{};
			Put(out.data(), 0x1c, Float3{from.x, from.y, height});
			c.Set("OutHit", out);
			c.Set("", has_floor && from.z >= height && to.z <= height);
		});
		Does(statics, "BreakHitResult", {{"Hit", "StructProperty", 0x88, FakeParam::In, hit}, {"bInitialOverlap", "BoolProperty", 1, FakeParam::Out}, {"ImpactPoint", "StructProperty", 12, FakeParam::Out, vector},
				{"ImpactNormal", "StructProperty", 12, FakeParam::Out, vector}}, [](FakeCall &c) {
			c.Set("ImpactPoint", Get<Float3>(c.Get<std::array<uint8_t, 0x88>>("Hit").data(), 0x1c));
			c.Set("ImpactNormal", Float3{0, 0, 1});
		});
	}

	void MakeRegistry()
	{
		const std::string package = "/Script/AssetRegistry";
		uint8_t *const inner = Field("Inner", "NameProperty", 0, 8);
		uint8_t *const filter = Struct("ARFilter", 0xe8, 8, package), *const data = Struct("AssetData", 0x50, 8, package);
		uint32_t place = 0;
		for (const char *const name : {"PackageNames", "PackagePaths", "ObjectPaths", "ClassNames"})
			Property(filter, name, "ArrayProperty", std::exchange(place, place + 16), 16, inner);
		place = 0xe0;
		for (const char *const name : {"bRecursivePaths", "bRecursiveClasses", "bIncludeOnlyOnDiskAssets"})
			Property(filter, name, "BoolProperty", place++, 1);
		place = 0;
		for (const char *const name : {"ObjectPath", "PackageName", "PackagePath", "AssetName", "AssetClass"})
			Property(data, name, "NameProperty", std::exchange(place, place + 8), 8);
		// Its functions are those of an interface, which the class of the object does not show.
		uint8_t *const face = Class("AssetRegistry", Class("Interface", nullptr, "/Script/CoreUObject"), package);
		registry = Object("AssetRegistryImpl_0", Class("AssetRegistryImpl", nullptr, package), Package(package));
		Does(Class("AssetRegistryHelpers", nullptr, package), "GetAssetRegistry", {{"", "InterfaceProperty", 16, FakeParam::Return}}, [this](FakeCall &c) { c.Set("", registry); });
		const auto below = [](const std::string &path, const std::string &folder) { return path.size() > folder.size() && path.starts_with(folder) && path[folder.size()] == '/'; };
		Does(face, "HasAssets", {{"PackagePath", "NameProperty", 8}, {"bRecursive", "BoolProperty", 1}, {"", "BoolProperty", 1, FakeParam::Return}}, [this, below](FakeCall &c) {
			Check(c.object == registry, "the_registry_is_asked");
			c.Set("", std::any_of(listing.begin(), listing.end(), [&](const auto &one) { return below(one.second, TextOf(c.Get<UeFName>("PackagePath"))); }));
		});
		Does(face, "GetAssets", {{"Filter", "StructProperty", 0xe8, FakeParam::In, filter}, {"OutAssetData", "ArrayProperty", 16, FakeParam::Out}, {"", "BoolProperty", 1, FakeParam::Return}}, [this, below](FakeCall &c) {
			Check(c.object == registry, "the_registry_is_asked");
			++registry_calls;
			const auto asked = c.Get<std::array<uint8_t, 0xe8>>("Filter");
			const auto name = [&](uint32_t at) {
				const auto list = Get<UeTArray<UeFName>>(asked.data(), at);
				return list.num == 1 ? TextOf(*list.data) : std::string();
			};
			Check(asked[0xe0] == 1 && asked[0xe2] == 1 && asked[0xe1] == 0 && !name(16).empty() && !name(48).empty(), "only_files_of_a_class_in_a_folder");
			std::vector<std::string> found;
			for (const auto &[cls, path] : listing)
				if (cls == name(48) && below(path, name(16)))
					found.push_back(path);
			uint8_t *const out = Blob(found.size() * 0x50 + 8);
			for (size_t i = 0; i < found.size(); ++i)
				Put(out, uint32_t(i * 0x50), Name(found[i]));
			c.Set("OutAssetData", UeTArray<uint8_t>{out, int32_t(found.size()), int32_t(found.size())});
			c.Set("", true);
		});
	}
};

}
