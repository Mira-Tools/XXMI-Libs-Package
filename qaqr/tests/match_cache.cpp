// The learned texture matches: what counts as proof, and the file shared with wwmi-dx12.
#define NOMINMAX
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include "../../DirectX11/Mira/MatchCache.cpp"

using Mira::MatchCache;

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

static const std::filesystem::path folder = std::filesystem::absolute("match_cache");

static std::wstring write(const char *name, const std::string &text)
{
	std::filesystem::create_directories(folder);
	std::ofstream(folder / name, std::ios::binary) << text;
	return (folder / name).wstring();
}

static std::string read(const std::wstring &path)
{
	std::ifstream file(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

static std::string without_comments(const std::string &text)
{
	std::string out;
	for (size_t at = 0; at < text.size(); ) {
		size_t end = text.find('\n', at);
		if (text[at] != ';')
			out += text.substr(at, end - at + 1);
		at = end + 1;
	}
	return out;
}

static bool any(uint32_t) { return true; }

static void test_learning()
{
	constexpr uint32_t BIG = 0xb160, MIP1 = 0x51, MIP2 = 0x52, MIP3 = 0x53, OTHER = 0x07e4;
	auto is_big = [](uint32_t hash) { return hash == BIG || hash == OTHER; };
	{
		MatchCache cache;
		check(cache.AddMip(MIP1, BIG, 1) && !cache.AddMip(MIP1, BIG, 1), "a mip is news once");
		check(cache.Lookup(MIP1, false, is_big) == BIG && !cache.Lookup(MIP2, true, is_big), "and only that one");
		uint32_t mip = 0;
		check(cache.Proven(MIP1, &mip) == BIG && mip == 1, "with its level");
		check(!cache.Lookup(MIP1, false, [](uint32_t) { return false; }), "no use without a section for it");
		check(cache.AddMip(MIP1, OTHER, 2) && cache.Degenerate(MIP1) && !cache.Lookup(MIP1, true, is_big), "the same data in two textures is neither");
		check(!cache.AddMip(MIP1, BIG, 1), "for good");
	}
	{
		// The game goes up through the sizes: 3 into 2, 2 into 1, and at last 1 into the full one
		MatchCache cache;
		check(!cache.AddFeed(MIP3, MIP2, 1, false) && !cache.AddFeed(MIP2, MIP1, 1, false), "nothing is known yet");
		check(cache.AddFeed(MIP1, BIG, 1, true), "the last step tells");
		uint32_t mip = 0;
		check(cache.Lookup(MIP3, false, is_big) == BIG && cache.Lookup(MIP2, false, is_big) == BIG && cache.Lookup(MIP1, false, is_big) == BIG, "about all of them");
		check(cache.Proven(MIP3, &mip) == BIG && mip == 3, "with their levels");
	}
	{
		// Down again, in the other order, and a full texture that itself is a lower mip:
		MatchCache cache;
		cache.AddFeed(MIP3, MIP2, 1, false);
		check(cache.AddMip(MIP2, MIP1, 1) && cache.Proven(MIP3) == MIP1, "through a texture without a section");
		check(cache.AddMip(MIP1, BIG, 1) && cache.Lookup(MIP3, false, is_big) == BIG && cache.Lookup(MIP2, false, is_big) == BIG, "to the one with a section");
	}
	{
		// A circle must end, and the texture itself never becomes its own low:
		MatchCache cache;
		cache.AddFeed(MIP1, MIP2, 1, false);
		cache.AddFeed(MIP2, MIP1, 1, false);
		cache.AddFeed(MIP1, BIG, 1, true);
		cache.AddFeed(BIG, MIP2, 1, false);
		check(!cache.Proven(BIG) && cache.Proven(MIP2) == BIG, "a circle");
	}
	{
		MatchCache cache;
		check(cache.AddLookAlike(MIP1, BIG, 0.9f) && !cache.AddLookAlike(MIP1, BIG, 0.95f), "a guess is news once");
		check(cache.Lookup(MIP1, true, is_big) == BIG && !cache.Lookup(MIP1, false, is_big), "used only where guesses are");
		cache.AddLookAlike(MIP1, OTHER, 0.89f);
		check(!cache.Lookup(MIP1, true, is_big), "two as good are none");
		check(cache.Lookup(MIP1, true, [](uint32_t hash) { return hash == OTHER; }) == OTHER, "one that no Mod names does not count");
		cache.AddLookAlike(MIP2, BIG, 0.9f);
		cache.AddLookAlike(MIP2, OTHER, 0.95f);
		check(cache.Lookup(MIP2, true, is_big) == OTHER, "a clearly better one wins");
		check(cache.AddFeed(MIP3, MIP2, 1, false) == false, "what fed an unclear one stays unknown");
		check(cache.AddMip(MIP1, BIG, 1) && cache.Lookup(MIP1, false, is_big) == BIG, "a proof replaces guesses");
		check(!cache.AddLookAlike(MIP1, OTHER, 1), "and stands");
	}
}

static void test_file()
{
	// As wwmi-dx12 writes it:
	const std::string text =
		"; wwmi-dx12 LOD texture matches. One line per target:  <target> = <low> <flags> | <low> <flags> ...\n"
		"0000aaaa = 00000011 mip=1 exact=1 chain=0 | 00000012 mip=0 exact=1 chain=1\n"
		"0000bbbb = 00000013 mip=0 exact=0 chain=0 ssim=0.912 | 00000014 mip=0 exact=0 chain=0 ssim=1.000 place=5\n"
		"degenerate = 00000021 00000022\n";
	MatchCache cache;
	cache.Load(write("own.lodcache", text));
	check(cache.Size() == 4 && !cache.Dirty(), "reads it");
	check(cache.Lookup(0x11, false, any) == 0xaaaa && cache.Lookup(0x12, false, any) == 0xaaaa && !cache.Lookup(0x13, false, any)
			&& cache.Lookup(0x13, true, any) == 0xbbbb && cache.Degenerate(0x21), "and means the same");
	check(!cache.Save(), "nothing to write");
	check(cache.AddMip(0x31, 0xaaaa, 2) && cache.Dirty() && cache.Save() && !cache.Dirty(), "writes what is new");
	check(without_comments(read((folder / "own.lodcache").wstring())) ==
		"0000aaaa = 00000011 mip=1 exact=1 chain=0 | 00000012 mip=0 exact=1 chain=1 | 00000031 mip=2 exact=1 chain=0\n"
		"0000bbbb = 00000013 mip=0 exact=0 chain=0 ssim=0.912 | 00000014 mip=0 exact=0 chain=0 ssim=1.000 place=5\n"
		"degenerate = 00000021 00000022\n", "line by line as wwmi-dx12 does");

	// Another cache: its proofs, not its guesses, and never into our file
	const size_t taken = cache.Import(write("other.lodcache",
		"0000cccc = 00000041 mip=1 exact=1 chain=0 | 00000042 mip=0 exact=0 chain=0 ssim=0.9\r\n"
		"0000dddd = 00000011 mip=1 exact=1 chain=0\r\n"
		"retracted 0000aaaa = 00000012\r\n"
		"degenerate = 00000031\r\n"));
	check(taken == 2 && cache.Lookup(0x41, true, any) == 0xcccc && !cache.Lookup(0x42, true, any), "proofs only");
	check(!cache.Lookup(0x11, true, any), "where two caches disagree the texture is left alone");
	check(!cache.Lookup(0x12, true, any), "a proof taken back");
	check(!cache.Lookup(0x31, true, any), "degenerate there is degenerate here");
	cache.Save();
	check(read((folder / "own.lodcache").wstring()).find("cccc") == std::string::npos, "what is imported stays where it is");

	check(cache.Import(write("bad.lodcache", "nonsense\n= = =\n0000eeee = zz exact=1\n0000eeee = 00000051 mip exact=1 | | 00000052 exact=1\n\xff\xfe\n")) <= 2, "nonsense does no harm");
	MatchCache none;
	none.Load((folder / "missing" / "none.lodcache").wstring());
	check(!none.Size() && none.AddMip(1, 2, 1) && none.Save() && std::filesystem::exists(folder / "missing" / "none.lodcache"), "a new file in a new folder");
}

int main()
{
	std::filesystem::remove_all(folder);
	test_learning();
	test_file();
	std::filesystem::remove_all(folder);
	if (!failures)
		std::cout << "PASS texture match cache\n";
	return failures != 0;
}
