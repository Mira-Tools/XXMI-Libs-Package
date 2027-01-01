#include "Inspect.h"

#include <algorithm>

namespace Mira::Unreal {
namespace {

using namespace Control;

constexpr uint32_t Page = 256;
constexpr int AtOnce = 64;                  // objects between two looks at the clock
constexpr size_t MostRows = 4096;           // that are kept of one search

// Without regard to case. `part` is in lower case.
bool has(std::string_view text, std::string_view part)
{
	return std::search(text.begin(), text.end(), part.begin(), part.end(), [](char a, char b) { return (a >= 'A' && a <= 'Z' ? char(a + 32) : a) == b; }) != text.end();
}

// Rows from `offset` on as many as fit, and where to go on.
template <class Row, class Write> void page(JsonWriter &w, std::string_view name, const std::vector<Row> &rows, uint32_t offset, Write &&write)
{
	constexpr size_t tail = 64;
	w.key(name).open('[');
	size_t next = std::min<size_t>(offset, rows.size());
	for (const size_t first = next; next < rows.size() && next - first < Page; ++next) {
		const auto before = w.mark();
		write(w, rows[next]);
		if (w.size() + tail > MaxReply) {
			w.rewind(before);
			break;
		}
	}
	w.close(']').key("next");
	if (next >= rows.size()) w.null();
	else w.integer(int64_t(next));
}

// ---- find: what has the word in its name, or in that of its class

class Finding final : public Inspection {
	const std::string id, word;
	const uint32_t offset;
	struct Type { std::string name, kind, path, parent; uint32_t objects = 0; };
	struct Object { std::string name, cls, path; };
	std::vector<Object> objects;
	std::vector<Type> types;
	std::unordered_map<const void *, size_t> type_at;    // the place in types, for those that match
	struct Kind { bool named, type; std::string name; }; // of a class: whether it has the word, and whether its objects are types
	std::unordered_map<const void *, Kind> kinds;
	int32_t next = 0;
	uint32_t total = 0;

	size_t Add(const Bridge &bridge, const void *type)
	{
		const auto [it, fresh] = type_at.try_emplace(type, types.size());
		if (fresh) {
			const void *const parent = bridge.IsA(type, "struct") ? bridge.SuperOf(type) : nullptr;
			types.push_back({bridge.ObjectName(type), bridge.ObjectName(bridge.ClassOf(type)), bridge.PathOf(type), parent ? bridge.ObjectName(parent) : std::string()});
		}
		return it->second;
	}

	void Visit(const Bridge &bridge, void *object)
	{
		const void *const cls = bridge.ClassOf(object);
		if (!cls)
			return;
		auto it = kinds.find(cls);
		if (it == kinds.end()) {
			std::string name = bridge.ObjectName(cls);
			const bool type = bridge.ClassIs(cls, "class") || bridge.ClassIs(cls, "scriptstruct") || bridge.ClassIs(cls, "enum");
			it = kinds.emplace(cls, Kind{has(name, word), type, std::move(name)}).first;
		}
		const Kind &kind = it->second;
		const std::string name = bridge.ObjectName(object);
		if (kind.type) {
			if (has(name, word) && bridge.IsAlive(object))
				Add(bridge, object);
			return;
		}
		if ((!kind.named && !has(name, word)) || !bridge.IsAlive(object) || bridge.IsDefault(object))
			return;
		if (kind.named)
			++types[Add(bridge, cls)].objects;
		if (++total <= MostRows)
			objects.push_back({name, kind.name, bridge.PathOf(object)});
	}

public:
	Finding(std::string_view id, std::string word, uint32_t offset) : id(id), word(std::move(word)), offset(offset) {}

	std::optional<Reply> Step(Bridge &bridge, const Deadline &share) override
	{
		const int32_t count = bridge.ObjectCount();
		while (next < count) {
			for (const int32_t end = std::min(count, next + AtOnce); next < end; ++next)
				if (void *const object = bridge.ObjectAt(next))
					Visit(bridge, object);
			if (share.Over())
				return std::nullopt;
		}
		// Classes with objects first, and short names before long ones, as the word is more of them.
		std::stable_sort(types.begin(), types.end(), [](const Type &a, const Type &b) { return !a.objects != !b.objects ? a.objects > 0 : a.name.size() < b.name.size(); });
		return std::function([id = id, offset = offset, count, total = total, types = std::move(types), objects = std::move(objects)] {
			auto w = reply_head(id, true);
			w.field("searched", count).field("typeCount", types.size()).field("objectCount", total);
			const auto text = [&](std::string_view key, const std::string &value) {
				w.key(key);
				if (value.empty()) w.null();
				else w.text(value);
			};
			// The types are on the first page only.
			w.key("types").open('[');
			for (size_t i = 0; !offset && i < types.size() && i < Page; ++i) {
				w.open('{').field("name", std::string_view(types[i].name)).field("kind", std::string_view(types[i].kind));
				text("path", types[i].path);
				text("parent", types[i].parent);
				w.field("objects", types[i].objects).close('}');
			}
			w.close(']');
			page(w, "objects", objects, offset, [](JsonWriter &to, const Object &o) {
				to.open('{').field("name", std::string_view(o.name)).field("class", std::string_view(o.cls)).field("path", std::string_view(o.path)).close('}');
			});
			return w.close('}').take();
		});
	}
};

// ---- class: what a class, a structure or an enumeration is made of

class Description final : public Inspection {
	const std::string id;
	std::string name;
	const bool all; // with what the parents have
	const uint32_t offset;
	bool asked = false;
	const void *type = nullptr, *at = nullptr;
	std::string kind, path;
	int32_t size = 0;
	std::vector<std::string> parents;
	struct Member { bool function; std::string name, text, in; uint32_t offset; int32_t size; };
	std::vector<Member> members;
	std::vector<std::pair<std::string, int64_t>> values; // of an enumeration
	std::vector<const void *> todo; // functions of `at`

	static std::string Signature(const Bridge &bridge, const void *function)
	{
		std::string out = "(", result;
		bridge.EachProperty(function, [&](const PropertyInfo &p) {
			if (!(p.flags & CPF_Parm))
				return false;
			if (p.flags & CPF_ReturnParm) {
				result = bridge.TypeOf(p);
				return true;
			}
			out += (out.size() > 1 ? ", " : "") + std::string(p.flags & CPF_OutParm ? "out " : "") + bridge.TypeOf(p) + ' ' + bridge.Text(p.name);
			return true;
		});
		out += ')';
		if (!result.empty())
			out += " -> " + result;
		const auto flags = bridge.memory.At<uint32_t>(function, bridge.Offsets().function_flags);
		struct Flag { uint32_t bit; const char *name; };
		for (const auto &[bit, word] : {Flag{FUNC_Static, " static"}, {FUNC_Native, " native"}, {FUNC_Event, " event"}, {FUNC_BlueprintCallable, " callable"}, {FUNC_Net, " net"}})
			if (flags & bit)
				out += word;
		return out;
	}

	void Values(const Bridge &bridge)
	{
		const auto list = bridge.memory.At<UeTArray<uint8_t>>(type, bridge.Offsets().enum_names);
		if (list.num <= 0 || list.num > list.max || list.num > 65536)
			return;
		for (int32_t i = 0; i < list.num && values.size() < MostRows; ++i) {
			const std::string value = bridge.Text(bridge.memory.At<UeFName>(list.data, size_t(i) * 16));
			if (value.empty())
				break;
			values.emplace_back(value, bridge.memory.At<int64_t>(list.data, size_t(i) * 16 + 8));
		}
	}

public:
	Description(std::string_view id, std::string name, bool all, uint32_t offset) : id(id), name(std::move(name)), all(all), offset(offset) {}

	std::optional<Reply> Step(Bridge &bridge, const Deadline &share) override
	{
		if (!type) {
			bool searching = false;
			type = bridge.FindClass(name, &searching);
			if (!type)
				return searching ? std::nullopt : std::optional<Reply>(error_reply(id, Error::NotFound));
			name = bridge.ObjectName(type);
			kind = bridge.ObjectName(bridge.ClassOf(type));
			path = bridge.PathOf(type);
			if (bridge.IsA(type, "enum")) {
				Values(bridge);
			} else {
				bridge.memory.Get(type, bridge.Offsets().struct_size, size);
				for (const void *up = bridge.SuperOf(type); up && parents.size() < 64; up = bridge.SuperOf(up))
					parents.push_back(bridge.ObjectName(up));
				at = type;
				Begin(bridge);
			}
			return std::nullopt;
		}
		// It may be unloaded while this goes on.
		if (!bridge.IsAlive(type))
			return error_reply(id, Error::Unavailable);
		while (at) {
			while (!todo.empty()) {
				const void *const function = todo.back();
				todo.pop_back();
				if (bridge.IsAlive(function) && members.size() < MostRows)
					members.push_back({true, bridge.ObjectName(function), Signature(bridge, function), bridge.ObjectName(at), 0, 0});
				if (share.Over())
					return std::nullopt;
			}
			at = all ? bridge.SuperOf(at) : nullptr;
			if (at)
				Begin(bridge);
		}
		return std::function([self = *this] { return self.Write(); });
	}

private:
	// The properties at once, as there are hundreds at the most, and the list of the functions.
	void Begin(const Bridge &bridge)
	{
		const std::string in = bridge.ObjectName(at);
		bridge.EachProperty(at, [&](const PropertyInfo &p) {
			members.push_back({false, bridge.Text(p.name), bridge.TypeOf(p), in, p.offset, p.size * p.dim});
			return members.size() < MostRows;
		});
		bridge.EachFunction(at, [&](void *function) {
			todo.push_back(function);
			return todo.size() < MostRows;
		});
		std::reverse(todo.begin(), todo.end());
	}

	std::string Write() const
	{
		auto w = reply_head(id, true);
		w.field("name", std::string_view(name)).field("kind", std::string_view(kind)).field("path", std::string_view(path)).field("size", size);
		w.key("parents").open('[');
		for (const auto &parent : parents)
			w.text(parent);
		w.close(']');
		if (!values.empty()) {
			page(w, "values", values, offset, [](JsonWriter &to, const auto &value) { to.open('{').field("name", std::string_view(value.first)).field("value", value.second).close('}'); });
			return w.close('}').take();
		}
		page(w, "members", members, offset, [&](JsonWriter &to, const Member &m) {
			to.open('{').field("name", std::string_view(m.name)).field(m.function ? "function" : "type", std::string_view(m.text));
			if (!m.function)
				to.field("offset", m.offset).field("size", m.size);
			if (all)
				to.field("in", std::string_view(m.in));
			to.close('}');
		});
		return w.close('}').take();
	}
};

}

std::unique_ptr<Inspection> MakeInspection(std::string_view id, std::span<const std::string> words, Error &error)
{
	error = Error::None;
	if (words.empty() || (words[0] != "find" && words[0] != "class"))
		return nullptr;
	// game find <word> [<offset>], game class <name> [all] [<offset>]
	error = Error::Malformed;
	size_t at = 2;
	uint32_t offset = 0;
	const bool all = words[0] == "class" && words.size() > at && words[at] == "all";
	at += all;
	if (words.size() > at && !whole(words[at++], offset))
		return nullptr;
	// One letter would be in everything.
	if (words.size() < 2 || words.size() != at || words[1].size() < 2)
		return nullptr;
	error = Error::None;
	if (words[0] == "find")
		return std::make_unique<Finding>(id, Lower(words[1]), offset);
	return std::make_unique<Description>(id, words[1], all, offset);
}

}
