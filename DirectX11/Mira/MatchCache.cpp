#include "MatchCache.h"

#include <windows.h>
#include <share.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Mira {

namespace {

// By how much a look-alike has to be ahead of a texture's others:
constexpr float CLEAR_MARGIN = 0.03f;
constexpr unsigned MAX_DEPTH = 16;

const char HEADER[] =
	"; Learned texture matches, in the format of wwmi-dx12. One line per target:  <target> = <low> <flags> | <low> <flags> ...\n"
	"; A low is a lower-resolution texture the game streams in; it is swapped as its target's mod texture.\n"
	";   mip=K         the low is the target's mip K (0: the level is not known)\n"
	";   exact=1       proven from the game's own data: the target's own mip, or a stream copy\n"
	";   exact=0       only looks alike, ssim=S of the most different patch\n"
	";   chain=1       learned through a chain of stream copies\n"
	"; degenerate = <low> <low> ...  identical to the mips of more than one target: never swapped, never learned again\n";

uint32_t below(uint32_t mip, uint32_t steps)
{
	return mip && steps ? mip + steps : 0;
}

void merge(std::vector<MatchCache::Link> &links, const MatchCache::Link &link)
{
	auto same = std::find_if(links.begin(), links.end(), [&](const MatchCache::Link &l) { return l.high == link.high; });
	if (same == links.end())
		links.push_back(link);
	else
		*same = link;
}

} // namespace

// ------------------------------------------------------ The file ------------------------------------------------------

bool MatchCache::ReadLine(const char *line, Table *table, std::vector<Retraction> *retracted)
{
	while (*line == ' ' || *line == '\t')
		line++;

	auto read_lows = [](const char *text, auto add) {
		for (char *end; ; text = end) {
			const uint32_t low = strtoul(text, &end, 16);
			if (end == text)
				return;
			if (low)
				add(low);
		}
	};
	const char *equals = strchr(line, '=');
	if (!equals)
		return false;
	if (!strncmp(line, "retracted", 9)) {
		const uint32_t high = strtoul(line + 9, nullptr, 16);
		if (high && retracted)
			read_lows(equals + 1, [&](uint32_t low) { retracted->push_back({low, high}); });
		return high != 0;
	}
	if (!strncmp(line, "degenerate", 10)) {
		read_lows(equals + 1, [&](uint32_t low) { table->degenerate.insert(low); });
		return true;
	}

	char *after;
	const uint32_t target = strtoul(line, &after, 16);
	if (!target || after == line || !strstr(line, "exact="))
		return false;

	for (const char *entry = equals + 1; entry; entry = strchr(entry, '|')) {
		if (*entry == '|')
			entry++;
		char *flags;
		const uint32_t low = strtoul(entry, &flags, 16);
		if (flags == entry)
			break;

		Link link;
		link.high = target;
		bool degenerate = false, misplaced = false;
		const char *end = flags + strcspn(flags, "|\r\n");
		for (const char *flag = flags; flag < end; ) {
			flag += strspn(flag, " \t");
			const size_t length = std::min<size_t>(strcspn(flag, " \t|\r\n"), end - flag);
			const std::string text(flag, length);
			const size_t split = text.find('=');
			flag += length;
			if (split == std::string::npos)
				continue;
			const std::string key = text.substr(0, split);
			const char *value = text.c_str() + split + 1;
			if (key == "mip")
				link.mip = strtoul(value, nullptr, 10);
			else if (key == "exact")
				link.exact = atoi(value) != 0;
			else if (key == "chain")
				link.chain = atoi(value) != 0;
			else if (key == "ssim")
				link.ssim = (float)atof(value);
			else if (key == "place")
				link.place = atoi(value), misplaced = link.place == 2 || link.place == 3;
			else if (key == "degenerate")
				degenerate = atoi(value) != 0;
		}
		if (!low || low == target || misplaced)
			continue;
		if (degenerate && link.exact)
			table->degenerate.insert(low);
		else
			merge(table->records[low], link);
	}
	return true;
}

bool MatchCache::Read(const std::wstring &file, Table *table, std::vector<Retraction> *retracted)
{
	FILE *f = _wfsopen(file.c_str(), L"rb", _SH_DENYNO);
	if (!f)
		return false;

	// A line holds every low of a target, or every degenerate one, so it has no length limit
	std::string line;
	char part[1024];
	while (fgets(part, sizeof(part), f)) {
		line += part;
		if (line.back() != '\n' && !feof(f))
			continue;
		if (line[0] != ';')
			ReadLine(line.c_str(), table, retracted);
		line.clear();
	}
	fclose(f);

	// A proof beats a guess, and two proofs of different targets prove neither:
	for (auto i = table->records.begin(); i != table->records.end(); ) {
		std::vector<Link> &links = i->second;
		std::erase_if(links, [](const Link &l) { return !l.exact && l.ssim <= 0; });
		if (std::any_of(links.begin(), links.end(), [](const Link &l) { return l.exact; })) {
			std::erase_if(links, [](const Link &l) { return !l.exact; });
			if (links.size() > 1)
				table->degenerate.insert(i->first);
		}
		i = links.empty() || table->degenerate.contains(i->first) ? table->records.erase(i) : std::next(i);
	}
	return true;
}

void MatchCache::Load(const std::wstring &file)
{
	std::unique_lock lock(mutex);
	own = Table();
	imported = Table();
	feeders.clear();
	dirty = false;
	path = file;
	Read(file, &own, nullptr);
}

size_t MatchCache::Import(const std::wstring &file)
{
	Table read;
	std::vector<Retraction> retracted;
	if (!Read(file, &read, &retracted))
		return 0;

	std::unique_lock lock(mutex);
	size_t taken = 0;
	for (uint32_t low : read.degenerate) {
		imported.degenerate.insert(low);
		imported.records.erase(low);
	}
	for (auto &[low, links] : read.records) {
		if (!links[0].exact || imported.degenerate.contains(low))
			continue;
		auto [there, added] = imported.records.try_emplace(low, links);
		if (!added) {
			const uint32_t one = there->second[0].high == links[0].high ? links[0].high : OneTexture(there->second[0].high, links[0].high);
			if (one == links[0].high)
				there->second = links;
			else if (one != there->second[0].high) {
				imported.degenerate.insert(low);
				imported.records.erase(there);
			}
		}
		taken++;
	}
	// Proofs that an earlier release gave and this one found wrong. They may have come into our own file with it:
	for (const Retraction &r : retracted) {
		for (Records *records : {&imported.records, &own.records}) {
			const Link *link = Exact(*records, r.low);
			if (link && link->high == r.high) {
				records->erase(r.low);
				dirty = dirty || records == &own.records;
			}
		}
	}
	return taken;
}

bool MatchCache::Dirty() const
{
	std::shared_lock lock(mutex);
	return dirty;
}

bool MatchCache::Save()
{
	std::string text = HEADER;
	std::wstring file;
	{
		std::unique_lock lock(mutex);
		if (path.empty() || !dirty)
			return false;
		dirty = false;
		file = path;

		std::map<uint32_t, std::map<uint32_t, const Link*>> by_target;
		for (const auto &[low, links] : own.records) {
			for (const Link &link : links)
				by_target[link.high][low] = &link;
		}
		char entry[128];
		for (const auto &[target, lows] : by_target) {
			snprintf(entry, sizeof(entry), "%08x = ", target);
			text += entry;
			const char *separator = "";
			for (const auto &[low, link] : lows) {
				snprintf(entry, sizeof(entry), "%s%08x mip=%u exact=%d chain=%d", separator, low, link->mip, link->exact, link->chain);
				text += entry;
				if (!link->exact) {
					snprintf(entry, sizeof(entry), " ssim=%.3f", link->ssim);
					text += entry;
				}
				if (link->place)
					text += " place=" + std::to_string(link->place);
				separator = " | ";
			}
			text += "\n";
		}
		if (!own.degenerate.empty()) {
			text += "degenerate =";
			for (uint32_t low : own.degenerate) {
				snprintf(entry, sizeof(entry), " %08x", low);
				text += entry;
			}
			text += "\n";
		}
	}

	CreateDirectoryW(file.substr(0, file.find_last_of(L"\\/")).c_str(), nullptr);
	const std::wstring temporary = file + L".tmp";
	FILE *f = _wfsopen(temporary.c_str(), L"wb", _SH_DENYNO);
	bool written = f && fwrite(text.data(), 1, text.size(), f) == text.size();
	written = f && !fclose(f) && written;
	if (written && MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
		return true;

	std::unique_lock lock(mutex);
	dirty = true;
	return false;
}

// ------------------------------------------------------- Asking -------------------------------------------------------

const MatchCache::Link *MatchCache::Exact(const Records &records, uint32_t low)
{
	auto i = records.find(low);
	return i != records.end() && !i->second.empty() && i->second[0].exact ? &i->second[0] : nullptr;
}

const MatchCache::Link *MatchCache::Exact(uint32_t low) const
{
	const Link *link = Exact(own.records, low);
	return link ? link : Exact(imported.records, low);
}

uint32_t MatchCache::OneTexture(uint32_t a, uint32_t b) const
{
	const Link *of_a = Exact(a), *of_b = Exact(b);
	if (of_b && of_b->high == a)
		return a;
	return of_a && of_a->high == b ? b : 0;
}

uint32_t MatchCache::Proven(uint32_t low, uint32_t *mip) const
{
	std::shared_lock lock(mutex);
	const Link *ours = Exact(own.records, low), *theirs = Exact(imported.records, low);
	const Link *link = ours ? ours : theirs;
	if (!link || own.degenerate.contains(low) || imported.degenerate.contains(low))
		return 0;
	// Where another cache proves something else, the texture is left as it is rather than drawn wrong:
	if (ours && theirs && ours->high != theirs->high) {
		const uint32_t one = OneTexture(ours->high, theirs->high);
		if (!one)
			return 0;
		link = one == ours->high ? ours : theirs;
	}
	if (mip)
		*mip = link->mip;
	return link->high;
}

uint32_t MatchCache::Lookup(uint32_t low, bool look_alikes, const IsTarget &is_target) const
{
	// The target may be known to the Mods only as what it is a lower mip of itself:
	uint32_t proven = Proven(low);
	for (unsigned depth = 0; proven && depth < MAX_DEPTH; depth++) {
		if (is_target(proven))
			return proven;
		proven = Proven(proven);
	}
	if (!look_alikes)
		return 0;

	std::shared_lock lock(mutex);
	auto i = own.records.find(low);
	if (i == own.records.end() || own.degenerate.contains(low) || imported.degenerate.contains(low))
		return 0;
	const Link *best = nullptr;
	float second = 0;
	for (const Link &link : i->second) {
		if (link.exact || !is_target(link.high))
			continue;
		if (best && link.ssim <= best->ssim) {
			second = std::max(second, link.ssim);
			continue;
		}
		if (best)
			second = best->ssim;
		best = &link;
	}
	return best && (!second || best->ssim - second >= CLEAR_MARGIN) ? best->high : 0;
}

bool MatchCache::Linked(uint32_t low) const
{
	std::shared_lock lock(mutex);
	return own.records.contains(low) || imported.records.contains(low);
}

bool MatchCache::Degenerate(uint32_t low) const
{
	std::shared_lock lock(mutex);
	return own.degenerate.contains(low) || imported.degenerate.contains(low);
}

size_t MatchCache::Size() const
{
	std::shared_lock lock(mutex);
	return own.records.size() + imported.records.size();
}

// ------------------------------------------------------ Learning ------------------------------------------------------

bool MatchCache::LearnExact(uint32_t low, uint32_t high, uint32_t mip, bool chain, bool same_data)
{
	if (!low || !high || low == high || own.degenerate.contains(low))
		return false;

	std::vector<Link> &links = own.records[low];
	if (!links.empty() && !links[0].exact)
		links.clear(); // guesses until now
	if (links.empty()) {
		links.push_back({high, mip, true, chain});
		return dirty = true;
	}

	Link &link = links[0];
	const uint32_t one = link.high == high ? high : OneTexture(link.high, high);
	if (one == link.high) {
		// The same proof, or one of a texture between the two. It may still say which mip it is:
		if (link.high != high || link.mip || !mip)
			return false;
		link.mip = mip;
		return dirty = true;
	}
	if (one == high) {
		link = {high, mip, true, chain};
		return dirty = true;
	}
	if (!same_data)
		return false;
	own.records.erase(low);
	own.degenerate.insert(low);
	return dirty = true;
}

bool MatchCache::LearnLookAlike(uint32_t low, const Link &link)
{
	if (!low || !link.high || low == link.high || own.degenerate.contains(low) || imported.degenerate.contains(low) || Exact(low))
		return false;
	std::vector<Link> &links = own.records[low];
	if (std::any_of(links.begin(), links.end(), [&](const Link &l) { return l.high == link.high; }))
		return false;
	links.push_back(link);
	return dirty = true;
}

// Gives a texture the link of the one it fed, and everything that fed it one level further down.
bool MatchCache::Walk(uint32_t low, const Link &link, unsigned depth, std::unordered_map<uint32_t, unsigned> *walked)
{
	if (!low || low == link.high || depth > MAX_DEPTH)
		return false;
	auto [seen, first] = walked->try_emplace(low, depth);
	if (!first && seen->second <= depth)
		return false;
	seen->second = depth;

	bool learned = false;
	const Link *exact = Exact(low);
	if (own.degenerate.contains(low) || (exact && exact->high != link.high))
		return false; // proven to be something else, and so is what is below it
	if (link.exact)
		learned = LearnExact(low, link.high, link.mip, true, false);
	else if (!exact)
		learned = LearnLookAlike(low, link);

	auto below_it = feeders.find(low);
	if (below_it == feeders.end())
		return learned;
	for (const Feeder &feeder : std::vector<Feeder>(below_it->second)) {
		Link next = link;
		next.mip = below(link.mip, feeder.steps);
		next.chain = true;
		learned = Walk(feeder.low, next, depth + 1, walked) || learned;
	}
	return learned;
}

bool MatchCache::AddMip(uint32_t low, uint32_t high, uint32_t mip)
{
	if (!low || !high || low == high)
		return false;
	std::unique_lock lock(mutex);
	bool learned = LearnExact(low, high, mip, false, true);
	if (own.degenerate.contains(low))
		return learned;

	auto fed_by = feeders.find(low);
	if (fed_by != feeders.end()) {
		std::unordered_map<uint32_t, unsigned> walked;
		for (const Feeder &feeder : std::vector<Feeder>(fed_by->second))
			learned = Walk(feeder.low, {high, below(mip, feeder.steps), true, true}, 0, &walked) || learned;
	}
	return learned;
}

bool MatchCache::AddFeed(uint32_t lower, uint32_t big, uint32_t steps, bool big_is_target)
{
	if (!lower || !big || lower == big)
		return false;
	std::unique_lock lock(mutex);
	std::vector<Feeder> &fed = feeders[big];
	if (std::none_of(fed.begin(), fed.end(), [&](const Feeder &f) { return f.low == lower; }))
		fed.push_back({lower, steps});

	Link link = {big, steps, true, true};
	if (!big_is_target) {
		// What big itself is a low of, or else exactly one thing it looks like. If neither is known yet, Walk comes
		// back for this one when it is:
		const Link *known = Exact(big);
		if (!known) {
			auto i = own.records.find(big);
			if (i == own.records.end() || i->second.size() != 1)
				return false;
			known = &i->second[0];
		}
		link = *known;
		link.mip = below(known->mip, steps);
		link.chain = true;
	}
	std::unordered_map<uint32_t, unsigned> walked;
	return Walk(lower, link, 0, &walked);
}

bool MatchCache::AddLookAlike(uint32_t low, uint32_t high, float ssim)
{
	std::unique_lock lock(mutex);
	return LearnLookAlike(low, {high, 0, false, false, 0, ssim});
}

} // namespace Mira
