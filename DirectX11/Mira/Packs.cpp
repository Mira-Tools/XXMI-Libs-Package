#include "Packs.h"

#include <algorithm>
#include <map>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace Mira {
namespace {

// As the file system compares names.
std::wstring folded(std::wstring text)
{
	std::replace(text.begin(), text.end(), L'/', L'\\');
	CharLowerBuffW(text.data(), DWORD(text.size()));
	return text;
}

}

PackFolders PackFolders::Of(const std::vector<std::wstring> &scripts)
{
	constexpr std::wstring_view root = L"mods\\";
	PackFolders out;
	out.owners.assign(scripts.size(), NoPack);
	std::vector<std::wstring> names(scripts.size());
	std::map<std::wstring, uint32_t> holders; // folders that hold a script, as far as they are needed
	for (size_t i = 0; i < scripts.size(); ++i) {
		names[i] = folded(scripts[i]);
		if (const size_t end = names[i].rfind(L'\\'); names[i].starts_with(root) && end >= root.size())
			holders.try_emplace(names[i].substr(0, end), NoPack);
	}
	std::map<std::wstring, uint32_t> alone;
	for (size_t i = 0; i < scripts.size(); ++i) {
		const auto &name = names[i];
		if (!name.starts_with(root))
			continue;
		auto pack = holders.end();
		size_t end = root.size() - 1;
		while (pack == holders.end() && (end = name.find(L'\\', end + 1)) != name.npos)
			pack = holders.find(name.substr(0, end));
		if (end == name.npos)
			end = name.size(); // directly in Mods
		if (pack == holders.end())
			pack = alone.try_emplace(name, NoPack).first;
		if (pack->second == NoPack) {
			pack->second = uint32_t(out.packs.size());
			out.packs.push_back({scripts[i].substr(0, end)});
		}
		out.owners[i] = pack->second;
		++out.packs[pack->second].scripts;
	}
	return out;
}

}
