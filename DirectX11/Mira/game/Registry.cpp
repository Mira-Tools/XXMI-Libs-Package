#include "Registry.h"

#include "../unreal/Bridge.h"

#include <algorithm>

namespace Mira::Game {
namespace {

constexpr int32_t MostEntries = 400000;
constexpr uint32_t Patience = 40; // looks after which a class that was not found is not there

// Writes the parts of a structure by their names.
struct Blank {
	std::vector<uint8_t> bytes;
	size_t written = 0;

	Blank(Unreal::Bridge &bridge, const void *type, std::span<const std::pair<std::string_view, const void *>> lists, std::span<const std::string_view> flags)
	{
		const int32_t size = bridge.memory.At<int32_t>(type, bridge.Offsets().struct_size);
		if (size <= 0 || size > 4096)
			return;
		bytes.resize(size_t(size));
		bridge.EachProperty(type, [&](const Unreal::PropertyInfo &property) {
			const std::string name = bridge.Text(property.name);
			for (const auto &[list, one] : lists)
				if (name == list && property.kind == "ArrayProperty" && property.offset + sizeof(Unreal::UeTArray<void>) <= bytes.size()) {
					// Of one element, which the engine only reads.
					const Unreal::UeTArray<const void> array{one, 1, 1};
					std::memcpy(bytes.data() + property.offset, &array, sizeof(array));
					++written;
				}
			for (const auto flag : flags)
				if (name == flag)
					if (const auto bits = bridge.BitsOf(property.field); bits && property.offset + bits->byte < bytes.size()) {
						bytes[property.offset + bits->byte] |= bits->write;
						++written;
					}
			return true;
		});
	}
};

}

Registry::Is Registry::Look(UeEngine &engine)
{
	if (engine.Alive(object))
		return Is::There;
	if (tries > Patience)
		return Is::Missing;
	// The function belongs to the interface, so all of its class has to be known.
	void *const helpers = engine.DefaultObject(Helpers);
	if (!helpers || !engine.Class(Interface) || !engine.Class("ARFilter") || !engine.Class("AssetData")) {
		if (!engine.GetBridge().Searching())
			++tries;
		return tries > Patience ? Is::Missing : Is::Searching;
	}
	UeCall get = engine.Call(helpers, "GetAssetRegistry");
	void *const found = get.Run() ? get.Object() : nullptr;
	// The one that has the functions of the interface:
	if (!found || !engine.IsA(found, "AssetRegistryImpl") || !engine.Call(found, "GetAssets", Interface).Exists()) {
		tries = Patience + 1;
		return Is::Missing;
	}
	object = engine.Weak(found);
	return Is::There;
}

bool Registry::Knows(UeEngine &engine, std::string_view folder)
{
	UeCall call = engine.Call(engine.Alive(object), "HasAssets", Interface);
	return call.Set("PackagePath", folder).Set("bRecursive", true).Run() && call.Flag();
}

bool Registry::Ask(UeEngine &engine, std::string_view cls, std::string_view folder)
{
	entries = nullptr;
	count = next = 0;
	auto &bridge = engine.GetBridge();
	void *const registry = engine.Alive(object), *const filter = engine.Class("ARFilter"), *const data = engine.Class("AssetData");
	const UeFName kind = engine.Name(cls), below = engine.Name(folder);
	if (!registry || !filter || !data || kind.IsNone() || below.IsNone())
		return false;
	const std::pair<std::string_view, const void *> lists[] = {{"ClassNames", &kind}, {"PackagePaths", &below}};
	// Only what is listed: to describe everything that is loaded as well would take long.
	const std::string_view flags[] = {"bRecursivePaths", "bIncludeOnlyOnDiskAssets"};
	const Blank wanted(bridge, filter, lists, flags);
	if (wanted.written != std::size(lists) + std::size(flags))
		return false;

	size = size_t(std::max(bridge.memory.At<int32_t>(data, bridge.Offsets().struct_size), 0));
	path_at = SIZE_MAX;
	bridge.EachProperty(data, [&](const Unreal::PropertyInfo &property) {
		if (bridge.Text(property.name) == "ObjectPath" && property.kind == "NameProperty")
			path_at = property.offset;
		return path_at == SIZE_MAX;
	});
	if (size < sizeof(UeFName) || size > 1024 || path_at > size - sizeof(UeFName))
		return false;

	UeCall call = engine.Call(registry, "GetAssets", Interface);
	if (!call.Raw("Filter", wanted.bytes.data(), wanted.bytes.size()).Run())
		return false;
	const auto list = call.As<Unreal::UeTArray<const uint8_t>>("OutAssetData");
	if (list.num < 0 || list.num > list.max || list.num > MostEntries || (list.num && !Unreal::IsPointer(list.data)))
		return false;
	entries = list.data;
	count = size_t(list.num);
	return true;
}

bool Registry::Read(UeEngine &engine, const Scene &scene, std::vector<Asset> &out)
{
	std::vector<uint8_t> bytes;
	while (next < count) {
		const size_t many = std::min<size_t>(count - next, 32);
		bytes.resize(many * size);
		if (!UeEngine::Copy(bytes.data(), entries + next * size, bytes.size())) {
			next = count;
			break;
		}
		next += many;
		for (size_t i = 0; i < many; ++i) {
			UeFName name;
			std::memcpy(&name, bytes.data() + i * size + path_at, sizeof(name));
			std::string path = engine.Text(name);
			if (const size_t dot = path.rfind('.'); dot != path.npos && path.starts_with('/'))
				out.push_back({path.substr(dot + 1), std::move(path)});
		}
		if (scene.slice.Used()) {
			scene.more = true;
			return false;
		}
	}
	return true;
}

}
