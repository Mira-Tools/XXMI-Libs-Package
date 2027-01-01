#include "TextureLook.h"

#include <windows.h>
#include <share.h>

#include <algorithm>
#include <cstdio>

namespace Mira {

using namespace texlook;

namespace {

constexpr uint32_t ALGORITHM = 1; // what a signature and a verdict mean
constexpr uint32_t MAGIC = 0x4b4c5854, MAGIC_PLACES = 0x324c5854, MAGIC_MESH = 0x334c5854; // TXLK, TXL2, TXL3
constexpr uint32_t TAG_FREE = 0x464c5854, TAG_PLACED = 0x504c5854, TAG_RETRACTED = 0x524c5854; // TXLF, TXLP, TXLR
constexpr size_t MAX_JOBS = 512;

template <typename T>
bool put(FILE *f, const T &value)
{
	return fwrite(&value, sizeof(value), 1, f) == 1;
}
template <typename T>
bool get(FILE *f, T &value)
{
	return fread(&value, sizeof(value), 1, f) == 1;
}

enum class Group { POWER_OF_TWO, FREE_DEFAULT, FREE_PLACED };

// Textures whose sides are no powers of two compare only at their own size, and are stored apart for it.
Group group_of(const LookSig &s)
{
	if (PowerOfTwo(s.w, s.h))
		return Group::POWER_OF_TWO;
	return s.at == DefaultSpots(s.w, s.h) ? Group::FREE_DEFAULT : Group::FREE_PLACED;
}

std::string text(const char *format, auto... values)
{
	char buffer[256];
	snprintf(buffer, sizeof(buffer), format, values...);
	return buffer;
}

} // namespace

TextureLook::~TextureLook()
{
	Stop();
}

void TextureLook::Start(const std::wstring &file, const std::vector<std::wstring> &references)
{
	Stop();
	std::lock_guard lock(mutex);
	path = file;
	reference_files = references;
	stop = loaded = dirty = false;
	this->references.clear();
	foreign.clear();
	verdicts.clear();
	places.clear();
	mesh_places.clear();
	generation = 1;
}

void TextureLook::Stop()
{
	{
		std::lock_guard lock(mutex);
		stop = true;
		jobs.clear();
	}
	wake.notify_all();
	if (thread.joinable())
		thread.join();
}

// --------------------------------------------------- On the upload ----------------------------------------------------

// A texture with a reference is what the reference is of, also while no Mod names it.
uint32_t TextureLook::TargetOf(uint32_t hash) const
{
	const uint32_t target = host.target_of(hash);
	std::lock_guard lock(mutex);
	return !target && references.contains(hash) ? hash : target;
}

// Holds mutex, as do the next ones.
bool TextureLook::Wants(uint32_t hash, uint32_t width, uint32_t height, uint32_t format, uint32_t target) const
{
	auto verdict = verdicts.find(hash);
	if (target) {
		if (verdict != verdicts.end() && verdict->second.kind == Kind::REFERENCE)
			return false;
		auto reference = references.find(target);
		return reference == references.end() || reference->second->sig.pw * reference->second->sig.ph < CellsOf(width, height);
	}
	if (verdict == verdicts.end() || verdict->second.kind == Kind::REFERENCE)
		return true;
	return verdict->second.kind == Kind::MATCH ? !host.linked(hash) : verdict->second.generation != generation;
}

std::vector<Spot> TextureLook::Spots(uint32_t width, uint32_t height, uint32_t format, uint32_t target) const
{
	std::vector<Spot> spots;
	if (target || PowerOfTwo(width, height))
		return spots; // the default ones
	for (const auto &[other, reference] : references) {
		const LookSig &s = reference->sig;
		if (s.w != width || s.h != height || s.codec != CodecOf(format))
			continue;
		for (const Spot &spot : s.at) {
			if (std::find(spots.begin(), spots.end(), spot) == spots.end())
				spots.push_back(spot);
		}
	}
	return spots;
}

void TextureLook::Offer(uint32_t hash, uint32_t width, uint32_t height, uint32_t format, const void *data, size_t size)
{
	if (!hash || !Eligible(width, height, format) || host.degenerate(hash))
		return;
	const uint32_t target = TargetOf(hash);

	std::vector<Spot> spots;
	{
		std::lock_guard lock(mutex);
		if (stop || jobs.size() >= MAX_JOBS || (loaded && !Wants(hash, width, height, format, target)))
			return;
		spots = Spots(width, height, format, target);
		if (loaded && !target && !PowerOfTwo(width, height) && spots.empty())
			return; // nothing it could be
	}
	TexLookCut cut = TexLookCutOf(static_cast<const uint8_t*>(data), size, width, height, format, spots);
	if (cut.blocks.empty())
		return;

	std::lock_guard lock(mutex);
	jobs.push_back({hash, std::move(cut)});
	if (!thread.joinable())
		thread = std::thread(&TextureLook::Run, this);
	wake.notify_one();
}

// ----------------------------------------------------- The thread -----------------------------------------------------

void TextureLook::Run()
{
	SetThreadDescription(GetCurrentThread(), L"Mira texture look");
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

	bool read;
	{
		std::lock_guard lock(mutex);
		read = !loaded;
		busy = true;
	}
	if (read) {
		Read(path, true);
		for (const std::wstring &file : reference_files)
			Read(file, false);
		std::lock_guard lock(mutex);
		loaded = true;
	}

	for (;;) {
		Job job;
		{
			std::unique_lock lock(mutex);
			busy = false;
			if (jobs.empty())
				idle.notify_all();
			wake.wait(lock, [&] { return stop || !jobs.empty(); });
			if (stop)
				return;
			job = std::move(jobs.front());
			jobs.pop_front();
			busy = true;
		}
		Decide(job);
	}
}

void TextureLook::Settle()
{
	std::unique_lock lock(mutex);
	idle.wait(lock, [&] { return stop || (jobs.empty() && !busy); });
}

bool TextureLook::Keep(uint32_t target, Ref &&reference, bool own)
{
	auto i = references.find(target);
	if (i != references.end() && i->second->sig.pw * i->second->sig.ph >= reference.sig.pw * reference.sig.ph)
		return false;
	references[target] = std::make_shared<const Ref>(std::move(reference));
	if (own)
		foreign.erase(target);
	else
		foreign.insert(target);
	generation++;
	return true;
}

void TextureLook::Decide(const Job &job)
{
	const uint32_t target = TargetOf(job.hash);
	{
		// Anything offered before the files were read:
		std::lock_guard lock(mutex);
		if (!Wants(job.hash, job.cut.w, job.cut.h, job.cut.fmt, target))
			return;
	}
	if (!target) {
		Match(job);
		return;
	}

	Ref reference;
	if (!SigOf(job.cut, DefaultSpots(job.cut.w, job.cut.h), reference.sig))
		return;
	reference.st = ViewOf(reference.sig, reference.sig.pw, reference.sig.ph).st;
	const bool flat = LivePatches(reference.st, reference.sig.nch) < kLiveMin;

	std::lock_guard lock(mutex);
	verdicts[job.hash] = {generation, Kind::REFERENCE};
	dirty = true;
	if (!flat)
		Keep(target, std::move(reference), true);
}

void TextureLook::Match(const Job &job)
{
	struct Candidate {
		LookSig signature;
		LookView view;
	};
	std::deque<Candidate> candidates; // one per set of spots
	auto candidate_at = [&](const texlook::Spots &at) -> const Candidate* {
		for (const Candidate &c : candidates) {
			if (c.signature.at == at)
				return &c;
		}
		Candidate c;
		if (!SigOf(job.cut, at, c.signature))
			return nullptr;
		c.view = ViewOf(c.signature, c.signature.pw, c.signature.ph);
		candidates.push_back(std::move(c));
		return &candidates.back();
	};

	std::vector<std::pair<uint32_t, std::shared_ptr<const Ref>>> against;
	uint32_t at_generation;
	{
		std::lock_guard lock(mutex);
		against.assign(references.begin(), references.end());
		at_generation = generation;
	}

	const bool own_size = !PowerOfTwo(job.cut.w, job.cut.h);
	bool missed = false;
	std::vector<std::pair<uint32_t, float>> found;
	for (const auto &[target, reference] : against) {
		const LookSig &s = reference->sig;
		if (target == job.hash || (own_size && (s.w != job.cut.w || s.h != job.cut.h || s.codec != CodecOf(job.cut.fmt))))
			continue;
		const Candidate *candidate = candidate_at(own_size ? s.at : DefaultSpots(job.cut.w, job.cut.h));
		if (!candidate) {
			missed = true; // a reference added since the blocks were cut
			continue;
		}
		const Score score = Compare(candidate->signature, candidate->view, *reference);
		if (score.match())
			found.emplace_back(target, score.ssim);
	}

	{
		std::lock_guard lock(mutex);
		verdicts[job.hash] = {missed ? 0 : at_generation, found.empty() ? Kind::NO_MATCH : Kind::MATCH};
		dirty = true;
	}
	for (const auto &[target, ssim] : found) {
		host.log(text("%08x %ux%u looks like %08x (ssim %.3f)", job.hash, job.cut.w, job.cut.h, target, ssim));
		host.found(job.hash, target, ssim);
	}
}

// ------------------------------------------------------ The file ------------------------------------------------------

bool TextureLook::ReadReferences(FILE *f, uint32_t count, bool own, bool with_spots)
{
	for (uint32_t i = 0; i < count; i++) {
		uint32_t target;
		Ref r;
		LookSig &s = r.sig;
		if (!get(f, target) || !get(f, s.codec) || !get(f, s.nch) || !get(f, s.w) || !get(f, s.h) || !get(f, s.pw) || !get(f, s.ph)
				|| !s.nch || s.nch > 4 || !s.pw || s.pw > kMaxCells || !s.ph || s.ph > kMaxCells)
			return false;
		s.px.resize((size_t)kPatches * s.pw * s.ph * s.nch);
		if (fread(s.px.data(), 1, s.px.size(), f) != s.px.size())
			return false;
		if (with_spots) {
			for (Spot &spot : s.at) {
				if (!get(f, spot.x) || !get(f, spot.y))
					return false;
			}
			if (PowerOfTwo(s.w, s.h) || !SpotsFit(s.w, s.h, s.at))
				return false;
		} else {
			s.at = DefaultSpots(s.w, s.h);
		}
		r.st = ViewOf(s, s.pw, s.ph).st;

		std::lock_guard lock(mutex);
		if (own)
			references[target] = std::make_shared<const Ref>(std::move(r));
		else
			Keep(target, std::move(r), false);
	}
	return true;
}

void TextureLook::Read(const std::wstring &file, bool own)
{
	FILE *f = file.empty() ? nullptr : _wfsopen(file.c_str(), L"rb", _SH_DENYNO);
	if (!f)
		return;

	size_t before;
	{
		std::lock_guard lock(mutex);
		before = references.size();
	}
	uint32_t magic, algorithm, file_generation, reference_count, verdict_count, count, tag;
	bool ok = get(f, magic) && get(f, algorithm) && get(f, file_generation) && get(f, reference_count) && get(f, verdict_count)
		&& (magic == MAGIC || magic == MAGIC_PLACES || magic == MAGIC_MESH) && algorithm == ALGORITHM
		&& ReadReferences(f, reference_count, own, false);
	for (uint32_t i = 0; ok && i < verdict_count; i++) {
		uint32_t hash;
		Verdict verdict;
		uint8_t kind;
		ok = get(f, hash) && get(f, verdict.generation) && get(f, kind) && kind <= (uint8_t)Kind::REFERENCE;
		verdict.kind = (Kind)kind;
		if (ok && own) {
			std::lock_guard lock(mutex);
			verdicts[hash] = verdict;
		}
	}
	for (Places *list : {&places, &mesh_places}) {
		if (!ok || magic == MAGIC || (list == &mesh_places && magic != MAGIC_MESH))
			break;
		ok = get(f, count);
		for (uint32_t i = 0; ok && i < count; i++) {
			std::pair<uint64_t, uint32_t> place;
			ok = get(f, place.first) && get(f, place.second);
			if (ok && own)
				list->push_back(place);
		}
	}
	if (ok && magic == MAGIC_MESH && get(f, tag) && tag == TAG_FREE) {
		ok = get(f, count) && ReadReferences(f, count, own, false);
		if (ok && get(f, tag) && tag == TAG_PLACED)
			ok = get(f, count) && ReadReferences(f, count, own, true);
		// References that an earlier release shipped and this one found wrong:
		if (ok && !own && get(f, tag) && tag == TAG_RETRACTED && get(f, count)) {
			std::lock_guard lock(mutex);
			for (uint32_t i = 0, target; i < count && get(f, target); i++)
				references.erase(target);
		}
	}
	fclose(f);

	std::lock_guard lock(mutex);
	if (own)
		generation = std::max(generation, file_generation);
	host.log(text("%zu references from %ls%s", references.size() - before, file.c_str(), ok ? "" : ", which ends early"));
}

bool TextureLook::Save()
{
	std::vector<std::pair<uint32_t, std::shared_ptr<const Ref>>> refs;
	std::vector<std::pair<uint32_t, Verdict>> decided;
	uint32_t at_generation;
	{
		std::lock_guard lock(mutex);
		if (!dirty || !loaded || path.empty())
			return false;
		dirty = false;
		for (const auto &reference : references) {
			if (!foreign.contains(reference.first))
				refs.push_back(reference);
		}
		decided.assign(verdicts.begin(), verdicts.end());
		at_generation = generation;
	}

	uint32_t counts[3] = {};
	for (const auto &[target, reference] : refs)
		counts[(int)group_of(reference->sig)]++;

	CreateDirectoryW(path.substr(0, path.find_last_of(L"\\/")).c_str(), nullptr);
	const std::wstring temporary = path + L".tmp";
	FILE *f = _wfsopen(temporary.c_str(), L"wb", _SH_DENYNO);
	if (!f)
		return false;
	auto write_references = [&](Group group) {
		bool ok = true;
		for (const auto &[target, reference] : refs) {
			const LookSig &s = reference->sig;
			if (group_of(s) != group)
				continue;
			ok = ok && put(f, target) && put(f, s.codec) && put(f, s.nch) && put(f, s.w) && put(f, s.h) && put(f, s.pw) && put(f, s.ph)
				&& fwrite(s.px.data(), 1, s.px.size(), f) == s.px.size();
			for (const Spot &spot : s.at) {
				if (group == Group::FREE_PLACED)
					ok = ok && put(f, spot.x) && put(f, spot.y);
			}
		}
		return ok;
	};
	bool ok = put(f, MAGIC_MESH) && put(f, ALGORITHM) && put(f, at_generation) && put(f, counts[0]) && put(f, (uint32_t)decided.size())
		&& write_references(Group::POWER_OF_TWO);
	for (const auto &[hash, verdict] : decided)
		ok = ok && put(f, hash) && put(f, verdict.generation) && put(f, (uint8_t)verdict.kind);
	for (const Places *list : {&places, &mesh_places}) {
		ok = ok && put(f, (uint32_t)list->size());
		for (const auto &[place, target] : *list)
			ok = ok && put(f, place) && put(f, target);
	}
	ok = ok && put(f, TAG_FREE) && put(f, counts[1]) && write_references(Group::FREE_DEFAULT);
	ok = ok && put(f, TAG_PLACED) && put(f, counts[2]) && write_references(Group::FREE_PLACED);
	ok = !fclose(f) && ok;
	return ok && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

} // namespace Mira
