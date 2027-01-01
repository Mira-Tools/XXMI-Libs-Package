#pragma once

// A scene of a made-up Unreal 4.26 game for the appearance features: the
// engine's own classes that they look for, with what their functions do, and
// things of the game among them that must never be touched.

#include "fake_engine.h"
#include "../../DirectX11/Mira/game/Features.h"

namespace unreal_test {

using Mira::Game::Look;

struct Bytes48 { alignas(16) uint8_t bytes[48]; };

class FakeScene : public FakeEngine {
public:
	bool can_add_components = true, can_spawn = true, console_works = true;

	uint8_t *settings = nullptr;  // FPostProcessSettings
	uint8_t *post_component = nullptr, *post_volume = nullptr, *camera_class = nullptr;
	uint8_t *light_class = nullptr, *sun_class = nullptr, *sky_light_class = nullptr, *fog_class = nullptr, *fog_actor = nullptr, *air_class = nullptr, *cloud_class = nullptr;
	uint8_t *effect_class = nullptr, *niagara = nullptr, *cascade = nullptr, *niagara_actor = nullptr, *niagara_system = nullptr;
	uint8_t *statics = nullptr, *materials = nullptr;
	uint8_t *camera = nullptr;    // the component the player looks through
	std::vector<uint8_t *> spawned;
	int destroyed = 0;

	// Where things are:
	static constexpr uint32_t Settings = 0x300, Priority = 0x220, Weight = 0x224, Flags = 0x228;
	static constexpr uint32_t Intensity = 0x200, Colour = 0x204, Density = 0x200, Start = 0x204, Inscattering = 0x210, Mie = 0x200, Luminance = 0x210;
	static constexpr uint32_t Turn = 0x180, Mobility = 0x1a0, SceneBits = 0x1a1, Active = 0x1a2, Asset = 0x400;
	std::map<std::string, uint32_t> field;  // of the settings
	std::map<std::string, uint8_t> mask;    // and its bit in the byte at the same place as in `bits`
	std::map<std::string, uint32_t> bits;

	FakeScene()
	{
		MakePicture();
		MakeWorldThings();
		MakeEffects();
		MakeStatics();
		StartGame();
		MakeCamera();
		Mira::Game::Slice::endless = true;
	}

	void AddField(const std::string &name, const char *type, uint32_t size, uint8_t *structure = nullptr)
	{
		const uint32_t n = uint32_t(field.size());
		bits[name] = n / 8;
		mask[name] = uint8_t(1 << n % 8);
		Bits(Property(settings, "bOverride_" + name, "BoolProperty", n / 8, 1), 1, 0, mask[name], mask[name]);
		field[name] = settings_end_;
		Property(settings, name, type, settings_end_, size, structure);
		settings_end_ += size;
	}

	// A picture setting in a component, volume or camera.
	void SetField(uint8_t *holder, const std::string &name, float value, bool says = true)
	{
		Put(holder, Settings + field.at(name), value);
		uint8_t &byte = holder[Settings + bits.at(name)];
		byte = uint8_t(says ? byte | mask.at(name) : byte & ~mask.at(name));
	}
	bool Says(const uint8_t *holder, const std::string &name) const { return holder[Settings + bits.at(name)] & mask.at(name); }
	float Field_(const uint8_t *holder, const std::string &name, uint32_t part = 0) const { return Get<float>(holder, Settings + field.at(name) + part * 4); }

	// The component of ours that is in the world now.
	uint8_t *Mine(uint8_t *cls)
	{
		for (uint8_t *actor : spawned)
			if (uint8_t *const root = Get<uint8_t *>(actor, 0x130); root && Get<uint8_t *>(root, layout.object_class) == cls && joined_.contains(root))
				return root;
		return nullptr;
	}
	float PriorityWhenJoined(uint8_t *component) const { return joined_.at(component); }

	uint8_t *Component(const std::string &name, uint8_t *cls, uint8_t *actor = nullptr, uint8_t *parent = nullptr)
	{
		uint8_t *component = Object(name, cls, actor ? actor : level);
		component[0x14c] = 0x20; // bVisible
		component[Active] = 1;
		if (parent)
			Attach(component, parent);
		else if (actor)
			Put(actor, 0x130, component);
		return component;
	}
	uint8_t *RootOf(uint8_t *actor) { return Get<uint8_t *>(actor, 0x130); }
	static bool Visible(const uint8_t *component) { return component[0x14c] & 0x20; }
	static bool Hidden(const uint8_t *component) { return component[SceneBits] & 1; }

	// An effect that plays this asset.
	uint8_t *Effect(const std::string &path, uint8_t *actor, uint8_t *parent, uint8_t *cls = nullptr)
	{
		uint8_t *component = Component("Effect", cls ? cls : niagara, actor, parent);
		Put(component, Asset, Object(path.substr(path.rfind('/') + 1), niagara_system, Package(path)));
		return component;
	}

	// Runs a feature for a while as the layer does.
	void Run(Mira::Unreal::Feature &feature, int milliseconds, const std::function<void()> &frame = {}, bool map_changed = false)
	{
		const uint64_t until = now + uint64_t(milliseconds);
		uint64_t due = 0;
		do {
			if (frame)
				frame();
			GetBridge().Search(Deadline(100000));
			GetBridge().memory.Renew();
			const uint32_t every = feature.IntervalMs();
			if (every && now >= due) {
				feature.Tick(Engine(), {now, .016, std::exchange(map_changed, false)});
				due = now + every;
			}
			now += 16;
		} while (now < until);
	}
	uint64_t now = GetTickCount64() + 1000;

	std::string Apply(Mira::Unreal::Feature &feature, std::initializer_list<std::pair<const char *, const char *>> lines)
	{
		std::vector<Mira::Unreal::FeatureSetting> list;
		for (const auto &[key, value] : lines)
			list.push_back({key, value, unsigned(list.size() + 3)});
		return feature.ApplySettings(list);
	}
	// A request of the pipe, asked again until there is an answer.
	std::string Ask(Mira::Unreal::Feature &feature, std::initializer_list<const char *> words, Mira::Control::Error *error = nullptr)
	{
		const std::vector<std::string> list(words.begin(), words.end());
		for (int i = 0; i < 200; ++i) {
			Mira::JsonWriter out;
			out.open('{');
			GetBridge().Search(Deadline(100000));
			const auto answer = feature.Control(Engine(), list, out);
			if (answer) {
				if (error)
					*error = *answer;
				return out.close('}').take();
			}
			Run(feature, 50);
		}
		return "never";
	}

	// Another map: everything in the old one is gone.
	void ChangeMap(Mira::Unreal::Feature &feature, const std::function<void()> &build = {})
	{
		for (uint8_t *actor : std::exchange(spawned, {})) {
			if (uint8_t *const root = Get<uint8_t *>(actor, 0x130))
				Destroy(root);
			Destroy(actor);
		}
		if (build)
			build();
		feature.Tick(Engine(), {now, .016, true});
	}

private:
	uint32_t settings_end_ = 0x40;
	std::map<uint8_t *, float> joined_;

	void MakePicture()
	{
		settings = Struct("PostProcessSettings", 0x200, 16, "/Script/Engine");
		for (const char *name : {"MotionBlurAmount", "VignetteIntensity", "SceneFringeIntensity", "LensFlareIntensity", "BloomIntensity", "HeroBloomIntensity", "DepthOfFieldFocalDistance",
				"GrainIntensity", "WhiteTemp", "BloomThreshold"})
			AddField(name, "FloatProperty", 4);
		settings_end_ = (settings_end_ + 15) & ~15u;
		AddField("SceneColorTint", "StructProperty", 16, linear_color);
		AddField("ColorSaturation", "StructProperty", 16, linear_color);
		uint8_t *blendables = Struct("WeightedBlendables", 16, 8, "/Script/Engine");
		Property(blendables, "Array", "ArrayProperty", 0, 16, Field("Array", "StructProperty", 0, 16, Struct("WeightedBlendable", 16, 8, "/Script/Engine")));
		AddField("WeightedBlendables", "StructProperty", 16, blendables);

		post_component = Class("PostProcessComponent", scene_component_class);
		post_volume = Class("PostProcessVolume", actor_class);
		for (uint8_t *cls : {post_component, post_volume}) {
			Property(cls, "Settings", "StructProperty", Settings, 0x200, settings);
			Property(cls, "Priority", "FloatProperty", Priority, 4);
			Property(cls, "BlendWeight", "FloatProperty", Weight, 4);
			Bits(Property(cls, "bEnabled", "BoolProperty", Flags, 1), 1, 0, 1, 1);
			Bits(Property(cls, "bUnbound", "BoolProperty", Flags, 1), 1, 0, 2, 2);
		}
		camera_class = Class("CameraComponent", scene_component_class);
		Property(camera_class, "PostProcessBlendWeight", "FloatProperty", Weight, 4);
		Property(camera_class, "PostProcessSettings", "StructProperty", Settings, 0x200, settings);
	}

	void MakeCamera()
	{
		uint8_t *target = Struct("TViewTarget", 0x100, 16, "/Script/Engine");
		Property(target, "Target", "ObjectProperty", 0, 8, actor_class);
		Property(camera_manager_class, "ViewTarget", "StructProperty", 0x600, 0x100, target);
		Put(camera_manager, 0x600, pawn);
		camera = Component("Camera", camera_class, pawn, RootOf(pawn));
		Property(controller_class, "bShowMouseCursor", "BoolProperty", 0x700, 1);
	}

	template <class T> void Setter(uint8_t *cls, const char *function, const char *argument, const char *type, uint32_t at, uint8_t *structure = nullptr)
	{
		Function(cls, function, {{argument, type, uint32_t(sizeof(T)), FakeParam::In, structure}}, [at, argument](FakeCall &c) { Put(c.object, at, c.Get<T>(argument)); });
	}

	void MakeWorldThings()
	{
		uint8_t *const scene = scene_component_class;
		Bits(Property(scene, "bHiddenInGame", "BoolProperty", SceneBits, 1), 1, 0, 1, 1);
		Property(scene, "Mobility", "ByteProperty", Mobility, 1, Enum("EComponentMobility", {"Static", "Stationary", "Movable"}));
		Bits(Property(component_class, "bIsActive", "BoolProperty", Active, 1), 1, 0, 1, 1);
		Function(scene, "SetVisibility", {{"bNewVisibility", "BoolProperty", 1}, {"bPropagateToChildren", "BoolProperty", 1}}, [](FakeCall &c) {
			c.object[0x14c] = uint8_t((c.object[0x14c] & ~0x20) | (c.Get<bool>("bNewVisibility") ? 0x20 : 0));
			Check(!c.Get<bool>("bPropagateToChildren"), "children_are_left_alone");
		});
		Function(scene, "SetHiddenInGame", {{"NewHidden", "BoolProperty", 1}, {"bPropagateToChildren", "BoolProperty", 1}}, [](FakeCall &c) {
			c.object[SceneBits] = uint8_t(c.Get<bool>("NewHidden"));
			Check(!c.Get<bool>("bPropagateToChildren"), "children_are_left_alone");
		});
		Function(component_class, "SetActive", {{"bNewActive", "BoolProperty", 1}, {"bReset", "BoolProperty", 1}}, [](FakeCall &c) { c.object[Active] = uint8_t(c.Get<bool>("bNewActive")); });
		Function(scene, "K2_GetComponentRotation", {{"", "StructProperty", 12, FakeParam::Return, rotator}}, [](FakeCall &c) { c.Set("", Get<Float3>(c.object, Turn)); });
		Function(scene, "K2_SetWorldRotation", {{"NewRotation", "StructProperty", 12, FakeParam::In, rotator}, {"bSweep", "BoolProperty", 1}, {"SweepHitResult", "StructProperty", 0x88, FakeParam::Out}, {"bTeleport", "BoolProperty", 1}},
			[](FakeCall &c) { Put(c.object, Turn, c.Get<Float3>("NewRotation")); });
		Function(scene, "K2_GetComponentLocation", {{"", "StructProperty", 12, FakeParam::Return, vector}}, [](FakeCall &c) { c.Set("", Get<Float3>(c.object, 0x11c)); });
		Function(scene, "K2_SetWorldLocation", {{"NewLocation", "StructProperty", 12, FakeParam::In, vector}, {"bSweep", "BoolProperty", 1}, {"SweepHitResult", "StructProperty", 0x88, FakeParam::Out}, {"bTeleport", "BoolProperty", 1}},
			[](FakeCall &c) { Put(c.object, 0x11c, c.Get<Float3>("NewLocation")); });

		uint8_t *const color = Struct("LightBytes", 4, 4);
		uint8_t *const base = Class("LightComponentBase", scene);
		Property(base, "Intensity", "FloatProperty", Intensity, 4);
		Property(base, "LightColor", "StructProperty", Colour, 4, color);
		light_class = Class("LightComponent", base);
		sun_class = Class("DirectionalLightComponent", light_class);
		Bits(Property(sun_class, "bAtmosphereSunLight", "BoolProperty", 0x20c, 1), 1, 0, 1, 1);
		sky_light_class = Class("SkyLightComponent", base);
		const auto bytes = [](const Mira::Unreal::UeColor &c) {
			const auto byte = [](float v) { return uint8_t(std::lround(std::clamp(v <= .0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - .055f, 0.f, 1.f) * 255)); };
			return std::array<uint8_t, 4>{byte(c.b), byte(c.g), byte(c.r), 255};
		};
		for (uint8_t *cls : {light_class, sky_light_class})
			Setter<float>(cls, "SetIntensity", "NewIntensity", "FloatProperty", Intensity);
		Function(light_class, "SetLightColor", {{"NewLightColor", "StructProperty", 16, FakeParam::In, linear_color}, {"bSRGB", "BoolProperty", 1}}, [bytes](FakeCall &c) {
			Check(c.Get<bool>("bSRGB"), "light_colours_are_for_screens");
			Put(c.object, Colour, bytes(c.Get<Mira::Unreal::UeColor>("NewLightColor")));
		});
		Function(sky_light_class, "SetLightColor", {{"NewLightColor", "StructProperty", 16, FakeParam::In, linear_color}}, [bytes](FakeCall &c) {
			Put(c.object, Colour, bytes(c.Get<Mira::Unreal::UeColor>("NewLightColor")));
		});

		fog_class = Class("ExponentialHeightFogComponent", scene);
		Property(fog_class, "FogDensity", "FloatProperty", Density, 4);
		Property(fog_class, "StartDistance", "FloatProperty", Start, 4);
		Property(fog_class, "FogHeightFalloff", "FloatProperty", 0x208, 4);
		Property(fog_class, "FogInscatteringColor", "StructProperty", Inscattering, 16, linear_color);
		Bits(Property(fog_class, "bEnableVolumetricFog", "BoolProperty", 0x220, 1), 1, 0, 1, 1);
		Setter<float>(fog_class, "SetFogDensity", "Value", "FloatProperty", Density);
		Setter<float>(fog_class, "SetStartDistance", "Value", "FloatProperty", Start);
		Setter<Mira::Unreal::UeColor>(fog_class, "SetFogInscatteringColor", "Value", "StructProperty", Inscattering, linear_color);
		fog_actor = Class("ExponentialHeightFog", actor_class);
		Property(fog_actor, "Component", "ObjectProperty", 0x300, 8, fog_class);

		air_class = Class("SkyAtmosphereComponent", scene);
		Property(air_class, "MieScatteringScale", "FloatProperty", Mie, 4);
		Property(air_class, "SkyLuminanceFactor", "StructProperty", Luminance, 16, linear_color);
		Setter<float>(air_class, "SetMieScatteringScale", "NewValue", "FloatProperty", Mie);
		Setter<Mira::Unreal::UeColor>(air_class, "SetSkyLuminanceFactor", "NewValue", "StructProperty", Luminance, linear_color);
		cloud_class = Class("VolumetricCloudComponent", scene);
	}

	void MakeEffects()
	{
		effect_class = Class("FXSystemComponent", scene_component_class);
		niagara = Class("NiagaraComponent", effect_class, "/Script/Niagara");
		cascade = Class("ParticleSystemComponent", effect_class);
		niagara_system = Class("NiagaraSystem", nullptr, "/Script/Niagara");
		Property(niagara, "Asset", "ObjectProperty", Asset, 8, niagara_system);
		Property(cascade, "Template", "ObjectProperty", Asset, 8);
		niagara_actor = Class("NiagaraActor", actor_class, "/Script/Niagara");
		Property(niagara_actor, "NiagaraComponent", "ObjectProperty", 0x300, 8, niagara);
	}

	void MakeStatics()
	{
		uint8_t *const library = Class("GameLibraryBase");
		statics = Class("GameplayStatics", library);
		materials = Class("KismetMaterialLibrary", library);
		Function(statics, "BeginDeferredActorSpawnFromClass", {{"WorldContextObject", "ObjectProperty", 8}, {"ActorClass", "ClassProperty", 8}, {"SpawnTransform", "StructProperty", 48, FakeParam::In, transform},
				{"CollisionHandlingOverride", "ByteProperty", 1}, {"Owner", "ObjectProperty", 8}, {"", "ObjectProperty", 8, FakeParam::Return}}, [this](FakeCall &c) {
			Check(c.Get<uint8_t *>("WorldContextObject") == world, "things_are_made_in_the_world");
			const auto at = c.Get<Mira::Unreal::UeColor>("SpawnTransform");
			Check(at.a == 1, "a_turn_is_a_quaternion");
			if (!can_spawn)
				return;
			uint8_t *actor = Object("Ours", c.Get<uint8_t *>("ActorClass"), level);
			if (c.Get<uint8_t *>("ActorClass") == fog_actor) {
				Put(actor, 0x300, Component("Fog", fog_class, actor));
				joined_[RootOf(actor)] = 0;
			}
			spawned.push_back(actor);
			c.Set("", actor);
		});
		Function(statics, "FinishSpawningActor", {{"Actor", "ObjectProperty", 8}, {"SpawnTransform", "StructProperty", 48, FakeParam::In, transform}, {"", "ObjectProperty", 8, FakeParam::Return}}, [](FakeCall &c) {
			c.Set("", c.Get<uint8_t *>("Actor"));
		});
		Function(actor_class, "K2_DestroyActor", {}, [this](FakeCall &c) {
			Check(std::find(spawned.begin(), spawned.end(), c.object) != spawned.end(), "only_our_own_actors_go");
			std::erase(spawned, c.object);
			if (uint8_t *const root = RootOf(c.object))
				Destroy(root);
			Destroy(c.object);
			++destroyed;
		});
	}

public:
	// Of Unreal 4.26, and left out to see what happens without.
	void LetAddComponents()
	{
		Function(actor_class, "AddComponentByClass", {{"Class", "ClassProperty", 8}, {"bManualAttachment", "BoolProperty", 1}, {"RelativeTransform", "StructProperty", 48, FakeParam::In, transform},
				{"bDeferredFinish", "BoolProperty", 1}, {"", "ObjectProperty", 8, FakeParam::Return}}, [this](FakeCall &c) {
			Check(c.Get<bool>("bDeferredFinish"), "a_component_is_prepared_before_it_joins");
			uint8_t *component = Object("OurComponent", c.Get<uint8_t *>("Class"), c.object);
			component[0x14c] = 0x20;
			c.Set("", component);
		});
		Function(actor_class, "FinishAddComponent", {{"Component", "ObjectProperty", 8}, {"bManualAttachment", "BoolProperty", 1}, {"RelativeTransform", "StructProperty", 48, FakeParam::In, transform}}, [this](FakeCall &c) {
			uint8_t *component = c.Get<uint8_t *>("Component");
			Put(c.object, 0x130, component);
			joined_[component] = Get<float>(component, Priority);
		});
	}
};

// What has to do with a fight is in every scene and has to be as it was in the
// end: an enemy with its effects, its bar on the screen and what runs the fight.
class Fight {
	FakeScene &e;
	std::vector<std::pair<uint8_t *, std::vector<uint8_t>>> before;
public:
	explicit Fight(FakeScene &e) : e(e)
	{
		uint8_t *const monster = e.Class("BP_MonsterBase_C", e.character_class, "/Game/Monster"), *const enemy = e.Actor("BP_Wolf_C_0", monster, "SK_Wolf");
		uint8_t *const mesh = e.Get<uint8_t *>(enemy, 0x280);
		std::vector<uint8_t *> all{enemy, mesh, e.RootOf(enemy), e.System("BattleManager"), e.System("DamageSystem"), e.System("TimeDilationManager")};
		for (const char *const path : {"/Game/Fx/Monster/NS_Wolf_Warning", "/Game/Fx/Role/Hero/NS_Hero_Hit", "/Game/Fx/Scene/Environment/NS_Dust", "/Game/Fx/Monster/NS_RainOfIce"})
			all.push_back(e.Effect(path, enemy, mesh));
		e.Put(enemy, 0x64, 1.f); // CustomTimeDilation
		e.Put(e.pawn, 0x64, 1.f);
		for (uint8_t *const cls : {monster, e.Class("SkillComponent", e.component_class, "/Script/Game"), e.Class("LockOnSystem", nullptr, "/Script/Game")}) {
			all.push_back(e.DefaultOf(cls));
			for (const char *const name : {"SetHealth", "ApplyDamage", "SetCooldown", "SetTimeDilation", "SetLockTarget"})
				e.Function(cls, name, {{"Value", "FloatProperty", 4}}, [](FakeCall &c) { Check(false, "nothing_of_a_fight_is_called", c.function.name); });
		}
		for (uint8_t *const one : all)
			before.emplace_back(one, std::vector<uint8_t>(one, one + 0x1000));
	}
	~Fight()
	{
		for (const auto &[one, was] : before)
			Check(!std::memcmp(one, was.data(), was.size()), "a_fight_is_left_alone", e.GetBridge().ObjectName(one));
		Check(e.Get<float>(e.pawn, 0x64) == 1, "time_runs_as_it_did");
	}
};

inline bool Near(double a, double b, double e = 1e-3) { return std::fabs(a - b) <= e * std::max(1., std::fabs(b)); }
inline bool Has(const std::string &text, const std::string &part) { return text.find(part) != text.npos; }

}
