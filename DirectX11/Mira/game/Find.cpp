#include "Find.h"

#include "../unreal/Bridge.h"

#include <algorithm>

namespace Mira::Game {

// The one pass that all sweeps share.
class Census {
	static constexpr int32_t AtOnce = 128; // objects between two looks at the clock
	struct Place { Sweep *sweep; size_t which; };
	std::unordered_map<const void *, std::vector<Place>> kinds; // by class, for one pass: a class can go and another take its address
	const void *bridge_seen = nullptr;
	int32_t next = 0;
public:
	std::vector<Sweep *> members;
	bool running = false;

	static Census &Get()
	{
		static auto &census = *new Census;
		return census;
	}
	void Begin()
	{
		running = true;
		next = 0;
		kinds.clear();
		for (Sweep *const sweep : members)
			for (auto &list : sweep->passing)
				list.clear();
	}
	void Go(UeEngine &engine, const Scene &scene)
	{
		auto &bridge = engine.GetBridge();
		if (std::exchange(bridge_seen, &bridge) != &bridge)
			Begin();
		// As the layer's own search does it, many at a time.
		const auto &layout = bridge.Offsets();
		const auto in_chunk = int32_t(layout.chunk_items);
		const size_t size = layout.item_size;
		std::vector<uint8_t> items(size_t(AtOnce) * size);
		const int32_t count = bridge.ObjectCount();
		while (next < count) {
			const int32_t many = std::min({AtOnce, count - next, in_chunk - next % in_chunk});
			const auto *const chunks = bridge.memory.At<uint8_t *const *>(bridge.Tables().objects);
			const auto *const chunk = bridge.memory.At<const uint8_t *>(chunks ? chunks + next / in_chunk : nullptr);
			const bool there = chunk && bridge.memory.Copy(items.data(), chunk + size_t(next % in_chunk) * size, size_t(many) * size);
			next += many;
			for (const uint8_t *item = items.data(), *const end = item + (there ? size_t(many) * size : 0); item < end; item += size) {
				void *object;
				std::memcpy(&object, item + layout.item_object, sizeof(object));
				const void *const cls = Unreal::IsPointer(object) ? bridge.ClassOf(object) : nullptr;
				if (!cls)
					continue;
				const auto [at, unknown] = kinds.try_emplace(cls);
				if (unknown)
					for (Sweep *const sweep : members)
						for (size_t i = 0; i < sweep->classes.size(); ++i)
							if (bridge.ClassIs(cls, sweep->classes[i])) {
								at->second.push_back({sweep, i});
								break;
							}
				if (!at->second.empty() && bridge.IsAlive(object) && !bridge.IsDefault(object))
					for (const auto &[sweep, which] : at->second)
						sweep->passing[which].push_back(engine.Weak(object));
			}
			if (scene.slice.Used()) {
				scene.more = true;
				return;
			}
		}
		running = false;
		for (Sweep *const sweep : members) {
			sweep->known.swap(sweep->passing);
			sweep->fresh = true;
		}
	}
};

Sweep::Sweep(std::vector<std::string> classes) : classes(std::move(classes)), passing(this->classes.size()), known(this->classes.size())
{
	Census::Get().members.push_back(this);
}

Sweep::~Sweep()
{
	std::erase(Census::Get().members, this);
	Census::Get().running = false;
}

bool Sweep::Step(UeEngine &engine, const Scene &scene, uint64_t every)
{
	if (!engine.IsReady())
		return false;
	Census &census = Census::Get();
	if (!fresh && !census.running && scene.now >= due)
		census.Begin();
	if (!fresh && census.running)
		census.Go(engine, scene);
	if (!std::exchange(fresh, false))
		return false;
	complete = true;
	due = scene.now + every;
	return true;
}

std::vector<void *> Sweep::Of(UeEngine &engine, size_t which) const
{
	std::vector<void *> out;
	for (const auto &handle : known[which])
		if (void *const object = engine.Alive(handle))
			out.push_back(object);
	return out;
}

void Sweep::Forget()
{
	for (auto &list : known)
		list.clear();
	fresh = complete = false;
	due = 0;
	Census::Get().running = false; // what it has is of the last map as well
}

bool TypeWalk::Step(UeEngine &engine, const Scene &scene, const std::function<void(const std::string &name, void *type)> &visit)
{
	const auto &bridge = engine.GetBridge();
	const auto &types = bridge.Types();
	while (next < types.size()) {
		for (const size_t end = std::min(types.size(), next + 16); next < end; ++next)
			if (void *const type = bridge.ObjectAt(types[next]))
				visit(bridge.ObjectName(type), type);
		if (scene.slice.Used()) {
			scene.more = true;
			return false;
		}
	}
	// More of them are found little by little.
	return !types.empty() && !bridge.Searching();
}

std::string DescribeType(UeEngine &engine, void *type)
{
	const auto &bridge = engine.GetBridge();
	std::string line = bridge.ObjectName(type);
	int count = 0;
	const auto member = [&](const std::string &text) {
		line += (count++ ? ", " : ": ") + text;
		return count < 200;
	};
	bridge.EachFunction(type, [&](void *function) { return member(bridge.ObjectName(function) + "()"); });
	bridge.EachProperty(type, [&](const Unreal::PropertyInfo &property) { return member(bridge.Text(property.name) + " " + bridge.TypeOf(property)); });
	return line;
}

std::vector<void *> ComponentsBelow(UeEngine &engine, void *actor, size_t most)
{
	std::vector<void *> out;
	if (void *const root = engine.GetObject(actor, "RootComponent"))
		out.push_back(root);
	for (size_t i = 0; i < out.size() && out.size() < most; ++i)
		for (void *const child : engine.GetObjects(out[i], "AttachChildren"))
			if (out.size() < most)
				out.push_back(child);
	return out;
}

void *OwnerOf(UeEngine &engine, void *component)
{
	void *const outer = engine.GetBridge().OuterOf(component);
	return engine.IsA(outer, "Actor") ? outer : nullptr;
}

void *Eye::Camera(UeEngine &engine, uint64_t now)
{
	void *const looks_at = engine.GetObject(engine.CameraManager(), "ViewTarget.Target");
	if (looks_at != engine.Alive(target) || now >= again) {
		target = engine.Weak(looks_at);
		camera = {};
		again = now + 2000;
		for (void *const component : ComponentsBelow(engine, looks_at, 256)) {
			bool active = false;
			if (!engine.IsA(component, "CameraComponent") || (camera.IsSet() && (!engine.GetFlag(component, "bIsActive", active) || !active)))
				continue;
			camera = engine.Weak(component);
			if (active || (engine.GetFlag(component, "bIsActive", active) && active))
				break;
		}
	}
	return engine.Alive(camera);
}

std::string TextOf(const Unreal::UeFString &text)
{
	if (text.num <= 1 || text.num > text.max || text.num > 1024)
		return {};
	std::wstring wide(size_t(text.num - 1), L'\0');
	return UeEngine::Copy(wide.data(), text.data, wide.size() * sizeof(wchar_t)) ? Unreal::Narrow(wide.data(), wide.size()) : std::string();
}

std::string TextIn(UeEngine &engine, void *object, std::string_view property)
{
	Unreal::UeFString text;
	const auto place = engine.Property(object, property);
	return place && place.size == sizeof(text) && engine.Get(object, property, text) ? TextOf(text) : std::string();
}

std::vector<std::string> Fields(UeEngine &engine, std::string_view type, std::string_view kind)
{
	std::vector<std::string> out;
	auto &bridge = engine.GetBridge();
	for (const void *at = bridge.FindClass(type); at; at = bridge.SuperOf(at))
		bridge.EachProperty(at, [&](const Unreal::PropertyInfo &property) {
			if (property.kind == kind)
				out.push_back(bridge.Text(property.name));
			return out.size() < 4096;
		});
	return out;
}

std::vector<NamedNumber> NumbersIn(UeEngine &engine, void *object, std::string_view array, std::string_view structure, std::string_view number)
{
	std::vector<NamedNumber> out;
	auto &bridge = engine.GetBridge();
	Unreal::UeTArray<uint8_t> list;
	if (!engine.Get(object, array, list) || list.num <= 0 || list.num > list.max || list.num > 4096)
		return out;
	void *const type = bridge.FindClass(structure);
	if (!type)
		return out;
	const int32_t size = bridge.memory.At<int32_t>(type, bridge.Offsets().struct_size);
	int32_t place = -1;
	bridge.EachProperty(type, [&](const Unreal::PropertyInfo &property) {
		if (bridge.Text(property.name) == number && property.kind == "FloatProperty")
			place = int32_t(property.offset);
		return place < 0;
	});
	if (size < 12 || size > 256 || place < 0 || place + 4 > size)
		return out;
	std::vector<uint8_t> bytes(size_t(size) * size_t(list.num));
	if (!UeEngine::Copy(bytes.data(), list.data, bytes.size()))
		return out;
	for (const uint8_t *at = bytes.data(); at < bytes.data() + bytes.size(); at += size) {
		UeFName name;
		float value;
		std::memcpy(&name, at, sizeof(name));
		std::memcpy(&value, at + place, sizeof(value));
		// An entry without a name means that the structure is not what it was taken for.
		const std::string text = engine.Text(name);
		if (text.empty() || !std::isfinite(value))
			return {};
		out.push_back({text, value});
	}
	return out;
}

std::string EffectOf(UeEngine &engine, void *component)
{
	void *asset = engine.GetObject(component, "Asset");
	if (!asset)
		asset = engine.GetObject(component, "Template");
	return engine.PathOf(asset);
}

}
