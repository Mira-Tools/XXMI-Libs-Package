// Which mesh sections are taken to belong to once a game update changed its hash: made-up games, scripts and updates
// against the rules in DirectX11/Mira/MatchRules.cpp. Every condition is met once and missed once.
#include "../../DirectX11/Mira/MatchRules.cpp"
#include "../../DirectX11/Mira/MatchTally.h"

#include <chrono>
#include <functional>
#include <random>
#include <thread>

using namespace Mira::Match;

static unsigned failures;
static const char *scene = "";
#define CHECK(ok) do { if (!(ok)) { failures++; printf("FAIL %s, line %d: %s\n", scene, __LINE__, #ok); } } while (0)

using Segments = std::vector<Segment>;

// Consecutive parts, as the sections of a mesh are.
static Segments parts(std::initializer_list<uint32_t> counts)
{
	Segments out;
	uint32_t first = 0;
	for (uint32_t c : counts) {
		out.push_back({first, c});
		first += c;
	}
	return out;
}
static uint64_t total(const Segments &s) { return s.empty() ? 0 : s.back().end(); }

struct Mesh {
	uint32_t hash = 0;
	Segments segments;
	std::vector<uint32_t> bones;      // per segment
	uint32_t shape_hash = 0;
	std::vector<ShapeBatch> shapes;
	uint64_t indices = 0;             // zero for as many as the segments have
};

struct World : Host {
	std::vector<Section> sections;
	std::map<std::pair<uint32_t, uint32_t>, Needs> stated; // script, hash
	std::set<uint32_t> hashes;                             // of any section
	std::map<uint32_t, std::pair<uint32_t, std::vector<uint32_t>>> remaps; // from -> to, scripts
	std::vector<std::string> lines;
	Filter filter;
	Rules rules{*this, filter};
	std::map<uint32_t, Mesh> game;
	unsigned slow = 0, reads = 0;
	bool unreadable = false;

	bool scripted(uint32_t hash) override { return hashes.contains(hash); }
	Needs needs(uint32_t script, uint32_t hash) override { return stated[{script, hash}]; }
	void remap(uint32_t from, uint32_t to, std::span<const uint32_t> scripts) override { remaps[from] = {to, {scripts.begin(), scripts.end()}}; }
	void unmap(uint32_t from, uint32_t to) override
	{
		CHECK(remaps.contains(from) && remaps[from].first == to);
		remaps.erase(from);
	}
	void log(const std::string &line) override { lines.push_back(line); }

	void script(uint32_t id, uint32_t hash, const Segments &segments, Needs needs = {})
	{
		for (const Segment &s : segments)
			sections.push_back({hash, s, id});
		hashes.insert(hash);
		hashes.insert(needs.shape_hashes.begin(), needs.shape_hashes.end());
		stated[{id, hash}] = std::move(needs);
	}
	// A script made from this mesh, as WWMI Tools does it.
	void script_of(uint32_t id, const Mesh &m)
	{
		Needs needs;
		for (size_t i = 0; i < m.bones.size(); i++)
			needs.bones.push_back({m.segments[i], m.bones[i]});
		if (m.shape_hash) {
			needs.shape_hashes = {m.shape_hash};
			needs.shapes = m.shapes;
		}
		script(id, m.hash, m.segments, needs);
	}
	void load(Settings settings = {}, Record record = {}, const char *version = "1.0")
	{
		rules.unload();
		rules.load(sections, settings, version, std::move(record));
	}
	void put(Mesh m) { game[m.hash] = std::move(m); }

	// What Match.cpp does for a draw whose vertex buffer is checked. Scripts see the hashes they know.
	void draw(const Mesh &m, size_t i, bool shaped = true)
	{
		const void *buffer = reinterpret_cast<const void*>(uintptr_t(m.hash) * 256);
		if (scripted(m.hash))
			rules.seen(m.hash);
		if (m.shape_hash && shaped) {
			if (scripted(m.shape_hash))
				rules.seen(m.shape_hash);
			if (filter.shapes)
				for (const ShapeBatch &b : m.shapes)
					if (rules.wants_shape(m.shape_hash))
						rules.shape(m.shape_hash, b);
		}
		if (!filter.watching() || !(filter.passes(m.segments[i]) || filter.followed))
			return;
		const bool followed = rules.followed(buffer);
		Rules::Slot *slot = rules.find(m.segments[i]);
		if (!followed && (!slot || rules.asked(*slot, buffer)))
			return;
		if (slot)
			rules.ask(*slot, buffer);
		slow++;
		if (!rules.draw({m.hash, m.segments[i], buffer, m.indices ? m.indices : total(m.segments)}))
			return;
		const auto wanted = rules.wanted_bones(m.hash);
		reads++;
		std::vector<uint32_t> counts;
		for (const Segment &s : wanted)
			for (size_t n = 0; n < m.segments.size(); n++)
				if (m.segments[n] == s && n < m.bones.size())
					counts.push_back(m.bones[n]);
		if (unreadable)
			counts.clear();
		rules.bones(m.hash, counts);
	}
	void frame(std::initializer_list<uint32_t> visible, bool shaped = true)
	{
		for (int pass = 0; pass < 2; pass++)
			for (uint32_t hash : visible)
				for (size_t i = 0; i < game.at(hash).segments.size(); i++)
					draw(game.at(hash), i, shaped);
		rules.end_frame();
	}
	void frames(int n, std::initializer_list<uint32_t> visible, bool shaped = true)
	{
		while (n--)
			frame(visible, shaped);
	}
	uint32_t target(uint32_t from) { return remaps.contains(from) ? remaps[from].first : 0; }
	Doubt doubt(uint32_t hash, uint32_t script = 1) { return rules.state(hash, script).doubt; }
	Record record()
	{
		return rules.take_record(true).value_or(Record());
	}
};

constexpr uint32_t OLD = 0x0a0a0a0a, NEW = 0x0b0b0b0b, OTHER = 0x0c0c0c0c, OLD2 = 0x0d0d0d0d;
static const Segments BODY = parts({12000, 9000, 30000, 600, 45000});

static void scenes()
{
	const auto run = [](const char *name, const std::function<void(World &)> &body) {
		scene = name;
		World w;
		body(w);
	};

	run("new vertices, same parts", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY});
		CHECK(w.filter.watching());
		w.frame({NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::None); // not before a whole frame was seen
		w.frame({NEW});
		CHECK(w.target(OLD) == NEW && w.remaps[OLD].second == std::vector<uint32_t>{1});
		CHECK(w.rules.state(OLD, 1).remapped && w.lines.size() == 1);
		const unsigned slow = w.slow;
		w.frames(60, {NEW});
		CHECK(w.slow == slow); // nothing is looked at twice
		w.frames(400, {NEW});
		CHECK(w.slow < slow + 200 && w.lines.size() == 1);
	});

	run("the old hash comes back", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY});
		w.put({OLD, BODY});
		w.frames(4, {NEW});
		CHECK(w.target(OLD) == NEW);
		w.frame({NEW, OLD});
		CHECK(!w.target(OLD) && w.lines.size() == 2);
		w.frames(300, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::None && !w.filter.watching());
		const Record r = w.record();
		CHECK(r.live.contains(OLD) && r.remaps.empty() && r.distinct.contains({OLD, NEW}));
		w.load({}, r);
		CHECK(!w.filter.watching());
		// A later version, where the old hash may be gone for good. This pair is known not to be one:
		World next;
		next.script(1, OLD, BODY);
		next.load({}, r, "2.0");
		next.put({NEW, BODY});
		next.frames(5, {NEW});
		CHECK(next.filter.watching() && !next.target(OLD));
	});

	run("the old hash is there from the start", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY});
		w.put({OLD, BODY});
		w.frames(5, {OLD, NEW});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.lines.empty());
	});

	run("an outfit of the same shape as one that is known to be in this version", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({OLD, BODY});
		w.put({NEW, BODY});
		w.frames(3, {OLD});
		const Record r = w.record();
		// The next run, in which only the other outfit is worn:
		World next;
		next.script(1, OLD, BODY);
		next.load({}, r);
		next.put({NEW, BODY});
		next.frames(5, {NEW});
		CHECK(!next.target(OLD) && !next.filter.watching());
	});

	run("one part in common", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, {{0, 12000}}, {}, 0, {}, 200000}); // whatever else it has is not on screen
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::FewSegments);
		w.put({OTHER, {{0, 12000}}}); // a mesh of that part alone cannot be the one
		w.frames(5, {OTHER});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::FewSegments);
	});

	run("two small parts of a large mesh", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, {{0, 12000}, {12000, 9000}}, {}, 0, {}, 200000});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::FewSegments);
		w.game[NEW].segments = BODY; // the rest is shown later
		w.game[NEW].indices = total(BODY);
		w.frames(300, {NEW});
		CHECK(w.target(OLD) == NEW);
	});

	run("another character with the same first parts", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, parts({12000, 9000, 27000, 3600, 45000, 6000})});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::None);
	});

	run("an outfit with one part more", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, parts({12000, 9000, 30000, 600, 45000, 3000})});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD));
	});

	run("a part that grew", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, parts({12000, 9000, 30000, 600, 45003})});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD));
	});

	run("an outfit with one part less", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, parts({12000, 9000, 30000, 600})});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD));
	});

	run("an extra part that is only shown later", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY, {}, 0, {}, 200000});
		w.frames(5, {NEW});
		CHECK(w.target(OLD) == NEW);
		w.put({NEW, parts({12000, 9000, 30000, 600, 45000, 3000}), {}, 0, {}, 200000});
		w.frames(200, {NEW});
		CHECK(!w.target(OLD) && w.record().distinct.contains({OLD, NEW}));
	});

	run("levels of detail", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		// The first part is too small to be reduced:
		w.put({OTHER, parts({12000, 4500, 15000, 600, 22500})});
		w.put({NEW, BODY});
		w.frames(5, {OTHER});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::None);
		w.frames(3, {OTHER, NEW});
		CHECK(w.target(OLD) == NEW);
	});

	run("all parts in one draw", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		Mesh m = {NEW, BODY};
		m.segments.push_back({0, uint32_t(total(BODY))}); // a depth pass
		m.indices = total(BODY);
		w.put(m);
		w.frames(3, {NEW});
		CHECK(w.target(OLD) == NEW);
	});

	run("two meshes fit", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY});
		w.put({OTHER, BODY});
		w.frames(5, {NEW, OTHER});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::Ambiguous && w.lines.empty());
	});

	run("a second mesh turns up later", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY});
		w.put({OTHER, BODY});
		w.frames(5, {NEW});
		CHECK(w.target(OLD) == NEW);
		w.frames(5, {OTHER});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::Ambiguous && w.lines.size() == 2);
		const Record r = w.record();
		World next;
		next.script(1, OLD, BODY);
		next.load({}, r);
		next.put({NEW, BODY});
		next.frames(5, {NEW});
		CHECK(!next.target(OLD));
	});

	run("two hashes of scripts claim one mesh", [](World &w) {
		w.script(1, OLD, BODY);
		w.script(2, OLD2, BODY);
		w.load();
		w.put({NEW, BODY});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && !w.target(OLD2) && w.doubt(OLD) == Doubt::Ambiguous && w.doubt(OLD2, 2) == Doubt::Ambiguous);
		w.put({OLD2, BODY}); // which settles it for the other
		w.frames(5, {OLD2, NEW});
		CHECK(w.target(OLD) == NEW && !w.target(OLD2));
	});

	run("scripts for the new hash", [](World &w) {
		w.script(1, OLD, BODY);
		w.script(2, NEW, BODY);
		w.load();
		w.put({NEW, BODY});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.lines.empty());
	});

	run("a lone part", [](World &w) {
		w.script(1, OLD, {{21000, 3000}});
		w.load();
		w.put({NEW, BODY});
		w.game[NEW].segments = parts({12000, 9000, 3000, 27600, 45000});
		w.frames(3, {NEW});
		CHECK(w.target(OLD) == NEW);
	});
	run("a lone part that is small", [](World &w) {
		w.script(1, OLD, {{21000, 2997}});
		w.load();
		w.put({NEW, parts({21000, 2997, 6000})});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::FewSegments);
	});
	run("a lone part that other scripts have as well", [](World &w) {
		w.script(1, OLD, {{0, 9000}});
		w.script(2, OLD2, {{0, 9000}, {9000, 3000}});
		w.load();
		w.put({NEW, parts({9000, 6000})});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && !w.target(OLD2));
	});

	run("bones", [](World &w) {
		const Mesh made_from = {OLD, BODY, {104, 32, 57, 8, 201}};
		w.script_of(1, made_from);
		w.script(2, OLD, BODY); // states none
		Mesh other = made_from;
		other.bones = {104, 32, 60, 8, 201};
		w.script_of(3, other);
		w.load();
		w.put({NEW, BODY, made_from.bones});
		w.frames(6, {NEW});
		CHECK(w.target(OLD) == NEW && w.reads == 1);
		CHECK((w.remaps[OLD].second == std::vector<uint32_t>{2, 1}) || (w.remaps[OLD].second == std::vector<uint32_t>{1, 2}));
		CHECK(w.doubt(OLD, 3) == Doubt::Bones);
	});
	run("the skeleton changed", [](World &w) {
		w.script_of(1, {OLD, BODY, {104, 32, 57, 8, 201}});
		w.load();
		w.put({NEW, BODY, {104, 32, 58, 8, 201}});
		w.frames(10, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::Bones && w.reads == 1 && w.lines.empty());
	});
	run("bones that cannot be read", [](World &w) {
		w.script_of(1, {OLD, BODY, {104, 32, 57, 8, 201}});
		w.load();
		w.unreadable = true;
		w.put({NEW, BODY, {104, 32, 57, 8, 201}});
		w.frames(200, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::BonesUnread && w.reads == 1);
	});

	run("shape keys", [](World &w) {
		const Mesh made_from = {OLD, BODY, {}, 0x55550001, {{1415, 0}, {1560, 50426}}};
		w.script_of(1, made_from);
		w.load();
		Mesh now = made_from;
		now.hash = NEW;
		w.put(now);
		w.frames(5, {NEW}, false); // the face does not move yet
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::ShapesUnseen);
		w.frames(2, {NEW});
		CHECK(w.target(OLD) == NEW && !w.filter.shapes);
	});
	run("shape keys laid out anew", [](World &w) {
		w.script_of(1, {OLD, BODY, {}, 0x55550001, {{1415, 0}}});
		w.load();
		w.put({NEW, BODY, {}, 0x55550001, {{1419, 0}}});
		w.frames(5, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::Shapes);
	});
	run("another number of vertices", [](World &w) {
		w.script_of(1, {OLD, BODY, {}, 0x55550001, {{1415, 0}}});
		w.load();
		w.put({NEW, BODY, {}, 0x55550002, {{1415, 0}}}); // the size of the buffer is what its hash is of
		w.frames(100, {NEW});
		CHECK(!w.target(OLD) && w.doubt(OLD) == Doubt::ShapesUnseen);
	});

	run("remap = 0", [](World &w) {
		w.script_of(1, {OLD, BODY, {104, 32, 57, 8, 201}});
		w.load(read_settings("; comment\r\n[match]\r\nremap = 0\r\n"));
		w.put({NEW, BODY, {104, 32, 57, 8, 201}});
		w.frames(10, {NEW});
		CHECK(w.remaps.empty() && w.doubt(OLD) == Doubt::Off && !w.reads && w.lines.empty());
		CHECK(w.record() == Record());
	});
	run("watch = 0", [](World &w) {
		w.script(1, OLD, BODY);
		w.load(read_settings("watch=0"));
		w.put({NEW, BODY});
		w.frames(5, {NEW});
		CHECK(!w.filter.watching() && !w.slow && w.remaps.empty());
	});

	run("kept for the next run", [](World &w) {
		const Mesh made_from = {OLD, BODY, {104, 32, 57, 8, 201}, 0x55550001, {{1415, 0}}};
		Mesh now = made_from;
		now.hash = NEW;
		w.script_of(1, made_from);
		w.load();
		w.put(now);
		w.frames(5, {NEW});
		const Record r = w.record();
		CHECK(r.remaps.size() == 1);
		CHECK(read_record(write_record(r)) == r);

		World next;
		next.script_of(1, made_from);
		next.load({}, r);
		CHECK(next.target(OLD) == NEW); // before anything was drawn
		next.put(now);
		next.frames(200, {NEW});
		CHECK(next.target(OLD) == NEW && !next.reads && next.lines.size() == 1);

		// A script with other bones than were found:
		World changed;
		Mesh wrong = made_from;
		wrong.bones[2] = 58;
		changed.script_of(1, wrong);
		changed.load({}, r);
		CHECK(!changed.target(OLD));

		// Another version of the game: what was found does not count until it is found again.
		World later;
		later.script_of(1, made_from);
		later.load({}, r, "2.0");
		CHECK(!later.target(OLD));
		later.put(now);
		later.frames(5, {NEW});
		CHECK(later.target(OLD) == NEW);
		const Record r2 = later.record();
		CHECK(r2.remaps.size() == 1 && r2.remaps[0].game == "2.0" && r2.game == "2.0");

		World again;
		again.script_of(1, made_from);
		again.script(2, NEW, BODY); // meanwhile there is a script for it
		again.load({}, r);
		CHECK(again.remaps.empty());
	});

	// Ten characters a script was made for, each with the parts and bones it still has:
	const auto known = [](World &w, uint32_t wrong) {
		for (uint32_t i = 0; i < 10; i++) {
			const Mesh now = {0x100 + i, parts({12000 + 30 * i, 9000, 600}), {50 + i, 20, 3}};
			Mesh made_from = now;
			made_from.bones[1] += wrong;
			w.script_of(i + 1, made_from);
			w.put(now);
		}
	};
	run("bone counts of known meshes", [&](World &w) {
		known(w, 0);
		w.load();
		for (int f = 0; f < 12; f++) {
			const unsigned reads = w.reads;
			w.frame({0x100, 0x101, 0x102, 0x103, 0x104});
			CHECK(w.reads <= reads + 1); // one at a time
		}
		CHECK(w.reads == 5 && w.rules.bone_check().agree == 5 && w.rules.bone_check().compared == 5 && w.filter.waiting == 5);
		const Record r = w.record();
		CHECK(r.bones.size() == 5 && read_record(write_record(r)) == r);
		// The next run goes on with others, up to eight:
		World next;
		known(next, 0);
		next.load({}, r);
		next.frames(5, {0x100, 0x101, 0x102, 0x103, 0x104});
		CHECK(!next.reads && next.filter.waiting == 5);
		next.frames(20, {0x105, 0x106, 0x107, 0x108, 0x109});
		CHECK(next.reads == 3 && next.rules.bone_check().compared == 8 && !next.filter.watching() && !next.filter.followed);
		const unsigned slow = next.slow;
		next.frames(200, {0x105, 0x106, 0x107, 0x108, 0x109});
		CHECK(next.slow == slow);
		const Record full = next.record();
		// Never again for this version, and anew for another:
		World same, later;
		known(same, 0);
		same.load({}, full);
		same.frames(20, {0x100, 0x105, 0x108, 0x109});
		CHECK(!same.reads && same.rules.bone_check().compared == 8);
		known(later, 0);
		later.load({}, full, "2.0");
		later.frames(20, {0x100, 0x101});
		CHECK(later.reads == 2 && later.rules.bone_check().compared == 2);
		World off;
		known(off, 0);
		off.load({true, false});
		off.frames(20, {0x100, 0x101});
		CHECK(!off.reads);
	});
	run("bone counts that hold for no mesh", [&](World &w) {
		known(w, 1);
		w.script_of(20, {OLD, BODY, {104, 32, 57, 8, 201}});
		w.load();
		w.put({NEW, BODY, {104, 32, 58, 8, 201}});
		w.frames(8, {NEW, 0x100, 0x101});
		CHECK(w.rules.bone_check().compared == 2 && w.rules.bone_check().usable() && w.doubt(OLD, 20) == Doubt::Bones);
		w.frames(8, {NEW, 0x102});
		CHECK(w.rules.bone_check().compared == 3 && !w.rules.bone_check().agree && !w.rules.bone_check().usable());
		CHECK(!w.target(OLD) && w.doubt(OLD, 20) == Doubt::BonesUnusable);
	});
	run("a known mesh that is loaded but not drawn", [&](World &w) {
		known(w, 0);
		w.load();
		for (uint32_t i = 0; i < 10; i++)
			w.rules.seen(0x100 + i);
		w.frames(350, {});
		CHECK(w.filter.waiting == 1);
		w.frames(700, {0x103}); // gets its turn among the others
		CHECK(w.rules.bone_check().compared == 1);
		w.frames(300 * 10 * 10, {});
		CHECK(!w.filter.watching() && w.rules.bone_check().compared == 1); // and then it was enough
	});
	run("known bones that cannot be read", [&](World &w) {
		known(w, 0);
		w.unreadable = true;
		w.load();
		w.frames(20, {0x100, 0x101});
		CHECK(w.reads == 2 && !w.rules.bone_check().compared && w.filter.waiting == 8);
	});

	run("forget", [](World &w) {
		// A mesh that moved, and one that was in the game in an earlier run only, whose place another has taken since:
		const Segments other = parts({9000, 21000, 3000});
		w.script(1, OLD, BODY);
		w.script(2, OLD2, other);
		Record before;
		before.game = "1.0";
		before.live = {OLD2};
		w.load({}, before);
		w.put({NEW, BODY});
		w.put({OTHER, other});
		w.frames(5, {NEW, OTHER});
		CHECK(w.target(OLD) == NEW && !w.target(OLD2) && w.rules.remapped() == 1);
		w.load({}, {});
		CHECK(w.remaps.empty() && !w.rules.remapped() && w.filter.waiting == 2);
		w.frames(5, {NEW, OTHER});
		CHECK(w.target(OLD) == NEW && w.target(OLD2) == OTHER && w.rules.remapped() == 2);
		// What is in the game in this run is no memory:
		w.put({OLD, BODY});
		w.frames(2, {OLD, NEW, OTHER});
		w.load({}, {});
		w.frames(5, {NEW, OTHER});
		CHECK(!w.target(OLD) && w.target(OLD2) == OTHER && w.record().live == std::set<uint32_t>{OLD});
	});

	run("settings that change", [](World &w) {
		w.script(1, OLD, BODY);
		w.script(2, OLD2, parts({6000, 9000}));
		w.load({false, true});
		w.put({OLD2, parts({6000, 9000})});
		w.put({NEW, BODY});
		w.frames(3, {OLD2, NEW}); // nothing is watched, but what is there is known later
		CHECK(!w.filter.watching() && w.remaps.empty());
		w.load({true, true});
		CHECK(w.filter.waiting == 1);
		w.frames(3, {NEW});
		CHECK(w.target(OLD) == NEW);
		const Record r = w.record();
		w.load({true, false}, r);
		w.frames(3, {NEW});
		CHECK(w.remaps.empty() && w.doubt(OLD) == Doubt::Off);
		w.load({true, true}, r);
		CHECK(w.target(OLD) == NEW);
	});

	run("reload", [](World &w) {
		w.script(1, OLD, BODY);
		w.load();
		w.put({NEW, BODY});
		w.put({OLD, BODY});
		w.frames(3, {NEW});
		CHECK(w.target(OLD) == NEW);
		const Record r = w.record();
		w.load({}, r);
		CHECK(w.target(OLD) == NEW);
		w.frames(2, {OLD});
		w.load({}, w.record());
		CHECK(!w.target(OLD) && !w.filter.watching());
	});
}

static void files()
{
	scene = "record";
	Record r;
	r.game = "4.26.2.0-65a1b2c3-8000000";
	r.remaps.push_back({OLD, NEW, r.game, 4, 5, 96000, 96600, {{{0, 12000}, 104}, {{12000, 9000}, 32}}});
	r.live = {1, 2};
	r.ambiguous = {3};
	r.shapes = {{4, {1415, 0}}, {4, {1560, 50426}}};
	r.distinct = {{5, 6}};
	r.bones = {{7, true}, {8, false}};
	const std::string good = write_record(r);
	CHECK(read_record(good) == r);
	CHECK(read_record(write_record({})) == std::nullopt || read_record(write_record({}))->remaps.empty());
	CHECK(!read_record("") && !read_record("mira-remap 2\nend 0\n") && !read_record("junk"));
	// Cut off anywhere, or with a character lost, it is either ignored or still means the same:
	for (size_t i = 0; i < good.size(); i++)
		CHECK(!read_record(std::string_view(good).substr(0, i)) || i == good.size() - 1);
	std::mt19937 random(5);
	for (int i = 0; i < 20000; i++) {
		std::string bad = good;
		for (int n = 1 + random() % 3; n--;)
			bad[random() % bad.size()] = char(random());
		(void)read_record(bad);
	}
	CHECK(read_settings("").remap && read_settings("\xef\xbb\xbfremap = 0").remap == false && read_settings("remap = maybe").remap);
}

// Many characters, outfits and levels of detail that share parts on purpose, and updates that change some of them.
// Whatever is remapped has to be the truth.
static void any_game()
{
	scene = "any game";
	unsigned moved = 0, found = 0, wrong = 0, left = 0, passing = 0;
	for (unsigned seed = 1; seed <= 150; seed++) {
		const bool stated = seed % 2; // the others have nothing but their segments to go by
		std::mt19937 random(seed);
		const auto some = [&](uint32_t low, uint32_t high) { return low + random() % (high - low + 1); };
		World w;
		std::vector<Mesh> meshes;
		std::map<uint32_t, uint32_t> truth;
		uint32_t next = 0x1000;
		for (int character = 0; character < 12; character++) {
			std::vector<uint32_t> counts;
			for (uint32_t n = some(1, 9); n--;)
				counts.push_back(some(1, 15) == 1 ? 600 : some(100, 20000) * 3);
			for (uint32_t outfit = 0, n = some(1, 3); outfit < n; outfit++) {
				std::vector<uint32_t> own = counts;
				for (size_t i = some(0, uint32_t(own.size())); outfit && i < own.size(); i++)
					own[i] = some(100, 20000) * 3;
				if (outfit && some(0, 2) == 0)
					own.push_back(some(100, 9000) * 3);
				for (int lod = 0; lod < 2; lod++) {
					Mesh m = {next++};
					uint32_t first = 0;
					for (uint32_t c : own) {
						m.segments.push_back({first, lod && c > 3000 ? c / 6 * 3 : c});
						first += m.segments.back().count;
						m.bones.push_back(some(1, 200));
					}
					meshes.push_back(m);
				}
			}
		}
		std::vector<uint32_t> visible;
		uint32_t script = 1;
		for (Mesh m : meshes) {
			if (some(0, 1)) {
				if (stated)
					w.script_of(script++, m);
				else
					w.script(script++, m.hash, m.segments);
			}
			if (some(0, 1)) { // new vertices, in one of four cases also new parts
				const uint32_t before = m.hash;
				m.hash = next++;
				if (some(0, 3) == 0) {
					m.segments.back().count += 3;
					m.bones.back()++;
				} else {
					truth[before] = m.hash;
				}
				moved += w.scripted(before) && truth.contains(before);
			}
			w.put(m);
			visible.push_back(m.hash);
		}
		w.load();
		for (int scene_no = 0; scene_no < 30; scene_no++) {
			std::ranges::shuffle(visible, random);
			for (int f = 0; f < 5; f++) {
				for (size_t v = 0; v < (seed % 3 ? 6 : 25) && v < visible.size(); v++) // also more than can be followed at once
					for (size_t i = 0; i < w.game[visible[v]].segments.size(); i++)
						w.draw(w.game[visible[v]], i);
				w.rules.end_frame();
			}
			// Without bones, an outfit cut into the same parts passes for the one of the script until that one shows up:
			for (const auto &[from, to] : w.remaps)
				if (!truth.contains(from) || truth[from] != to.first)
					stated ? wrong++ : passing++;
		}
		for (const auto &[from, to] : w.remaps) {
			found++;
			if (!truth.contains(from) || truth[from] != to.first) {
				(stated ? wrong : left)++;
				if (stated)
					printf("  seed %u: %x goes by %x\n", seed, from, to.first);
			}
		}
	}
	printf("any game: %u of %u moved meshes with scripts were found, %u wrong; without bones to compare %u are, and %u for a while\n", found, moved, wrong, left, passing);
	CHECK(!wrong && found > moved / 2);
}

// Draws on other threads while the rules start over again and again.
static void restarts()
{
	scene = "restarts";
	World w;
	for (uint32_t i = 0; i < 200; i++)
		w.script(i + 1, 0x10000 + i, parts({9000 + 3 * i, 12000, 600}));
	w.load();
	std::atomic<bool> stop = false;
	std::atomic<unsigned> draws = 0, found = 0;
	std::vector<std::thread> threads;
	for (int t = 0; t < 3; t++)
		threads.emplace_back([&, t] {
			for (uint32_t i = uint32_t(t); !stop; i = (i * 7 + 1) % 300) {
				const Segments mesh = parts({9000 + 3 * i, 12000, 600});
				const void *buffer = reinterpret_cast<const void*>(uintptr_t(i + 1) * 256);
				for (const Segment &s : mesh) {
					draws++;
					if (!w.filter.watching() || !(w.filter.passes(s) || w.filter.followed))
						continue;
					Rules::Slot *slot = w.rules.find(s);
					if (!w.rules.followed(buffer) && (!slot || w.rules.asked(*slot, buffer)))
						continue;
					if (slot)
						w.rules.ask(*slot, buffer);
					if (w.rules.draw({0x20000 + i, s, buffer, total(mesh)}))
						w.rules.bones(0x20000 + i, {});
					found++;
				}
			}
		});
	for (int i = 0; i < 400 || (i < 5000 && (draws < 50000 || found < 5000)); i++) {
		w.rules.unload();
		w.rules.load(w.sections, {}, "1.0", {});
		for (int f = 0; f < 5; f++)
			w.rules.end_frame();
	}
	stop = true;
	for (auto &t : threads)
		t.join();
	CHECK(draws > 1000 && found > 100);
	w.rules.unload();
	CHECK(w.remaps.empty());
}

static void cost()
{
	scene = "cost";
	std::mt19937 random(3);
	World w;
	std::vector<Segment> known;
	for (uint32_t i = 0; i < 1000; i++) {
		Segments s;
		uint32_t first = 0;
		for (int n = 0; n < 8; n++) {
			s.push_back({first, (random() % 20000 + 1) * 3});
			first += s.back().count;
		}
		w.script(i, 0x10000 + i, s);
		known.insert(known.end(), s.begin(), s.end());
	}
	std::vector<Segment> draws;
	for (int i = 0; i < 4096; i++)
		draws.push_back({random() % 3 ? 0 : random() % 200000 * 3, (random() % 20000 + 1) * 3});
	const auto time = [&](const char *what) {
		std::vector<double> times;
		uintptr_t sum = 0;
		for (int round = 0; round < 60; round++) {
			const auto start = std::chrono::steady_clock::now();
			for (int again = 0; again < 25; again++) {
				for (const Segment &s : draws) {
					if (!w.filter.watching())
						continue;
					if (!w.filter.passes(s) && !w.filter.followed)
						continue;
					const void *buffer = reinterpret_cast<const void*>(uintptr_t(s.count));
					const Rules::Slot *slot = w.rules.find(s);
					sum += (slot && w.rules.asked(*slot, buffer)) + w.rules.followed(buffer);
				}
			}
			times.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 25 / double(draws.size()));
		}
		std::ranges::sort(times);
		printf("%s: %.2f ns per draw (%u)\n", what, times[times.size() / 2], unsigned(sum & 1));
		return times[times.size() / 2];
	};
	time("no table");
	w.load();
	CHECK(time("8000 segments waiting") < 50); // 3 to 4 when nothing else is running
	Tally tally;
	const auto start = std::chrono::steady_clock::now();
	for (uint32_t i = 0; i < 100000000; i++) {
		tally.hit(i / 1000);
		std::atomic_signal_fence(std::memory_order_seq_cst);
	}
	printf("counting a match: %.2f ns (%u)\n", std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 1e8, tally.last & 1);
}

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	scenes();
	files();
	any_game();
	restarts();
	cost();
	if (failures)
		return printf("%u failures\n", failures), 1;
	printf("match rules agree\n");
	return 0;
}
