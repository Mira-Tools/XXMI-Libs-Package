#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "TextureSignature.h"

// Recognising a texture by its picture, for what no proof reaches: the UHD resources and textures a game update encoded
// again. The search, its limits and the tex_look.bin and .texlook files are those of textures/tex_look_index.cpp of
// lekarsenten/wwmi-dx12 (GPL-3.0); what is not taken over is matching by the place a texture is drawn at.
//
// Everything but cutting a few blocks out of an upload happens on a thread of its own, started with the first texture.

namespace Mira {

class TextureLook {
public:
	struct Host {
		// The target a texture is or is proven to be a lower mip of, 0 for one the Mods do not know:
		std::function<uint32_t(uint32_t hash)> target_of;
		std::function<bool(uint32_t hash)> linked, degenerate;
		std::function<void(uint32_t hash, uint32_t target, float ssim)> found;
		std::function<void(const std::string &line)> log;
	};

	explicit TextureLook(Host host) : host(std::move(host)) {}
	~TextureLook();

	// Reads file, which later saves go to, and the references of the others, once the thread runs.
	void Start(const std::wstring &file, const std::vector<std::wstring> &references);
	void Stop();

	// A texture's first mip as it is uploaded, rows of blocks without gaps:
	void Offer(uint32_t hash, uint32_t width, uint32_t height, uint32_t format, const void *data, size_t size);

	// For tests: waits until everything offered is decided.
	void Settle();
	// Writes the file if anything is new.
	bool Save();

private:
	enum class Kind : uint8_t { NO_MATCH = 0, MATCH = 1, REFERENCE = 2 };
	struct Verdict {
		uint32_t generation = 0; // of the references it was decided against, 0: decided again when seen again
		Kind kind = Kind::NO_MATCH;
	};
	struct Job {
		uint32_t hash;
		TexLookCut cut;
	};
	// Written back as they were read, as this program does not use them:
	using Places = std::vector<std::pair<uint64_t, uint32_t>>;

	uint32_t TargetOf(uint32_t hash) const;
	void Run();
	void Read(const std::wstring &file, bool own);
	bool ReadReferences(FILE *f, uint32_t count, bool own, bool with_spots);
	bool Keep(uint32_t target, texlook::Ref &&reference, bool own);
	bool Wants(uint32_t hash, uint32_t width, uint32_t height, uint32_t format, uint32_t target) const;
	std::vector<texlook::Spot> Spots(uint32_t width, uint32_t height, uint32_t format, uint32_t target) const;
	void Decide(const Job &job);
	void Match(const Job &job);

	Host host;
	std::wstring path;
	std::vector<std::wstring> reference_files;

	mutable std::mutex mutex; // everything below
	std::condition_variable wake, idle;
	std::deque<Job> jobs;
	bool stop = false, busy = false, loaded = false;
	std::thread thread;
	// A reference is never changed, so comparing needs no lock:
	std::unordered_map<uint32_t, std::shared_ptr<const texlook::Ref>> references;
	std::unordered_set<uint32_t> foreign; // of them, those from another file, which are not written into ours
	std::unordered_map<uint32_t, Verdict> verdicts;
	Places places, mesh_places;
	uint32_t generation = 1;
	bool dirty = false;
};

} // namespace Mira
