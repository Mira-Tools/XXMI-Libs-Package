#include "MatchRules.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdio>

namespace Mira::Match {

namespace {

// A single segment proves little unless it is a large one.
constexpr uint32_t LoneSegment = 3000;
// Far more than a game has skinned meshes on screen that share a segment with a script.
constexpr size_t MaxMeshes = 1024;
// Frames after which a mesh that is gone from the screen is not waited for any longer.
constexpr uint32_t Patience = 600;
// Remapped meshes are looked at again for a frame this often, a buffer at a slot twice as rarely.
constexpr uint32_t Audit = 64;
// Shape key dispatches to look at before giving up. Both batches of a mesh run in every frame of an animated face.
constexpr uint32_t Samples = 16;
// Frames to wait for a mesh whose bones are to be compared before it is another one's turn, and how many turns one gets.
constexpr uint32_t CheckPatience = 300, CheckTurns = 10;

std::string text(const char *format, auto... args)
{
	char out[512];
	const int size = snprintf(out, sizeof(out), format, args...);
	return std::string(out, std::clamp(size, 0, int(sizeof(out)) - 1));
}

template <class T, class U> bool add(std::vector<T> &to, const U &value)
{
	if (std::ranges::find(to, value) != to.end())
		return false;
	to.push_back(value);
	return true;
}

}

std::string_view doubt_name(Doubt doubt)
{
	switch (doubt) {
		case Doubt::None: return "none";
		case Doubt::Watching: return "watching";
		case Doubt::FewSegments: return "few_segments";
		case Doubt::Ambiguous: return "ambiguous";
		case Doubt::Bones: return "bones";
		case Doubt::BonesUnusable: return "bones_unusable";
		case Doubt::BonesUnread: return "bones_unread";
		case Doubt::Shapes: return "shape_keys";
		case Doubt::ShapesUnseen: return "shape_keys_unseen";
		case Doubt::Off: return "off";
	}
	return "none";
}

// ---------------------------------------------------------------- the table

struct Rules::Slot {
	Segment segment;
	std::atomic<uint32_t> waiting{0}; // hashes with this segment that were not seen yet, or whose bones are to be compared
	std::atomic<uint64_t> last{0};    // the buffer it was asked about last
	uint32_t begin = 0, end = 0;      // into owners
};

// The segments of all hashes that may have moved, open addressing at half load
// at most, with the bits for the filter in front of it.
class SegmentTable {
public:
	explicit SegmentTable(std::vector<std::pair<Segment, uint32_t>> list)
	{
		std::ranges::sort(list);
		list.erase(std::ranges::unique(list).begin(), list.end());
		size_t segments = 0;
		for (size_t i = 0; i < list.size(); i++)
			segments += !i || list[i].first != list[i - 1].first;

		const int slot_bits = std::bit_width(std::max<size_t>(segments * 2, 4) - 1);
		const int word_bits = std::clamp(slot_bits - 3, 1, Filter::MaxWordBits); // 8 bits a slot
		slot_shift = 64 - slot_bits;
		word_shift = 64 - word_bits;
		mask = (size_t(1) << slot_bits) - 1;
		slots = std::make_unique<Rules::Slot[]>(mask + 1);
		words.resize(size_t(1) << Filter::MaxWordBits); // whatever shift a draw on another thread still goes by

		for (const auto &[segment, owner] : list) {
			const uint64_t hash = Filter::mix(segment);
			size_t i = hash >> slot_shift;
			while (slots[i].segment.count && slots[i].segment != segment)
				i = (i + 1) & mask;
			if (!slots[i].segment.count) {
				slots[i].segment = segment;
				slots[i].begin = uint32_t(owners.size());
				words[hash >> word_shift] |= Filter::bit(hash, word_shift);
			}
			owners.push_back(owner);
			slots[i].end = uint32_t(owners.size());
			slots[i].waiting++;
		}
	}

	Rules::Slot *find(Segment segment) const
	{
		for (size_t i = Filter::mix(segment) >> slot_shift; slots[i].segment.count; i = (i + 1) & mask)
			if (slots[i].segment == segment)
				return &slots[i];
		return nullptr;
	}
	std::span<const uint32_t> owners_of(const Rules::Slot &slot) const { return std::span(owners).subspan(slot.begin, slot.end - slot.begin); }

	void open(Filter &filter) const
	{
		filter.shift.store(word_shift, std::memory_order_relaxed);
		filter.words.store(words.data(), std::memory_order_release);
	}

private:
	std::vector<uint64_t> words;
	std::unique_ptr<Rules::Slot[]> slots;
	std::vector<uint32_t> owners; // the ones of a slot follow each other, as the list is sorted
	size_t mask = 0;
	int slot_shift = 0, word_shift = 0;
};

// ---------------------------------------------------------------- the meshes

// A hash of the scripts.
struct Rules::Old {
	uint32_t hash = 0;
	std::vector<Segment> segments; // sorted
	std::vector<uint32_t> scripts;
	uint64_t indices = 0, extent = 0;
	bool whole = false;            // its segments cover a mesh from its first index on
	bool known = false;            // the game has it as it is
	uint32_t to = 0;               // the mesh its sections go by as well
	std::vector<uint32_t> adopted; // scripts
	std::vector<uint32_t> meshes;  // that share a segment with it
	std::map<uint32_t, Doubt> doubts; // per script
	std::map<uint32_t, Needs> needs;
	uint32_t turns = 0;            // it was waited for to compare its bones
};

// A mesh of the game that no section is for.
struct Rules::Mesh {
	enum class Read : uint8_t { No, Wanted, Reading, Done, Failed };

	uint32_t hash = 0;
	std::vector<Segment> segments; // sorted
	uint64_t indices = 0;
	std::vector<const void*> buffers;
	uint32_t drawn = 0, changed = 0;
	bool settled = false;          // it was drawn for a whole frame without a new segment
	bool following = false;
	uint32_t until = 0;
	uint32_t watched = 0;          // the frame from which on no draw of it is missed, or zero
	Read read = Read::No;
	std::vector<Segment> wanted;
	std::map<Segment, uint32_t> bones;
	std::vector<uint32_t> owners;  // olds that share a segment with it
};

Rules::Rules(Host &host, Filter &filter) : host(host), filter(filter) {}
Rules::~Rules() = default;

// Two copies of a mesh are cut into the same segments, whatever happened to
// its vertices. Other meshes may have some of them by chance, or on purpose
// where outfits share a part, but then the next ones start or end elsewhere.
Rules::Fit Rules::compare(const Old &old, const Mesh &mesh)
{
	Fit fit;
	if (mesh.indices && mesh.indices < old.extent)
		return {true};
	const auto ends_part = [&](uint64_t end) { return std::ranges::any_of(old.segments, [&](const Segment &o) { return o.end() == end; }); };
	const auto starts_part = [&](uint32_t first) { return std::ranges::any_of(old.segments, [&](const Segment &o) { return o.first == first; }); };
	for (const Segment &s : mesh.segments) {
		if (old.whole && s.first >= old.extent)
			return {true};
		for (const Segment &o : old.segments) {
			if (s == o) {
				fit.matched++;
				fit.indices += o.count;
			} else if (s.first < o.end() && o.first < s.end()) {
				// Several parts in one draw, or the whole mesh, are no contradiction. Any other overlap is:
				if ((s.first || s.end() != mesh.indices) && !(s.first <= o.first && s.end() >= o.end() && starts_part(s.first) && ends_part(s.end())))
					return {true};
			}
		}
	}
	return fit;
}

bool Rules::enough(const Old &old, const Fit &fit) const
{
	if (old.segments.size() == 1) {
		const Segment &s = old.segments.front();
		const Slot *slot = current ? current->find(s) : nullptr;
		return fit.matched && s.count >= LoneSegment && slot && slot->end - slot->begin == 1;
	}
	return fit.matched >= 2 && fit.indices * 2 >= old.indices;
}

// ---------------------------------------------------------------- loading

void Rules::load(std::span<const Section> sections, Settings settings, std::string_view program, Record loaded)
{
	std::lock_guard lock(mutex);
	options = settings;
	game = program;
	record = std::move(loaded);
	record_dirty = record_urgent = false;
	if (record.game != game) {
		// Nothing that was found out about another version holds for this one.
		record.game = game;
		record.live.clear();
		record.ambiguous.clear();
		record.shapes.clear();
		record.bones.clear();
	}
	count_checks();
	if (!options.watch)
		return;

	for (const Section &s : sections) {
		if (!s.segment.count || !s.hash)
			continue;
		const auto [i, added] = old_index.try_emplace(s.hash, uint32_t(olds.size()));
		if (added)
			olds.emplace_back().hash = s.hash;
		Old &old = olds[i->second];
		add(old.segments, s.segment);
		add(old.scripts, s.script);
	}
	if (olds.empty())
		return;

	std::vector<std::pair<Segment, uint32_t>> list;
	uint32_t unknown = 0;
	for (uint32_t i = 0; i < olds.size(); i++) {
		Old &old = olds[i];
		std::ranges::sort(old.segments);
		old.whole = old.segments.size() > 1;
		uint64_t end = 0;
		for (const Segment &s : old.segments) {
			old.whole &= s.first == end;
			end = s.end();
			old.extent = std::max(old.extent, end);
			old.indices += s.count;
			list.push_back({s, i});
		}
		if (run_seen.contains(old.hash) && options.remap && record.live.insert(old.hash).second)
			changed(false);
		old.known = run_seen.contains(old.hash) || record.live.contains(old.hash);
		unknown += !old.known;
	}
	current = std::make_unique<SegmentTable>(std::move(list));
	for (Old &old : olds)
		if (old.known)
			for (const Segment &s : old.segments)
				current->find(s)->waiting--;
	table.store(current.get(), std::memory_order_release);
	current->open(filter);
	filter.waiting.store(unknown, std::memory_order_release);

	if (!options.remap)
		return;
	for (Old &old : olds)
		if (run_seen.contains(old.hash))
			question(old);
	if (!checks.empty())
		start_check();
	uint32_t restored = 0;
	for (const Record::Remap &r : record.remaps) {
		const auto i = old_index.find(r.from);
		if (r.game != game || i == old_index.end())
			continue;
		Old &old = olds[i->second];
		if (old.known || old.to || record.ambiguous.contains(r.from) || record.distinct.contains({r.from, r.to}) || host.scripted(r.to) || meshes.contains(r.to))
			continue;
		Mesh &mesh = meshes[r.to];
		mesh.hash = r.to;
		mesh.bones.insert(r.bones.begin(), r.bones.end());
		mesh.read = mesh.bones.empty() ? Mesh::Read::No : Mesh::Read::Done;
		mesh.owners.push_back(i->second);
		old.meshes.push_back(r.to);
		for (uint32_t script : old.scripts)
			if (check(old, script, mesh) == Doubt::None)
				old.adopted.push_back(script);
		// Whatever has to be read for the others is, once it is drawn:
		mesh.wanted.clear();
		if (mesh.read == Mesh::Read::Wanted)
			mesh.read = Mesh::Read::No;
		if (old.adopted.empty())
			continue;
		old.to = r.to;
		host.remap(old.hash, old.to, old.adopted);
		restored++;
	}
	if (restored)
		host.log(text("%u meshes go by the hashes found in this version of the game before", restored));
}

void Rules::unload()
{
	std::lock_guard lock(mutex);
	// A draw on another thread may be past the test, so the last table stays until the next load:
	filter.waiting = filter.followed = 0;
	filter.shapes = busy = false;
	table = nullptr;
	retired = std::move(current);
	for (Old &old : olds)
		if (old.to)
			host.unmap(old.hash, old.to);
	olds.clear();
	old_index.clear();
	meshes.clear();
	following.clear();
	dirty.clear();
	arrived.clear();
	shape_hashes.clear();
	shape_owners.clear();
	checks.clear();
	check_open = false;
	bones_agree = bones_compared = 0;
}

// ---------------------------------------------------------------- draws

Rules::Slot *Rules::find(Segment segment) const
{
	const SegmentTable *t = table.load(std::memory_order_acquire);
	Slot *slot = t ? t->find(segment) : nullptr;
	return slot && slot->waiting.load(std::memory_order_relaxed) ? slot : nullptr;
}

bool Rules::asked(const Slot &slot, const void *buffer) const
{
	return slot.last.load(std::memory_order_relaxed) == (uint64_t(buffer) ^ epoch.load(std::memory_order_relaxed));
}

void Rules::ask(Slot &slot, const void *buffer) const
{
	slot.last.store(uint64_t(buffer) ^ epoch.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

void Rules::follow(Mesh &mesh, uint32_t until)
{
	mesh.until = std::max(mesh.until, until);
	if (mesh.following)
		return;
	mesh.following = true;
	following.push_back(mesh.hash);
	busy = true;
	publish_followed();
}

void Rules::publish_followed()
{
	uint32_t n = 0;
	for (uint32_t hash : following) {
		// The rest waits for room:
		Mesh &mesh = meshes.at(hash);
		if (n + mesh.buffers.size() > follow_list.size()) {
			mesh.watched = 0;
			continue;
		}
		for (const void *buffer : mesh.buffers)
			follow_list[n++].store(buffer, std::memory_order_relaxed);
		if (!mesh.watched)
			mesh.watched = frame;
	}
	filter.followed.store(n, std::memory_order_release);
}

void Rules::link(Mesh &mesh, Segment segment)
{
	const Slot *slot = current->find(segment);
	if (!slot)
		return;
	for (uint32_t i : current->owners_of(*slot)) {
		if (olds[i].known)
			continue;
		add(mesh.owners, i);
		add(olds[i].meshes, mesh.hash);
	}
}

bool Rules::draw(const Draw &d)
{
	std::lock_guard lock(mutex);
	if (!current || !d.hash || !d.segment.count)
		return false;
	if (check_open && d.hash == olds[checks.front()].hash)
		return !check_reading;
	auto i = meshes.find(d.hash);
	if (i == meshes.end()) {
		const Slot *slot = current->find(d.segment);
		const auto missing = [&](uint32_t n) { return !olds[n].known; };
		// A hash that scripts have sections for is theirs alone:
		if (!slot || std::ranges::none_of(current->owners_of(*slot), missing) || meshes.size() >= MaxMeshes || host.scripted(d.hash))
			return false;
		i = meshes.try_emplace(d.hash).first;
		i->second.hash = d.hash;
	}
	Mesh &mesh = i->second;
	mesh.drawn = frame;
	mesh.indices = std::max(mesh.indices, d.indices);
	const bool moved = std::ranges::find(mesh.buffers, d.buffer) == mesh.buffers.end();
	if (moved) {
		// A copy of its own, or the same one after it was loaded again:
		if (mesh.buffers.size() >= 4)
			mesh.buffers.erase(mesh.buffers.begin());
		mesh.buffers.push_back(d.buffer);
		mesh.changed = frame; // its first draws were missed
	}
	const auto at = std::ranges::lower_bound(mesh.segments, d.segment);
	if (at == mesh.segments.end() || *at != d.segment) {
		mesh.segments.insert(at, d.segment);
		mesh.changed = frame;
		mesh.settled = false;
		link(mesh, d.segment);
	}
	if (!mesh.settled || mesh.read == Mesh::Read::Wanted)
		follow(mesh, UINT32_MAX);
	if (moved && mesh.following)
		publish_followed();
	return mesh.read == Mesh::Read::Wanted;
}

std::vector<Segment> Rules::wanted_bones(uint32_t hash)
{
	std::lock_guard lock(mutex);
	if (check_open && hash == olds[checks.front()].hash) {
		check_reading = true;
		check_since = frame;
		return check_wanted;
	}
	const auto i = meshes.find(hash);
	if (i == meshes.end() || i->second.read != Mesh::Read::Wanted)
		return {};
	i->second.read = Mesh::Read::Reading;
	return i->second.wanted;
}

void Rules::bones(uint32_t hash, std::span<const uint32_t> counts)
{
	std::lock_guard lock(mutex);
	if (check_open && check_reading && hash == olds[checks.front()].hash) {
		if (!counts.empty() && counts.size() == check_wanted.size()) {
			bool agree = true;
			for (size_t n = 0; n < counts.size(); n++)
				agree &= std::ranges::any_of(olds[checks.front()].needs, [&](const auto &need) {
					return std::ranges::find(need.second.bones, std::pair(check_wanted[n], counts[n])) != need.second.bones.end();
				});
			record.bones[hash] = agree;
			changed(false);
			count_checks();
		}
		stop_check(false);
		return;
	}
	const auto i = meshes.find(hash);
	if (i == meshes.end() || i->second.read != Mesh::Read::Reading)
		return;
	Mesh &mesh = i->second;
	mesh.read = !counts.empty() && counts.size() == mesh.wanted.size() ? Mesh::Read::Done : Mesh::Read::Failed;
	if (mesh.read == Mesh::Read::Done)
		for (size_t n = 0; n < counts.size(); n++)
			mesh.bones[mesh.wanted[n]] = counts[n];
	mesh.wanted.clear();
	touch(mesh);
}

void Rules::seen(uint32_t hash)
{
	if (!options.watch)
		return;
	std::lock_guard lock(mutex);
	if (!run_seen.insert(hash).second)
		return;
	const auto i = old_index.find(hash);
	const auto shapes = shape_owners.find(hash);
	if (i != old_index.end())
		arrived.insert(i->second);
	if (shapes != shape_owners.end())
		dirty.insert(shapes->second.begin(), shapes->second.end());
	if (i != old_index.end() || shapes != shape_owners.end())
		busy = true;
}

bool Rules::wants_shape(uint32_t hash)
{
	std::lock_guard lock(mutex);
	const auto i = shape_hashes.find(hash);
	if (i == shape_hashes.end())
		return false;
	if (i->second--)
		return true;
	shape_hashes.erase(i);
	return false;
}

void Rules::shape(uint32_t hash, ShapeBatch batch)
{
	std::lock_guard lock(mutex);
	if (!record.shapes.insert({hash, batch}).second)
		return;
	changed(false);
	if (const auto i = shape_owners.find(hash); i != shape_owners.end())
		dirty.insert(i->second.begin(), i->second.end());
	busy = true;
}

// ---------------------------------------------------------------- decisions

void Rules::touch(const Mesh &mesh)
{
	dirty.insert(mesh.owners.begin(), mesh.owners.end());
	busy = true;
}

// Its hash is in the game after all.
void Rules::retire(Old &old)
{
	if (options.remap && record.live.insert(old.hash).second)
		changed(false);
	if (old.to)
		revoke(old, "it is in the game itself", true);
	if (!old.known) {
		old.known = true;
		for (const Segment &s : old.segments)
			current->find(s)->waiting--;
		filter.waiting--;
	}
	old.doubts.clear();
	// What it stood in the way of may be clear now:
	for (uint32_t hash : old.meshes)
		touch(meshes.at(hash));
	question(old);
}

// Takes a mesh that is in the game to compare its bones, if its scripts say how many there are.
void Rules::question(Old &old)
{
	const uint32_t index = uint32_t(&old - olds.data());
	if (!options.remap || record.bones.size() >= BoneCheck::Most || record.bones.contains(old.hash)
			|| checks.size() >= BoneCheck::Most * 2 || std::ranges::find(checks, index) != checks.end())
		return;
	if (std::ranges::none_of(old.scripts, [&](uint32_t script) { return !needs(old, script).bones.empty(); }))
		return;
	checks.push_back(index);
}

// Lets the draws of the first mesh pass, and no longer than it takes: the filter closes again with the last one.
void Rules::start_check()
{
	const Old &old = olds[checks.front()];
	check_open = true;
	check_since = frame;
	check_reading = false;
	check_wanted.clear();
	for (const auto &[script, need] : old.needs)
		for (const auto &[segment, count] : need.bones)
			if (std::ranges::binary_search(old.segments, segment))
				add(check_wanted, segment);
	for (const Segment &s : old.segments) {
		Slot *slot = current->find(s);
		slot->last = 0;
		slot->waiting++;
	}
	filter.waiting++;
}

void Rules::stop_check(bool again)
{
	const uint32_t index = checks.front();
	for (const Segment &s : olds[index].segments)
		current->find(s)->waiting--;
	filter.waiting--;
	check_open = false;
	checks.pop_front();
	if (again)
		checks.push_back(index);
	if (record.bones.size() >= BoneCheck::Most)
		checks.clear();
	busy = true; // the next one starts with the next frame
}

void Rules::count_checks()
{
	bones_compared = uint32_t(record.bones.size());
	bones_agree = uint32_t(std::ranges::count_if(record.bones, [](const auto &b) { return b.second; }));
}

void Rules::end_frame()
{
	std::lock_guard lock(mutex);
	if (busy)
		decide();
	if (check_open && frame - check_since > (check_reading ? Patience : CheckPatience))
		stop_check(!check_reading && ++olds[checks.front()].turns < CheckTurns);
	if (!check_open && !checks.empty())
		start_check();
	++frame;
	if (!(frame % (Audit * 2)))
		epoch = uint64_t(frame / (Audit * 2) & 0xffff) << 48;
	if (!(frame % Audit))
		for (Old &old : olds)
			if (old.to && !meshes.at(old.to).buffers.empty())
				follow(meshes.at(old.to), frame);
}

void Rules::decide()
{
	for (uint32_t i : arrived)
		retire(olds[i]);
	arrived.clear();

	const size_t followed = following.size();
	std::erase_if(following, [&](uint32_t hash) {
		Mesh &mesh = meshes.at(hash);
		if (!mesh.settled && mesh.drawn == frame && frame > mesh.changed && mesh.watched && frame > mesh.watched) {
			mesh.settled = true;
			touch(mesh);
		}
		const bool done = mesh.settled ? mesh.read != Mesh::Read::Wanted && (mesh.until == UINT32_MAX || mesh.until <= frame) : frame - mesh.drawn > Patience;
		if (done) {
			mesh.following = false;
			mesh.until = mesh.watched = 0;
		}
		return done;
	});
	bool republish = following.size() != followed;

	for (int round = 0; !dirty.empty() && round < 8; round++) {
		const std::set<uint32_t> now = std::move(dirty);
		dirty.clear();
		for (uint32_t i : now)
			evaluate(olds[i]);
		republish = true;
	}
	if (republish)
		publish_followed();
	filter.shapes = !shape_hashes.empty();
	busy = !following.empty() || !dirty.empty();
}

const Needs &Rules::needs(Old &old, uint32_t script)
{
	const auto found = old.needs.find(script);
	if (found != old.needs.end())
		return found->second;
	const Needs &added = old.needs.emplace(script, host.needs(script, old.hash)).first->second;
	for (uint32_t hash : added.shape_hashes)
		shape_owners[hash].insert(uint32_t(&old - olds.data()));
	return added;
}

// Whether what a script takes for granted about its mesh holds for this one.
Doubt Rules::check(Old &old, uint32_t script, Mesh &mesh)
{
	const Needs &need = needs(old, script);
	bool unread = false;
	std::map<Segment, bool> agree;
	for (const auto &[segment, count] : need.bones) {
		const auto found = mesh.bones.find(segment);
		if (found != mesh.bones.end()) {
			agree[segment] |= found->second == count;
			continue;
		}
		unread = true;
		if (mesh.read != Mesh::Read::Failed && mesh.read != Mesh::Read::Reading) {
			mesh.read = Mesh::Read::Wanted;
			add(mesh.wanted, segment);
		}
	}
	for (const auto &[segment, same] : agree)
		if (!same)
			return Doubt::Bones;
	if (unread)
		return mesh.read == Mesh::Read::Failed ? Doubt::BonesUnread : Doubt::Watching;

	if (need.shape_hashes.empty())
		return Doubt::None;
	bool ran = false;
	for (uint32_t hash : need.shape_hashes) {
		if (need.shapes.empty() && run_seen.contains(hash))
			return Doubt::None;
		for (auto i = record.shapes.lower_bound({hash, {}}); i != record.shapes.end() && i->first == hash; ++i) {
			ran = true;
			const auto same = [&](const ShapeBatch &b) { return b.checksum == i->second.checksum && (b.vertex_offset == i->second.vertex_offset || b.vertex_offset == ShapeBatch::AnyOffset); };
			if (std::ranges::any_of(need.shapes, same)) {
				shape_hashes.erase(hash);
				return Doubt::None;
			}
		}
	}
	if (!ran && !need.shapes.empty())
		for (uint32_t hash : need.shape_hashes)
			shape_hashes.try_emplace(hash, Samples);
	return ran ? Doubt::Shapes : Doubt::ShapesUnseen;
}

void Rules::evaluate(Old &old)
{
	if (old.known)
		return;
	Mesh *mesh = nullptr;
	Fit fit;
	bool several = false, rival = false;
	for (uint32_t hash : old.meshes) {
		Mesh &m = meshes.at(hash);
		const Fit f = compare(old, m);
		if (f.conflict) {
			if (hash == old.to)
				revoke(old, "its segments differ", true);
			continue;
		}
		if (record.distinct.contains({old.hash, hash}))
			continue;
		rival |= old.to && hash != old.to && m.settled && enough(old, f);
		several |= mesh != nullptr;
		mesh = &m;
		fit = f;
	}
	if (old.to && rival) {
		record.ambiguous.insert(old.hash);
		revoke(old, "a second mesh fits as well", false);
	}

	const auto doubt = [&](Doubt why) {
		old.doubts.clear();
		for (uint32_t script : old.scripts)
			old.doubts[script] = why;
	};
	if (old.to) {
		mesh = &meshes.at(old.to); // the only one that counts, also with little of it on screen
		fit = compare(old, *mesh);
	} else {
		if (!mesh)
			return doubt(Doubt::None);
		if (several || record.ambiguous.contains(old.hash))
			return doubt(Doubt::Ambiguous);
		if (!mesh->settled)
			return doubt(Doubt::Watching);
		if (!enough(old, fit))
			return doubt(Doubt::FewSegments);
		for (uint32_t i : mesh->owners) {
			const Old &other = olds[i];
			if (&other == &old || other.known || record.distinct.contains({other.hash, mesh->hash}))
				continue;
			const Fit f = compare(other, *mesh);
			if (other.to == mesh->hash || (!other.to && !f.conflict && enough(other, f)))
				return doubt(Doubt::Ambiguous);
		}
		if (!options.remap)
			return doubt(Doubt::Off);
	}

	const Mesh::Read before = mesh->read;
	bool more = false;
	for (uint32_t script : old.scripts) {
		if (std::ranges::find(old.adopted, script) != old.adopted.end())
			continue;
		const Doubt why = check(old, script, *mesh);
		old.doubts[script] = why;
		if (why == Doubt::None) {
			old.adopted.push_back(script);
			more = true;
		}
	}
	if (mesh->read == Mesh::Read::Wanted && before != Mesh::Read::Wanted)
		follow(*mesh, UINT32_MAX);
	if (more)
		adopt(old, *mesh, fit);
}

void Rules::adopt(Old &old, Mesh &mesh, const Fit &fit)
{
	const bool first = !old.to;
	old.to = mesh.hash;
	host.remap(old.hash, old.to, old.adopted);

	Record::Remap entry = {old.hash, old.to, game, fit.matched, uint32_t(old.segments.size()), fit.indices, old.indices};
	entry.bones.assign(mesh.bones.begin(), mesh.bones.end());
	const auto same = std::ranges::find(record.remaps, old.hash, &Record::Remap::from);
	if (same == record.remaps.end())
		record.remaps.push_back(std::move(entry));
	else if (first)
		*same = std::move(entry);
	else
		same->bones = std::move(entry.bones);
	changed(true);

	host.log(text("mesh %08x goes by %08x: %u of %u segments and %llu of %llu indices are the same, %s; %u of %u scripts",
		old.hash, old.to, fit.matched, unsigned(old.segments.size()), fit.indices, old.indices,
		mesh.bones.empty() ? "no bone count to compare" : "so are the bones", unsigned(old.adopted.size()), unsigned(old.scripts.size())));
}

void Rules::revoke(Old &old, const char *why, bool distinct)
{
	if (distinct)
		record.distinct.insert({old.hash, old.to});
	host.unmap(old.hash, old.to);
	host.log(text("mesh %08x does not go by %08x any longer: %s", old.hash, old.to, why));
	std::erase_if(record.remaps, [&](const Record::Remap &r) { return r.from == old.hash; });
	changed(true);
	old.to = 0;
	old.adopted.clear();
}

Rules::State Rules::state(uint32_t hash, uint32_t script)
{
	std::lock_guard lock(mutex);
	const auto i = old_index.find(hash);
	if (i == old_index.end())
		return {};
	const Old &old = olds[i->second];
	if (std::ranges::find(old.adopted, script) != old.adopted.end())
		return {true};
	const auto found = old.doubts.find(script);
	const Doubt doubt = found == old.doubts.end() ? Doubt::None : found->second;
	return {false, doubt == Doubt::Bones && !bone_check().usable() ? Doubt::BonesUnusable : doubt};
}

uint32_t Rules::target(uint32_t hash)
{
	std::lock_guard lock(mutex);
	const auto i = old_index.find(hash);
	return i == old_index.end() ? 0 : olds[i->second].to;
}

std::vector<uint32_t> Rules::open_scripts()
{
	std::lock_guard lock(mutex);
	std::vector<uint32_t> out;
	if (!options.remap)
		return out;
	// Also the ones of meshes that are in the game, until enough of those had their bones compared:
	const bool all = record.bones.size() < BoneCheck::Most;
	for (const Old &old : olds)
		if (all || !old.known)
			out.insert(out.end(), old.scripts.begin(), old.scripts.end());
	std::ranges::sort(out);
	out.erase(std::ranges::unique(out).begin(), out.end());
	return out;
}

std::optional<Record> Rules::take_record(bool all)
{
	std::lock_guard lock(mutex);
	if (!record_urgent && !(all && record_dirty))
		return {};
	record_dirty = record_urgent = false;
	return record;
}

// ---------------------------------------------------------------- files

namespace {

std::string_view trimmed(std::string_view s)
{
	const size_t first = s.find_first_not_of(" \t\r");
	return first == s.npos ? std::string_view() : s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

// The words of a line, and lines of a text.
bool take(std::string_view &rest, char separator, std::string_view &out)
{
	if (rest.empty())
		return false;
	const size_t end = rest.find(separator);
	out = trimmed(rest.substr(0, end));
	rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
	return true;
}

template <class T> bool number(std::string_view s, T &out, int base = 10)
{
	const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), out, base);
	return error == std::errc() && end == s.data() + s.size();
}

bool hash(std::string_view s, uint32_t &out) { return s.size() == 8 && number(s, out, 16); }

// Numbers with ':' in between.
template <class... T> bool numbers(std::string_view s, T &...out)
{
	std::string_view part;
	return ((take(s, ':', part) && number(part, out)) && ...) && s.empty();
}

constexpr std::string_view Head = "mira-remap 1";
constexpr size_t MaxRecord = size_t(4) << 20;

}

Settings read_settings(std::string_view rest)
{
	Settings settings;
	std::string_view line, key;
	if (rest.starts_with("\xef\xbb\xbf"))
		rest.remove_prefix(3);
	while (take(rest, '\n', line)) {
		if (line.empty() || line.front() == ';' || line.front() == '[' || !take(line, '=', key))
			continue;
		const std::string_view value = trimmed(line);
		bool *setting = key == "remap" ? &settings.remap : key == "watch" ? &settings.watch : nullptr;
		if (setting && (value == "0" || value == "1"))
			*setting = value == "1";
	}
	return settings;
}

std::string write_record(const Record &r)
{
	std::string out = std::string(Head) + "\n# Written by the runtime, see qaqr/docs/match.md. Delete the file to start over.\n";
	size_t lines = 1;
	const auto line = [&](std::string s) { out += s + "\n"; lines++; };
	out += "game " + r.game + "\n";
	for (const Record::Remap &m : r.remaps) {
		std::string s = text("remap %08x %08x %s %u/%u %llu/%llu", m.from, m.to, m.game.c_str(), m.matched, m.segments, m.matched_indices, m.indices);
		for (const auto &[segment, count] : m.bones)
			s += text(" %u:%u:%u", segment.first, segment.count, count);
		line(s);
	}
	for (uint32_t h : r.live)
		line(text("live %08x", h));
	for (uint32_t h : r.ambiguous)
		line(text("ambiguous %08x", h));
	for (const auto &[h, batch] : r.shapes)
		line(text("shape %08x %u:%u", h, batch.checksum, batch.vertex_offset));
	for (const auto &[h, agree] : r.bones)
		line(text("bones %08x %u", h, unsigned(agree)));
	for (const auto &[from, to] : r.distinct)
		line(text("distinct %08x %08x", from, to));
	return out + text("end %zu\n", lines);
}

std::optional<Record> read_record(std::string_view rest)
{
	Record r;
	std::string_view line, word;
	if (rest.size() > MaxRecord || !take(rest, '\n', line) || line != Head)
		return {};
	size_t lines = 0;
	bool ended = false;
	while (take(rest, '\n', line)) {
		if (line.empty() || line.front() == '#')
			continue;
		if (ended)
			return {};
		std::vector<std::string_view> words;
		while (take(line, ' ', word))
			words.push_back(word);
		const std::string_view kind = words.front();
		uint32_t a = 0, b = 0;
		bool ok = false;
		if (kind == "end") {
			size_t count = 0;
			ok = ended = words.size() == 2 && number(words[1], count) && count == lines;
			lines--;
		} else if (kind == "game") {
			ok = words.size() == 2 && r.game.empty();
			if (ok)
				r.game = words[1];
		} else if (kind == "remap" && words.size() >= 6) {
			Record::Remap m;
			m.game = words[3];
			std::string_view first, second = words[4], third = words[5];
			ok = hash(words[1], m.from) && hash(words[2], m.to) && m.from != m.to
				&& take(second, '/', first) && number(first, m.matched) && number(second, m.segments)
				&& take(third, '/', first) && number(first, m.matched_indices) && number(third, m.indices);
			for (size_t i = 6; ok && i < words.size(); i++) {
				auto &[segment, count] = m.bones.emplace_back();
				ok = numbers(words[i], segment.first, segment.count, count);
			}
			r.remaps.push_back(std::move(m));
		} else if (kind == "live" || kind == "ambiguous") {
			ok = words.size() == 2 && hash(words[1], a);
			(kind == "live" ? r.live : r.ambiguous).insert(a);
		} else if (kind == "shape") {
			ShapeBatch batch;
			ok = words.size() == 3 && hash(words[1], a) && numbers(words[2], batch.checksum, batch.vertex_offset);
			r.shapes.insert({a, batch});
		} else if (kind == "bones") {
			ok = words.size() == 3 && hash(words[1], a) && number(words[2], b) && b < 2;
			r.bones[a] = b;
		} else if (kind == "distinct") {
			ok = words.size() == 3 && hash(words[1], a) && hash(words[2], b);
			r.distinct.insert({a, b});
		}
		if (!ok)
			return {};
		lines++;
	}
	return ended ? std::optional(std::move(r)) : std::nullopt;
}

}
