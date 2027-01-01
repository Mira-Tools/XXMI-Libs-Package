#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

// Which game texture is another one at a lower resolution, by the hashes both go by. A Mod names the full texture, the
// game streams in a smaller one: `low -> target`. The rules of what is learned, and the .lodcache file, are those of
// textures/tex_lod_*.cpp of lekarsenten/wwmi-dx12 (GPL-3.0), so that either program takes the other's file. The table
// is read here only once per texture, so it is an ordinary one.
//
// Knows neither D3D nor the engine: qaqr/tests/match_cache.cpp runs it.

namespace Mira {

class MatchCache {
public:
	struct Link {
		uint32_t high = 0;
		uint32_t mip = 0;   // which mip of its target the low is, 0: not known
		bool exact = false; // proven from the game's own data, otherwise it only looks alike
		bool chain = false; // proven through other sizes in between
		uint32_t place = 0; // a look-alike by where it is drawn, for the reasons wwmi-dx12 numbers
		float ssim = 0;     // how alike a look-alike is
	};
	using Records = std::unordered_map<uint32_t, std::vector<Link>>;
	using IsTarget = std::function<bool(uint32_t hash)>;

	// Forgets everything and reads the learned matches from file, which Save writes again.
	void Load(const std::wstring &file);
	// Reads the proofs of another cache or of shipped matches. They are never written.
	size_t Import(const std::wstring &file);
	bool Dirty() const;
	bool Save();

	// The target to draw `low` as, 0 for none: proven, or with look_alikes also the clearest guess.
	uint32_t Lookup(uint32_t low, bool look_alikes, const IsTarget &is_target) const;
	// The target of a proven low, whether or not a Mod names it, and which of its mips that is:
	uint32_t Proven(uint32_t low, uint32_t *mip = nullptr) const;
	bool Linked(uint32_t low) const;
	// The same data is a mip of two textures, so it is never either of them:
	bool Degenerate(uint32_t low) const;

	// Each returns whether something new is known since:
	bool AddMip(uint32_t low, uint32_t high, uint32_t mip);
	// The game filled a lower mip of big, steps below its first, with all of lower:
	bool AddFeed(uint32_t lower, uint32_t big, uint32_t steps, bool big_is_target);
	bool AddLookAlike(uint32_t low, uint32_t high, float ssim);

	size_t Size() const;

private:
	struct Feeder {
		uint32_t low, steps;
	};
	struct Table {
		Records records;
		std::set<uint32_t> degenerate;
	};
	struct Retraction {
		uint32_t low, high;
	};

	static bool Read(const std::wstring &file, Table *table, std::vector<Retraction> *retracted);
	static bool ReadLine(const char *line, Table *table, std::vector<Retraction> *retracted);
	static const Link *Exact(const Records &records, uint32_t low);
	const Link *Exact(uint32_t low) const; // ours or an imported one
	// Of two hashes of one texture, one a proven low of the other, the higher, else 0:
	uint32_t OneTexture(uint32_t a, uint32_t b) const;
	bool LearnExact(uint32_t low, uint32_t high, uint32_t mip, bool chain, bool same_data);
	bool LearnLookAlike(uint32_t low, const Link &link);
	bool Walk(uint32_t low, const Link &link, unsigned depth, std::unordered_map<uint32_t, unsigned> *walked);

	mutable std::shared_mutex mutex;
	std::wstring path;
	Table own, imported;
	std::unordered_map<uint32_t, std::vector<Feeder>> feeders; // of this session
	bool dirty = false;
};

} // namespace Mira
