#include "Held.h"

#include "../unreal/Bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace Mira::Game {
static constexpr float Above = 1e6f; // nobody gives a picture setting such a priority

bool Same(const Numbers &a, const Numbers &b)
{
	for (size_t i = 0; i < a.size(); ++i)
		if (std::fabs(a[i] - b[i]) > 1e-7 + 1e-4 * std::max(std::fabs(a[i]), std::fabs(b[i])))
			return false;
	return true;
}

bool Store(UeEngine &engine, void *to, const void *from, size_t size) { return engine.GetBridge().Write(to, from, size); }

bool SetBy(UeEngine &engine, void *object, std::string_view function, const Numbers &value, bool colour)
{
	if (!engine.IsAlive(object))
		return false;
	auto &bridge = engine.GetBridge();
	const auto known = bridge.FindFunction(bridge.ClassOf(object), function);
	if (!known)
		return false;
	for (const auto &p : known->params) {
		if (p.is_return_param)
			continue;
		UeCall call = engine.Call(object, function);
		using enum Unreal::ReflectedParamKind;
		if (colour && p.kind == Struct && p.element_size == sizeof(UeColor))
			return call.Set(p.name, UeColor{float(value[0]), float(value[1]), float(value[2]), float(value[3])}).Run();
		if (!colour && (p.is_bool || p.kind == Float || p.kind == Double || p.kind == Int))
			return call.Set(p.name, value[0]).Run();
		break;
	}
	return false;
}

Way NumberWay(std::string property, std::string function)
{
	return {
		[property](UeEngine &engine, void *object, Numbers &out) {
			float number = 0;
			const auto place = engine.Property(object, property);
			if (!place || place.size != sizeof(number) || !engine.Get(object, property, number))
				return false;
			out = From(number);
			return true;
		},
		[property, function](UeEngine &engine, void *object, const Numbers &value) {
			return function.empty() ? engine.Put(object, property, float(value[0])) : SetBy(engine, object, function, value);
		},
	};
}

Way FlagWay(std::string property, std::string function)
{
	return {
		[property](UeEngine &engine, void *object, Numbers &out) {
			bool flag = false;
			if (!engine.GetFlag(object, property, flag))
				return false;
			out = From(flag ? 1 : 0);
			return true;
		},
		[property, function](UeEngine &engine, void *object, const Numbers &value) {
			return function.empty() ? engine.PutFlag(object, property, value[0] != 0) : SetBy(engine, object, function, value);
		},
	};
}

Way ColourWay(std::string property, std::string function)
{
	return {
		[property](UeEngine &engine, void *object, Numbers &out) {
			UeColor colour;
			if (!engine.Get(object, property, colour))
				return false;
			out = From(colour);
			return true;
		},
		[function](UeEngine &engine, void *object, const Numbers &value) { return SetBy(engine, object, function, value, true); },
	};
}

// The bytes are in the order of sRGB screens, blue first, and the function
// makes them from linear numbers, so the numbers here are linear as well.
Way ByteColourWay(std::string property, std::string function)
{
	return {
		[property](UeEngine &engine, void *object, Numbers &out) {
			uint8_t bytes[4];
			const auto place = engine.Property(object, property);
			if (!place || place.size != sizeof(bytes) || !engine.Get(object, property, bytes))
				return false;
			const auto linear = [](uint8_t byte) {
				const double v = byte / 255.;
				return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
			};
			out = {linear(bytes[2]), linear(bytes[1]), linear(bytes[0]), bytes[3] / 255.};
			return true;
		},
		[function](UeEngine &engine, void *object, const Numbers &value) {
			const UeColor colour{float(value[0]), float(value[1]), float(value[2]), float(value[3])};
			// The light has a second argument that says so, the sky light none.
			auto &bridge = engine.GetBridge();
			const auto known = engine.IsAlive(object) ? bridge.FindFunction(bridge.ClassOf(object), function) : nullptr;
			const bool tells = known && std::any_of(known->params.begin(), known->params.end(), [](const auto &p) { return p.name == "bSRGB"; });
			if (tells)
				return engine.Call(object, function).Set("NewLightColor", colour).Set("bSRGB", true).Run();
			return SetBy(engine, object, function, value, true);
		},
	};
}

Way TurnWay()
{
	return {
		[](UeEngine &engine, void *object, Numbers &out) {
			UeCall call = engine.Call(object, "K2_GetComponentRotation");
			if (!call.Run())
				return false;
			const UeVector turn = call.Vector();
			out = {turn.x, turn.y, turn.z, 0};
			return true;
		},
		[](UeEngine &engine, void *object, const Numbers &value) {
			return engine.Call(object, "K2_SetWorldRotation").Set("NewRotation", UeVector{value[0], value[1], value[2]}).Set("bTeleport", true).Run();
		},
	};
}

Way ConsoleWay(std::string name)
{
	return {
		[name](UeEngine &engine, void *, Numbers &out) {
			const double value = engine.Variable(name, NAN);
			out = From(value);
			return !std::isnan(value);
		},
		[name](UeEngine &engine, void *, const Numbers &value) {
			char command[160];
			std::snprintf(command, sizeof(command), "%s %g", name.c_str(), value[0]);
			return engine.Console(command);
		},
	};
}

// --- Held

const char *Held::Keep(UeEngine &engine, uint64_t now, const Wish &wish)
{
	void *const at = engine.Alive(object);
	if (!at)
		return State::Waiting;
	if (refused)
		return State::Unsupported;
	if (now < rest_until)
		return State::Contested;
	Numbers is{};
	if (!way.read(engine, at, is)) {
		refused = true;
		return State::Unsupported;
	}
	if (held) {
		const bool changed = !Same(is, written);
		taken = taken * .85 + (changed ? 1 : 0);
		if (taken > patience) {
			rest_until = now + (uint64_t(rest) << std::min(tired, 5u));
			++tired;
			held = false;
			taken = 0;
			return State::Contested;
		}
		if (changed)
			own = is;
	} else {
		own = is;
	}
	const Numbers want = wish(own);
	if (!Same(is, want)) {
		Numbers after{};
		if (!way.write(engine, at, want) || !way.read(engine, at, after)) {
			refused = true;
			held = false;
			return State::Unsupported;
		}
		// Some are kept in bytes or within limits, so what it is now counts. A
		// release build leaves many console variables alone without a word.
		if (Same(after, is) && std::fabs(after[0] - want[0]) + std::fabs(after[1] - want[1]) + std::fabs(after[2] - want[2]) > .02) {
			refused = true;
			held = false;
			return State::Unsupported;
		}
		is = after;
	}
	written = is;
	held = true;
	return State::Held;
}

void Held::GiveBack(UeEngine &engine)
{
	void *const at = engine.Alive(object);
	Numbers is{};
	// The game may have set it since.
	if (std::exchange(held, false) && at && way.read(engine, at, is) && Same(is, written) && !Same(is, own))
		way.write(engine, at, own);
	refused = false;
	taken = 0;
	tired = 0;
	rest_until = 0;
}

const char *Better(const char *a, const char *b)
{
	for (const char *const state : {State::Held, State::Contested, State::Waiting})
		if (a == state || b == state)
			return state;
	return State::Unsupported;
}

std::string HeldOnes::Name(const void *object, std::string_view what)
{
	char text[32];
	std::snprintf(text, sizeof(text), "%p ", object);
	return text + std::string(what);
}

const char *HeldOnes::Keep(UeEngine &engine, uint64_t now, const std::string &name, void *object, const std::function<Way()> &way, const Held::Wish &wish)
{
	if (!object)
		return State::Waiting;
	auto at = all.find(name);
	if (at != all.end() && at->second.Object(engine) != object) {
		at->second.GiveBack(engine);
		all.erase(at);
		at = all.end();
	}
	if (at == all.end()) {
		at = all.emplace(name, Held(engine, object, way())).first;
		at->second.patience = patience;
		at->second.rest = rest;
	}
	return at->second.Keep(engine, now, wish);
}

void HeldOnes::GiveBack(UeEngine &engine, const std::string &name)
{
	if (const auto at = all.find(name); at != all.end()) {
		at->second.GiveBack(engine);
		all.erase(at);
	}
}

void HeldOnes::Keep(UeEngine &engine, const std::function<bool(const std::string &)> &passes)
{
	for (auto at = all.begin(); at != all.end();) {
		if (passes(at->first)) {
			++at;
			continue;
		}
		at->second.GiveBack(engine);
		at = all.erase(at);
	}
}

void HeldOnes::GiveBack(UeEngine &engine)
{
	for (auto &[name, held] : all)
		held.GiveBack(engine);
	all.clear();
}

const Held *HeldOnes::Find(const std::string &name) const
{
	const auto at = all.find(name);
	return at == all.end() ? nullptr : &at->second;
}

// --- OwnThing

void *OwnThing::Get(UeEngine &engine, uint64_t now, const Kind &kind, const std::function<void(void *)> &prepare)
{
	if (void *const known = engine.Alive(component))
		return known;
	if (failed || now < again || !engine.World())
		return nullptr;
	// Classes are found little by little.
	void *const wanted = engine.Class(kind.component), *const plain = engine.Class("Actor");
	if (!wanted || !plain || !engine.DefaultObject("GameplayStatics")) {
		again = now + 500;
		failed = !engine.GetBridge().Searching() && ++tries > 8;
		return nullptr;
	}
	by_actor = !engine.Call(engine.DefaultObject("Actor"), "AddComponentByClass").Exists() || !engine.Call(engine.DefaultObject("Actor"), "FinishAddComponent").Exists();
	void *const cls = by_actor ? engine.Class(kind.actor) : plain;
	if (!cls) {
		again = now + 500;
		failed = !engine.GetBridge().Searching() && ++tries > 8;
		return nullptr;
	}
	// One that keeps disappearing is taken down by the game.
	again = now + 1000;
	failed = ++tries > 8;
	const Transform at;
	constexpr int AlwaysSpawn = 1;
	UeCall begin = engine.Library("GameplayStatics", "BeginDeferredActorSpawnFromClass");
	begin.Set("ActorClass", cls).Raw("SpawnTransform", &at, sizeof(at)).Set("CollisionHandlingOverride", AlwaysSpawn);
	void *const made = begin.Run() ? begin.Object() : nullptr;
	if (!made) {
		failed = true;
		return nullptr;
	}
	actor = engine.Weak(made);
	void *added = nullptr;
	if (by_actor) {
		added = kind.property.empty() ? made : engine.GetObject(made, kind.property);
		if (added && prepare)
			prepare(added);
	}
	const bool finished = engine.Library("GameplayStatics", "FinishSpawningActor").Set("Actor", made).Raw("SpawnTransform", &at, sizeof(at)).Run();
	if (!by_actor && finished) {
		// It joins the world with FinishAddComponent and takes what it has by then.
		UeCall add = engine.Call(made, "AddComponentByClass");
		add.Set("Class", wanted).Set("bManualAttachment", false).Raw("RelativeTransform", &at, sizeof(at)).Set("bDeferredFinish", true);
		added = add.Run() ? add.Object() : nullptr;
		if (added && prepare)
			prepare(added);
		if (added && !engine.Call(made, "FinishAddComponent").Set("Component", added).Set("bManualAttachment", false).Raw("RelativeTransform", &at, sizeof(at)).Run())
			added = nullptr;
	}
	if (!added || !finished || !engine.IsAlive(added)) {
		Remove(engine);
		failed = true;
		return nullptr;
	}
	component = engine.Weak(added);
	return added;
}

void OwnThing::Remove(UeEngine &engine)
{
	if (void *const made = engine.Alive(actor))
		engine.Call(made, "K2_DestroyActor").Run();
	actor = component = {};
	Forget(engine);
}

void OwnThing::Forget(UeEngine &engine)
{
	if (engine.Alive(component))
		return;
	actor = component = {};
	again = 0;
	tries = 0;
	failed = false;
}

// --- OwnPicture

const char *OwnPicture::Put(UeEngine &engine, uint64_t now, std::string_view field, const void *bytes, int32_t size)
{
	void *const mine = thing.Get(engine, now, {"PostProcessComponent", "PostProcessVolume", {}}, [&](void *made) {
		// The world sorts them when they join.
		engine.Put(made, "Priority", Above);
		engine.PutFlag(made, "bUnbound", true);
		engine.PutFlag(made, "bEnabled", true);
		engine.Put(made, "BlendWeight", 1.f);
	});
	if (!mine)
		return thing.Failed() ? State::Unsupported : State::Waiting;
	const auto place = engine.Property(mine, "Settings." + std::string(field));
	if (!place || place.size != size || !engine.PutFlag(mine, "Settings.bOverride_" + std::string(field), true))
		return State::Unsupported;
	if (!Store(engine, place.at, bytes, size_t(size)))
		return State::Unsupported;
	if (std::find(fields.begin(), fields.end(), field) == fields.end())
		fields.emplace_back(field);
	return State::Held;
}

const char *OwnPicture::Set(UeEngine &engine, uint64_t now, std::string_view field, double value)
{
	const float number = float(value);
	return Put(engine, now, field, &number, sizeof(number));
}

const char *OwnPicture::Set(UeEngine &engine, uint64_t now, std::string_view field, const UeColor &value)
{
	return Put(engine, now, field, &value, sizeof(value));
}

void OwnPicture::Unset(UeEngine &engine, std::string_view field)
{
	const auto at = std::find(fields.begin(), fields.end(), field);
	if (at == fields.end())
		return;
	engine.PutFlag(thing.Now(engine), "Settings.bOverride_" + std::string(field), false);
	fields.erase(at);
	if (fields.empty())
		Remove(engine);
}

void OwnPicture::Silence(UeEngine &engine)
{
	for (const auto &field : std::exchange(fields, {}))
		engine.PutFlag(thing.Now(engine), "Settings.bOverride_" + field, false);
}

void OwnPicture::Remove(UeEngine &engine)
{
	fields.clear();
	thing.Remove(engine);
}

}
