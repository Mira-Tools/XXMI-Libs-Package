#include "TextureMatches.h"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../globals.h"
#include "../ResourceHash.h"
#include "Display.h"
#include "EngineHooks.h"
#include "MatchCache.h"
#include "TextureFormat.h"
#include "TextureLook.h"

namespace Mira::TextureMatches {

std::atomic<bool> active = false;

namespace {

constexpr wchar_t PROOFS_FILE[] = L"lod_tex_cache.lodcache", LOOKS_FILE[] = L"tex_look.bin"; // wwmi-dx12's names
constexpr uint32_t MIN_PIXELS = 64 * 64; // below that a hash says little about a picture
constexpr unsigned SAVE_FRAMES = 600;
constexpr size_t MAX_WAITING = 256;

bool look_enabled;
std::wstring folder;

bool IsTarget(uint32_t hash)
{
	EnterCriticalSectionPretty(&G->mCriticalSection);
	const bool found = G->mTextureOverrideMap.contains(hash);
	LeaveCriticalSection(&G->mCriticalSection);
	return found;
}

// Something new is known, so textures without a section are asked for once more.
void Learned()
{
	engine_hooks.texture_alias_generation++;
}

MatchCache &Cache()
{
	static MatchCache *cache = new MatchCache; // never destroyed: other threads may still use it at the end
	return *cache;
}

TextureLook &Look()
{
	static TextureLook *look = new TextureLook({
		[](uint32_t hash) { return IsTarget(hash) ? hash : Cache().Proven(hash); },
		[](uint32_t hash) { return Cache().Linked(hash); },
		[](uint32_t hash) { return Cache().Degenerate(hash); },
		[](uint32_t hash, uint32_t target, float ssim) { if (Cache().AddLookAlike(hash, target, ssim)) Learned(); },
		[](const std::string &line) { LogInfo("Texture matches: %s\n", line.c_str()); },
	});
	return *look;
}

// ------------------------------------------------------ Textures ------------------------------------------------------

// Mips that came before the first one, with their hashes. The first one says whether they matter. The textures are only
// compared with: what waits for one that is gone goes when another has its address.
struct Waiting {
	ID3D11Resource *texture;
	uint32_t mip, hash;
	bool copied; // out of a texture with this hash
};
std::mutex waiting_mutex;
std::vector<Waiting> waiting;

void Wait(const Waiting &mip)
{
	std::lock_guard lock(waiting_mutex);
	if (waiting.size() >= MAX_WAITING)
		waiting.erase(waiting.begin(), waiting.begin() + MAX_WAITING / 4);
	waiting.push_back(mip);
}

std::vector<Waiting> TakeWaiting(ID3D11Resource *texture)
{
	std::lock_guard lock(waiting_mutex);
	auto others = std::stable_partition(waiting.begin(), waiting.end(), [&](const Waiting &w) { return w.texture != texture; });
	std::vector<Waiting> taken(others, waiting.end());
	waiting.erase(others, waiting.end());
	return taken;
}

bool IsTexture2D(ID3D11Resource *resource)
{
	D3D11_RESOURCE_DIMENSION dimension;
	resource->GetType(&dimension);
	return dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D;
}

bool IsMaterialTexture(const D3D11_TEXTURE2D_DESC &desc)
{
	return desc.ArraySize == 1 && desc.SampleDesc.Count == 1 && desc.BindFlags == D3D11_BIND_SHADER_RESOURCE
		&& (BlockBytes(desc.Format) || PixelBytes(desc.Format));
}

struct Layout {
	UINT width, height, rows, row_bytes;
	bool telling; // large enough for its hash to mean this picture
};
Layout LayoutOf(const D3D11_TEXTURE2D_DESC &desc, UINT mip)
{
	Layout l;
	l.width = std::max(1u, desc.Width >> mip);
	l.height = std::max(1u, desc.Height >> mip);
	const uint32_t block = BlockBytes(desc.Format);
	l.rows = block ? (l.height + 3) / 4 : l.height;
	l.row_bytes = block ? (l.width + 3) / 4 * block : l.width * PixelBytes(desc.Format);
	l.telling = (uint64_t)l.width * l.height >= MIN_PIXELS;
	return l;
}

// The game creates a texture it will copy into with zeros, all of them alike.
bool IsBlank(const void *data, UINT row_pitch, const Layout &l)
{
	const uint8_t *row = static_cast<const uint8_t*>(data);
	for (UINT y = 0; y < l.rows; y++, row += row_pitch) {
		if (row[0] || memcmp(row, row + 1, l.row_bytes - 1))
			return false;
	}
	return true;
}

// The hash the game's texture would have that has this mip for its first.
uint32_t MipHash(D3D11_TEXTURE2D_DESC desc, UINT mip, const void *data, UINT row_pitch)
{
	desc.Width = std::max(1u, desc.Width >> mip);
	desc.Height = std::max(1u, desc.Height >> mip);
	desc.MipLevels -= mip;
	const D3D11_SUBRESOURCE_DATA initial = {data, row_pitch};
	return CalcTexture2DDescHash(CalcTexture2DDataHash(&desc, &initial), &desc);
}

// The texture the Mods know this one as, and how many mips it is below that.
uint32_t TargetOf(uint32_t hash, uint32_t *mip)
{
	*mip = 0;
	return IsTarget(hash) ? hash : Cache().Proven(hash, mip);
}

void AddMip(uint32_t mip_hash, uint32_t hash, uint32_t target, uint32_t target_mip, UINT mip)
{
	if (mip_hash != hash && mip_hash != target && Cache().AddMip(mip_hash, target, target == hash ? mip : target_mip ? target_mip + mip : 0))
		Learned();
}

// The first mip is there, and with it the texture's hash.
void Identified(ID3D11Resource *texture, uint32_t hash, const D3D11_TEXTURE2D_DESC &desc, const Layout &first, const void *data, UINT row_pitch)
{
	uint32_t target_mip;
	const uint32_t target = TargetOf(hash, &target_mip);

	for (const Waiting &w : TakeWaiting(texture)) {
		if (!w.copied) {
			if (target)
				AddMip(w.hash, hash, target, target_mip, w.mip);
		} else if (Cache().AddFeed(w.hash, hash, w.mip, IsTarget(hash))) {
			Learned();
		}
	}

	if (look_enabled && (target || !Cache().Linked(hash)) && BlockBytes(desc.Format)) {
		if (row_pitch == first.row_bytes) {
			Look().Offer(hash, first.width, first.height, desc.Format, data, (size_t)first.row_bytes * first.rows);
		} else {
			std::vector<uint8_t> tight((size_t)first.row_bytes * first.rows);
			for (UINT y = 0; y < first.rows; y++)
				memcpy(&tight[(size_t)y * first.row_bytes], static_cast<const uint8_t*>(data) + (size_t)y * row_pitch, first.row_bytes);
			Look().Offer(hash, first.width, first.height, desc.Format, tight.data(), tight.size());
		}
	}
}

// Calls change with the runtime's record of a texture, under its lock.
template <typename Change>
void WithInfo(ID3D11Resource *resource, Change change)
{
	EnterCriticalSectionPretty(&G->mResourcesLock);
	auto i = lookup_resource_handle_info(resource);
	if (i != G->mResources.end() && i->second.type == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
		change(i->second);
	LeaveCriticalSection(&G->mResourcesLock);
}

// It is not the picture that was copied into it any more.
void Forget(ID3D11Resource *texture)
{
	WithInfo(texture, [](ResourceHandleInfo &info) {
		if (info.copied_from) {
			info.copied_from = 0;
			info.texture_alias_generation--;
		}
	});
}

uint32_t Alias(const ResourceHandleInfo &info)
{
	if (info.type != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
		return 0;
	// Its picture was copied out of a larger texture on the graphics card, so no data of its own was ever seen:
	if (info.copied_from)
		return IsTarget(info.copied_from) ? info.copied_from : Cache().Lookup(info.copied_from, look_enabled, IsTarget);
	return info.hash_is_of_picture ? Cache().Lookup(info.hash, look_enabled, IsTarget) : 0;
}

// ------------------------------------------------------- Files -------------------------------------------------------

std::wstring Widen(const std::string &text)
{
	std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), wide.data(), (int)wide.size());
	return wide;
}

void LoadFiles(const DisplaySettings &settings)
{
	namespace fs = std::filesystem;

	folder = Display::RuntimeFolder() + (settings.cache.empty() ? L"mira-textures" : Widen(settings.cache));
	if (!settings.cache.empty() && fs::path(Widen(settings.cache)).is_absolute())
		folder = Widen(settings.cache);
	Cache().Load(folder + L"\\" + PROOFS_FILE);

	// What wwmi-dx12 learned and shipped, where it is installed for this game, or the folder given instead. Only read:
	wchar_t executable[MAX_PATH];
	std::vector<fs::path> folders;
	if (!settings.import.empty())
		folders = {Widen(settings.import)};
	else if (GetModuleFileNameW(nullptr, executable, MAX_PATH))
		folders = {fs::path(executable).parent_path() / L"wwmi_dx12\\cache", fs::path(executable).parent_path() / L"wwmi_dx12\\texture_matches"};
	folders.push_back(folder);

	std::vector<std::wstring> references;
	for (const fs::path &from : folders) {
		std::error_code error;
		for (const fs::directory_entry &entry : fs::directory_iterator(from, error)) {
			const std::wstring name = entry.path().filename().wstring(), extension = entry.path().extension().wstring();
			const bool ours = from == fs::path(folder);
			if (!_wcsnicmp(name.c_str(), L"DISABLED", 8))
				continue;
			if (!_wcsicmp(extension.c_str(), L".lodcache") && !(ours && !_wcsicmp(name.c_str(), PROOFS_FILE)))
				LogInfoW(L"Texture matches: %Iu proofs from %ls\n", Cache().Import(entry.path().wstring()), entry.path().c_str());
			else if (!_wcsicmp(extension.c_str(), L".texlook") || (!ours && !_wcsicmp(name.c_str(), LOOKS_FILE)))
				references.push_back(entry.path().wstring());
		}
	}
	if (look_enabled)
		Look().Start(folder + L"\\" + LOOKS_FILE, references);
	LogInfo("Texture matches: %Iu textures known\n", Cache().Size());
}

} // namespace

void OnConfigLoaded(const DisplaySettings &settings)
{
	const bool wanted = settings.mips && !G->mTextureOverrideMap.empty();
	static DisplaySettings loaded;
	static bool files_loaded = false;

	if (look_enabled && !(wanted && settings.look)) {
		Look().Save();
		Look().Stop();
	}
	look_enabled = wanted && settings.look;
	engine_hooks.texture_alias = wanted ? Alias : nullptr;
	active = wanted;
	Learned();

	// What was learned since the last save would be lost by reading the files again, and a reload changes none of them
	if (wanted && (!files_loaded || loaded.cache != settings.cache || loaded.import != settings.import || loaded.look != settings.look)) {
		if (files_loaded)
			Cache().Save();
		LoadFiles(settings);
		loaded = settings;
		files_loaded = true;
	}
}

void OnPresent()
{
	static std::atomic<bool> saving = false;
	if (!active || G->frame_no % SAVE_FRAMES || (!Cache().Dirty() && !look_enabled) || saving.exchange(true))
		return;
	// The files can be large, and a frame is no time to write them
	auto save = [](PTP_CALLBACK_INSTANCE, void*) {
		Cache().Save();
		if (look_enabled)
			Look().Save();
		saving = false;
	};
	if (!TrySubmitThreadpoolCallback(save, nullptr, nullptr))
		saving = false;
}

void OnCreate(ID3D11Texture2D *texture, const D3D11_TEXTURE2D_DESC &desc, const D3D11_SUBRESOURCE_DATA *data)
{
	TakeWaiting(texture);
	if (!data || !data[0].pSysMem || !IsMaterialTexture(desc))
		return;
	const Layout first = LayoutOf(desc, 0);
	if (!first.telling || data[0].SysMemPitch < first.row_bytes || IsBlank(data[0].pSysMem, data[0].SysMemPitch, first))
		return;

	uint32_t hash = 0;
	WithInfo(texture, [&](ResourceHandleInfo &info) {
		info.hash_is_of_picture = true;
		hash = info.hash;
	});
	if (!hash)
		return;

	uint32_t target_mip;
	if (const uint32_t target = TargetOf(hash, &target_mip)) {
		for (UINT mip = 1; mip < desc.MipLevels; mip++) {
			const Layout l = LayoutOf(desc, mip);
			if (!l.telling)
				break;
			if (data[mip].pSysMem && data[mip].SysMemPitch >= l.row_bytes && !IsBlank(data[mip].pSysMem, data[mip].SysMemPitch, l))
				AddMip(MipHash(desc, mip, data[mip].pSysMem, data[mip].SysMemPitch), hash, target, target_mip, mip);
		}
	}
	Identified(texture, hash, desc, first, data[0].pSysMem, data[0].SysMemPitch);
}

void OnUpload(ID3D11Resource *resource, UINT subresource, const void *data, UINT row_pitch, bool whole)
{
	if (!IsTexture2D(resource))
		return;
	if (!whole) {
		if (!subresource)
			Forget(resource);
		return;
	}

	D3D11_TEXTURE2D_DESC desc = {};
	uint32_t hash = 0;
	bool known = false;
	WithInfo(resource, [&](ResourceHandleInfo &info) {
		desc = info.desc2D;
		hash = info.hash;
		known = info.hash_is_of_picture;
	});
	// Created with all mips there are, or with one:
	if (!desc.Width || !IsMaterialTexture(desc) || subresource >= std::max(1u, desc.MipLevels))
		return;
	const Layout l = LayoutOf(desc, subresource);
	if (!data || !l.telling || row_pitch < l.row_bytes)
		return;

	if (!subresource) {
		// The runtime only follows this with track_texture_updates = 1
		const bool telling = G->track_texture_updates == 1 && !IsBlank(data, row_pitch, l);
		WithInfo(resource, [&](ResourceHandleInfo &info) {
			info.hash_is_of_picture = telling;
			info.copied_from = 0;
			info.texture_alias_generation--;
		});
		if (telling)
			Identified(resource, hash, desc, l, data, row_pitch);
		return;
	}

	uint32_t target_mip = 0;
	const uint32_t target = known ? TargetOf(hash, &target_mip) : 0;
	if ((known && !target) || IsBlank(data, row_pitch, l))
		return;
	const uint32_t mip_hash = MipHash(desc, subresource, data, row_pitch);
	if (known) {
		AddMip(mip_hash, hash, target, target_mip, subresource);
		return;
	}
	Wait({resource, subresource, mip_hash, false});
}

void OnCopy(ID3D11Resource *to, UINT to_mip, ID3D11Resource *from, UINT from_mip, bool whole)
{
	// The mips further down go along with one of the first
	if (to == from || (to_mip && from_mip) || !IsTexture2D(to) || !IsTexture2D(from))
		return;
	if (!whole) {
		if (!to_mip)
			Forget(to);
		return;
	}

	D3D11_TEXTURE2D_DESC source = {}, destination = {};
	uint32_t source_hash = 0, source_copied_from = 0, destination_hash = 0;
	bool source_known = false, destination_known = false;
	WithInfo(from, [&](ResourceHandleInfo &info) {
		source = info.desc2D;
		source_hash = info.hash;
		source_known = info.hash_is_of_picture;
		source_copied_from = info.copied_from;
	});
	WithInfo(to, [&](ResourceHandleInfo &info) {
		destination = info.desc2D;
		destination_hash = info.hash;
		destination_known = info.hash_is_of_picture;
	});
	if (!source.Width || !destination.Width || source.Format != destination.Format || !IsMaterialTexture(source) || !IsMaterialTexture(destination)
			|| from_mip >= std::max(1u, source.MipLevels) || to_mip >= std::max(1u, destination.MipLevels))
		return;
	const Layout a = LayoutOf(source, from_mip), b = LayoutOf(destination, to_mip);
	if (a.width != b.width || a.height != b.height || !a.telling)
		return;

	if (to_mip) {
		// A larger one is filled from the smaller it replaces
		if (source_known && !destination_known)
			Wait({to, to_mip, source_hash, true});
		else if (source_known && Cache().AddFeed(source_hash, destination_hash, to_mip, IsTarget(destination_hash)))
			Learned();
		return;
	}

	// The whole picture, or a lower mip of it as the first of a smaller one
	const uint32_t picture = source_known ? source_hash : source_copied_from;
	WithInfo(to, [&](ResourceHandleInfo &info) {
		info.hash_is_of_picture = false;
		info.copied_from = picture;
		info.texture_alias_generation--;
	});
}

} // namespace Mira::TextureMatches
