#include "Packs.h"

#include <algorithm>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace Mira {

std::wstring FoldedPath(std::wstring path)
{
	std::replace(path.begin(), path.end(), L'/', L'\\');
	while (!path.empty() && path.back() == L'\\')
		path.pop_back();
	CharLowerBuffW(path.data(), DWORD(path.size()));
	return path;
}

PackFolders PackFolders::From(const std::vector<std::wstring> &scripts)
{
	constexpr std::wstring_view root = L"mods\\";
	PackFolders out;
	out.owners.assign(scripts.size(), NoPack);
	std::vector<std::wstring> names(scripts.size());
	std::map<std::wstring, uint32_t> holders, alone; // folders that hold a script, and scripts in none
	for (size_t i = 0; i < scripts.size(); ++i) {
		names[i] = FoldedPath(scripts[i]);
		if (const size_t end = names[i].rfind(L'\\'); names[i].starts_with(root) && end >= root.size())
			holders.try_emplace(names[i].substr(0, end), NoPack);
	}
	for (size_t i = 0; i < scripts.size(); ++i) {
		const auto &name = names[i];
		if (!name.starts_with(root))
			continue;
		auto pack = holders.end();
		size_t end = root.size() - 1;
		while (pack == holders.end() && (end = name.find(L'\\', end + 1)) != name.npos)
			pack = holders.find(name.substr(0, end));
		if (pack == holders.end()) {
			end = name.size();
			pack = alone.try_emplace(name, NoPack).first;
		}
		if (pack->second == NoPack) {
			pack->second = uint32_t(out.packs.size());
			out.packs.push_back({scripts[i].substr(0, end)});
		}
		out.owners[i] = pack->second;
		++out.packs[pack->second].scripts;
	}
	return out;
}

std::optional<bool> PackChoices::For(const std::map<std::wstring, bool> &choices, const std::wstring &path)
{
	if (choices.empty())
		return {};
	for (size_t end = path.size(); end && end != path.npos; end = path.rfind(L'\\', end - 1))
		if (const auto found = choices.find(path.substr(0, end)); found != choices.end())
			return found->second;
	return {};
}

void PackChoices::Choose(std::map<std::wstring, bool> &choices, const std::wstring &path, bool value, bool otherwise)
{
	choices.erase(path);
	if (For(choices, path).value_or(otherwise) != value)
		choices[path] = value;
}

std::string ReadPackChoices(std::string_view text, PackChoices &out)
{
	const auto trimmed = [](std::string_view s) {
		const auto first = s.find_first_not_of(" \t\r"), last = s.find_last_not_of(" \t\r");
		return first == s.npos ? std::string_view() : s.substr(first, last - first + 1);
	};
	const auto folded = [](std::string_view s) {
		std::string out(s);
		std::transform(out.begin(), out.end(), out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
		return out;
	};
	if (text.starts_with("\xef\xbb\xbf"))
		text.remove_prefix(3);
	PackChoices read;
	std::map<std::wstring, bool> *section = nullptr;
	for (unsigned number = 1; !text.empty(); ++number) {
		const auto end = text.find('\n');
		const auto line = trimmed(text.substr(0, end));
		text.remove_prefix(end == text.npos ? text.size() : end + 1);
		if (line.empty() || line[0] == ';' || line[0] == '#')
			continue;
		const auto wrong = [&](std::string_view what) { return "line " + std::to_string(number) + ": " + std::string(what); };
		if (line[0] == '[') {
			const auto name = folded(line);
			section = name == "[packs]" ? &read.on : name == "[keys]" ? &read.keys : nullptr;
			if (!section)
				return wrong("unknown section " + std::string(line));
			continue;
		}
		const auto equals = line.find('=');
		const auto word = folded(trimmed(line.substr(0, equals)));
		const auto path = equals == line.npos ? std::string_view() : trimmed(line.substr(equals + 1));
		if (!section || (word != "on" && word != "off") || path.empty())
			return wrong("expected on or off and a folder");
		const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), int(path.size()), nullptr, 0);
		if (!size)
			return wrong("the folder is not UTF-8");
		std::wstring wide(size_t(size), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, path.data(), int(path.size()), wide.data(), size);
		(*section)[FoldedPath(std::move(wide))] = word == "on";
	}
	out = std::move(read);
	return {};
}

std::vector<const PackNeed *> BrokenNeeds(const std::vector<bool> &on, const std::vector<PackNeed> &needs, const std::set<uint32_t> &off)
{
	std::vector<const PackNeed *> out;
	const auto gone = [&](uint32_t pack) { return off.contains(pack) || !on.at(pack); };
	for (const auto &need : needs)
		if (!gone(need.user) && std::any_of(need.providers.begin(), need.providers.end(), [&](uint32_t pack) { return off.contains(pack); })
				&& std::all_of(need.providers.begin(), need.providers.end(), gone))
			out.push_back(&need);
	return out;
}

}
