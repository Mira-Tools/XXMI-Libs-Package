#include "Person.h"

#include "Find.h"
#include "Words.h"

#include "../unreal/Bridge.h"

#include <algorithm>

namespace Mira::Game {
namespace {

struct Quat { double x, y, z, w; };
struct Vec { double x, y, z; };

Quat Turn(const Transform &t) { return {t.rotation[0], t.rotation[1], t.rotation[2], t.rotation[3]}; }
Vec Place(const Transform &t) { return {t.place[0], t.place[1], t.place[2]}; }
Vec Size(const Transform &t) { return {t.size[0], t.size[1], t.size[2]}; }
Quat operator*(const Quat &a, const Quat &b) // b first
{
	return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
		a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Quat Back(const Quat &q) { return {-q.x, -q.y, -q.z, q.w}; }
Vec Rotate(const Quat &q, const Vec &v)
{
	const Vec t{2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
	return {v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}
Transform Make(const Quat &q, const Vec &p, const Vec &s)
{
	const double n = std::max(std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w), 1e-9);
	return {{float(q.x / n), float(q.y / n), float(q.z / n), float(q.w / n)}, {float(p.x), float(p.y), float(p.z), 0}, {float(s.x), float(s.y), float(s.z), 0}};
}
double Over(double a, double b) { return std::fabs(b) < 1e-6 ? 0 : a / b; }

bool Close(const Transform &a, const Transform &b, double reach = .1)
{
	double turn = 0, away = 0, size = 0;
	for (int i = 0; i < 4; ++i)
		turn += double(a.rotation[i]) * b.rotation[i];
	for (int i = 0; i < 3; ++i) {
		away = std::max(away, double(std::fabs(a.place[i] - b.place[i])));
		size = std::max(size, double(std::fabs(a.size[i] - b.size[i])));
	}
	return std::fabs(turn) > .99999 && away < reach && size < 1e-3;
}

// How a component is drawn, besides its mesh. Numbers and switches only.
constexpr const char *Switches[] = {"CastShadow", "bCastDynamicShadow", "bCastInsetShadow", "bCastContactShadow", "bCastFarShadow", "bCastVolumetricTranslucentShadow", "bSelfShadowOnly",
	"bAffectDynamicIndirectLighting", "bAffectDistanceFieldLighting", "bLightAttachmentsAsGroup", "bReceivesDecals", "bRenderCustomDepth", "bRenderInMainPass", "bRenderInDepthPass",
	"bUseAsOccluder", "bPerBoneMotionBlur", "bDisableClothSimulation", "bOverrideMinLod", "bComponentUseFixedSkelBounds", "bAllowCullDistanceVolume", "bVisibleInReflectionCaptures",
	"bVisibleInRayTracing", "bVisibleInRealTimeSkyCaptures"};
constexpr const char *Values[] = {"CustomDepthStencilValue", "CustomDepthStencilWriteMask", "TranslucencySortPriority", "LightingChannels", "IndirectLightingCacheQuality", "LightmapType",
	"StreamingDistanceMultiplier", "MinLodModel", "ForcedLodModel"};
// Those that a copy has in its own way:
constexpr const char *Own[] = {"bGenerateOverlapEvents", "bCanEverAffectNavigation", "bEnableUpdateRateOptimizations", "CanCharacterStepUpOn", "BoundsScale"};

// What lies in the array that replaces the materials of a mesh, holes included.
std::vector<void *> Overrides(UeEngine &engine, void *component)
{
	Unreal::UeTArray<void *> list;
	std::vector<void *> out;
	const auto place = engine.Property(component, "OverrideMaterials");
	if (!place || place.size != sizeof(list) || !UeEngine::Copy(&list, place.at, sizeof(list)) || list.num <= 0 || list.num > list.max || list.num > 256)
		return out;
	out.resize(size_t(list.num));
	if (!UeEngine::Copy(out.data(), list.data, out.size() * sizeof(void *)))
		out.clear();
	return out;
}

// The skinned meshes of an actor itself, the body first, each after what it hangs on.
std::vector<void *> Meshes(UeEngine &engine, void *actor, std::vector<std::string> *left = nullptr)
{
	std::vector<void *> out;
	void *const body = BodyOf(engine, actor);
	if (!body)
		return out;
	out.push_back(body);
	std::vector<void *> carried;
	for (void *const component : ComponentsBelow(engine, actor, 512)) {
		if (component == body || !engine.IsA(component, "SkeletalMeshComponent"))
			continue;
		void *const mesh = engine.GetObject(component, "SkeletalMesh");
		if (!mesh)
			continue;
		const std::string name = engine.NameOf(component);
		// What hangs on a weapon goes with it. Another actor's things are not the character's.
		bool other = OwnerOf(engine, component) != actor || IsCarried(name) || IsCarried(engine.NameOf(mesh));
		for (void *at = component; at && !other; at = engine.GetObject(at, "AttachParent"))
			other = std::find(carried.begin(), carried.end(), at) != carried.end();
		if (UeFName socket; !other && engine.Get(component, "AttachSocketName", socket) && !socket.IsNone())
			other = IsCarried(engine.Text(socket));
		if (other) {
			carried.push_back(component);
			if (left)
				left->push_back(name);
		} else if (out.size() < 24) {
			out.push_back(component);
		}
	}
	return out;
}

uint64_t Mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001b3 + (h >> 47); }
uint64_t Number(const void *p) { return reinterpret_cast<uint64_t>(p); }

}

Transform Then(const Transform &a, const Transform &b)
{
	const Vec p = Place(a), s = Size(b), at = Rotate(Turn(b), {p.x * s.x, p.y * s.y, p.z * s.z}), to = Place(b), own = Size(a);
	return Make(Turn(b) * Turn(a), {at.x + to.x, at.y + to.y, at.z + to.z}, {own.x * s.x, own.y * s.y, own.z * s.z});
}

Transform Inverse(const Transform &t)
{
	const Quat q = Back(Turn(t));
	const Vec p = Place(t), s = Size(t), at = Rotate(q, {-p.x, -p.y, -p.z}), one{Over(1, s.x), Over(1, s.y), Over(1, s.z)};
	return Make(q, {at.x * one.x, at.y * one.y, at.z * one.z}, one);
}

Transform Facing(double yaw)
{
	const double half = yaw * .5 / 57.29577951308232;
	return Make({0, 0, std::sin(half), std::cos(half)}, {0, 0, 0}, {1, 1, 1});
}

bool IsCarried(std::string_view name)
{
	const Words words(name);
	return words.Holds("weapon") || words.HasAny({"wp", "wpn", "sword", "broadblade", "blade", "gun", "pistol", "rifle", "gauntlet", "gauntlets", "rectifier", "spear", "staff", "prop", "props",
		"fx", "effect", "effects", "vfx", "trail", "after image", "ghost", "glider", "paraglider"});
}

bool Piece::Like(const Piece &other) const
{
	return from.expected_ptr == other.from.expected_ptr && from.object_index == other.from.object_index && mesh.expected_ptr == other.mesh.expected_ptr && on == other.on && socket == other.socket &&
		Close(place, other.place, 1);
}

bool Person::Like(const Person &other) const
{
	return pieces.size() == other.pieces.size() && std::equal(pieces.begin(), pieces.end(), other.pieces.begin(), [](const Piece &a, const Piece &b) { return a.Like(b); });
}

void *BodyOf(UeEngine &engine, void *actor)
{
	if (!engine.IsAlive(actor))
		return nullptr;
	if (void *const mesh = engine.GetObject(actor, "Mesh"); mesh && engine.IsA(mesh, "SkeletalMeshComponent") && engine.GetObject(mesh, "SkeletalMesh"))
		return mesh;
	for (void *const component : ComponentsBelow(engine, actor, 128))
		if (engine.IsA(component, "SkeletalMeshComponent") && OwnerOf(engine, component) == actor && engine.GetObject(component, "SkeletalMesh"))
			return component;
	return nullptr;
}

void *LeaderOf(UeEngine &engine, void *component)
{
	for (int i = 0; i < 4; ++i) {
		void *const next = engine.GetObject(component, "MasterPoseComponent");
		if (!next)
			break;
		component = next;
	}
	return component;
}

bool IsShown(UeEngine &engine, void *component)
{
	bool visible = true, hidden = false;
	engine.GetFlag(component, "bVisible", visible);
	engine.GetFlag(component, "bHiddenInGame", hidden);
	return visible && !hidden;
}

bool IsSeen(UeEngine &engine, void *component)
{
	bool hidden = false;
	engine.GetFlag(OwnerOf(engine, component), "bHidden", hidden);
	return !hidden && IsShown(engine, component);
}

uint64_t MarkOf(UeEngine &engine, void *actor)
{
	uint64_t h = 0xcbf29ce484222325;
	for (void *const component : Meshes(engine, actor)) {
		h = Mix(Mix(Mix(h, Number(component)), Number(engine.GetObject(component, "SkeletalMesh"))), Number(engine.GetObject(component, "AttachParent")));
		for (const void *const material : Overrides(engine, component))
			h = Mix(h, Number(material));
	}
	return h;
}

Person Study(UeEngine &engine, void *actor, bool worn)
{
	Person out;
	const auto meshes = Meshes(engine, actor, &out.left);
	if (meshes.empty())
		return out;
	out.actor = engine.Weak(actor);
	out.mark = MarkOf(engine, actor);
	const auto world = [&](void *component) {
		UeCall call = engine.Call(component, "K2_GetComponentToWorld");
		return call.Run() ? call.As<Transform>() : Transform();
	};
	const Transform body = world(meshes[0]);
	if (UeCall turn = engine.Call(actor, "K2_GetActorRotation"); turn.Run()) {
		out.stance = Then(body, Inverse(Facing(turn.Vector().y)));
		std::fill_n(out.stance.place, 3, 0.f);
	}
	for (void *const component : meshes) {
		Piece piece;
		piece.name = engine.NameOf(component);
		piece.from = engine.Weak(component);
		piece.mesh = engine.Weak(engine.GetObject(component, "SkeletalMesh"));
		if (worn)
			for (void *const material : Overrides(engine, component))
				piece.materials.push_back(engine.Weak(material));
		if (component != meshes[0]) {
			// Up to the next piece of it, or to the body when there is none.
			void *at = component;
			UeFName socket;
			for (int depth = 0; piece.on < 0 && depth < 32; ++depth) {
				void *const parent = engine.GetObject(at, "AttachParent");
				if (!parent)
					break;
				if (const auto known = std::find(meshes.begin(), meshes.end(), parent); known != meshes.end()) {
					const auto index = size_t(known - meshes.begin());
					if (index >= out.pieces.size())
						break; // hangs on one that comes later: as good as on the body
					piece.on = int(index);
					engine.Get(at, "AttachSocketName", socket);
				}
				at = parent;
			}
			Transform from = body;
			if (piece.on >= 0) {
				piece.socket = socket;
				constexpr int World = 0;
				UeCall call = engine.Call(meshes[size_t(piece.on)], "GetSocketTransform");
				from = !socket.IsNone() && call.Set("InSocketName", socket).Set("TransformSpace", World).Run() ? call.As<Transform>() : world(meshes[size_t(piece.on)]);
			} else {
				piece.on = 0;
			}
			piece.place = Then(world(component), Inverse(from));
			// Far from the middle of the world numbers are coarse.
			if (Close(piece.place, Transform()))
				piece.place = {};
		}
		out.pieces.push_back(std::move(piece));
	}
	return out;
}

Person FromMesh(UeEngine &engine, void *mesh)
{
	Person out;
	if (engine.IsA(mesh, "SkeletalMesh")) {
		out.pieces.emplace_back().mesh = engine.Weak(mesh);
		out.pieces[0].name = engine.NameOf(mesh);
		out.mark = Number(mesh);
	}
	return out;
}

std::vector<std::string> Peculiar(UeEngine &engine, void *component)
{
	std::vector<std::string> out;
	auto &bridge = engine.GetBridge();
	const void *const cls = engine.IsAlive(component) ? bridge.ClassOf(component) : nullptr;
	const auto *const own = static_cast<const uint8_t *>(component), *const usual = static_cast<const uint8_t *>(bridge.DefaultOf(cls));
	for (const void *at = cls; usual && at && !bridge.NameIs(bridge.NameOf(at), "scenecomponent"); at = bridge.SuperOf(at))
		bridge.EachProperty(at, [&](const Unreal::PropertyInfo &property) {
			const auto &kind = property.kind;
			uint8_t a[8]{}, b[8]{};
			if (kind == "BoolProperty") {
				const auto bits = bridge.BitsOf(property.field);
				if (!bits || !UeEngine::Copy(a, own + property.offset + bits->byte, 1) || !UeEngine::Copy(b, usual + property.offset + bits->byte, 1) || !((a[0] ^ b[0]) & bits->own))
					return out.size() < 80;
			} else if (kind == "FloatProperty" || kind == "IntProperty" || kind == "ByteProperty" || kind == "EnumProperty") {
				const auto size = size_t(std::clamp(property.size, 0, 8));
				if (!UeEngine::Copy(a, own + property.offset, size) || !UeEngine::Copy(b, usual + property.offset, size) || !std::memcmp(a, b, size))
					return out.size() < 80;
			} else {
				return true;
			}
			std::string name = bridge.Text(property.name);
			const auto is = [&](const char *one) { return name == one; };
			if (std::none_of(std::begin(Switches), std::end(Switches), is) && std::none_of(std::begin(Values), std::end(Values), is) && std::none_of(std::begin(Own), std::end(Own), is))
				out.push_back(std::move(name));
			return out.size() < 80;
		});
	return out;
}

// --- Copy

std::optional<bool> Copy::Possible(UeEngine &engine)
{
	void *const actor = engine.DefaultObject("Actor"), *const component = engine.DefaultObject("SkeletalMeshComponent"), *const statics = engine.DefaultObject("GameplayStatics");
	if (!actor || !component || !statics)
		return engine.GetBridge().Searching() ? std::nullopt : std::optional(false);
	for (const char *const function : {"BeginDeferredActorSpawnFromClass", "FinishSpawningActor"})
		if (!engine.Call(statics, function).Exists())
			return false;
	for (const char *const function : {"K2_DestroyActor", "SetActorHiddenInGame", "SetActorEnableCollision"})
		if (!engine.Call(actor, function).Exists())
			return false;
	// Without the last ones it would stand in the way, or in the pose of its bones.
	for (const char *const function : {"SetSkeletalMesh", "SetMaterial", "K2_SetWorldTransform", "K2_AttachToComponent", "SetCollisionEnabled", "SetMasterPoseComponent"})
		if (!engine.Call(component, function).Exists())
			return false;
	return true;
}

void *Copy::NewActor(UeEngine &engine, void *cls)
{
	const Transform at;
	constexpr int AlwaysSpawn = 1;
	UeCall begin = engine.Library("GameplayStatics", "BeginDeferredActorSpawnFromClass");
	void *const made = cls && begin.Set("ActorClass", cls).Raw("SpawnTransform", &at, sizeof(at)).Set("CollisionHandlingOverride", AlwaysSpawn).Run() ? begin.Object() : nullptr;
	if (!made)
		return nullptr;
	actors.push_back(engine.Weak(made));
	const bool quiet = engine.Call(made, "SetActorHiddenInGame").Set("bNewHidden", true).Run() && engine.Call(made, "SetActorEnableCollision").Set("bNewActorEnableCollision", false).Run();
	const bool finished = engine.Library("GameplayStatics", "FinishSpawningActor").Set("Actor", made).Raw("SpawnTransform", &at, sizeof(at)).Run();
	return quiet && finished && engine.IsAlive(made) ? made : nullptr;
}

// Before it joins the world.
bool Copy::Prepare(UeEngine &engine, void *component, const Piece &like)
{
	constexpr int NoCollision = 0, Nobody = 0;
	if (!engine.Call(component, "SetCollisionEnabled").Set("NewType", NoCollision).Run())
		return false;
	if (UeCall is = engine.Call(component, "GetCollisionEnabled"); is.Run() && is.Number() != NoCollision)
		return false;
	for (const char *const flag : {"bGenerateOverlapEvents", "bCanEverAffectNavigation", "bEnableUpdateRateOptimizations"})
		engine.PutFlag(component, flag, false);
	engine.Put(component, "CanCharacterStepUpOn", uint8_t(Nobody));
	if (void *const source = engine.Alive(like.from)) {
		for (const char *const flag : Switches)
			if (bool value = false; engine.GetFlag(source, flag, value))
				engine.PutFlag(component, flag, value);
		for (const char *const name : Values) {
			uint8_t value[16];
			const auto from = engine.Property(source, name), to = engine.Property(component, name);
			if (from && to && from.size == to.size && from.size > 0 && size_t(from.size) <= sizeof(value) && UeEngine::Copy(value, from.at, size_t(from.size)))
				Store(engine, to.at, value, size_t(to.size));
		}
	}
	// A dance can take her some way from where she stands, and what is out of its bounds is not drawn.
	engine.Put(component, "BoundsScale", 2.f);
	void *const mesh = engine.Alive(like.mesh);
	return mesh && engine.Call(component, "SetSkeletalMesh").Set("NewMesh", mesh).Set("bReinitPose", true).Run() && engine.GetObject(component, "SkeletalMesh") == mesh;
}

Copy::Step Copy::Build(UeEngine &engine, const Person &person)
{
	if (done || person.pieces.empty())
		return done ? Step::Done : Step::Refused;
	void *const plain = engine.DefaultObject("Actor");
	// Unreal puts components on actors since 4.26. Before that an actor comes with one.
	const bool adds = engine.Call(plain, "AddComponentByClass").Exists() && engine.Call(plain, "FinishAddComponent").Exists();
	if (adds && actors.empty())
		return NewActor(engine, engine.Class("Actor")) ? Step::More : Step::Refused;

	const Piece &like = person.pieces[pieces.size()];
	void *const parent = like.on >= 0 ? Part(engine, size_t(like.on)) : nullptr;
	if (like.on >= 0 && !parent)
		return Step::Refused;
	void *component = nullptr;
	if (adds) {
		void *const actor = engine.Alive(actors[0]);
		const bool by_hand = parent != nullptr;
		const Transform at = by_hand ? like.place : Transform();
		UeCall add = engine.Call(actor, "AddComponentByClass");
		add.Set("Class", engine.Class("SkeletalMeshComponent")).Set("bManualAttachment", by_hand).Raw("RelativeTransform", &at, sizeof(at)).Set("bDeferredFinish", true);
		component = add.Run() ? add.Object() : nullptr;
		if (!component || !Prepare(engine, component, like) ||
			!engine.Call(actor, "FinishAddComponent").Set("Component", component).Set("bManualAttachment", by_hand).Raw("RelativeTransform", &at, sizeof(at)).Run())
			return Step::Refused;
	} else {
		void *const actor = NewActor(engine, engine.Class("SkeletalMeshActor"));
		component = engine.GetObject(actor, "SkeletalMeshComponent");
		if (!component || !Prepare(engine, component, like))
			return Step::Refused;
	}
	if (parent) {
		// Where it is from its parent is what it has already.
		constexpr int KeepRelative = 0, SnapToTarget = 2;
		const int rule = adds ? KeepRelative : SnapToTarget;
		if (!engine.Call(component, "K2_AttachToComponent").Set("Parent", parent).Set("SocketName", like.socket).Set("LocationRule", rule).Set("RotationRule", rule).Set("ScaleRule", rule)
				.Set("bWeldSimulatedBodies", false).Run() || !engine.GetObject(component, "AttachParent"))
			return Step::Refused;
		if (!adds && !engine.Call(component, "K2_SetRelativeTransform").Raw("NewRelativeTransform", &like.place, sizeof(like.place)).Set("bTeleport", true).Run())
			return Step::Refused;
	}
	if (!engine.IsAlive(component))
		return Step::Refused;
	pieces.push_back(engine.Weak(component));
	hidden.push_back(false);
	done = pieces.size() == person.pieces.size();
	return done ? Step::Done : Step::More;
}

bool Copy::Broken(UeEngine &engine) const
{
	const auto gone = [&](const UeWeakObjectHandle &one) { return !engine.Alive(one); };
	return std::any_of(actors.begin(), actors.end(), gone) || std::any_of(pieces.begin(), pieces.end(), gone);
}

void Copy::Dress(UeEngine &engine, const Person &person)
{
	for (size_t i = 0; i < pieces.size() && i < person.pieces.size(); ++i) {
		void *const component = engine.Alive(pieces[i]);
		const auto &materials = person.pieces[i].materials;
		const auto now = Overrides(engine, component);
		for (size_t k = 0; k < std::max(materials.size(), now.size()); ++k) {
			void *const wanted = k < materials.size() ? engine.Alive(materials[k]) : nullptr;
			if (wanted != (k < now.size() ? now[k] : nullptr))
				engine.Call(component, "SetMaterial").Set("ElementIndex", int(k)).Set("Material", wanted).Run();
		}
		// Numbers that the materials read from the component.
		std::vector<float> numbers;
		for (const char *const list : {"CustomPrimitiveDataInternal.Data", "CustomPrimitiveData.Data"}) {
			Unreal::UeTArray<float> array;
			if (!engine.Get(engine.Alive(person.pieces[i].from), list, array) || array.num <= 0 || array.num > array.max || array.num > 64)
				continue;
			numbers.resize(size_t(array.num));
			if (!UeEngine::Copy(numbers.data(), array.data, numbers.size() * sizeof(float)))
				numbers.clear();
			break;
		}
		for (size_t k = 0; k < numbers.size(); ++k)
			engine.Call(component, "SetCustomPrimitiveDataFloat").Set("DataIndex", int(k)).Set("Value", double(numbers[k])).Run();
	}
}

bool Copy::Follow(UeEngine &engine, size_t index, void *leader)
{
	void *const component = Part(engine, index);
	if (!component || component == leader)
		return false;
	if (engine.GetObject(component, "MasterPoseComponent") == leader)
		return true;
	return engine.Call(component, "SetMasterPoseComponent").Set("NewMasterBoneComponent", leader).Run();
}

bool Copy::Stand(UeEngine &engine, const Transform &at)
{
	return engine.Call(Part(engine, 0), "K2_SetWorldTransform").Raw("NewTransform", &at, sizeof(at)).Set("bSweep", false).Set("bTeleport", true).Run();
}

void Copy::Show(UeEngine &engine, bool show)
{
	if (std::exchange(shown, show) == show)
		return;
	for (const auto &actor : actors)
		engine.Call(engine.Alive(actor), "SetActorHiddenInGame").Set("bNewHidden", !show).Run();
}

void Copy::ShowPiece(UeEngine &engine, size_t index, bool show)
{
	if (index < hidden.size() && hidden[index] == show) {
		hidden[index] = !show;
		engine.Call(Part(engine, index), "SetVisibility").Set("bNewVisibility", show).Set("bPropagateToChildren", false).Run();
	}
}

bool Copy::IsMine(const void *actor) const
{
	return std::any_of(actors.begin(), actors.end(), [&](const auto &one) { return one.expected_ptr == actor; });
}

void Copy::Remove(UeEngine &engine)
{
	for (auto actor = actors.rbegin(); actor != actors.rend(); ++actor)
		if (void *const made = engine.Alive(*actor))
			engine.Call(made, "K2_DestroyActor").Run();
	Drop();
}

}
