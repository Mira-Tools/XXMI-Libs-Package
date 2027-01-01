#pragma once

// Finds out which mesh of the game the [TextureOverride] sections of a script
// are meant for once an update changed the hash they were written with, and
// decides whether that is certain enough to go by. qaqr/docs/match.md has the
// conditions and what each of them guards against.
//
// Knows neither the engine nor the graphics API: Match.cpp feeds it the draws
// of 3DMigoto and carries out what it decides.

#include <array>
#include <atomic>
#include <chrono>
#include <compare>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mira::Match {

// What a draw takes from its index buffer: match_first_index and match_index_count.
struct Segment {
	uint32_t first = 0, count = 0;

	uint64_t end() const { return uint64_t(first) + count; }
	auto operator<=>(const Segment &) const = default;
};

// A section that names both, and the hash it is under.
struct Section {
	uint32_t hash = 0;
	Segment segment;
	uint32_t script = 0;
};

// Shape keys come in up to two batches. The game tells a batch by the sum of
// its first four offsets and by the vertex it starts at.
struct ShapeBatch {
	static constexpr uint32_t AnyOffset = UINT32_MAX; // for a script that does not say
	uint32_t checksum = 0, vertex_offset = 0;
	auto operator<=>(const ShapeBatch &) const = default;
};

// What a script takes for granted about the mesh of the game it replaces.
struct Needs {
	// Bones of the skeleton the game binds for a segment. A script that states
	// more than one number for a segment is content with any of them.
	std::vector<std::pair<Segment, uint32_t>> bones;
	// Its sections for the buffer the game writes shape key offsets to, and the batches it replaces.
	std::vector<uint32_t> shape_hashes;
	std::vector<ShapeBatch> shapes;
};

// Why sections that seem to have a mesh in the game are left alone.
enum class Doubt : uint8_t {
	None,
	Watching,     // not all of the mesh was seen yet
	FewSegments,  // too little of it agrees
	Ambiguous,    // two meshes fit, or two hashes claim the same one
	Bones,         // the game binds another number of bones
	BonesUnusable, // the same, but the numbers of scripts do not hold for any mesh of this game
	BonesUnread,   // the vertices could not be read
	Shapes,       // the shape keys were laid out anew
	ShapesUnseen, // the game did not run the shape keys the script knows
	Off,          // it would be done, but remap = 0
};
std::string_view doubt_name(Doubt doubt);

struct Settings {
	bool watch = true; // look for the meshes at all
	bool remap = true; // and use what was found
	bool operator==(const Settings &) const = default;
};
Settings read_settings(std::string_view text);

// mira-remap.txt. `game` tells the game's program apart from other versions of it.
struct Record {
	struct Remap {
		uint32_t from = 0, to = 0;
		std::string game;
		uint32_t matched = 0, segments = 0;
		uint64_t matched_indices = 0, indices = 0;
		std::vector<std::pair<Segment, uint32_t>> bones;
		bool operator==(const Remap &) const = default;
	};
	std::string game;
	std::vector<Remap> remaps;
	// Facts about the program above only: hashes that are in it as they are,
	// ones that two meshes fit, the shape keys that ran, and whether the bones
	// of a mesh in it are as many as scripts say.
	std::set<uint32_t> live, ambiguous;
	std::set<std::pair<uint32_t, ShapeBatch>> shapes;
	std::map<uint32_t, bool> bones;
	// Pairs that turned out to be two meshes.
	std::set<std::pair<uint32_t, uint32_t>> distinct;

	bool operator==(const Record &) const = default;
};
std::string write_record(const Record &record);
// Nothing if any of it is damaged.
std::optional<Record> read_record(std::string_view text);

class SegmentTable;

// All that a draw nobody cares about has to look at: this and one word of the
// bits. It lies next to nothing that is written during a frame.
struct alignas(64) Filter {
	static constexpr int MaxWordBits = 11; // 16 KB

	std::atomic<const uint64_t*> words{nullptr}; // always has room for the most bits there can be
	std::atomic<uint32_t> waiting{0};            // hashes that were not seen yet
	std::atomic<uint32_t> followed{0};           // buffers of which all draws are wanted
	std::atomic<int> shift{63};
	std::atomic<bool> shapes{false};             // dispatches are wanted

	static uint64_t mix(Segment s) { return (uint64_t(s.first) << 32 | s.count) * 0x9e3779b97f4a7c15; }
	static uint64_t bit(uint64_t hash, int shift) { return uint64_t(1) << (hash >> (shift - 6) & 63); }
	bool watching() const { return waiting.load(std::memory_order_relaxed) != 0; }
	// Only while watching. False if no section waits for this segment, true in rare other cases.
	bool passes(Segment s) const
	{
		const uint64_t hash = mix(s);
		const int n = shift.load(std::memory_order_relaxed);
		return words.load(std::memory_order_acquire)[hash >> n] & bit(hash, n);
	}
};

// What the engine does for the rules. All but scripted() are called from
// load(), unload() and end_frame(), and none may call the rules back.
class Host {
public:
	virtual ~Host() = default;
	virtual bool scripted(uint32_t hash) = 0; // any section goes by this hash
	virtual Needs needs(uint32_t script, uint32_t hash) = 0;
	// From the next frame on, the sections these scripts have under `from` also go by `to`.
	virtual void remap(uint32_t from, uint32_t to, std::span<const uint32_t> scripts) = 0;
	virtual void unmap(uint32_t from, uint32_t to) = 0;
	virtual void log(const std::string &line) = 0;
};

// Comparing bones rests on how the tools that write scripts count them. Meshes
// that scripts still match tell whether that is right.
struct BoneCheck {
	static constexpr uint32_t Most = 8, Enough = 3;
	uint32_t agree = 0, compared = 0;
	bool usable() const { return agree || compared < Enough; }
};

struct Draw {
	uint32_t hash = 0;
	Segment segment;
	const void *buffer = nullptr; // which the hash is of
	uint64_t indices = 0;         // the index buffer has, or zero
};

class Rules {
public:
	Rules(Host &host, Filter &filter);
	~Rules();

	// The sections of a config, on the thread that also calls end_frame(). Both
	// can follow each other at any time, also while draws are looked at: with the
	// same sections it starts over, with other settings or an empty record. What
	// was seen in this run stays known, as it says what is in the game.
	void load(std::span<const Section> sections, Settings settings, std::string_view game, Record record);
	void unload();

	// ---- Any thread, for draws that pass the filter, or all while any buffer is followed ----

	// A segment that sections wait for, or null.
	struct Slot;
	Slot *find(Segment segment) const;
	// All draws of this buffer are wanted for now.
	bool followed(const void *buffer) const
	{
		for (uint32_t i = 0, n = filter.followed.load(std::memory_order_acquire); i < n; i++)
			if (follow_list[i].load(std::memory_order_relaxed) == buffer)
				return true;
		return false;
	}
	// Whether the last draw of this segment was of the same buffer, so that there
	// is nothing new to it. Looked at again every few seconds.
	bool asked(const Slot &slot, const void *buffer) const;
	void ask(Slot &slot, const void *buffer) const;

	// ---- Any thread, rarely ----

	// A resource with this hash, which sections go by, is in the game.
	void seen(uint32_t hash);
	// A skinned draw that passed the tests above. True if the caller should
	// read the mesh now: take wanted_bones() and answer with bones().
	bool draw(const Draw &draw);
	std::vector<Segment> wanted_bones(uint32_t mesh);
	// Bones per wanted segment, in order, or nothing if they could not be read.
	void bones(uint32_t mesh, std::span<const uint32_t> counts);
	bool wants_shape(uint32_t hash);
	void shape(uint32_t hash, ShapeBatch batch);

	void end_frame();
	// There is something for end_frame() to do, also while the filter lets nothing pass.
	bool pending() const { return busy.load(std::memory_order_relaxed); }

	// ---- State ----

	// Takes no lock.
	BoneCheck bone_check() const { return {bones_agree, bones_compared}; }

	struct State {
		bool remapped = false;
		Doubt doubt = Doubt::None;
	};
	State state(uint32_t hash, uint32_t script);
	uint32_t target(uint32_t hash); // the mesh its sections go by now, or zero
	uint32_t remapped();            // how many hashes have one
	const Settings &settings() const { return options; }
	// The record to save, if it changed since it was last taken. Without `all`, only if meshes were remapped or put back.
	std::optional<Record> take_record(bool all);

private:
	struct Old;
	struct Mesh;
	struct Fit { bool conflict = false; uint32_t matched = 0; uint64_t indices = 0; };

	static Fit compare(const Old &old, const Mesh &mesh);
	bool enough(const Old &old, const Fit &fit) const;
	void link(Mesh &mesh, Segment segment);
	void follow(Mesh &mesh, uint32_t until);
	void publish_followed();
	void decide();
	void evaluate(Old &old);
	void adopt(Old &old, Mesh &mesh, const Fit &fit);
	void revoke(Old &old, const char *why, bool distinct);
	Doubt check(Old &old, uint32_t script, Mesh &mesh);
	const Needs &needs(Old &old, uint32_t script);
	void retire(Old &old);
	void touch(const Mesh &mesh);
	void question(Old &old);
	void start_check();
	void stop_check(bool again);
	void count_checks();
	void changed(bool urgent) { record_dirty = true; record_urgent |= urgent; }

	Host &host;
	Filter &filter;
	Settings options;
	std::string game;

	// Readers go without the lock: the table is replaced as a whole.
	std::atomic<const SegmentTable*> table{nullptr};
	std::unique_ptr<SegmentTable> current;
	std::vector<std::pair<std::chrono::steady_clock::time_point, std::unique_ptr<SegmentTable>>> retired;
	std::atomic<uint64_t> epoch{0}; // makes up for addresses that another buffer uses later
	std::array<std::atomic<const void*>, 8> follow_list{};

	std::atomic<uint32_t> bones_agree{0}, bones_compared{0};
	std::atomic<bool> busy{false}; // there is something to decide at the end of the frame

	std::mutex mutex;
	uint32_t frame = 1;
	std::vector<Old> olds;
	std::unordered_map<uint32_t, uint32_t> old_index;
	std::unordered_map<uint32_t, Mesh> meshes;
	std::vector<uint32_t> following;       // meshes
	std::set<uint32_t> dirty, arrived;     // indices of olds
	// Olds in the game whose bones are to be compared. Draws of the first one pass while it is open.
	std::deque<uint32_t> checks;
	bool check_open = false;
	std::vector<Segment> check_wanted;
	uint32_t check_since = 0;
	bool check_reading = false;
	std::unordered_set<uint32_t> run_seen; // hashes, for the whole run
	std::map<uint32_t, uint32_t> shape_hashes;                    // to look at, and how often
	std::unordered_map<uint32_t, std::set<uint32_t>> shape_owners; // olds whose scripts have sections for them
	Record record;
	bool record_dirty = false, record_urgent = false;
};

}
