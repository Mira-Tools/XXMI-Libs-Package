// Recognising textures by their picture, on made-up pictures in the formats the game uses, and the file with wwmi-dx12.
#define NOMINMAX
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include "../../DirectX11/Mira/TextureLook.cpp"
#include "../../DirectX11/Mira/TextureSignature.cpp"
#include "pictures.h"

using namespace Mira;

static int failures;

static void check(bool ok, const std::string &what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

struct Mods {
	std::set<uint32_t> targets;
	std::map<uint32_t, uint32_t> proven;
	std::map<uint32_t, std::map<uint32_t, float>> found;
	std::mutex mutex;

	TextureLook::Host host()
	{
		return {
			[this](uint32_t hash) { return targets.contains(hash) ? hash : proven.contains(hash) ? proven[hash] : 0; },
			[this](uint32_t hash) { std::lock_guard lock(mutex); return found.contains(hash); },
			[](uint32_t) { return false; },
			[this](uint32_t hash, uint32_t target, float ssim) { std::lock_guard lock(mutex); found[hash][target] = ssim; },
			[](const std::string &) {},
		};
	}
	std::string found_text(uint32_t hash)
	{
		std::string text;
		for (const auto &[target, ssim] : found[hash])
			text += " " + std::to_string(target) + ":" + std::to_string(ssim);
		return text.empty() ? " nothing" : text;
	}
};

static void test_matching()
{
	constexpr uint32_t SIZE = 512;
	for (uint32_t format : {98u, 80u, 83u}) {
		const std::string name = " (format " + std::to_string(format) + ")";
		Mods mods;
		mods.targets = {1, 2, 3};
		TextureLook look(mods.host());
		look.Start(L"", {});
		std::vector<Pixels> pictures;
		for (unsigned i = 1; i <= 3; i++) {
			pictures.push_back(picture(SIZE, SIZE, i));
			auto data = encode(pictures.back(), SIZE, SIZE, format);
			look.Offer(i, SIZE, SIZE, format, data.data(), data.size());
		}
		auto offer = [&](uint32_t hash, const Pixels &p, uint32_t size, int dither = 0) {
			auto data = encode(p, size, size, format, dither);
			look.Offer(hash, size, size, format, data.data(), data.size());
		};
		offer(101, pictures[0], SIZE, 1);                                // encoded again
		offer(102, half(pictures[1], SIZE, SIZE), SIZE / 2);              // smaller
		offer(103, half(pictures[2], SIZE, SIZE), SIZE / 2, 1);           // both
		offer(104, picture(SIZE * 2, SIZE * 2, 1), SIZE * 2);             // the UHD one of it
		offer(105, picture(SIZE, SIZE, 4), SIZE);                        // something else
		offer(106, picture(SIZE, SIZE, 1, 40), SIZE);                    // a recoloured one
		look.Settle();
		check(mods.found[101].size() == 1 && mods.found[101].contains(1), "encoded again" + name + mods.found_text(101));
		check(mods.found[102].size() == 1 && mods.found[102].contains(2), "at half the size" + name + mods.found_text(102));
		check(mods.found[103].size() == 1 && mods.found[103].contains(3), "smaller and encoded again" + name + mods.found_text(103));
		check(mods.found[104].size() == 1 && mods.found[104].contains(1), "at twice the size" + name + mods.found_text(104));
		check(mods.found[105].empty(), "another picture" + name + mods.found_text(105));
		check(mods.found[106].empty(), "other colours" + name + mods.found_text(106));
	}

	// In another aspect or codec nothing is compared, and flat pictures are no reference:
	Mods mods;
	mods.targets = {1, 2};
	TextureLook look(mods.host());
	look.Start(L"", {});
	auto square = encode(picture(256, 256, 1), 256, 256, 98), wide = encode(picture(512, 256, 1), 512, 256, 98), flat = encode(Pixels(256 * 256 * 4, 90), 256, 256, 98);
	look.Offer(1, 256, 256, 98, square.data(), square.size());
	look.Offer(2, 256, 256, 98, flat.data(), flat.size());
	look.Offer(11, 512, 256, 98, wide.data(), wide.size());
	look.Offer(12, 256, 256, 98, flat.data(), flat.size());
	look.Offer(13, 256, 256, 28, wide.data(), wide.size());
	look.Settle();
	check(mods.found.empty() || (mods.found[11].empty() && mods.found[12].empty() && mods.found[13].empty()), "nothing to compare");
}

static void test_file(const char *seed)
{
	namespace fs = std::filesystem;
	const fs::path folder = fs::absolute("texture_look");
	fs::remove_all(folder);
	const std::wstring file = (folder / "tex_look.bin").wstring();
	auto data = encode(picture(256, 256, 1), 256, 256, 98), again = encode(picture(256, 256, 1), 256, 256, 98, 1);
	// Not a power of two a side: compared only at its own size
	auto odd = encode(picture(384, 256, 2), 384, 256, 98), odd_again = encode(picture(384, 256, 2), 384, 256, 98, 1);
	{
		Mods mods;
		mods.targets = {1, 2};
		TextureLook look(mods.host());
		look.Start(file, {});
		look.Offer(1, 256, 256, 98, data.data(), data.size());
		look.Offer(2, 384, 256, 98, odd.data(), odd.size());
		look.Offer(12, 384, 256, 98, odd_again.data(), odd_again.size());
		look.Settle();
		check(look.Save() && !look.Save(), "written once");
	}
	{
		Mods mods;
		TextureLook look(mods.host());
		look.Start(file, {});
		look.Offer(11, 256, 256, 98, again.data(), again.size());
		look.Settle();
		check(mods.found[11].contains(1), "recognised by a reference from the file, also while no Mod names it");
		look.Offer(12, 384, 256, 98, odd_again.data(), odd_again.size());
		look.Settle();
		check(mods.found[12].contains(2), "at its own size" + mods.found_text(12));
	}
	{
		// The same as somebody else's file: used, and not written into ours
		Mods mods;
		TextureLook look(mods.host());
		look.Start((folder / "ours.bin").wstring(), {file});
		look.Offer(11, 256, 256, 98, again.data(), again.size());
		look.Settle();
		check(mods.found[11].contains(1) && look.Save(), "recognised by another program's reference");
		check(fs::file_size(folder / "ours.bin") < 100, "which stays there");
	}
	{
		std::ofstream(folder / "short.bin", std::ios::binary) << "TXLK\1\0\0\0";
		Mods mods;
		TextureLook look(mods.host());
		look.Start((folder / "short.bin").wstring(), {(folder / "missing.texlook").wstring()});
		look.Offer(11, 256, 256, 98, again.data(), again.size());
		look.Settle();
		check(mods.found.empty(), "a broken file is as good as none");
	}
	if (seed) {
		// Matches shipped with wwmi-dx12, when they are at hand:
		std::atomic<size_t> read = 0;
		Mods mods;
		auto host = mods.host();
		host.log = [&](const std::string &line) { read = std::max<size_t>(read, atoi(line.c_str())); };
		TextureLook look(host);
		look.Start(L"", {fs::path(seed).wstring()});
		const ULONGLONG start = GetTickCount64();
		look.Offer(11, 256, 256, 98, again.data(), again.size());
		look.Settle();
		std::cout << "  " << read << " references of " << seed << " in " << GetTickCount64() - start << " ms\n";
		check(read > 1000, "the shipped references");
		check(mods.found.empty(), "a made-up picture is none of them");
	}
	fs::remove_all(folder);
}

int main(int argc, char **argv)
{
	test_matching();
	const std::string given = argc > 1 ? argv[1] : ""; // build.ps1 hands every test the runtime
	test_file(given.ends_with(".texlook") ? given.c_str() : nullptr);
	if (!failures)
		std::cout << "PASS texture look\n";
	return failures != 0;
}
