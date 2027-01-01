// Which Mods are switched off and which others keep them on, without the engine: mira-packs.ini, the requests and
// replies of `pack`, and what Mods need of each other.
// with: Mira/Packs.cpp Mira/PackCommand.cpp Mira/ControlProtocol.cpp

#include "../../DirectX11/Mira/PackCommand.h"

#include <cstdio>
#include <sstream>

#pragma comment(lib, "user32.lib")

using namespace Mira;
using namespace Mira::Control;

static int failures;
#define CHECK(...) do { if (!(__VA_ARGS__)) { printf("pack_rules line %d: %s\n", __LINE__, #__VA_ARGS__); ++failures; } } while (0)

static void choices()
{
	PackChoices c;
	CHECK(ReadPackChoices("", c).empty() && c == PackChoices{} && c.On(L"mods\\any"));
	CHECK(ReadPackChoices("\xef\xbb\xbf; made by hand\r\n\r\n[Packs]\r\noff = Mods\\Role\r\n  ON=Mods/Role/Coat/\r\n# more\n[keys]\noff = Mods\\\xe5\x90\x8d\n", c).empty());
	CHECK(!c.On(L"mods\\role") && !c.On(L"mods\\role\\shoes\\x") && c.On(L"mods\\role\\coat") && c.On(L"mods\\role\\coat\\inner") && c.On(L"mods\\role2") && c.On(L"mods"));
	CHECK(PackChoices::For(c.keys, L"mods\\\u540d\\sub") == false && !PackChoices::For(c.keys, L"mods\\role"));

	// A choice for one folder inside of another that has one:
	PackChoices::Choose(c.on, L"mods\\role\\shoes", true, true);
	CHECK(c.On(L"mods\\role\\shoes") && !c.On(L"mods\\role\\hat") && c.on.size() == 3);
	PackChoices::Choose(c.on, L"mods\\role\\shoes", false, true);
	CHECK(!c.On(L"mods\\role\\shoes") && c.on.size() == 2); // nothing that the outer one does not say
	PackChoices::Choose(c.on, L"mods\\else", false, true);
	PackChoices::Choose(c.on, L"mods\\else", true, true);
	CHECK(c.On(L"mods\\else") && c.on.size() == 2);

	const PackChoices before = c;
	for (const char *text : {"off = Mods\\A\n", "[packs]\noff\n", "[packs]\nmaybe = Mods\\A\n", "[packs]\noff =\n", "[pack]\n", "[packs\noff = a\n", "[packs]\noff = \xff\xfe\n"})
		CHECK(!ReadPackChoices(text, c).empty() && c == before);
	CHECK(ReadPackChoices("[packs]\n\noff Mods\\A\n", c) == "line 3: expected on or off and a folder");
	CHECK(FoldedPath(L"Mods/A\\\\") == L"mods\\a");
}

static void needs()
{
	// 1 needs 0. 2 needs 0 or 3, whichever is there. 4 needs 2.
	const std::vector<PackNeed> needs{{1, {0}, "$\\lib\\x"}, {2, {0, 3}, "commandlist\\both\\y"}, {4, {2}, "resource\\z"}};
	const auto broken = [&](std::vector<bool> on, std::set<uint32_t> off) {
		std::string out;
		for (const auto *need : BrokenNeeds(on, needs, off))
			out += std::to_string(need->user);
		return out;
	};
	const std::vector<bool> all(5, true);
	CHECK(broken(all, {}).empty() && broken(all, {0}) == "1" && broken(all, {3}).empty() && broken(all, {0, 3}) == "12" && broken(all, {0, 1}).empty());
	CHECK(broken(all, {2}) == "4" && broken(all, {2, 4}).empty() && broken({true, false, true, false, true}, {0}) == "2");
	CHECK(broken({false, true, true, true, true}, {1}).empty()); // 1 was without 0 already
}

static std::optional<PackRequest> ask(const char *line)
{
	std::vector<std::string> args;
	std::istringstream words(line);
	for (std::string word; words >> word;)
		args.push_back(word);
	return parse_pack(args);
}

static void requests()
{
	using List = std::vector<uint32_t>;
	CHECK(ask("")->kind == PackRequest::List);
	auto r = ask("enable 5 3,7 disable 0");
	CHECK(r && r->kind == PackRequest::Switch && r->generation == 5 && r->on == List{3, 7} && r->off == List{0} && !r->force);
	r = ask("disable 5 0-2,9 force");
	CHECK(r && r->on.empty() && r->off == List{0, 1, 2, 9} && r->force);
	r = ask("disable 5 1 enable 2 force");
	CHECK(r && r->on == List{2} && r->force);
	r = ask("keys off 5 1");
	CHECK(r && r->kind == PackRequest::Keys && r->off == List{1});
	for (const char *line : {"enable", "enable 5", "enable x 1", "enable 5 1,", "enable 5 1 enable 2", "enable 5 1 disable", "enable 5 1 disable 1", "enable 5 1,1", "enable 5 3-1",
			"enable 5 0-70000", "keys 5 1", "keys on 5 1 force", "all"})
		CHECK(!ask(line));

	const std::vector<PackRow> rows{{"Mods\\Lib", true, true, 1, 0, {1}}, {"Mods\\User", false, false, 2, 3}};
	CHECK(packs_reply("p", 5, rows) == R"({"protocol":1,"id":"p","ok":true,"generation":5,"packs":[{"index":0,"path":"Mods\\Lib","enabled":true,"keys":true,"native":false,"scripts":1,"bindings":0,"requiredBy":[1]},)"
		R"({"index":1,"path":"Mods\\User","enabled":false,"keys":false,"native":false,"scripts":2,"bindings":3,"requiredBy":[]}]})");
	const PackNeed need{1, {0}, "$\\lib\\x"};
	const std::vector<const PackNeed *> blocking{&need};
	const std::vector<std::string> paths{"Mods\\Lib", "Mods\\User"};
	CHECK(required_reply("p", paths, blocking) == R"({"protocol":1,"id":"p","ok":false,"error":"required","requiredBy":[{"index":1,"path":"Mods\\User","needs":[0],"name":"$\\lib\\x"}]})");
}

int main()
{
	choices();
	needs();
	requests();
	if (!failures)
		printf("pack rules agree\n");
	return failures != 0;
}
