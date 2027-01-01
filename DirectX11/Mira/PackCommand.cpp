#include "PackCommand.h"

#include <algorithm>

namespace Mira::Control {

bool parse_indices(std::string_view text, std::vector<uint32_t> &out)
{
	constexpr size_t limit = 65536;
	while (true) {
		const auto comma = text.find(',');
		const auto word = text.substr(0, comma);
		const auto dash = word.find('-');
		uint32_t first{}, last{};
		if (!whole(word.substr(0, dash), first) || (dash != word.npos && !whole(word.substr(dash + 1), last)))
			return false;
		if (dash == word.npos)
			last = first;
		if (last < first || last - first >= limit || out.size() + (last - first) >= limit)
			return false;
		for (uint64_t i = first; i <= last; ++i)
			out.push_back(uint32_t(i));
		if (comma == text.npos)
			break;
		text.remove_prefix(comma + 1);
	}
	auto sorted = out;
	std::sort(sorted.begin(), sorted.end());
	return std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end();
}

std::optional<PackRequest> parse_pack(std::span<const std::string> args)
{
	PackRequest out;
	if (args.empty())
		return out;
	const auto &part = args[0];
	if (part == "keys") {
		out.kind = PackRequest::Keys;
		if (args.size() != 4 || (args[1] != "on" && args[1] != "off") || !whole(args[2], out.generation) ||
				!parse_indices(args[3], args[1] == "on" ? out.on : out.off))
			return {};
		return out;
	}
	if (part != "enable" && part != "disable")
		return {};
	out.kind = PackRequest::Switch;
	if (args.back() == "force") {
		out.force = true;
		args = args.first(args.size() - 1);
	}
	const bool on = part == "enable";
	auto &first = on ? out.on : out.off, &second = on ? out.off : out.on;
	if ((args.size() != 3 && args.size() != 5) || !whole(args[1], out.generation) || !parse_indices(args[2], first))
		return {};
	if (args.size() == 5 && (args[3] != (on ? "disable" : "enable") || !parse_indices(args[4], second)))
		return {};
	for (const auto i : out.on)
		if (std::find(out.off.begin(), out.off.end(), i) != out.off.end())
			return {};
	return out;
}

std::string packs_reply(std::string_view id, uint32_t generation, std::span<const PackRow> rows)
{
	auto w = reply_head(id, true);
	w.field("generation", generation).key("packs").open('[');
	for (size_t i = 0; i < rows.size(); ++i) {
		const auto &row = rows[i];
		w.open('{').field("index", i).field("path", std::string_view(row.path)).field("enabled", row.enabled).field("keys", row.keys)
		 .field("native", false).field("scripts", row.scripts).field("bindings", row.bindings).key("requiredBy").open('[');
		for (const auto user : row.required_by)
			w.integer(user);
		w.close(']').close('}');
		if (w.size() > MaxReply)
			return error_reply(id, Error::TooLarge);
	}
	return w.close(']').close('}').take();
}

std::string required_reply(std::string_view id, std::span<const std::string> paths, std::span<const PackNeed *const> blocking)
{
	auto w = reply_head(id, false);
	w.field("error", error_name(Error::Required)).key("requiredBy").open('[');
	for (const auto *need : blocking) {
		w.open('{').field("index", need->user).field("path", std::string_view(paths[need->user])).key("needs").open('[');
		for (const auto i : need->providers)
			w.integer(i);
		w.close(']').field("name", std::string_view(need->name)).close('}');
		if (w.size() > MaxReply)
			return error_reply(id, Error::Required);
	}
	return w.close(']').close('}').take();
}

}
