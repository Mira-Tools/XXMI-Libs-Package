#include "TextureMemory.h"
#include "SettingsFiles.h"
#include "TextureMips.h"

#include "DDSTextureLoader.h"
#include "WICTextureLoader.h"
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "log.h"

using Microsoft::WRL::ComPtr;

namespace Mira {

namespace {

constexpr uint64_t kMiB = 1ull << 20;
constexpr uint64_t kSampleMs = 250;
// Unused for this long before a texture is reduced, and before it is released:
constexpr uint64_t kIdleMs = 5000, kReleaseMs = 20000;
// Short for this long before a texture on screen is reduced, and unused for
// this long to count as off screen. In between, it is not known yet:
constexpr uint64_t kShownMs = 3000, kOffScreenMs = 1000, kOnScreenMs = 250;
// After a pass, for the card to give back what it freed, and after one that
// found nothing to do:
constexpr uint64_t kSettleMs = 1000, kQuietMs = 5000;
// Released textures of up to 16 MiB stay with the driver for the next one of
// their size. This much of that is taken from it, and not more often:
constexpr uint64_t kTrimBytes = 64 * kMiB, kTrimMs = 60000;
constexpr uint64_t kLogMs = 10000;
constexpr uint64_t kMaxInFlight = 256 * kMiB;
constexpr UINT kMaxDown = 4;
constexpr UINT kMinSide = 128, kMinShownSide = 512;
// What a draw waits for when a released texture is used again. The rest of
// it follows from the other thread:
constexpr UINT kQuickSide = 1024;
constexpr double kStepBudgetMs = 1.0;
// What levels made on the card are limited to. Smaller textures are often read
// like a table, where the texels next to each other are not a picture, and one
// that the encoder gets wrong by more than this is left as it is:
constexpr UINT kMinMadeSide = 256;
constexpr double kMinDecibels = 30;
// The texels a frame reads for that, about 0.1 ms of a fast card and 2 ms of a
// slow one. New textures wait for the old ones to go beyond this many bytes:
constexpr uint64_t kMakeTexels = 4 << 20, kMakeBytes = 64 * kMiB;
constexpr size_t kMaxChains = 32;

constexpr GUID kOriginalGuid = { 0x5f0c3a1e, 0x7d42, 0x4b9a, { 0x8e, 0x31, 0x6c, 0x2f, 0x90, 0x4d, 0xa7, 0x15 } };
constexpr GUID kCountedGuid = { 0x5f0c3a1f, 0x7d42, 0x4b9a, { 0x8e, 0x31, 0x6c, 0x2f, 0x90, 0x4d, 0xa7, 0x15 } };

struct Counters {
	std::atomic<uint64_t> texture_bytes{ 0 }, buffer_bytes{ 0 }, budget{ 0 }, used{ 0 };
	std::atomic<unsigned> textures{ 0 }, smaller{ 0 }, out{ 0 };
	std::atomic<unsigned> reduced{ 0 }, released{ 0 }, restored{ 0 }, loaded_later{ 0 };
	std::atomic<unsigned> shrunk{ 0 }, chained{ 0 }, refused{ 0 };
	std::atomic<uint64_t> shrunk_bytes{ 0 }, chained_bytes{ 0 };
	std::atomic<float> longest_restore_ms{ 0 }, longest_background_ms{ 0 };
} counters;

// Private data of a counted resource, which D3D11 releases along with it, so
// the count drops without the places that release it. As the DX12 add-on's
// VramLedger does.
class Counted final : public IUnknown {
public:
	Counted(std::atomic<uint64_t> &counter, uint64_t bytes) : counter(counter), bytes(bytes) { counter += bytes; }

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
	{
		if (riid != __uuidof(IUnknown)) {
			*out = nullptr;
			return E_NOINTERFACE;
		}
		*out = static_cast<IUnknown*>(this);
		AddRef();
		return S_OK;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG left = --references;
		if (!left)
			delete this;
		return left;
	}

private:
	~Counted() { counter -= bytes; }
	std::atomic<uint64_t> &counter;
	uint64_t bytes;
	std::atomic<ULONG> references{ 1 };
};

void Count(ID3D11Resource *resource, std::atomic<uint64_t> &counter, uint64_t bytes)
{
	Counted *counted = new Counted(counter, bytes);
	resource->SetPrivateDataInterface(kCountedGuid, counted);
	counted->Release();
}

double MsSince(const LARGE_INTEGER &start)
{
	LARGE_INTEGER now, frequency;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&frequency);
	return (now.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart;
}

void Longest(std::atomic<float> &longest, double ms)
{
	if (ms > longest)
		longest = (float)ms;
}

#pragma region Formats

UINT BlockBytes(DXGI_FORMAT format)
{
	switch (format) {
	case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
	case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM:
		return 8;
	case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
	case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
	case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM:
	case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC6H_SF16:
	case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
		return 16;
	default:
		return 0;
	}
}

// The formats a shader samples with filtering. An integer or a typeless one
// is read some other way, and is left alone:
UINT TexelBytes(DXGI_FORMAT format)
{
	switch (format) {
	case DXGI_FORMAT_R32G32B32A32_FLOAT:
		return 16;
	case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_SNORM:
		return 8;
	case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_SNORM:
	case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
	case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
	case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R11G11B10_FLOAT:
	case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R16G16_UNORM: case DXGI_FORMAT_R16G16_SNORM:
		return 4;
	case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R8G8_SNORM: case DXGI_FORMAT_R16_FLOAT:
	case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_SNORM:
	case DXGI_FORMAT_B5G6R5_UNORM: case DXGI_FORMAT_B5G5R5A1_UNORM: case DXGI_FORMAT_B4G4R4A4_UNORM:
		return 2;
	case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_SNORM: case DXGI_FORMAT_A8_UNORM:
		return 1;
	default:
		return 0;
	}
}

bool Sampled(DXGI_FORMAT format)
{
	return BlockBytes(format) || TexelBytes(format);
}

uint64_t TextureBytes(DXGI_FORMAT format, UINT width, UINT height, UINT mips, UINT array)
{
	const uint64_t block = BlockBytes(format), texel = TexelBytes(format);
	uint64_t sum = 0;

	for (UINT level = 0; level < mips; level++) {
		const uint64_t w = std::max(width >> level, 1u), h = std::max(height >> level, 1u);
		sum += block ? (w + 3) / 4 * ((h + 3) / 4) * block : w * h * texel;
	}
	// The card hands out 64K pages:
	return (sum * array + 0xffff) & ~0xffffull;
}

// Whether a stored level can be the largest one of a texture of its own. A
// compressed one needs whole blocks, and the rest are held to the same:
bool CanBeTop(UINT width, UINT height, UINT level)
{
	width >>= level;
	height >>= level;
	return width >= 4 && height >= 4 && !(width % 4) && !(height % 4);
}

// The largest stored level within a limit, or 0 to keep them all when that
// one cannot be the largest:
UINT LevelWithin(UINT width, UINT height, UINT mips, UINT limit)
{
	for (UINT level = 0; level < mips; level++) {
		if (std::max(width, height) >> level <= limit)
			return CanBeTop(width, height, level) ? level : 0;
	}
	return 0;
}

struct DdsInfo {
	UINT width = 0, height = 0, mips = 0;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; // Only when the file names one
	bool plain = false; // Not a cube map, an array or a volume
};

bool ReadDds(const uint8_t *data, size_t size, DdsInfo *info)
{
	auto field = [data](size_t offset) { uint32_t value; memcpy(&value, data + offset, sizeof(value)); return value; };

	if (size < 128 || memcmp(data, "DDS ", 4) || field(4) != 124)
		return false;
	info->height = field(12);
	info->width = field(16);
	info->mips = std::max(field(28), 1u);
	if ((field(80) & 0x4) && field(84) == MAKEFOURCC('D', 'X', '1', '0')) {
		if (size < 148)
			return false;
		info->format = (DXGI_FORMAT)field(128);
		info->plain = field(132) == D3D11_RESOURCE_DIMENSION_TEXTURE2D && !(field(136) & 0x4) && field(140) <= 1;
	} else {
		info->plain = !(field(8) & 0x800000) && !(field(112) & 0x200200);
	}
	return info->width && info->height && info->mips <= 16;
}

// The size DirectXTK takes for a limit: that of the first stored level within
// it, or 0 for the whole file:
size_t SizeWithin(UINT limit, const uint8_t *data, size_t size)
{
	DdsInfo info;

	if (!limit || !ReadDds(data, size, &info) || !info.plain || (info.format != DXGI_FORMAT_UNKNOWN && !Sampled(info.format)))
		return 0;
	const UINT level = LevelWithin(info.width, info.height, info.mips, limit);
	return level ? std::max(info.width, info.height) >> level : 0;
}

HRESULT CreateTexture(ID3D11Device *device, const TextureFile &file, const uint8_t *data, size_t size, size_t limit, ID3D11Resource **resource)
{
	if (file.dds)
		return DirectX::CreateDDSTextureFromMemoryEx(device, data, size, limit, D3D11_USAGE_DEFAULT, file.bind_flags, 0,
				file.misc_flags, (DirectX::DDS_LOADER_FLAGS)file.load_flags, resource, nullptr, nullptr);
	return DirectX::CreateWICTextureFromMemoryEx(device, data, size, 0, D3D11_USAGE_DEFAULT, file.bind_flags, 0,
			file.misc_flags, (DirectX::WIC_LOADER_FLAGS)file.load_flags, resource, nullptr);
}

#pragma endregion Formats

#pragma region Files

bool SameContents(const FileIdentity &a, const FileIdentity &b)
{
	return a.volume == b.volume && a.index == b.index && a.size == b.size && a.last_write == b.last_write;
}

// A mapped file that may have been renamed since it was last read, along with
// the folders above it: a Mod that was just turned off is still in use until
// the config is reloaded.
class FileView {
	static constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

public:
	~FileView()
	{
		if (data)
			UnmapViewOfFile(data);
		if (mapping)
			CloseHandle(mapping);
		if (handle != INVALID_HANDLE_VALUE)
			CloseHandle(handle);
	}

	// With an identity, only the file that has it will do:
	bool Open(const std::wstring &path, const FileIdentity *wanted)
	{
		handle = CreateFileW(path.c_str(), GENERIC_READ, kShareAll, nullptr,
				OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		if (handle != INVALID_HANDLE_VALUE)
			identified = GetFileIdentity(handle, &identity);
		if (wanted && !(identified && SameContents(identity, *wanted))) {
			OpenById(path, *wanted);
			if (!(identified && SameContents(identity, *wanted)))
				return false;
		}
		if (handle == INVALID_HANDLE_VALUE)
			return false;

		LARGE_INTEGER length;
		if (!GetFileSizeEx(handle, &length) || length.QuadPart <= 0)
			return false;
		mapping = CreateFileMappingW(handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
		if (mapping)
			data = (const uint8_t*)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
		size = (size_t)length.QuadPart;
		return data != nullptr;
	}

	// Asks for the whole file at once. Windows 8 and later:
	void Prefetch() const
	{
		static const auto prefetch = (decltype(&PrefetchVirtualMemory))
			GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "PrefetchVirtualMemory");
		WIN32_MEMORY_RANGE_ENTRY range{ (void*)data, size };

		if (prefetch)
			prefetch(GetCurrentProcess(), 1, &range, 0);
	}

	// Waits for the disk here rather than inside D3D11:
	void Read() const
	{
		volatile uint8_t sink;

		for (size_t offset = 0; offset < size; offset += 4096)
			sink = data[offset];
		(void)sink;
	}

	const uint8_t *data = nullptr;
	size_t size = 0;
	FileIdentity identity;
	bool identified = false;

private:
	void OpenById(const std::wstring &path, const FileIdentity &wanted)
	{
		wchar_t volume[MAX_PATH];
		FILE_ID_DESCRIPTOR id{ sizeof(id), FileIdType };

		if (handle != INVALID_HANDLE_VALUE)
			CloseHandle(handle);
		handle = INVALID_HANDLE_VALUE;
		identified = false;
		if (!GetVolumePathNameW(path.c_str(), volume, MAX_PATH))
			return;
		HANDLE root = CreateFileW(volume, 0, kShareAll, nullptr,
				OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
		if (root == INVALID_HANDLE_VALUE)
			return;
		id.FileId.QuadPart = wanted.index;
		handle = OpenFileById(root, &id, GENERIC_READ, kShareAll, nullptr, FILE_FLAG_SEQUENTIAL_SCAN);
		CloseHandle(root);
		if (handle != INVALID_HANDLE_VALUE)
			identified = GetFileIdentity(handle, &identity);
	}

	HANDLE handle = INVALID_HANDLE_VALUE;
	HANDLE mapping = nullptr;
};

#pragma endregion Files

// A texture to read and create. Runs on the other thread, or right away when
// a draw cannot do without:
struct Job {
	std::weak_ptr<FileTexture> texture;
	unsigned serial = 0;
	TextureFile file;
	ComPtr<ID3D11Device> device;
	FileIdentity identity;
	bool identified = false;
	// Not created before. Its size is not known yet, and an identical file
	// may already have been loaded:
	bool first = false;
	bool share = false;
	SharedResourceKey key;
	// The size limit, and the stored level it stands for once that is known:
	size_t limit = 0;
	UINT level = 0;
	uint64_t bytes = 0;
	LARGE_INTEGER requested{};
	// Only creates a texture like this, for the Making with that ticket:
	D3D11_TEXTURE2D_DESC empty{};
	unsigned ticket = 0;
};

struct Result {
	std::weak_ptr<FileTexture> texture;
	unsigned serial = 0, ticket = 0;
	ComPtr<ID3D11Resource> resource;
	// The texture an identical file was loaded into, if it is one of ours:
	std::shared_ptr<FileTexture> same;
	std::weak_ptr<FileTexture> same_loading;
	bool shared = false;
	SharedResourceKey key;
	FileIdentity identity;
	bool identified = false;
	uint64_t file_size = 0;
	DdsInfo info;
	UINT level = 0;
	uint64_t bytes = 0;
	LARGE_INTEGER requested{};
	HRESULT hr = S_OK;
	double ms = 0;
};

struct Settings {
	bool budget = true;
	unsigned game_share = 50;
	// In MiB, 0 for what Windows allows:
	unsigned card_limit = 0;
	UINT max_size = 0;
	bool mips = false;
	bool background_load = false;
	bool log = true;
};

struct Reading {
	uint64_t budget = 0, used = 0;
};

enum class StepKind { Limit, Reduce, Release, ReduceShown, Chain, Unchain };

struct Step {
	std::weak_ptr<FileTexture> texture;
	StepKind kind;
	// Skipped if it was used more recently than this:
	uint64_t unused = 0;
};

// Levels the file does not have, made on the card over some frames. Until they
// are there the texture stays what it is:
struct Making {
	std::weak_ptr<FileTexture> texture;
	StepKind kind; // Reduce, ReduceShown or Chain
	uint64_t unused = 0; // As of a step
	// Of the texture with them, and what it takes less than the one before:
	uint64_t bytes = 0, frees = 0;
	// The other thread creates the new texture, which can take the driver some
	// milliseconds. Once it is there, next to the old one, it has `started`:
	unsigned ticket = 0;
	bool started = false, running = false;
	TextureMips::Job job;
};

bool ReadMemory(ID3D11Device *device, Reading *reading);
void TrimMemory(ID3D11Device *device);

struct State {
	bool active = false;
	std::wstring path;
	Settings settings;
	uint64_t now = 0;
	uint64_t next_id = 1;
	std::vector<FileTexture*> all;
	// Some texture is or was smaller than its file:
	bool altered = false;

	// The card. More in use than `high` is short, until it is below `low`:
	bool (*read_memory)(ID3D11Device*, Reading*) = ReadMemory;
	void (*trim_memory)(ID3D11Device*) = TrimMemory;
	uint64_t (*clock)() = GetTickCount64;
	bool known = false, tight = false;
	Reading memory;
	uint64_t high = 0, low = 0, tight_since = 0, next_sample = 0, quiet_until = 0;
	std::deque<Step> steps;
	uint64_t goal = 0, freed = 0;
	bool planned = false;
	// What should be in use once the last pass shows:
	uint64_t expected = 0, next_trim = 0;

	TextureMips mips;
	std::deque<Making> making;
	// Those that are made to free memory, and what is counted on the card now
	// but will be gone once they are there:
	unsigned freeing = 0;
	uint64_t going = 0;
	unsigned last_ticket = 0;

	// Textures in use below the size they should have, and what they lacked
	// room for:
	std::vector<std::weak_ptr<FileTexture>> wanted;
	uint64_t ask = 0;

	std::mutex lock;
	std::condition_variable wake;
	std::deque<Job> jobs;
	std::vector<Result> results;
	bool thread = false;
	unsigned outstanding = 0;
	uint64_t in_flight = 0;

	uint64_t next_log = 0;
	unsigned logged[6] = {};
};

// Never destroyed: textures are released, and the thread may still run, while
// the process exits.
State &s = *new State;

// D3D11 predicates copies too, and the game may have left a predicate set:
class Unpredicated {
public:
	explicit Unpredicated(ID3D11DeviceContext *context) : context(context)
	{
		context->GetPredication(&predicate, &value);
		if (predicate)
			context->SetPredication(nullptr, FALSE);
	}
	~Unpredicated()
	{
		if (predicate)
			context->SetPredication(predicate.Get(), value);
	}

private:
	ID3D11DeviceContext *context;
	ComPtr<ID3D11Predicate> predicate;
	BOOL value = FALSE;
};

} // namespace

#pragma region FileTexture

// One texture created from a file, whichever custom resources use it.
class FileTexture : public std::enable_shared_from_this<FileTexture> {
public:
	FileTexture(const TextureFile &file, ID3D11Device *device) :
		file(file), device(device), id(s.next_id++), last_use(s.now), index(s.all.size())
	{
		s.all.push_back(this);
		counters.textures++;
	}

	~FileTexture()
	{
		s.all.back()->index = index;
		s.all[index] = s.all.back();
		s.all.pop_back();
		counters.textures--;
		Tally(-1);
		if (view)
			view->Release();
		if (current)
			current->Release();
	}

	uint64_t Bytes(UINT at, bool with_made) const { return TextureBytes(format, width >> at, height >> at, (with_made ? full : mips) - at, array); }
	// As its file brings it back, or would be with the levels made:
	uint64_t BytesAt(UINT at) const { return Bytes(at, at > 0); }
	uint64_t BytesNow() const { return current ? Bytes(level, made) : 0; }
	// Whether there are levels to make before it can go down:
	bool Unmade() const { return full > mips && !made; }
	UINT SideAt(UINT at) const { return std::max(width, height) >> at; }
	// The level it should have while in use:
	UINT Floor() const { return whole || !deepest || !s.settings.max_size ? 0 : LevelWithin(width, height, mips, s.settings.max_size); }

	// Keeps `behind`, the one thing Use() looks at, in step with the rest:
	void Refresh() { behind = !lost && (!current || level > Floor() || (made && whole)); }

	// Takes over the reference, and hands the resource to everything that
	// holds the previous one:
	void SetCurrent(ID3D11Resource *resource, UINT to, bool with_made = false)
	{
		Tally(-1);
		for (TextureHolder *holder : holders)
			Replace(holder->resource, resource);
		if (shared)
			UpdateSharedFileResource(file_size, this, resource);
		if (view)
			view->Release();
		view = nullptr;
		if (current)
			current->Release();
		current = resource;
		level = to;
		made = with_made;
		Tally(1);
		Refresh();
	}

	// What the texture was created as. False for one better left alone:
	bool Describe(ID3D11Resource *resource, const DdsInfo *info, UINT at)
	{
		D3D11_RESOURCE_DIMENSION dimension;
		D3D11_TEXTURE2D_DESC desc;

		resource->GetType(&dimension);
		if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
			return false;
		static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
		cube = desc.ArraySize == 6 && (desc.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE);
		if (desc.SampleDesc.Count != 1 || (desc.ArraySize != 1 && !cube) || desc.Usage != D3D11_USAGE_DEFAULT
				|| desc.CPUAccessFlags || desc.BindFlags != D3D11_BIND_SHADER_RESOURCE
				|| (desc.MiscFlags & ~D3D11_RESOURCE_MISC_TEXTURECUBE) || !Sampled(desc.Format))
			return false;

		width = desc.Width;
		height = desc.Height;
		mips = desc.MipLevels;
		array = desc.ArraySize;
		format = desc.Format;
		stored = 0;
		if (info && info->plain && !cube && desc.Width == std::max(info->width >> at, 1u)
				&& desc.Height == std::max(info->height >> at, 1u) && desc.MipLevels == info->mips - at) {
			width = info->width;
			height = info->height;
			mips = info->mips;
			stored = std::max(Deepest(mips), at);
		}
		full = mips;
		if (mips == 1 && !cube && std::min(width, height) >= kMinMadeSide)
			full = TextureMips::Levels(device, format, width, height);
		deepest = full > mips ? Deepest(full) : stored;
		Mark(resource);
		return true;
	}

	// The furthest of so many levels that may become the largest one:
	UINT Deepest(UINT levels) const
	{
		UINT down = 0;
		while (down < kMaxDown && down + 1 < levels && CanBeTop(width, height, down + 1) && SideAt(down + 1) >= kMinSide)
			down++;
		return down;
	}

	// Levels cannot be made, or not well enough:
	void Refuse()
	{
		full = mips;
		deepest = stored;
		counters.refused++;
	}

	// The size and identity the resource stands for, for whoever holds it:
	void Mark(ID3D11Resource *resource)
	{
		const OriginalData original{ id, width, height, mips };
		D3D11_TEXTURE2D_DESC desc;

		resource->SetPrivateData(kOriginalGuid, sizeof(original), &original);
		static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
		Count(resource, counters.texture_bytes, TextureBytes(desc.Format, desc.Width, desc.Height, desc.MipLevels, desc.ArraySize));
	}

	Job MakeJob(UINT to)
	{
		Job job;
		job.texture = weak_from_this();
		job.serial = ++serial;
		job.file = file;
		job.device = device;
		job.identity = identity;
		job.identified = identified;
		job.first = first;
		job.share = first && share;
		job.key = key;
		job.level = to;
		job.limit = first ? (whole ? 0 : s.settings.max_size) : to ? SideAt(to) : 0;
		job.bytes = first ? 0 : BytesAt(to);
		QueryPerformanceCounter(&job.requested);
		return job;
	}

	bool Load(UINT to);
	bool LoadQuick();
	void LoadBehind(UINT to);
	bool Finish(Result &result);
	void CatchUp(TextureUse use);
	bool CreateView();
	bool Reduce(ID3D11DeviceContext *context, UINT to);
	bool Unchain(ID3D11DeviceContext *context);
	bool Evict(ID3D11DeviceContext *context);
	bool Unchanged() const;
	void PinFull();

	struct OriginalData { uint64_t id; UINT width, height, mips; };

	const TextureFile file;
	ID3D11Device *const device;
	const uint64_t id;
	FileIdentity identity;
	bool identified = false;
	uint64_t file_size = 0;
	// As created from the whole file:
	UINT width = 0, height = 0, mips = 0, array = 1;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	bool cube = false;
	// The furthest level that may be the largest one, 0 to keep them all, and
	// the furthest that is in the file:
	UINT deepest = 0, stored = 0;
	// How many levels there are with those that can be made on the card. Only
	// for a file with one:
	UINT full = 0;

	// The resource now, without the levels before `level`. None while the
	// texture is out, or not loaded yet:
	ID3D11Resource *current = nullptr;
	ID3D11ShaderResourceView *view = nullptr;
	// Its contents in system memory while it is out, if they cannot come
	// from the file as quickly:
	ComPtr<ID3D11Texture2D> parked;
	UINT level = 0;
	bool behind = false;
	bool made = false; // It has the levels that are not in the file
	bool making = false; // They are in s.making
	bool whole = false;
	bool pinned = false;
	// Its file can no longer be read. Whatever is on the card stays:
	bool lost = false;
	bool wanted = false;
	bool loading = false;
	// Not created before, with what it takes to share it once it is:
	bool first = false, share = false, shared = false;
	SharedResourceKey key;
	unsigned serial = 0;
	uint64_t last_use;
	std::vector<TextureHolder*> holders;
	size_t index;

private:
	friend class TextureHolder;

	static void Replace(ID3D11Resource **pointer, ID3D11Resource *resource)
	{
		if (resource)
			resource->AddRef();
		if (*pointer)
			(*pointer)->Release();
		*pointer = resource;
	}

	void Tally(int by)
	{
		if (first)
			return;
		if (!current)
			counters.out += by;
		else if (level > 0)
			counters.smaller += by;
	}

	void MoveTo(const std::shared_ptr<FileTexture> &other)
	{
		while (!holders.empty()) {
			TextureHolder *holder = holders.back();
			holder->Set(other);
			Replace(holder->resource, other->current);
		}
		other->last_use = std::max(other->last_use, last_use);
	}
};

#pragma endregion FileTexture

#pragma region TextureHolder

void TextureHolder::Set(std::shared_ptr<FileTexture> to)
{
	if (to == texture)
		return;
	Reset();
	if (!to)
		return;
	texture = std::move(to);
	index = texture->holders.size();
	texture->holders.push_back(this);
}

void TextureHolder::Set(FileTexture *to)
{
	if (to != texture.get())
		Set(to ? to->shared_from_this() : nullptr);
}

void TextureHolder::Reset()
{
	if (!texture)
		return;
	std::vector<TextureHolder*> &holders = texture->holders;
	holders.back()->index = index;
	holders[index] = holders.back();
	holders.pop_back();
	texture.reset();
}

#pragma endregion TextureHolder

#pragma region Loading

namespace {

// Textures the thread has created whose results have not been taken yet:
struct Recent {
	SharedResourceKey key;
	std::wstring path;
	std::weak_ptr<FileTexture> texture;
};

void Run(const Job &job, Result &result, std::vector<Recent> *recent)
{
	std::optional<FileView> opened(std::in_place);

	result.texture = job.texture;
	result.serial = job.serial;
	result.ticket = job.ticket;
	result.level = job.level;
	result.bytes = job.bytes;
	result.requested = job.requested;
	result.hr = E_FAIL;
	if (job.ticket) {
		ID3D11Texture2D *texture = nullptr;
		result.hr = job.device->CreateTexture2D(&job.empty, nullptr, &texture);
		result.resource.Attach(texture);
		return;
	}

	// A file saved again since has another identity, and will do if it still
	// holds a texture of the same size:
	if (!opened->Open(job.file.path, job.identified ? &job.identity : nullptr)) {
		opened.emplace();
		if (!job.identified || !opened->Open(job.file.path, nullptr)) {
			result.hr = HRESULT_FROM_WIN32(GetLastError());
			return;
		}
	}
	const FileView &view = *opened;
	view.Prefetch();
	if (recent)
		view.Read();
	result.identity = view.identity;
	result.identified = view.identified;
	result.file_size = view.size;

	size_t limit = job.limit;
	if (job.first) {
		if (job.share) {
			result.key = job.key;
			ID3D11Resource *found = FindSharedFileResource(result.key, view.data, view.size, &job.file.path,
					view.identified ? &view.identity : nullptr, &result.same);
			result.resource.Attach(found);
			result.shared = found || result.same;
			if (result.shared) {
				result.hr = S_OK;
				return;
			}
			for (size_t i = 0; recent && i < recent->size(); i++) {
				const Recent &other = (*recent)[i];
				FileView contents;
				if (!(other.key == result.key) || other.texture.expired() || !contents.Open(other.path, nullptr)
						|| contents.size != view.size || memcmp(contents.data, view.data, view.size))
					continue;
				result.same_loading = other.texture;
				result.hr = S_OK;
				return;
			}
		}
		if (job.file.dds)
			ReadDds(view.data, view.size, &result.info);
		limit = SizeWithin((UINT)limit, view.data, view.size);
		for (result.level = 0; limit && std::max(result.info.width, result.info.height) >> result.level > limit; )
			result.level++;
	}

	// WIC is COM, and the thread that renders has it set up already:
	if (recent && !job.file.dds) {
		static thread_local HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		(void)com;
	}
	result.hr = CreateTexture(job.device.Get(), job.file, view.data, view.size, limit, &result.resource);
	if (SUCCEEDED(result.hr) && job.first && recent && job.share)
		recent->push_back({ result.key, job.file.path, job.texture });
}

void Work()
{
	std::vector<Recent> recent;

	for (;;) {
		Job job;
		{
			std::unique_lock lock(s.lock);
			s.wake.wait(lock, [] { return !s.jobs.empty(); });
			job = std::move(s.jobs.front());
			s.jobs.pop_front();
			// The rest have been taken, and are found the usual way:
			if (s.results.empty())
				recent.clear();
		}
		Result result;
		if (!job.texture.expired())
			Run(job, result, &recent);
		result.ms = MsSince(job.requested);
		result.bytes = job.bytes;
		std::lock_guard lock(s.lock);
		s.results.push_back(std::move(result));
	}
}

void Submit(Job job)
{
	if (!s.thread) {
		// The thread has no way out, so neither has the module it runs in:
		HMODULE module;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)&s, &module);
		std::thread(Work).detach();
		s.thread = true;
	}
	s.outstanding++;
	s.in_flight += job.bytes;
	{
		std::lock_guard lock(s.lock);
		s.jobs.push_back(std::move(job));
	}
	s.wake.notify_one();
}

bool CreatesOnAnyThread(ID3D11Device *device)
{
	return !(device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED);
}

} // namespace

// Puts what a job made in place. Whoever calls holds a reference: an identical
// texture may take over everything that holds this one.
bool FileTexture::Finish(Result &result)
{
	const bool was_first = first;

	loading = false;
	if (!result.same)
		result.same = result.same_loading.lock();
	if (result.same) {
		if (result.same->current || !result.same->lost) {
			MoveTo(result.same);
			return true;
		}
		result.hr = E_FAIL;
	}
	if (SUCCEEDED(result.hr) && !result.resource) {
		// The identical one was dropped before it got here, by a reload:
		LoadBehind(0);
		return false;
	}
	if (SUCCEEDED(result.hr) && was_first) {
		file_size = result.file_size;
		if (!Describe(result.resource.Get(), file.dds ? &result.info : nullptr, result.level) || result.shared)
			pinned = true;
	} else if (SUCCEEDED(result.hr)) {
		D3D11_TEXTURE2D_DESC desc;
		static_cast<ID3D11Texture2D*>(result.resource.Get())->GetDesc(&desc);
		if (desc.Width != width >> result.level || desc.Height != height >> result.level
				|| desc.MipLevels != mips - result.level || desc.Format != format)
			result.hr = E_FAIL;
		else
			Mark(result.resource.Get());
	}
	if (was_first) {
		first = false;
		Tally(1);
	}
	if (FAILED(result.hr)) {
		if (was_first)
			LogOverlayW(LOG_WARNING, L"Failed to load custom texture resource %ls: 0x%x\n", file.path.c_str(), result.hr);
		else
			LogInfoW(L"Cannot load %ls again, %ls: 0x%x\n", file.path.c_str(), current ? L"it stays smaller" : L"it is left out", result.hr);
		lost = true;
		Refresh();
		return false;
	}
	identity = result.identity;
	identified = result.identified;
	s.altered = s.altered || result.level;
	SetCurrent(result.resource.Detach(), result.level);
	if (was_first && share && !result.shared) {
		ShareFileResource(result.key, file.path, current, identified ? &identity : nullptr, shared_from_this());
		shared = true;
	}
	return true;
}

// For a use that cannot wait:
bool FileTexture::Load(UINT to)
{
	const bool was_first = first;
	LARGE_INTEGER start;
	Result result;

	QueryPerformanceCounter(&start);
	if (current && made && !level) {
		// All of it is there, with more than there should be:
		ComPtr<ID3D11DeviceContext> context;
		device->GetImmediateContext(&context);
		return Unchain(context.Get());
	}
	if (parked) {
		D3D11_TEXTURE2D_DESC desc;
		ComPtr<ID3D11DeviceContext> context;
		ID3D11Texture2D *texture;

		parked->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.CPUAccessFlags = 0;
		desc.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
		if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)))
			return false;
		device->GetImmediateContext(&context);
		{
			Unpredicated copies(context.Get());
			context->CopyResource(texture, parked.Get());
		}
		parked.Reset();
		Mark(texture);
		SetCurrent(texture, 0);
	} else {
		Run(MakeJob(to), result, nullptr);
		if (!Finish(result))
			return false;
	}
	if (!was_first) {
		// Counted once: the rest of it may still have to follow.
		counters.restored += !behind;
		Longest(counters.longest_restore_ms, MsSince(start));
	}
	return true;
}

// What can be read while a draw waits:
bool FileTexture::LoadQuick()
{
	UINT quick = Floor();

	while (quick < stored && SideAt(quick) > kQuickSide)
		quick++;
	return Load(quick);
}

void FileTexture::LoadBehind(UINT to)
{
	loading = true;
	Submit(MakeJob(to));
}

// Used while it is out or smaller than it should be. Rare, and only this
// often again until it has caught up:
void FileTexture::CatchUp(TextureUse use)
{
	const UINT floor = Floor();

	if (use != TextureUse::Material || whole) {
		Load(floor);
		return;
	}
	if (!current) {
		if (loading)
			return; // The first time: the game's own texture stays bound
		if (!parked && s.settings.background_load && !stored && CreatesOnAnyThread(device)) {
			LoadBehind(floor);
			return;
		}
		if (!LoadQuick())
			return;
	}
	if (level > floor && !wanted && !loading) {
		wanted = true;
		s.wanted.push_back(weak_from_this());
	}
}

#pragma endregion Loading

#pragma region Moving

bool FileTexture::CreateView()
{
	D3D11_SHADER_RESOURCE_VIEW_DESC desc{};

	desc.Format = format;
	desc.ViewDimension = cube ? D3D11_SRV_DIMENSION_TEXTURECUBE : D3D11_SRV_DIMENSION_TEXTURE2D;
	desc.Texture2D.MipLevels = (UINT)-1; // At the same place for a cube
	return SUCCEEDED(device->CreateShaderResourceView(current, &desc, &view));
}

// Whether the file can bring the texture back as it is:
bool FileTexture::Unchanged() const
{
	FileIdentity now;
	return file.dds && identified && GetFileIdentity(file.path.c_str(), &now) && SameContents(now, identity);
}

void FileTexture::PinFull()
{
	whole = true;
	Refresh();
	if (behind)
		Load(0);
	pinned = true;
}

// Copies the smaller levels into a texture of their own:
bool FileTexture::Reduce(ID3D11DeviceContext *context, UINT to)
{
	ID3D11Texture2D *smaller;
	D3D11_TEXTURE2D_DESC desc;

	if (!Unchanged())
		return false;
	static_cast<ID3D11Texture2D*>(current)->GetDesc(&desc);
	desc.Width = width >> to;
	desc.Height = height >> to;
	desc.MipLevels -= to - level;
	if (FAILED(device->CreateTexture2D(&desc, nullptr, &smaller)))
		return false;
	{
		Unpredicated copies(context);
		for (UINT mip = 0; mip < desc.MipLevels; mip++)
			context->CopySubresourceRegion(smaller, mip, 0, 0, 0, current, mip + to - level, nullptr);
	}
	Mark(smaller);
	s.altered = true;
	SetCurrent(smaller, to, made);
	counters.reduced++;
	return true;
}

// Leaves only what is in the file:
bool FileTexture::Unchain(ID3D11DeviceContext *context)
{
	ID3D11Texture2D *plain;
	D3D11_TEXTURE2D_DESC desc;

	static_cast<ID3D11Texture2D*>(current)->GetDesc(&desc);
	desc.MipLevels = mips;
	if (FAILED(device->CreateTexture2D(&desc, nullptr, &plain)))
		return false;
	{
		Unpredicated copies(context);
		for (UINT mip = 0; mip < mips; mip++)
			context->CopySubresourceRegion(plain, mip, 0, 0, 0, current, mip, nullptr);
	}
	Mark(plain);
	SetCurrent(plain, 0);
	return true;
}

bool FileTexture::Evict(ID3D11DeviceContext *context)
{
	if (!Unchanged()) {
		MEMORYSTATUSEX system{ sizeof(system) };
		D3D11_TEXTURE2D_DESC desc;

		if (level || !GlobalMemoryStatusEx(&system)
				|| std::min(system.ullAvailPhys, system.ullAvailPageFile) < 2048 * kMiB + BytesAt(0))
			return false;
		static_cast<ID3D11Texture2D*>(current)->GetDesc(&desc);
		desc.MipLevels = mips;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		if (FAILED(device->CreateTexture2D(&desc, nullptr, &parked)))
			return false;
		Unpredicated copies(context);
		if (made)
			context->CopySubresourceRegion(parked.Get(), 0, 0, 0, 0, current, 0, nullptr);
		else
			context->CopyResource(parked.Get(), current);
	}
	SetCurrent(nullptr, 0);
	counters.released++;
	return true;
}

#pragma endregion Moving

#pragma region Budget

namespace {

bool ReadMemory(ID3D11Device *device, Reading *reading)
{
	static ID3D11Device *from = nullptr;
	static ComPtr<IDXGIAdapter3> adapter;
	DXGI_QUERY_VIDEO_MEMORY_INFO info;

	if (from != device) {
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> any;
		from = device;
		adapter.Reset();
		if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&any)))
			any.As(&adapter);
	}
	if (!adapter || FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
		return false;
	reading->budget = info.Budget;
	reading->used = info.CurrentUsage;
	return true;
}

void TrimMemory(ID3D11Device *device)
{
	ComPtr<IDXGIDevice3> dxgi;

	if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))))
		dxgi->Trim();
}

// What Mod textures may keep on screen at full size when the card is short:
uint64_t Allotment()
{
	const uint64_t share = s.memory.budget / 100 * (100 - s.settings.game_share), margin = s.memory.budget - s.high;
	return share > margin ? share - margin : 0;
}

bool Idle(const FileTexture *texture, uint64_t ms)
{
	return texture->current && !texture->pinned && !texture->lost && !texture->loading && !texture->making && texture->last_use + ms <= s.now;
}

// Whether it can go down, which takes the shader if levels have to be made:
bool CanGoDown(const FileTexture *texture)
{
	return !texture->whole && texture->level < texture->deepest
			&& (!texture->Unmade() || s.mips.Prepare(texture->device, texture->format) == TextureMips::Answer::There);
}

// The order to free memory in: unused textures go down to a quarter of their
// size, then out, the ones unused for longest first. Textures on screen are
// next only if Mods take more than what is left beside the game's share, and
// not before everything off screen is out, however recently it was used.
// A texture that can go out is not made smaller first if that takes levels its
// file does not have.
void Plan(uint64_t goal)
{
	const bool all = s.tight && s.now >= s.tight_since + kShownMs && counters.texture_bytes > Allotment();
	const uint64_t reduce = all ? kOffScreenMs : kIdleMs, release = all ? kOffScreenMs : kReleaseMs;
	std::vector<FileTexture*> idle, shown;
	bool leaving = false, preparing = false;

	for (FileTexture *texture : s.all) {
		preparing = preparing || (texture->Unmade() && texture->deepest
				&& s.mips.Prepare(texture->device, texture->format) == TextureMips::Answer::Pending);
		if (Idle(texture, reduce))
			idle.push_back(texture);
		else if (Idle(texture, kOnScreenMs))
			leaving = true;
		else if (Idle(texture, 0) && !texture->whole)
			shown.push_back(texture);
	}
	std::sort(idle.begin(), idle.end(), [](const FileTexture *a, const FileTexture *b) { return a->last_use < b->last_use; });
	for (FileTexture *texture : idle) {
		if (texture->Unmade() && Idle(texture, release))
			s.steps.push_back({ texture->weak_from_this(), StepKind::Release, release });
		else if (CanGoDown(texture))
			s.steps.push_back({ texture->weak_from_this(), StepKind::Reduce, reduce });
	}
	for (FileTexture *texture : idle) {
		if (!texture->Unmade() && Idle(texture, release))
			s.steps.push_back({ texture->weak_from_this(), StepKind::Release, release });
	}
	if (all && !leaving) {
		std::sort(shown.begin(), shown.end(), [](const FileTexture *a, const FileTexture *b) {
			return a->BytesNow() > b->BytesNow();
		});
		for (FileTexture *texture : shown) {
			if (texture->SideAt(texture->level + 1) >= kMinShownSide && CanGoDown(texture))
				s.steps.push_back({ texture->weak_from_this(), StepKind::ReduceShown });
		}
	}
	s.goal = goal;
	s.freed = 0;
	s.expected = s.memory.used;
	s.planned = !s.steps.empty();
	if (!s.planned) // There is more to choose from once it has been short for long, or the shader is there
		s.quiet_until = s.now + (s.tight && (!all || preparing) ? kSettleMs : kQuietMs);
}

void Sample(ID3D11Device *device)
{
	const bool was = s.tight;

	s.next_sample = s.now + kSampleMs;
	s.known = s.settings.budget && s.read_memory(device, &s.memory) && s.memory.budget;
	if (!s.known) {
		s.tight = false;
		counters.budget = counters.used = 0;
		return;
	}
	if (s.settings.card_limit)
		s.memory.budget = std::min(s.memory.budget, s.settings.card_limit * kMiB);
	s.high = s.memory.budget - s.memory.budget / 20;
	s.low = s.high - s.memory.budget / 40;
	counters.budget = s.memory.budget;
	counters.used = s.memory.used;
	s.tight = s.memory.used > s.high || (was && s.memory.used > s.low);
	if (s.tight && !was) {
		s.tight_since = s.now;
		s.quiet_until = 0;
	}
	if (s.memory.used > s.low - s.memory.budget / 10) {
		// The shader takes a few seconds to get ready, so it is asked for early:
		for (const FileTexture *texture : s.all) {
			if (texture->Unmade() && texture->deepest)
				s.mips.Prepare(texture->device, texture->format);
		}
	}
	if (!s.steps.empty() || s.freeing || s.now < s.quiet_until)
		return;
	if (s.tight && s.expected && s.memory.used > s.expected + kTrimBytes && s.now >= s.next_trim) {
		s.trim_memory(device);
		s.expected = 0;
		s.next_trim = s.now + kTrimMs;
		s.quiet_until = s.now + kSettleMs;
		return;
	}
	s.expected = 0;

	uint64_t goal = 0;
	if (s.tight)
		goal = s.memory.used - s.low;
	else if (s.ask && s.memory.used + s.in_flight + s.ask > s.low)
		goal = s.memory.used + s.in_flight + s.ask - s.low;
	s.ask = 0;
	if (goal)
		Plan(goal);
}

bool SameDevice(ID3D11DeviceChild *a, ID3D11DeviceChild *b)
{
	ComPtr<ID3D11Device> of_a, of_b;

	a->GetDevice(&of_a);
	b->GetDevice(&of_b);
	return of_a == of_b;
}

// What Mod textures take once what is being made smaller is there:
uint64_t Coming()
{
	const uint64_t now = counters.texture_bytes;
	return now > s.going ? now - s.going : 0;
}

// Goes down by the levels there are, or has them made first. Returns what it
// frees:
uint64_t Lower(ID3D11DeviceContext *context, FileTexture &texture, UINT to, const Step &step)
{
	const uint64_t before = texture.BytesNow();

	if (!texture.Unmade())
		return texture.Reduce(context, to) ? before - texture.BytesNow() : 0;
	if (!texture.Unchanged() || !CanGoDown(&texture))
		return 0;
	Making making{ step.texture, step.kind, step.unused, texture.Bytes(to, true) };
	making.frees = before - making.bytes;
	making.job.level = to;
	texture.making = true;
	s.freeing++;
	s.going += making.frees;
	s.making.push_back(std::move(making));
	return s.making.back().frees;
}

void Take(ID3D11DeviceContext *context)
{
	LARGE_INTEGER start;

	QueryPerformanceCounter(&start);
	do {
		const Step step = std::move(s.steps.front());
		s.steps.pop_front();
		const std::shared_ptr<FileTexture> texture = step.texture.lock();
		if (!texture || !Idle(texture.get(), step.unused) || !SameDevice(texture->current, context))
			continue;

		const UINT floor = texture->Floor();
		uint64_t freed = 0;
		switch (step.kind) {
		case StepKind::Limit:
			if (texture->level < floor)
				texture->Reduce(context, floor);
			break;
		case StepKind::Unchain:
			if (texture->made && !texture->level && !s.settings.mips)
				texture->Unchain(context);
			break;
		case StepKind::Chain:
			break; // Never a step
		case StepKind::Reduce:
			if (!texture->whole && texture->level < texture->deepest)
				freed = Lower(context, *texture, std::min(std::max(texture->level, floor) + 2, texture->deepest), step);
			break;
		case StepKind::Release:
			freed = texture->BytesNow();
			if (!texture->Evict(context))
				freed = 0;
			break;
		case StepKind::ReduceShown:
			if (!texture->whole && texture->level < texture->deepest && Coming() > Allotment())
				freed = Lower(context, *texture, texture->level + 1, step);
			break;
		}
		if (!freed)
			continue;
		s.freed += freed;
		s.goal -= std::min(s.goal, freed);
		if (!s.goal)
			s.steps.clear();
	} while (!s.steps.empty() && MsSince(start) < kStepBudgetMs);

	if (s.steps.empty() && s.planned) {
		s.quiet_until = s.now + (s.freed ? kSettleMs : kQuietMs);
		s.expected = s.freed ? s.expected - std::min(s.expected, s.freed) : 0;
		s.planned = false;
	}
}

// Textures in use that have no smaller levels get them, if mips=on and as far
// as there is room. Those that wait to come back to full size go first:
void FindChains()
{
	if (s.tight || !s.wanted.empty())
		return;
	for (FileTexture *texture : s.all) {
		if (s.making.size() >= kMaxChains)
			break;
		// Only what has been bound to a pixel shader of the game has a view:
		if (!texture->Unmade() || !Idle(texture, 0) || texture->whole || !texture->view || texture->last_use + kSettleMs < s.now
				|| (s.known && s.memory.used + s.in_flight + texture->Bytes(0, true) > s.low))
			continue;
		texture->making = true;
		s.making.push_back({ texture->weak_from_this(), StepKind::Chain, 0, texture->Bytes(0, true) });
	}
}

// Whether what is being made would still be put in place:
bool Needed(const Making &making, const FileTexture *texture)
{
	if (!texture || !texture->current || !texture->Unmade() || texture->whole || texture->pinned || texture->loading
			|| (making.job.from && making.job.from.Get() != texture->current))
		return false;
	switch (making.kind) {
	case StepKind::Chain:
		return s.settings.mips && !s.tight;
	case StepKind::ReduceShown:
		return s.tight;
	default:
		return texture->last_use + making.unused <= s.now;
	}
}

// Asks for the texture that the levels go into. False if there is no room:
bool Begin(ID3D11DeviceContext *context, Making &making, FileTexture &texture)
{
	Job job;

	if (making.kind == StepKind::Chain && s.known && s.memory.used + s.in_flight + making.bytes > s.low)
		return false;
	if (!SameDevice(texture.current, context))
		return false;
	making.job.from = static_cast<ID3D11Texture2D*>(texture.current);
	making.job.from->GetDesc(&job.empty);
	job.empty.Width = texture.width >> making.job.level;
	job.empty.Height = texture.height >> making.job.level;
	job.empty.MipLevels = texture.full - making.job.level;
	job.texture = making.texture;
	job.device = texture.device;
	job.bytes = making.bytes;
	job.ticket = making.ticket = ++s.last_ticket;
	Submit(std::move(job));
	return true;
}

// And here it is, if it is still wanted:
void Start(Result &result, FileTexture &texture)
{
	for (Making &making : s.making) {
		if (making.ticket != result.ticket)
			continue;
		if (FAILED(result.hr)) {
			texture.Refuse(); // Which Needed() sees
			return;
		}
		making.job.to.Attach(static_cast<ID3D11Texture2D*>(result.resource.Detach()));
		making.started = true;
		texture.Mark(making.job.to.Get());
		s.memory.used += making.bytes;
		if (making.kind != StepKind::Chain)
			s.going += making.bytes;
		return;
	}
}

// The levels are there. Draws from now on get them, and what the texture was
// goes once the card is done with it:
void Place(Making &making, FileTexture &texture)
{
	if (std::min(making.job.color, making.job.alpha) < kMinDecibels) {
		texture.Refuse();
		return;
	}
	const uint64_t before = texture.BytesNow();
	s.altered = true;
	texture.SetCurrent(making.job.to.Detach(), making.job.level, true);
	s.memory.used -= std::min(s.memory.used, before);
	if (making.kind == StepKind::Chain) {
		counters.chained++;
		counters.chained_bytes += making.bytes - before;
	} else {
		counters.reduced++;
		counters.shrunk++;
		counters.shrunk_bytes += making.frees;
	}
}

// Takes one off the list, whether it was put in place or not:
void Finished(Making &making, FileTexture *texture, bool placed)
{
	const uint64_t new_bytes = making.started ? making.bytes : 0;

	if (texture)
		texture->making = false;
	if (!placed)
		s.memory.used -= std::min(s.memory.used, new_bytes);
	if (making.kind == StepKind::Chain)
		return;
	s.going -= making.frees + new_bytes;
	if (!placed && s.expected)
		s.expected += making.frees;
	// The next pass, if it is still short, knows what came of this one:
	if (!--s.freeing)
		s.quiet_until = std::max(s.quiet_until, s.now + kSettleMs);
}

void Make(ID3D11DeviceContext *context)
{
	LARGE_INTEGER start;
	uint64_t left = kMakeTexels, waiting = 0;
	unsigned running = 0; // The encoder takes one at a time, until it is done

	QueryPerformanceCounter(&start);
	for (const Making &making : s.making) {
		waiting += making.ticket ? making.bytes : 0;
		running = making.running ? making.ticket : running;
	}
	for (auto making = s.making.begin(); making != s.making.end(); ) {
		const std::shared_ptr<FileTexture> texture = making->texture.lock();
		TextureMips::Job &job = making->job;
		bool over = !Needed(*making, texture.get()), placed = false;

		if (!over && job.done) {
			const TextureMips::Answer answer = s.mips.Check(context, job);
			over = answer != TextureMips::Answer::Pending;
			if (answer == TextureMips::Answer::There)
				Place(*making, *texture);
			else if (answer == TextureMips::Answer::Failed)
				texture->Refuse();
			placed = over && texture->made;
		} else if (!over && (making->started ? left && (!running || running == making->ticket)
				: !making->ticket && waiting < kMakeBytes && MsSince(start) < kStepBudgetMs)) {
			const TextureMips::Answer answer = s.mips.Prepare(texture->device, texture->format);
			if (answer == TextureMips::Answer::There && making->started) {
				const uint64_t read = s.mips.Run(context, job, left);
				left -= std::min(left, read);
				making->running = read && !job.done;
				running = making->running ? making->ticket : 0;
				over = !read;
			} else if (answer == TextureMips::Answer::There) {
				over = !Begin(context, *making, *texture);
				waiting += over ? 0 : making->bytes;
			}
			if (answer == TextureMips::Answer::Failed || (over && making->started)) {
				texture->Refuse();
				over = true;
			}
		}
		if (over && making->running)
			running = 0;
		if (!over) {
			++making;
			continue;
		}
		Finished(*making, texture.get(), placed);
		making = s.making.erase(making);
	}
}

// Textures in use come back to full size as far as there is room:
void Raise()
{
	std::vector<std::weak_ptr<FileTexture>> waiting;

	s.ask = 0;
	for (std::weak_ptr<FileTexture> &item : s.wanted) {
		const std::shared_ptr<FileTexture> texture = item.lock();
		if (!texture)
			continue;
		// Asks again when it is used again:
		if (!texture->behind || !texture->current || texture->loading || texture->last_use + kSettleMs < s.now) {
			texture->wanted = false;
			continue;
		}
		const UINT floor = texture->Floor();
		const uint64_t cost = texture->BytesAt(floor);
		if (s.known && (s.tight || s.memory.used + s.in_flight + cost > s.low)) {
			s.ask = std::min(s.ask + cost, kMaxInFlight);
			waiting.push_back(std::move(item));
			continue;
		}
		if (s.in_flight && s.in_flight + cost > kMaxInFlight) {
			waiting.push_back(std::move(item));
			continue;
		}
		texture->wanted = false;
		if (CreatesOnAnyThread(texture->device))
			texture->LoadBehind(floor);
		else
			texture->Load(floor);
	}
	s.wanted.swap(waiting);
}

void TakeResults()
{
	std::vector<Result> results;

	{
		std::lock_guard lock(s.lock);
		results.swap(s.results);
	}
	for (Result &result : results) {
		const std::shared_ptr<FileTexture> texture = result.texture.lock();
		s.outstanding--;
		s.in_flight -= result.bytes;
		if (result.ticket) {
			if (texture)
				Start(result, *texture);
			continue;
		}
		// Loaded for a use that could not wait in the meantime:
		if (!texture || result.serial != texture->serial)
			continue;
		const bool first = texture->first;
		// Counted as in use until the next reading of the card shows it:
		s.memory.used += result.bytes;
		if (!texture->Finish(result))
			continue;
		if (first) {
			// Not one that turned out to be loaded already:
			counters.loaded_later += texture->current != nullptr;
		} else {
			counters.restored++;
			Longest(counters.longest_background_ms, result.ms);
		}
	}
}

void Report()
{
	const unsigned now[6] = { counters.reduced, counters.released, counters.restored, counters.loaded_later, counters.shrunk, counters.chained };
	char made[160] = "";

	s.next_log = s.now + kLogMs;
	if (s.making.empty())
		s.mips.Rest();
	if (!s.settings.log || !memcmp(now, s.logged, sizeof(now)))
		return;
	if (counters.shrunk + counters.chained + counters.refused)
		snprintf(made, sizeof(made), "; made on the card since the start: %u smaller (%.0f MiB less), %u mip chains (%.0f MiB more), %u not good enough",
				now[4], (double)counters.shrunk_bytes / kMiB, now[5], (double)counters.chained_bytes / kMiB, counters.refused.load());
	LogInfo("Mod video memory: textures %.0f MiB (%u, %u smaller, %u out), buffers %.0f MiB, card %.0f of %.0f MiB%s; "
			"since the last line %u reduced, %u released, %u restored, %u loaded behind; longest restore %.1f ms, behind %.1f ms%s\n",
			(double)counters.texture_bytes / kMiB, counters.textures.load(), counters.smaller.load(), counters.out.load(),
			(double)counters.buffer_bytes / kMiB, (double)counters.used / kMiB, (double)counters.budget / kMiB,
			s.tight ? ", short" : "", now[0] - s.logged[0], now[1] - s.logged[1], now[2] - s.logged[2], now[3] - s.logged[3],
			counters.longest_restore_ms.load(), counters.longest_background_ms.load(), made);
	memcpy(s.logged, now, sizeof(now));
}

std::string Trimmed(const std::string &text)
{
	const size_t first = text.find_first_not_of(" \t\r\n");
	return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

Settings ReadSettings(const std::wstring &path)
{
	Settings settings;
	FILE *file = nullptr;
	char line[512];
	bool ours = true;

	if (_wfopen_s(&file, path.c_str(), L"rb") || !file)
		return settings;
	for (bool first = true; fgets(line, sizeof(line), file); first = false) {
		std::string text = Trimmed(first && !strncmp(line, "\xef\xbb\xbf", 3) ? line + 3 : line);
		if (text.empty() || text[0] == ';')
			continue;
		if (text[0] == '[') {
			ours = !_stricmp(text.c_str(), "[VideoMemory]");
			continue;
		}
		const size_t equals = text.find('=');
		if (!ours || equals == std::string::npos)
			continue;
		const std::string key = Trimmed(text.substr(0, equals)), value = Trimmed(text.substr(equals + 1));
		const bool on = !_stricmp(value.c_str(), "on") || !_stricmp(value.c_str(), "true") || value == "1";
		const unsigned number = strtoul(value.c_str(), nullptr, 10);

		if (!_stricmp(key.c_str(), "budget"))
			settings.budget = on;
		else if (!_stricmp(key.c_str(), "game_share"))
			settings.game_share = std::clamp(number, 10u, 80u);
		else if (!_stricmp(key.c_str(), "card_limit"))
			settings.card_limit = number;
		else if (!_stricmp(key.c_str(), "texture_max_size"))
			settings.max_size = number == 1024 || number == 2048 || number == 4096 ? number : 0;
		else if (!_stricmp(key.c_str(), "mips"))
			settings.mips = on;
		else if (!_stricmp(key.c_str(), "background_load"))
			settings.background_load = on;
		else if (!_stricmp(key.c_str(), "log"))
			settings.log = on;
		else
			LogInfo("mira-video.ini: unknown setting %s\n", key.c_str());
	}
	fclose(file);
	return settings;
}

} // namespace

#pragma endregion Budget

#pragma region Textures

namespace Textures {

void Start(const std::wstring &directory)
{
	if (s.active)
		return;
	s.path = directory + L"mira-video.ini";
	s.now = s.clock();
	Configure();
	s.active = true;
}

static const bool settings_known = SettingsFiles::Add("video",
		[] { return s.path.empty() ? std::vector<std::filesystem::path>() : std::vector<std::filesystem::path>{s.path}; }, Configure);

bool Active()
{
	return s.active;
}

bool LoadsLater()
{
	return s.active && s.settings.background_load;
}

void Configure()
{
	SettingsFiles::Begin("video");
	s.settings = ReadSettings(s.path);
	LogInfo("Mod video memory: budget=%s game_share=%u card_limit=%u texture_max_size=%u mips=%s background_load=%s\n",
			s.settings.budget ? "on" : "off", s.settings.game_share, s.settings.card_limit, s.settings.max_size,
			s.settings.mips ? "on" : "off", s.settings.background_load ? "on" : "off");
	for (FileTexture *texture : s.all) {
		texture->Refresh();
		if (texture->level < texture->Floor())
			s.steps.push_back({ texture->weak_from_this(), StepKind::Limit });
		if (texture->made && !texture->level && !s.settings.mips)
			s.steps.push_back({ texture->weak_from_this(), StepKind::Unchain });
	}
}

void Tick(ID3D11DeviceContext *context)
{
	if (!s.active)
		return;
	s.now = s.clock();
	if (s.outstanding)
		TakeResults();
	if (s.now >= s.next_sample && !s.all.empty()) {
		ComPtr<ID3D11Device> device;
		context->GetDevice(&device);
		Sample(device.Get());
		if (s.settings.mips)
			FindChains();
	}
	if (!s.wanted.empty())
		Raise();
	if (!s.steps.empty())
		Take(context);
	if (!s.making.empty())
		Make(context);
	if (s.now >= s.next_log)
		Report();
}

TextureStats GetStats()
{
	TextureStats stats;

	stats.texture_bytes = counters.texture_bytes;
	stats.buffer_bytes = counters.buffer_bytes;
	stats.textures = counters.textures;
	stats.smaller = counters.smaller;
	stats.out = counters.out;
	stats.reduced = counters.reduced;
	stats.released = counters.released;
	stats.restored = counters.restored;
	stats.loaded_later = counters.loaded_later;
	stats.shrunk = counters.shrunk;
	stats.chained = counters.chained;
	stats.refused = counters.refused;
	stats.shrunk_bytes = counters.shrunk_bytes;
	stats.chained_bytes = counters.chained_bytes;
	stats.longest_restore_ms = counters.longest_restore_ms;
	stats.longest_background_ms = counters.longest_background_ms;
	stats.budget = counters.budget;
	stats.used = counters.used;
	return stats;
}

size_t SizeLimit(TextureUse use, const uint8_t *data, size_t size)
{
	return use == TextureUse::Full || use == TextureUse::View ? 0 : SizeWithin(s.settings.max_size, data, size);
}

std::shared_ptr<FileTexture> Adopt(const TextureFile &file, ID3D11Device *device, ID3D11Resource *resource,
		const uint8_t *data, size_t size, size_t limit, const FileIdentity *identity, bool may_move)
{
	DdsInfo info;
	UINT level = 0;

	if (!s.active)
		return nullptr;
	if (!may_move) {
		D3D11_RESOURCE_DIMENSION dimension;
		D3D11_TEXTURE2D_DESC desc;

		resource->GetType(&dimension);
		if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
			static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
			Count(resource, counters.texture_bytes, TextureBytes(desc.Format, desc.Width, desc.Height, desc.MipLevels, desc.ArraySize));
		}
		return nullptr;
	}
	const bool dds = file.dds && ReadDds(data, size, &info);
	while (limit && std::max(info.width, info.height) >> level > limit)
		level++;

	const auto texture = std::make_shared<FileTexture>(file, device);
	if (!texture->Describe(resource, dds ? &info : nullptr, level))
		return nullptr;
	if (identity) {
		texture->identity = *identity;
		texture->identified = true;
	}
	resource->AddRef();
	texture->current = resource;
	texture->level = level;
	texture->file_size = size;
	texture->shared = true;
	texture->Refresh();
	if (level) {
		counters.smaller++;
		s.altered = true;
	}
	return texture;
}

std::shared_ptr<FileTexture> LoadLater(TextureUse use, const TextureFile &file, ID3D11Device *device, const SharedResourceKey *share)
{
	if (!LoadsLater() || (use != TextureUse::Material && use != TextureUse::Reference) || !CreatesOnAnyThread(device))
		return nullptr;

	const auto texture = std::make_shared<FileTexture>(file, device);
	texture->first = true;
	texture->share = share != nullptr;
	if (share)
		texture->key = *share;
	texture->Refresh();
	texture->LoadBehind(0);
	return texture;
}

void Pin(TextureHolder &holder)
{
	// An identical texture may take over while this one loads:
	for (std::shared_ptr<FileTexture> texture; texture.get() != holder.get(); ) {
		texture = holder.get()->shared_from_this();
		if (!texture->pinned)
			texture->PinFull();
	}
}

ID3D11Resource* Use(TextureHolder &holder, TextureUse use, DXGI_FORMAT format, ID3D11View **view, FileTexture **managed)
{
	FileTexture *texture = holder.get();
	const bool bound = use == TextureUse::View || use == TextureUse::Material;

	texture->last_use = s.now;
	if (use == TextureUse::Reference) {
		*managed = texture;
	} else if (use == TextureUse::Describe) {
		if (!texture->current && !texture->lost) {
			const std::shared_ptr<FileTexture> held = texture->shared_from_this();
			texture->LoadQuick();
			texture = holder.get();
		}
	} else {
		for (FileTexture *before = nullptr; texture != before; ) {
			if (use != TextureUse::Material && !texture->whole) {
				texture->whole = true;
				texture->Refresh();
			}
			before = texture;
			if (texture->behind) {
				const std::shared_ptr<FileTexture> held = texture->shared_from_this();
				texture->CatchUp(use);
				// An identical one may have taken over, and be out itself:
				texture = holder.get();
			}
		}
		if (!texture->current && texture->loading)
			*managed = texture;
	}
	if (bound && texture->current && texture->format != DXGI_FORMAT_UNKNOWN) {
		// A view of another format is made and kept by the caller, and
		// would keep the texture on the card too:
		if (format != DXGI_FORMAT_UNKNOWN && format != texture->format) {
			if (!texture->pinned)
				texture->PinFull();
		} else if (texture->view || texture->CreateView()) {
			texture->view->AddRef();
			*view = texture->view;
		}
	}
	if (texture->current)
		texture->current->AddRef();
	return texture->current;
}

ID3D11View* Held(const TextureHolder &holder, TextureUse use, DXGI_FORMAT format)
{
	FileTexture *texture = holder.get();

	if (texture->behind || !texture->current || (use != TextureUse::Material && !texture->whole)
			|| (format != DXGI_FORMAT_UNKNOWN && format != texture->format))
		return nullptr;

	texture->last_use = s.now;
	return texture->view;
}

void OriginalDesc(ID3D11Resource *resource, D3D11_TEXTURE2D_DESC *desc)
{
	FileTexture::OriginalData original;
	UINT size = sizeof(original);

	if (!s.altered || FAILED(resource->GetPrivateData(kOriginalGuid, &size, &original)) || size != sizeof(original))
		return;
	desc->Width = original.width;
	desc->Height = original.height;
	desc->MipLevels = original.mips;
}

const void* Identity(ID3D11Resource *resource)
{
	FileTexture::OriginalData original;
	UINT size = sizeof(original);

	// Small numbers, which no resource has for an address:
	if (!s.all.empty() && SUCCEEDED(resource->GetPrivateData(kOriginalGuid, &size, &original)) && size == sizeof(original))
		return (const void*)(uintptr_t)original.id;
	return resource;
}

void CountBuffer(ID3D11Resource *buffer, uint64_t bytes)
{
	if (s.active)
		Count(buffer, counters.buffer_bytes, bytes);
}

} // namespace Textures

#pragma endregion Textures

} // namespace Mira
