// Checks the video memory of Mod textures on the real D3D11 runtime: what is
// reduced or released comes back bit for bit, on WARP by default.
//   texture_memory            every check
//   texture_memory --card     what it saves and costs on the graphics card
#define CRC32C_STATIC
#define UNICODE
#define _UNICODE
// This is built without the paths and libraries the runtime has. The library
// is the one build.ps1 names, or the debug one below build/qaqr by hand:
#pragma include_alias("crc32c.h", "../../ThirdPartyLibs/CRC32C/crc32c.h")
#pragma include_alias("log.h", "../../log.h")
#pragma include_alias("util.h", "../../util.h")
#pragma include_alias("DDSTextureLoader.h", "../../vcpkg-installed/x64-windows-static/include/directxtk/DDSTextureLoader.h")
#pragma include_alias("WICTextureLoader.h", "../../vcpkg-installed/x64-windows-static/include/directxtk/WICTextureLoader.h")
#ifdef _DEBUG
#pragma comment(lib, "../../../../vcpkg-installed/x64-windows-static/debug/lib/DirectXTK.lib")
#else
#pragma comment(lib, "DirectXTK.lib")
#endif

#include "../../DirectX11/Mira/TextureMemory.cpp"
#include "../../DirectX11/Mira/TextureMips.cpp"
#include "../../DirectX11/ResourceLoading.cpp"
#include "../../ThirdPartyLibs/CRC32C/crc32c.cpp"
#include "block_pictures.h"

#include <cassert>
#include <filesystem>
#include <functional>
#include <map>
#include <psapi.h>
#include <random>

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "windowscodecs.lib")

FILE *LogFile = nullptr;
wchar_t lower_past_ascii(wchar_t c) { return (wchar_t)towlower(c); }
LogVerbosity gLogVerbosity = LogVerbosity::DISABLED;
bool gLogDebug = false;
void LogOverlayW(LogLevel, const wchar_t*, ...) {}
void LogOverlay(LogLevel, const char*, ...) {}
CRITICAL_SECTION resource_creation_mode_lock;

namespace fs = std::filesystem;
using namespace Mira;

#define CHECK(condition) \
	do { if (!(condition)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #condition); exit(1); } } while (0)

static ComPtr<ID3D11Device> device;
static ComPtr<ID3D11DeviceContext> context;
static fs::path folder;
static std::mt19937 noise(1);

// A clock and a card of our own. The card holds the game and what is counted:
static uint64_t test_clock = 1000000;
static uint64_t test_budget = 1ull << 40, test_game = 0;
// Released, but still with the driver:
static uint64_t test_kept = 0;
static unsigned test_trims = 0;

static uint64_t TestClock() { return test_clock; }
static bool TestMemory(ID3D11Device*, Reading *reading)
{
	reading->budget = test_budget;
	reading->used = test_game + test_kept + counters.texture_bytes + counters.buffer_bytes;
	return true;
}
static void TestTrim(ID3D11Device*)
{
	test_kept = 0;
	test_trims++;
}

// The folder this runs in has the runtime just built, under the same name as
// the system's own:
static HRESULT CreateDevice(D3D_DRIVER_TYPE type)
{
	wchar_t path[MAX_PATH];

	GetSystemDirectoryW(path, MAX_PATH);
	wcscat_s(path, L"\\d3d11.dll");
	const HMODULE module = LoadLibraryW(path);
	const auto create = module ? (PFN_D3D11_CREATE_DEVICE)GetProcAddress(module, "D3D11CreateDevice") : nullptr;
	return create ? create(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf()) : E_FAIL;
}

#pragma region Files

static std::vector<uint8_t> Dds(DXGI_FORMAT format, UINT width, UINT height, UINT mips, UINT faces = 1)
{
	std::vector<uint8_t> file(148);
	auto field = [&](size_t offset, uint32_t value) { memcpy(&file[offset], &value, sizeof(value)); };
	memcpy(&file[0], "DDS ", 4);
	field(4, 124);
	field(8, 0x1007 | (mips > 1 ? 0x20000 : 0));
	field(12, height);
	field(16, width);
	field(28, mips);
	field(76, 32);
	field(80, 4);
	memcpy(&file[84], "DX10", 4);
	field(108, 0x1000);
	field(128, format);
	field(132, D3D11_RESOURCE_DIMENSION_TEXTURE2D);
	field(136, faces == 6 ? 4 : 0);
	field(140, 1);
	uint64_t bytes = 0;
	for (UINT mip = 0; mip < mips; mip++) {
		const uint64_t w = std::max(width >> mip, 1u), h = std::max(height >> mip, 1u);
		bytes += BlockBytes(format) ? (w + 3) / 4 * ((h + 3) / 4) * BlockBytes(format) : w * h * TexelBytes(format);
	}
	const size_t start = file.size();
	file.resize(start + bytes * faces);
	for (size_t i = start; i + 4 <= file.size(); i += 4) {
		const uint32_t value = noise();
		memcpy(&file[i], &value, 4);
	}
	return file;
}

// A picture that can be compressed, without mips:
static std::vector<uint8_t> Dds(const pictures::Picture &picture, DXGI_FORMAT format, int codec = 7)
{
	std::vector<uint8_t> file = Dds(format, picture.width, picture.height, 1);
	const std::vector<uint8_t> blocks = pictures::Encode(picture, codec);
	CHECK(file.size() == 148 + blocks.size());
	memcpy(&file[148], blocks.data(), blocks.size());
	return file;
}

// The same, of one picture over and over. `number` makes it a file of its own:
static std::vector<uint8_t> Dds(const pictures::Picture &tile, DXGI_FORMAT format, UINT width, UINT height, UINT number)
{
	const std::vector<uint8_t> blocks = pictures::Encode(tile, 7);
	const size_t row = (size_t)tile.width * 4;
	std::vector<uint8_t> file = Dds(format, 4, 4, 1);
	const uint32_t size[2] = { height, width };

	memcpy(&file[12], size, sizeof(size));
	file.resize(148);
	file.reserve(148 + (size_t)width * height);
	for (UINT y = 0; y < height / 4; y++) {
		for (UINT x = 0; x < width / tile.width; x++)
			file.insert(file.end(), &blocks[y % (tile.height / 4) * row], &blocks[y % (tile.height / 4) * row] + row);
	}
	memset(&file[148], 0, 16);
	pictures::Put(&file[148], 0, 7, 0x40);
	pictures::Put(&file[148], 7, 7, number);
	return file;
}

static std::vector<uint8_t> Bitmap(UINT width, UINT height)
{
	std::vector<uint8_t> file(54 + (size_t)width * height * 4);
	auto field = [&](size_t offset, uint32_t value) { memcpy(&file[offset], &value, sizeof(value)); };
	file[0] = 'B'; file[1] = 'M';
	field(2, (uint32_t)file.size());
	field(10, 54); field(14, 40); field(18, width); field(22, height);
	file[26] = 1; file[28] = 32;
	for (size_t i = 54; i < file.size(); i++)
		file[i] = (uint8_t)noise();
	return file;
}

static std::wstring Write(const std::wstring &name, const std::vector<uint8_t> &data)
{
	const fs::path path = folder / name;
	fs::create_directories(path.parent_path());
	FILE *file = nullptr;
	_wfopen_s(&file, path.c_str(), L"wb");
	CHECK(file && fwrite(data.data(), 1, data.size(), file) == data.size());
	fclose(file);
	return path.wstring();
}

#pragma endregion Files

// The part of a CustomResource that loads a texture, step for step as
// CustomResource::LoadFromFile() does:
struct Section {
	std::wstring path;
	ID3D11Resource *resource = nullptr;
	TextureHolder managed{ &resource };
	bool may_move = true;

	explicit Section(std::wstring path, TextureUse use = TextureUse::Material, bool may_move = true) : path(path), may_move(may_move)
	{
		Load(use);
	}
	// A custom resource that another one is assigned to by reference:
	Section() {}
	~Section() { if (resource) resource->Release(); }

	void Load(TextureUse use)
	{
		std::shared_ptr<FileTexture> texture;
		SharedResourceKey key;
		FileIdentity identity;
		TextureFile file;

		file.path = path;
		file.dds = path.ends_with(L".dds");
		file.bind_flags = D3D11_BIND_SHADER_RESOURCE;
		key.device = device.Get();
		key.loader = file.dds ? SharedResourceLoader::DDS : SharedResourceLoader::WIC;
		key.bind_flags = file.bind_flags;
		CHECK(GetFileIdentity(path.c_str(), &identity));
		resource = FindRetainedFileResource(key, path, identity, &texture);
		if (!resource && !texture) {
			texture = may_move ? Textures::LoadLater(use, file, device.Get(), &key) : nullptr;
			if (texture) {
				managed.Set(std::move(texture));
				return;
			}
			MappedFile data(path.c_str());
			CHECK(data.valid() && data.identity(&identity));
			resource = FindSharedFileResource(key, data.data, data.size, &path, &identity, &texture);
			if (!resource && !texture) {
				const size_t limit = file.dds && may_move ? Textures::SizeLimit(use, data.data, data.size) : 0;
				CHECK(SUCCEEDED(CreateTexture(device.Get(), file, data.data, data.size, limit, &resource)));
				texture = Textures::Adopt(file, device.Get(), resource, data.data, data.size, limit, &identity, may_move);
				ShareFileResource(key, path, resource, &identity, texture);
			}
		}
		if (texture) {
			managed.Set(std::move(texture));
			if (!may_move)
				Textures::Pin(managed);
		}
	}

	// As a slot is bound, or as `ResourceOther = ref ResourceThis` runs:
	ComPtr<ID3D11Resource> Use(TextureUse use, ComPtr<ID3D11ShaderResourceView> *srv = nullptr, FileTexture **handed = nullptr)
	{
		ID3D11View *view = nullptr;
		FileTexture *pending = nullptr;
		ComPtr<ID3D11Resource> result;
		if (!managed) {
			result = resource;
			return result;
		}
		result.Attach(Textures::Use(managed, use, DXGI_FORMAT_UNKNOWN, &view, &pending));
		CHECK(resource == managed.get()->current);
		if (view) {
			ComPtr<ID3D11Resource> of;
			view->GetResource(&of);
			CHECK(of == result);
			if (srv)
				view->QueryInterface(IID_PPV_ARGS(srv->GetAddressOf()));
			view->Release();
		} else {
			CHECK(!result || (use != TextureUse::Material && use != TextureUse::View));
		}
		if (handed)
			*handed = pending;
		return result;
	}
};

static D3D11_TEXTURE2D_DESC Desc(ID3D11Resource *resource)
{
	D3D11_TEXTURE2D_DESC desc;
	static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
	return desc;
}

// Compares every level that is there with the file it came from:
static bool Same(ID3D11Resource *resource, const std::vector<uint8_t> &file, UINT level)
{
	const D3D11_TEXTURE2D_DESC desc = Desc(resource);
	D3D11_TEXTURE2D_DESC staging = desc;
	ComPtr<ID3D11Texture2D> copy;
	const bool bitmap = file[0] == 'B';
	DdsInfo info;

	staging.Usage = D3D11_USAGE_STAGING;
	staging.BindFlags = staging.MiscFlags = 0;
	staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	CHECK(SUCCEEDED(device->CreateTexture2D(&staging, nullptr, &copy)));
	context->CopyResource(copy.Get(), resource);
	if (bitmap)
		info.width = desc.Width, info.height = desc.Height, info.mips = 1;
	else
		CHECK(ReadDds(file.data(), file.size(), &info));
	if (desc.Width != std::max(info.width >> level, 1u) || desc.Height != std::max(info.height >> level, 1u) || desc.MipLevels != info.mips - level)
		return false;

	const UINT block = BlockBytes(desc.Format);
	const uint8_t *data = file.data() + (bitmap ? 54 : 148);
	for (UINT face = 0; face < desc.ArraySize; face++) {
		for (UINT mip = 0; mip < info.mips; mip++) {
			const UINT w = std::max(info.width >> mip, 1u), h = std::max(info.height >> mip, 1u);
			const UINT row = block ? (w + 3) / 4 * block : w * TexelBytes(desc.Format), rows = block ? (h + 3) / 4 : h;
			if (mip >= level) {
				D3D11_MAPPED_SUBRESOURCE map;
				const UINT index = D3D11CalcSubresource(mip - level, face, desc.MipLevels);
				bool equal = true;
				CHECK(SUCCEEDED(context->Map(copy.Get(), index, D3D11_MAP_READ, 0, &map)));
				for (UINT y = 0; y < rows; y++) {
					// Bitmaps are stored upside down:
					const uint8_t *from = data + (size_t)(bitmap ? rows - 1 - y : y) * row;
					equal = equal && !memcmp((const uint8_t*)map.pData + (size_t)y * map.RowPitch, from, row);
				}
				context->Unmap(copy.Get(), index);
				if (!equal)
					return false;
			}
			data += (size_t)row * rows;
		}
	}
	return true;
}

static void FinishOthers()
{
	// The thread, if all it has to do is to create textures for levels:
	for (bool over = false; !over && !s.making.empty(); ) {
		Sleep(0);
		std::lock_guard lock(s.lock);
		over = s.results.size() == s.outstanding;
	}
	const D3D11_QUERY_DESC query{ D3D11_QUERY_EVENT };
	ComPtr<ID3D11Query> done;
	CHECK(SUCCEEDED(device->CreateQuery(&query, &done)));
	context->End(done.Get());
	while (context->GetData(done.Get(), nullptr, 0, 0) == S_FALSE)
		Sleep(0);
}

static void Frames(unsigned count, uint64_t ms = 16, const std::function<void()> &each = nullptr)
{
	for (unsigned i = 0; i < count; i++) {
		test_clock += ms;
		if (each)
			each();
		Textures::Tick(context.Get());
		// So that the next one finds what this one had made:
		if (!s.making.empty())
			FinishOthers();
	}
}

// Lets the other thread finish:
static void Settle(const std::function<void()> &each = nullptr)
{
	for (unsigned i = 0; i < 4000 && (s.outstanding || !s.wanted.empty() || i < 4); i++) {
		Frames(1, 16, each);
		Sleep(1);
	}
}

static void Configure(const char *text)
{
	const fs::path path = folder / L"mira-video.ini";
	if (text) {
		FILE *file = nullptr;
		_wfopen_s(&file, path.c_str(), L"wb");
		fputs(text, file);
		fclose(file);
	} else {
		fs::remove(path);
	}
	Textures::Configure();
}

static void Drop()
{
	RetainSharedFileResources({});
	RetainSharedFileResources({});
	ReleaseSharedFileResources();
	test_budget = 1ull << 40;
	test_game = 0;
	Configure(nullptr);
	Frames(8, 1000);
	context->ClearState();
	context->Flush();
	CHECK(s.making.empty() && !s.freeing && !s.going);
	CHECK(s.all.empty() && counters.texture_bytes == 0 && counters.textures == 0 && counters.smaller == 0 && counters.out == 0);
}

// Short by enough to have every unused texture reduced, then released:
static void Squeeze()
{
	Frames(40, 1000);
	test_budget = counters.texture_bytes / 64 + 32768; // A texture takes 64 KiB at least
	Frames(200, 250);
	context->Flush(); // A copy of a texture may still hold it
}

static void Relax() { test_budget = 1ull << 40; Frames(8, 1000); }

struct Shape { const char *name; DXGI_FORMAT format; UINT width, height, mips, faces; UINT deepest; };

static const Shape shapes[] = {
	{ "BC1", DXGI_FORMAT_BC1_UNORM, 1024, 1024, 11, 1, 3 },
	{ "BC3 sRGB", DXGI_FORMAT_BC3_UNORM_SRGB, 2048, 512, 12, 1, 4 },
	{ "BC5", DXGI_FORMAT_BC5_UNORM, 512, 1024, 11, 1, 3 },
	{ "BC7", DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11, 1, 3 },
	{ "BC7 without mips", DXGI_FORMAT_BC7_UNORM_SRGB, 1024, 1024, 1, 1, 0 },
	{ "BC7 of 1000", DXGI_FORMAT_BC7_UNORM, 1000, 1000, 10, 1, 1 },
	{ "BC1 of 1028x516", DXGI_FORMAT_BC1_UNORM, 1028, 516, 11, 1, 0 },
	{ "BC7 with three mips", DXGI_FORMAT_BC7_UNORM, 2048, 2048, 3, 1, 2 },
	{ "RGBA8", DXGI_FORMAT_R8G8B8A8_UNORM, 1024, 512, 11, 1, 3 },
	{ "RGBA8 of 515x259 without mips", DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 515, 259, 1, 1, 0 },
	{ "RGBA16F cube", DXGI_FORMAT_R16G16B16A16_FLOAT, 256, 256, 9, 6, 0 },
};

static void RestoresEveryShape()
{
	for (const Shape &shape : shapes) {
		const std::vector<uint8_t> file = Dds(shape.format, shape.width, shape.height, shape.mips, shape.faces);
		const std::wstring path = Write(L"shapes/a.dds", file);
		for (int exact = 0; exact < 2; exact++) {
			Section section(path);
			CHECK(section.managed && section.managed.get()->stored == shape.deepest);
			ID3D11Resource *const original = section.Use(TextureUse::Material).Get();
			const void *const identity = Textures::Identity(original);
			CHECK(Same(original, file, 0));

			// Reduced first. It says it is the size it was:
			Frames(6, 1000);
			test_budget = counters.texture_bytes + 1;
			Frames(3, 250);
			if (shape.deepest) {
				CHECK(counters.smaller == 1 && section.managed.get()->level == std::min(2u, shape.deepest));
				CHECK(Same(section.resource, file, section.managed.get()->level));
				D3D11_TEXTURE2D_DESC desc = Desc(section.resource);
				CHECK(desc.Width < shape.width);
				Textures::OriginalDesc(section.resource, &desc);
				CHECK(desc.Width == shape.width && desc.Height == shape.height && desc.MipLevels == shape.mips);
				CHECK(Textures::Identity(section.resource) == identity);
			}
			Squeeze();
			CHECK(!section.resource && counters.out == 1 && counters.texture_bytes == 0);

			Relax();
			if (exact) {
				// Asked for its size only, it does not have to be all there:
				const ComPtr<ID3D11Resource> described = section.Use(TextureUse::Describe);
				D3D11_TEXTURE2D_DESC desc = Desc(described.Get());
				Textures::OriginalDesc(described.Get(), &desc);
				CHECK(desc.Width == shape.width && desc.MipLevels == shape.mips && !section.managed.get()->whole);
			}
			if (exact) {
				CHECK(Same(section.Use(TextureUse::Full).Get(), file, 0));
				CHECK(section.managed.get()->whole);
			} else {
				const ComPtr<ID3D11Resource> first = section.Use(TextureUse::Material);
				CHECK(first && Same(first.Get(), file, section.managed.get()->level));
				CHECK(!shape.deepest == !section.managed.get()->behind || shape.width <= 1024);
				Settle([&] { section.Use(TextureUse::Material); });
				ComPtr<ID3D11ShaderResourceView> view;
				const ComPtr<ID3D11Resource> full = section.Use(TextureUse::Material, &view);
				CHECK(Same(full.Get(), file, 0) && view);
				D3D11_SHADER_RESOURCE_VIEW_DESC desc;
				view->GetDesc(&desc);
				CHECK(desc.Format == shape.format && desc.Texture2D.MipLevels == shape.mips && desc.Texture2D.MostDetailedMip == 0
						&& desc.ViewDimension == (shape.faces == 6 ? D3D11_SRV_DIMENSION_TEXTURECUBE : D3D11_SRV_DIMENSION_TEXTURE2D));
			}
			CHECK(Textures::Identity(section.resource) == identity);
			CHECK(counters.smaller == 0 && counters.out == 0);
		}
		Drop();
	}
	printf("PASS %zu shapes come back bit for bit\n", std::size(shapes));
}

static void LeavesThingsAloneWithRoom()
{
	const std::vector<uint8_t> file = Dds(DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11);
	std::vector<std::unique_ptr<Section>> sections;
	std::vector<ID3D11Resource*> before;
	const unsigned moved = counters.reduced + counters.released + counters.restored;

	for (int i = 0; i < 8; i++) {
		std::vector<uint8_t> own = file;
		own[200] = (uint8_t)i;
		sections.push_back(std::make_unique<Section>(Write(L"room/" + std::to_wstring(i) + L".dds", own)));
		before.push_back(sections.back()->resource);
	}
	// All of it unused for an hour, with 91 % of the card in use:
	test_budget = 1ull << 30;
	test_game = test_budget / 100 * 91 - counters.texture_bytes;
	Frames(1000, 3600);
	for (size_t i = 0; i < sections.size(); i++)
		CHECK(sections[i]->resource == before[i] && !sections[i]->managed.get()->behind);
	CHECK(counters.reduced + counters.released + counters.restored == moved);
	sections.clear();
	Drop();
	printf("PASS nothing moves while there is room\n");
}

static void ReleasesLongestUnusedFirst()
{
	std::vector<std::unique_ptr<Section>> sections;
	for (int i = 0; i < 6; i++) {
		sections.push_back(std::make_unique<Section>(Write(L"order/" + std::to_wstring(i) + L".dds", Dds(DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11))));
		Frames(6, 1000, [&] { for (int k = 0; k <= i; k++) if (k >= 3) sections[k]->Use(TextureUse::Material); });
	}
	const uint64_t one = sections[0]->managed.get()->BytesAt(0);
	// Room for about four: the first two go down, and what is in use stays.
	test_budget = (uint64_t)(counters.texture_bytes / 0.95) - one;
	Frames(8, 250, [&] { for (int k = 3; k < 6; k++) sections[k]->Use(TextureUse::Material); });
	CHECK(sections[0]->managed.get()->level == 2 && sections[1]->managed.get()->level == 2);
	for (int k = 3; k < 6; k++)
		CHECK(sections[k]->managed.get()->level == 0);
	sections.clear();
	Drop();
	printf("PASS unused textures go first, the longest unused before the rest\n");
}

static void TakesBackWhatTheDriverKeeps()
{
	std::vector<std::unique_ptr<Section>> sections;
	for (int i = 0; i < 6; i++)
		sections.push_back(std::make_unique<Section>(Write(L"trim/" + std::to_wstring(i) + L".dds", Dds(DXGI_FORMAT_BC7_UNORM, 1024, 1024, 1))));
	auto use = [&] { for (int i = 2; i < 6; i++) sections[i]->Use(TextureUse::Material); };

	// The first two go, and everything they held stays with the driver:
	Frames(30, 1000, use);
	test_game = 1ull << 30;
	test_budget = (uint64_t)((test_game + counters.texture_bytes) / 0.95) - kMiB;
	test_kept = 0;
	for (int i = 0; i < 200; i++) {
		const unsigned released = counters.released;
		Frames(1, 50, use);
		if (counters.released != released)
			test_kept += 100 * kMiB;
	}
	CHECK(test_trims == 1 && !test_kept && counters.out == 2);
	for (int i = 2; i < 6; i++)
		CHECK(sections[i]->resource);
	sections.clear();
	Drop();
	printf("PASS what the driver keeps is taken back before more is released\n");
}

static void KeepsToTheShareOnScreen()
{
	std::vector<std::unique_ptr<Section>> sections;
	auto use = [&] { for (auto &section : sections) section->Use(TextureUse::Material); };
	std::vector<std::vector<uint8_t>> files;
	for (int i = 0; i < 6; i++) {
		files.push_back(Dds(DXGI_FORMAT_BC7_UNORM, 2048, 2048, 12));
		sections.push_back(std::make_unique<Section>(Write(L"share/" + std::to_wstring(i) + L".dds", files.back())));
	}
	const uint64_t mods = counters.texture_bytes;

	// The game takes the card. Mod textures on screen are within their half:
	test_budget = mods * 3;
	test_game = test_budget;
	Frames(400, 50, use);
	CHECK(counters.smaller == 0 && counters.out == 0);
	test_game = 0;
	Frames(20, 50, use);

	// They take more than their half, but what just went off screen is enough:
	{
		Section other(Write(L"share/other.dds", Dds(DXGI_FORMAT_BC7_UNORM, 2048, 2048, 1)));
		other.Use(TextureUse::View); // Read by position, so it cannot be reduced
		test_budget = mods * 2;
		test_game = (uint64_t)(mods * 0.84);
		const unsigned before = counters.reduced;
		Frames(40, 50, [&] { use(); other.Use(TextureUse::View); });
		Frames(100, 50, use);
		CHECK(!other.resource && counters.reduced == before);
	}
	RetainSharedFileResources({});
	RetainSharedFileResources({});

	// Now the card is short all the same:
	test_budget = mods * 3 / 2;
	test_game = test_budget / 2;
	Frames(400, 50, use);
	CHECK(counters.smaller > 0 && counters.out == 0);
	CHECK(counters.texture_bytes + test_game <= test_budget);
	const unsigned reduced = counters.reduced;
	Frames(1000, 50, use);
	CHECK(counters.reduced == reduced); // No back and forth

	// And back, once there is room:
	test_game = 0;
	Settle(use);
	Frames(200, 50, use);
	Settle(use);
	for (size_t i = 0; i < sections.size(); i++)
		CHECK(Same(sections[i]->Use(TextureUse::Material).Get(), files[i], 0));
	sections.clear();
	Drop();
	printf("PASS textures on screen are reduced only beyond their share, and come back\n");
}

static void LimitsTheSize()
{
	const struct { Shape shape; UINT level; } cases[] = {
		{ { "BC7", DXGI_FORMAT_BC7_UNORM, 4096, 2048, 13, 1, 4 }, 2 },
		{ { "within", DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11, 1, 3 }, 0 },
		{ { "without mips", DXGI_FORMAT_BC1_UNORM, 4096, 4096, 1, 1, 0 }, 0 },
		{ { "not whole blocks", DXGI_FORMAT_BC1_UNORM, 2056, 2056, 12, 1, 1 }, 0 },
		{ { "thin", DXGI_FORMAT_BC7_UNORM, 4096, 8, 13, 1, 1 }, 0 },
		{ { "RGBA8", DXGI_FORMAT_R8G8B8A8_UNORM, 2048, 2048, 12, 1, 4 }, 1 },
	};
	Configure("; comment\r\n[VideoMemory]\r\ntexture_max_size = 1024\r\n");
	CHECK(s.settings.max_size == 1024 && s.settings.budget && !s.settings.background_load);
	for (const auto &test : cases) {
		const std::vector<uint8_t> file = Dds(test.shape.format, test.shape.width, test.shape.height, test.shape.mips);
		const std::wstring path = Write(L"limit/a.dds", file);
		{
			Section section(path);
			CHECK(section.managed.get()->level == test.level && !section.managed.get()->behind);
			CHECK(Same(section.Use(TextureUse::Material).Get(), file, test.level));
			D3D11_TEXTURE2D_DESC desc = Desc(section.resource);
			Textures::OriginalDesc(section.resource, &desc);
			CHECK(desc.Width == test.shape.width && desc.Height == test.shape.height && desc.MipLevels == test.shape.mips);
			// A section that copies the same file gets all of it, and so does
			// everything that shares the texture with it:
			Section copies(path, TextureUse::Full, false);
			CHECK(Same(copies.resource, file, 0) && copies.resource == section.resource);
			CHECK(Same(section.Use(TextureUse::Material).Get(), file, 0));
		}
		Drop();
		Configure("texture_max_size=1024");
	}

	// Read by position elsewhere: full size from the first use on.
	const std::vector<uint8_t> file = Dds(DXGI_FORMAT_BC7_UNORM, 4096, 2048, 13);
	const std::wstring path = Write(L"limit/a.dds", file);
	{
		Section section(path);
		CHECK(section.managed.get()->level == 2);
		CHECK(Same(section.Use(TextureUse::View).Get(), file, 0));
		CHECK(Same(section.Use(TextureUse::Material).Get(), file, 0));
		Section other(Write(L"limit/b.dds", Dds(DXGI_FORMAT_BC7_UNORM, 4096, 2048, 13)), TextureUse::View);
		CHECK(other.managed.get()->level == 0);
	}
	Drop();

	// Changed while loaded, as F10 does:
	{
		Section section(path);
		auto use = [&] { section.Use(TextureUse::Material); };
		Configure("texture_max_size=2048");
		Settle(use);
		CHECK(section.managed.get()->level == 1 && Same(section.resource, file, 1));
		Configure("texture_max_size=1024");
		Settle(use);
		CHECK(section.managed.get()->level == 2 && Same(section.resource, file, 2));
		Configure("texture_max_size=off");
		Settle(use);
		CHECK(section.managed.get()->level == 0 && Same(section.resource, file, 0));
	}
	Drop();
	printf("PASS texture_max_size starts at a stored level and leaves the rest alone\n");
}

static void HandsTexturesOn()
{
	const std::vector<uint8_t> file = Dds(DXGI_FORMAT_BC7_UNORM, 2048, 2048, 12);
	{
		Section section(Write(L"hand/a.dds", file)), other;
		FileTexture *handed = nullptr;
		auto assign = [&] {
			const ComPtr<ID3D11Resource> resource = section.Use(TextureUse::Reference, nullptr, &handed);
			CHECK(handed == section.managed.get());
			other.managed.Set(handed);
			if (other.resource != resource.Get()) {
				if (other.resource)
					other.resource->Release();
				if ((other.resource = resource.Get()))
					other.resource->AddRef();
			}
		};
		assign();
		CHECK(other.resource == section.resource);
		Squeeze();
		CHECK(!other.resource && !section.resource);
		Relax();
		assign(); // Handing it on does not bring it back
		CHECK(!other.resource && !section.resource);
		CHECK(other.Use(TextureUse::Material) && other.resource == section.resource);
		Settle([&] { other.Use(TextureUse::Material); });
		CHECK(Same(other.resource, file, 0) && other.resource == section.resource);

		// Something is copied into it: it is left as it is from now on.
		Textures::Pin(other.managed);
		other.managed.Reset();
		CHECK(other.resource && other.resource == section.resource);
		Squeeze();
		CHECK(other.resource && other.resource == section.resource);
	}
	Drop();
	printf("PASS a texture handed to another resource stays one texture\n");
}

static void SurvivesItsFile()
{
	const std::vector<uint8_t> file = Dds(DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11), plain = Dds(DXGI_FORMAT_BC7_UNORM, 512, 512, 1);
	const std::vector<uint8_t> bitmap = Bitmap(400, 300);

	// The folder is renamed while the texture is out:
	{
		Section section(Write(L"files/mod/a.dds", file));
		Squeeze();
		CHECK(!section.resource);
		Relax();
		fs::remove_all(folder / L"files/DISABLED_mod");
		fs::rename(folder / L"files/mod", folder / L"files/DISABLED_mod");
		CHECK(Same(section.Use(TextureUse::Full).Get(), file, 0));
		// It is not where it was, so it is kept in system memory next time:
		Squeeze();
		CHECK(!section.resource && section.managed.get()->parked);
		fs::remove_all(folder / L"files/DISABLED_mod");
		Relax();
		CHECK(Same(section.Use(TextureUse::Material).Get(), file, 0) && !section.managed.get()->parked);
	}
	Drop();

	// Saved again with other contents of the same size, and then with another size:
	{
		std::vector<uint8_t> changed = file;
		changed[1000] ^= 1;
		Section section(Write(L"files/b.dds", file)), other(Write(L"files/c.dds", plain));
		Squeeze();
		CHECK(!section.resource && !other.resource);
		Relax();
		Write(L"files/b.dds", changed);
		CHECK(Same(section.Use(TextureUse::Full).Get(), changed, 0));
		Write(L"files/c.dds", file);
		CHECK(!other.Use(TextureUse::Material) && other.managed.get()->lost);
		FileTexture *handed = nullptr;
		CHECK(!other.Use(TextureUse::Material, nullptr, &handed) && !handed);
	}
	Drop();

	// A picture has no levels to go down to, and is slow to decode again:
	{
		Section section(Write(L"files/d.bmp", bitmap));
		CHECK(section.managed && Same(section.resource, bitmap, 0));
		Squeeze();
		CHECK(!section.resource && section.managed.get()->parked);
		Relax();
		CHECK(Same(section.Use(TextureUse::Material).Get(), bitmap, 0));
	}
	Drop();
	printf("PASS renamed, removed and changed files\n");
}

static void LoadsBehindTheGame()
{
	std::vector<std::vector<uint8_t>> files;
	std::vector<std::wstring> paths;
	for (int i = 0; i < 24; i++) {
		// Every fourth is a copy of the one before it, in another file:
		files.push_back(i % 4 == 3 ? files.back() : Dds(shapes[i % 10].format, shapes[i % 10].width, shapes[i % 10].height, shapes[i % 10].mips));
		paths.push_back(Write(L"later/" + std::to_wstring(i) + L".dds", files.back()));
	}
	const std::vector<uint8_t> bitmap = Bitmap(256, 128);
	paths.push_back(Write(L"later/picture.bmp", bitmap));
	files.push_back(bitmap);

	Configure("background_load=on");
	const unsigned later = counters.loaded_later;
	{
		std::vector<std::unique_ptr<Section>> sections;
		for (const std::wstring &path : paths)
			sections.push_back(std::make_unique<Section>(path));
		FileTexture *pending = nullptr;
		for (auto &section : sections) {
			CHECK(!section->resource);
			CHECK(!section->Use(TextureUse::Material, nullptr, &pending) && pending == section->managed.get());
		}
		// One that cannot wait does not:
		CHECK(Same(sections[5]->Use(TextureUse::View).Get(), files[5], 0));
		Settle([&] { for (auto &section : sections) section->Use(TextureUse::Material); });
		for (size_t i = 0; i < sections.size(); i++)
			CHECK(Same(sections[i]->Use(TextureUse::Material).Get(), files[i], 0));
		for (size_t i = 3; i < 24; i += 4)
			CHECK(sections[i]->resource == sections[i - 1]->resource && sections[i]->managed.get() == sections[i - 1]->managed.get());
		CHECK(counters.textures == 19 && counters.loaded_later == later + 18);
	}
	Drop();

	// The one an identical file was loaded into may be out by now:
	Configure("background_load=on");
	{
		Section first(paths[0]);
		Settle([&] { first.Use(TextureUse::Material); });
		for (const TextureUse use : { TextureUse::Material, TextureUse::View }) {
			Squeeze();
			CHECK(!first.resource);
			Relax();
			Section second(Write(use == TextureUse::View ? L"later/view.dds" : L"later/again.dds", files[0]));
			CHECK(!second.resource && second.managed.get() != first.managed.get());
			if (use == TextureUse::Material)
				Settle([&] { second.Use(use); });
			CHECK(Same(second.Use(use).Get(), files[0], 0));
			CHECK(second.resource == first.resource && second.managed.get() == first.managed.get());
		}
	}
	Drop();

	// A reload in the middle of it, and then another that leaves nothing:
	Configure("background_load=on");
	for (int round = 0; round < 12; round++) {
		std::vector<std::unique_ptr<Section>> sections;
		for (int again = 0; again < 2; again++) {
			sections.clear();
			RetainSharedFileResources({});
			for (const std::wstring &path : paths)
				sections.push_back(std::make_unique<Section>(path));
			Sleep(round * 3);
			if (round & 1)
				Frames(1);
		}
		if (round & 2)
			continue;
		Settle([&] { for (auto &section : sections) section->Use(TextureUse::Material); });
		for (size_t i = 0; i < sections.size(); i++)
			CHECK(Same(sections[i]->Use(TextureUse::Material).Get(), files[i], 0));
	}
	Settle();
	Drop();
	printf("PASS textures load behind the game, identical files once\n");
}

static void ReloadsWithoutLeaking()
{
	std::vector<std::vector<uint8_t>> files;
	std::vector<std::wstring> paths;
	std::unordered_set<std::wstring> lower;
	for (int i = 0; i < 12; i++) {
		files.push_back(Dds(shapes[i % 10].format, shapes[i % 10].width, shapes[i % 10].height, shapes[i % 10].mips));
		paths.push_back(Write(L"reload/" + std::to_wstring(i) + L".dds", files.back()));
		lower.insert(LowerPath(paths.back()));
	}
	std::vector<std::unique_ptr<Section>> sections;
	uint64_t bytes = 0;
	DWORD handles = 0;
	SIZE_T memory = 0;

	for (int round = 0; round < 25; round++) {
		// As ReloadConfig() does: the sections go, the textures stay.
		sections.clear();
		RetainSharedFileResources(lower);
		Textures::Configure();
		for (const std::wstring &path : paths)
			sections.push_back(std::make_unique<Section>(path));
		CHECK(counters.textures == paths.size());
		if (round & 1) { // Every other time with everything reduced or out
			Squeeze();
			CHECK(counters.texture_bytes < bytes / 8);
			Relax();
			continue;
		}
		Settle([&] { for (auto &section : sections) section->Use(TextureUse::Material); });
		for (size_t i = 0; i < sections.size(); i++)
			CHECK(Same(sections[i]->Use(TextureUse::Material).Get(), files[i], 0));
		context->Flush();

		PROCESS_MEMORY_COUNTERS_EX process{};
		DWORD now = 0;
		GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&process, sizeof(process));
		GetProcessHandleCount(GetCurrentProcess(), &now);
		if (round == 4) {
			handles = now;
			memory = process.PrivateUsage;
		}
		if (!bytes)
			bytes = counters.texture_bytes;
		CHECK(counters.texture_bytes == bytes);
		if (round == 24) {
			CHECK(now <= handles + 8);
			CHECK(process.PrivateUsage < memory + 24 * kMiB);
			printf("PASS 25 reloads: %u handles then %u, %.1f MiB of private memory then %.1f\n", handles, now,
					memory / (double)kMiB, process.PrivateUsage / (double)kMiB);
		}
	}
	sections.clear();
	Drop();
}

// Many textures used at random while the card comes and goes:
static void HoldsUpUnderChurn(bool background)
{
	constexpr int count = 40;
	std::vector<std::vector<uint8_t>> files;
	std::vector<std::unique_ptr<Section>> sections;
	std::mt19937 random(7);

	if (background)
		Configure("background_load=on");
	for (int i = 0; i < count; i++) {
		files.push_back(Dds(shapes[i % 11].format, shapes[i % 11].width, shapes[i % 11].height, shapes[i % 11].mips, shapes[i % 11].faces));
		sections.push_back(std::make_unique<Section>(Write(L"churn/" + std::to_wstring(i) + L".dds", files.back())));
	}
	Settle();
	const uint64_t all = counters.texture_bytes;
	unsigned checked = 0;
	for (int frame = 0; frame < 6000; frame++) {
		if (frame % 300 == 0)
			test_budget = all / 8 + random() % (all * 2);
		// Six at a time, for about 40 frames each:
		for (int k = 0; k < 6; k++) {
			Section &section = *sections[(frame / 40 * 7 + k * 5) % count];
			const TextureUse use = random() % 200 ? TextureUse::Material : TextureUse::Full;
			const ComPtr<ID3D11Resource> resource = section.Use(use);
			if (random() % 50 || !resource)
				continue;
			CHECK(Same(resource.Get(), files[(frame / 40 * 7 + k * 5) % count], section.managed.get()->level));
			checked++;
		}
		Frames(1, 50);
	}
	Relax();
	Settle([&] { for (auto &section : sections) section->Use(TextureUse::Material); });
	for (int i = 0; i < count; i++)
		CHECK(Same(sections[i]->Use(TextureUse::Material).Get(), files[i], 0));
	CHECK(counters.texture_bytes == all && counters.smaller == 0 && counters.out == 0);
	sections.clear();
	Drop();
	printf("PASS churn%s: %u bindings compared, %u reduced, %u released, %u restored\n", background ? " with background_load" : "",
			checked, counters.reduced.load(), counters.released.load(), counters.restored.load());
}

static void IgnoresPredication()
{
	const std::vector<uint8_t> file = Dds(DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11);
	ComPtr<ID3D11Predicate> predicate;
	const D3D11_QUERY_DESC query{ D3D11_QUERY_OCCLUSION_PREDICATE, 0 };
	{
		Section section(Write(L"predicate/a.dds", file));
		CHECK(SUCCEEDED(device->CreatePredicate(&query, &predicate)));
		context->Begin(predicate.Get());
		context->End(predicate.Get());
		context->SetPredication(predicate.Get(), FALSE); // Nothing was drawn, so copies are skipped
		Frames(6, 1000);
		test_budget = counters.texture_bytes + 1;
		Frames(3, 250);
		context->SetPredication(nullptr, FALSE);
		CHECK(section.managed.get()->level == 2 && Same(section.resource, file, 2));
	}
	Drop();
	printf("PASS copies are made whatever the game predicates\n");
}

#pragma region Made levels

// What a texture without mips becomes, checked against averages made here:
struct Plain {
	std::vector<uint8_t> file;
	pictures::Picture first;
	std::vector<pictures::Picture> levels;
	int codec;

	Plain(pictures::Kind kind, DXGI_FORMAT format, UINT width, UINT height, int codec = 7, uint32_t seed = 1) : codec(codec)
	{
		file = Dds(pictures::Make(kind, width, height, seed), format, codec);
		first = pictures::Decode(&file[148], width / 4 * pictures::BlockSize(codec), width, height, codec);
		levels = pictures::Levels(first, 12, format == DXGI_FORMAT_BC7_UNORM_SRGB || format == DXGI_FORMAT_BC3_UNORM_SRGB);
	}

	// In decibels, all levels of a resource that starts at `level` together.
	// The first one of them all has to be that of the file:
	double Closeness(ID3D11Resource *resource, UINT level) const
	{
		D3D11_TEXTURE2D_DESC desc = Desc(resource);
		const UINT size = pictures::BlockSize(codec);
		ComPtr<ID3D11Texture2D> copy;
		double sum = 0, texels = 0;

		CHECK(desc.Width == first.width >> level && desc.Height == first.height >> level);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &copy)));
		context->CopyResource(copy.Get(), resource);
		for (UINT mip = 0; mip < desc.MipLevels; mip++) {
			D3D11_MAPPED_SUBRESOURCE map;
			const UINT width = std::max(desc.Width >> mip, 1u), height = std::max(desc.Height >> mip, 1u);
			CHECK(SUCCEEDED(context->Map(copy.Get(), mip, D3D11_MAP_READ, 0, &map)));
			if (!level && !mip) {
				for (UINT y = 0; y < height / 4; y++)
					CHECK(!memcmp((const uint8_t*)map.pData + (size_t)y * map.RowPitch, &file[148 + (size_t)y * width / 4 * size], width / 4 * size));
			} else {
				const pictures::Picture made = pictures::Decode((const uint8_t*)map.pData, map.RowPitch, width, height, codec);
				CHECK(!made.texels.empty());
				sum += made.texels.size() / std::pow(10, pictures::Psnr(levels[level + mip], made, 0, codec == 5 ? 1 : 3) / 10);
				texels += made.texels.size();
			}
			context->Unmap(copy.Get(), mip);
		}
		return -10 * std::log10(sum / texels);
	}
};

static bool SaysItIs(ID3D11Resource *resource, UINT width, UINT height, UINT mips)
{
	D3D11_TEXTURE2D_DESC desc = Desc(resource);
	Textures::OriginalDesc(resource, &desc);
	return desc.Width == width && desc.Height == height && desc.MipLevels == mips;
}

static void GoesDownWithoutMips()
{
	const struct { const char *name; pictures::Kind kind; DXGI_FORMAT format; int codec; } cases[] = {
		{ "BC7 sRGB", pictures::Kind::Cloth, DXGI_FORMAT_BC7_UNORM_SRGB, 7 },
		{ "BC7", pictures::Kind::Mask, DXGI_FORMAT_BC7_UNORM, 7 },
		{ "BC5", pictures::Kind::Normal, DXGI_FORMAT_BC5_UNORM, 5 },
		{ "BC3 sRGB", pictures::Kind::Cutout, DXGI_FORMAT_BC3_UNORM_SRGB, 3 },
	};
	for (const auto &test : cases) {
		const Plain plain(test.kind, test.format, 2048, 512, test.codec);
		const std::wstring path = Write(L"plain/a.dds", plain.file);
		{
			// On screen, one level at a time. The game leaves no room for it:
			Section section(path);
			auto use = [&] { section.Use(TextureUse::Material); };
			const FileTexture &texture = *section.managed.get();
			const void *const identity = Textures::Identity(section.resource);
			const unsigned shrunk = counters.shrunk, reduced = counters.reduced;
			const uint64_t whole = counters.texture_bytes;

			Frames(20, 50, use);
			s.settings.game_share = 80;
			test_budget = whole * 3;
			test_game = test_budget - whole;
			Frames(50, 50, use);
			CHECK(!texture.level && !texture.making); // Not before it has been short for 3 seconds
			for (int i = 0; i < 100 && !texture.level; i++)
				Frames(1, 50, use);
			CHECK(texture.level == 1 && texture.made && counters.shrunk == shrunk + 1 && counters.reduced == reduced + 1);
			CHECK(SaysItIs(section.resource, 2048, 512, 1) && Textures::Identity(section.resource) == identity);
			const double close = plain.Closeness(section.resource, 1);
			printf("  %-8s one level down %.1f dB, %.1f MiB instead of %.1f\n", test.name, close,
					texture.BytesNow() / (double)kMiB, whole / (double)kMiB);
			CHECK(close > kMinDecibels && Desc(section.resource).MipLevels == 11);
			context->Flush();
			CHECK(counters.texture_bytes == texture.BytesNow()); // What it was is gone

			// Still short: the next one is there already. And no further:
			test_game = test_budget = whole;
			Frames(300, 50, use);
			CHECK(texture.level == 2 && texture.made && counters.shrunk == shrunk + 1 && counters.reduced == reduced + 2);
			CHECK(plain.Closeness(section.resource, 2) > kMinDecibels - 4); // Passed along with the one above it

			// Room again. It comes from its file:
			test_game = 0;
			test_budget = 1ull << 40;
			Settle(use);
			CHECK(!texture.level && !texture.made && Same(section.Use(TextureUse::Material).Get(), plain.file, 0));
			CHECK(counters.texture_bytes == whole && Textures::Identity(section.resource) == identity);

			// Off screen, two levels at once, and in use again at once:
			Frames(6, 1000);
			test_budget = whole + 1;
			s.settings.game_share = 50;
			Frames(3, 250);
			CHECK(texture.level == 2 && counters.shrunk == shrunk + 2);
			CHECK(plain.Closeness(section.resource, 2) > kMinDecibels - 4);
			CHECK(section.Use(TextureUse::Material) && texture.level == 2);
			test_budget = 1ull << 40;
			// Read by position, it does not wait for anything:
			if (test.codec == 7)
				CHECK(Same(section.Use(TextureUse::View).Get(), plain.file, 0) && texture.whole);
			Settle(use);
			CHECK(Same(section.Use(TextureUse::Material).Get(), plain.file, 0));

			// Unused for long it goes out, without being made smaller first:
			Frames(30, 1000);
			const unsigned released = counters.released;
			test_budget = whole + 1;
			Frames(3, 250);
			CHECK(!section.resource && counters.released == released + 1 && counters.shrunk == shrunk + 2);
			test_budget = 1ull << 40;
			CHECK(Same(section.Use(TextureUse::Material).Get(), plain.file, 0));
		}
		Drop();
	}
	printf("PASS textures without mips go down like the others, and come back bit for bit\n");
}

static void LeavesWhatItWouldSpoil()
{
	const std::vector<uint8_t> random = Dds(pictures::Make(pictures::Kind::Random, 1024, 1024), DXGI_FORMAT_BC7_UNORM);
	const Plain narrow(pictures::Kind::Cloth, DXGI_FORMAT_BC7_UNORM, 2048, 128);
	{
		// Nothing can compress it: it is tried once, and stays what it was.
		Section section(Write(L"spoil/a.dds", random)), table(Write(L"spoil/b.dds", narrow.file));
		ID3D11Resource *const original = section.resource;
		const unsigned refused = counters.refused, shrunk = counters.shrunk;
		auto use = [&] { table.Use(TextureUse::Material); };
		Frames(6, 1000, use);
		test_budget = counters.texture_bytes + 1;
		Frames(20, 250, use);
		CHECK(counters.refused == refused + 1 && counters.shrunk == shrunk);
		CHECK((section.resource == original && Same(original, random, 0)) || !section.resource);
		CHECK(!section.managed.get()->deepest && !table.managed.get()->deepest && Same(table.resource, narrow.file, 0));
		Frames(20, 1000, use);
		CHECK(!section.resource);
		Relax();
		CHECK(Same(section.Use(TextureUse::Material).Get(), random, 0));
	}
	Drop();
	printf("PASS what would come out badly is left alone\n");
}

static void CompletesChains()
{
	const Plain cloth(pictures::Kind::Cloth, DXGI_FORMAT_BC7_UNORM_SRGB, 1024, 2048), relief(pictures::Kind::Normal, DXGI_FORMAT_BC5_UNORM, 1024, 1024, 5);
	const std::vector<uint8_t> complete = Dds(DXGI_FORMAT_BC7_UNORM, 1024, 1024, 11), small_one = Dds(pictures::Make(pictures::Kind::Cloth, 128, 128), DXGI_FORMAT_BC7_UNORM);

	// Without being asked to, nothing of the kind:
	{
		Section section(Write(L"chain/a.dds", cloth.file));
		const ID3D11Resource *const original = section.resource;
		Frames(200, 50, [&] { section.Use(TextureUse::Material); });
		CHECK(section.resource == original && s.making.empty());
	}
	Drop();

	Configure("mips=on");
	CHECK(s.settings.mips);
	{
		Section section(Write(L"chain/a.dds", cloth.file)), normal(Write(L"chain/b.dds", relief.file)), other(Write(L"chain/c.dds", complete)),
				least(Write(L"chain/d.dds", small_one)), read(Write(L"chain/e.dds", cloth.file)), unused(Write(L"chain/f.dds", relief.file));
		ID3D11Resource *const original = section.resource, *const there = other.resource, *const tiny = least.resource;
		CHECK(read.managed.get() == section.managed.get() && unused.managed.get() == normal.managed.get()); // Identical files
		Section alone(Write(L"chain/g.dds", Dds(pictures::Make(pictures::Kind::Cloth, 512, 512, 3), DXGI_FORMAT_BC7_UNORM)));
		ID3D11Resource *const never = alone.resource;
		auto use = [&] { section.Use(TextureUse::Material); normal.Use(TextureUse::Material); other.Use(TextureUse::Material); least.Use(TextureUse::Material); };
		const unsigned chained = counters.chained;
		const uint64_t before = counters.texture_bytes;

		use();
		CHECK(section.resource == original);
		Frames(60, 50, use);
		ComPtr<ID3D11ShaderResourceView> view;
		ComPtr<ID3D11Resource> now = section.Use(TextureUse::Material, &view);
		D3D11_SHADER_RESOURCE_VIEW_DESC desc;
		view->GetDesc(&desc);
		CHECK(now.Get() != original && Desc(now.Get()).MipLevels == 12 && desc.Texture2D.MipLevels == 12);
		CHECK(counters.chained == chained + 2 && !section.managed.get()->level && counters.smaller == 0);
		const double close = cloth.Closeness(now.Get(), 0), slopes = relief.Closeness(normal.resource, 0);
		printf("  chains below %.1f and %.1f dB, %.1f MiB more for %.1f\n", close, slopes,
				counters.chained_bytes / (double)kMiB, before / (double)kMiB);
		CHECK(close > kMinDecibels && slopes > kMinDecibels);
		CHECK(SaysItIs(now.Get(), 1024, 2048, 1) && SaysItIs(normal.resource, 1024, 1024, 1));
		CHECK(other.resource == there && least.resource == tiny && alone.resource == never);
		context->Flush();
		now.Reset();
		view.Reset();
		CHECK(counters.texture_bytes > before && counters.texture_bytes < before * 3 / 2);

		// Bound where it may be read by position, it is the file again:
		now = read.Use(TextureUse::View);
		CHECK(Desc(now.Get()).MipLevels == 1 && Same(now.Get(), cloth.file, 0) && section.resource == now.Get());
		Frames(60, 50, use);
		CHECK(section.resource == now.Get()); // And stays so

		// Short of memory it goes down by what is there:
		Settle(use);
		const unsigned shrunk = counters.shrunk;
		Frames(6, 1000);
		test_budget = counters.texture_bytes / 2;
		Frames(3, 250);
		CHECK(alone.managed.get()->level == 2 && counters.shrunk == shrunk + 1);
		CHECK(normal.managed.get()->level == 2 && relief.Closeness(normal.resource, 2) > kMinDecibels);
		Relax();
		Settle(use);
		Frames(60, 50, use);
		CHECK(!normal.managed.get()->level && normal.managed.get()->made && relief.Closeness(normal.resource, 0) > kMinDecibels);

		// Turned off while it is there:
		Configure(nullptr);
		Frames(4, 50, use);
		CHECK(!normal.managed.get()->made && Desc(normal.resource).MipLevels == 1 && Same(normal.resource, relief.file, 0));
		alone.Use(TextureUse::Full);
		context->Flush();
		CHECK(counters.texture_bytes == before);
	}
	Drop();

	// Not while there is no room for it, and not for long once the room is gone:
	Configure("mips=on");
	{
		Section section(Write(L"chain/a.dds", cloth.file));
		auto use = [&] { section.Use(TextureUse::Material); };
		const ID3D11Resource *const original = section.resource;
		test_budget = 64 * kMiB;
		test_game = test_budget / 100 * 91;
		Frames(100, 50, use);
		CHECK(!s.tight && section.resource == original && counters.texture_bytes == section.managed.get()->Bytes(0, false));
		test_game = 0;
		Frames(100, 50, use);
		CHECK(section.managed.get()->made);

		// Its file changes, and it goes out to system memory without them:
		Write(L"chain/a.dds", small_one);
		Squeeze();
		CHECK(!section.resource && section.managed.get()->parked);
		Relax();
		const ComPtr<ID3D11Resource> back = section.Use(TextureUse::Material);
		CHECK(Desc(back.Get()).MipLevels == 1 && Same(back.Get(), cloth.file, 0));
	}
	Drop();
	printf("PASS mips=on completes the chain of what the game samples, the first level as it is\n");
}

// Whatever happens to a texture while its levels are being made:
static void IsInterrupted()
{
	const std::vector<uint8_t> file = Dds(pictures::Make(pictures::Kind::Cloth, 256, 256), DXGI_FORMAT_BC7_UNORM_SRGB, 4096, 2048, 1);
	const std::wstring path = Write(L"cut/a.dds", file);
	for (int how = 0; how < 7; how++) {
		Configure("mips=on");
		{
			auto section = std::make_unique<Section>(path);
			auto use = [&] { if (section) section->Use(TextureUse::Material); };
			const unsigned chained = counters.chained;
			for (int i = 0; i < 100 && (s.making.empty() || !s.making[0].started); i++)
				Frames(1, 50, use);
			CHECK(s.making.size() == 1 && !s.making[0].job.done && counters.chained == chained);
			ID3D11Resource *const original = section->resource;
			switch (how) {
			case 0: // Used by position
				CHECK(section->Use(TextureUse::View).Get() == original);
				break;
			case 1: // Copied into
				Textures::Pin(section->managed);
				break;
			case 2: // Dropped by a reload
				section.reset();
				RetainSharedFileResources({});
				RetainSharedFileResources({});
				break;
			case 3: // Not wanted any more
				Configure(nullptr);
				break;
			case 4: // No room any more
				test_budget = 1ull << 30;
				test_game = test_budget;
				s.next_sample = 0;
				break;
			case 5: // Given another resource by something else
				section->managed.get()->Load(0);
				CHECK(section->resource != original);
				break;
			case 6: { // The game has another device by now
				const ComPtr<ID3D11Device> first = device;
				const ComPtr<ID3D11DeviceContext> first_context = context;
				CHECK(SUCCEEDED(CreateDevice(D3D_DRIVER_TYPE_WARP)));
				s.mips.Prepare(device.Get(), DXGI_FORMAT_BC7_UNORM);
				device = first;
				context = first_context;
				break;
			}
			}
			if (section && how < 5)
				CHECK(section->resource == original);
			Frames(1, 50, use);
			if (how == 6) { // Its shader is compiled again
				while (!s.making.empty())
					Frames(1, 50, use);
				CHECK(s.mips.Prepare(device.Get(), DXGI_FORMAT_BC7_UNORM_SRGB) == TextureMips::Answer::There);
			}
			CHECK(s.making.empty() || how == 5);
			Frames(8, 50);
			if (section && how != 4) {
				if (how == 5)
					Frames(100, 50, use);
				CHECK(counters.chained == chained + (how == 5));
				CHECK(Same(section->Use(TextureUse::Full).Get(), file, 0));
			}
			context->Flush();
			if (!section)
				CHECK(!counters.texture_bytes);
		}
		Drop();
	}
	printf("PASS a texture can be used, dropped or taken back while its levels are made\n");
}

// Many of them at random, with the card coming and going:
static void MadeLevelsHoldUpUnderChurn(bool chains)
{
	constexpr int count = 24, kinds = 6;
	std::vector<Plain> plains;
	std::vector<std::unique_ptr<Section>> sections;
	std::mt19937 random(11);

	for (int i = 0; i < kinds; i++)
		plains.emplace_back(i % 3 == 0 ? pictures::Kind::Cloth : i % 3 == 1 ? pictures::Kind::Mask : pictures::Kind::Cutout,
				i % 2 ? DXGI_FORMAT_BC7_UNORM : DXGI_FORMAT_BC7_UNORM_SRGB, i < 3 ? 1024 : 512, i % 2 ? 1024 : 512, 7, i + 1);
	for (int i = 0; i < count; i++) {
		// The last block is one of its own, so no two files are the same:
		std::vector<uint8_t> file = plains[i % kinds].file;
		uint8_t *const block = &file[file.size() - 16];
		memset(block, 0, 16);
		pictures::Put(block, 0, 7, 0x40);
		pictures::Put(block, 7, 7, i);
		sections.push_back(std::make_unique<Section>(Write(L"made/" + std::to_wstring(i) + L".dds", file)));
	}
	if (chains)
		Configure("mips=on");
	const uint64_t all = counters.texture_bytes;
	const unsigned shrunk = counters.shrunk, chained = counters.chained;
	unsigned checked = 0;
	for (int frame = 0; frame < 4000; frame++) {
		if (frame % 300 == 0)
			test_budget = all / 6 + random() % (all * 2);
		for (int k = 0; k < 6; k++) {
			const int which = (frame / 40 * 7 + k * 5) % count;
			Section &section = *sections[which];
			const ComPtr<ID3D11Resource> resource = section.Use(random() % 400 ? TextureUse::Material : TextureUse::Full);
			if (random() % 50 || !resource)
				continue;
			const D3D11_TEXTURE2D_DESC desc = Desc(resource.Get());
			const FileTexture &texture = *section.managed.get();
			CHECK(desc.Width == texture.width >> texture.level && desc.MipLevels == (texture.made ? texture.full : 1) - texture.level);
			CHECK(!texture.whole || (!texture.made && !texture.level));
			if (texture.level && !(random() % 8))
				CHECK(plains[which % kinds].Closeness(resource.Get(), texture.level) > kMinDecibels - 4);
			checked++;
		}
		Frames(1, 50);
	}
	Configure(nullptr);
	Relax();
	Settle([&] { for (auto &section : sections) section->Use(TextureUse::Material); });
	for (int i = 0; i < count; i++) {
		const ComPtr<ID3D11Resource> resource = sections[i]->Use(TextureUse::Material);
		CHECK(Desc(resource.Get()).MipLevels == 1 && Desc(resource.Get()).Width == plains[i % kinds].first.width);
	}
	context->Flush(); // Until then the last ones replaced are still there
	CHECK(s.making.empty() && !s.freeing && !s.going && counters.texture_bytes == all && counters.smaller == 0 && counters.out == 0);
	sections.clear();
	Drop();
	printf("PASS churn without mips%s: %u bindings compared, %u made smaller, %u chains\n", chains ? ", mips=on" : "",
			checked, counters.shrunk - shrunk, counters.chained - chained);
}

#pragma endregion Made levels

#pragma region Card

static uint64_t Used()
{
	Reading reading;
	context->Flush();
	for (int i = 0; i < 20; i++) { // Destruction waits for the GPU
		Sleep(20);
		context->Flush();
	}
	CHECK(ReadMemory(device.Get(), &reading));
	return reading.used;
}

static double PrivateMiB()
{
	PROCESS_MEMORY_COUNTERS_EX process{};
	GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&process, sizeof(process));
	return process.PrivateUsage / (double)kMiB;
}

// Forty textures without mips on screen while the card runs short, and with
// mips=on. At the pace of a game, with the real clock:
static void MeasureMade()
{
	constexpr int count = 40;
	constexpr UINT side = 4096;
	const pictures::Picture tile = pictures::Make(pictures::Kind::Cloth, 1024, 1024);
	std::vector<std::unique_ptr<Section>> sections;
	const uint64_t empty = Used();
	for (int i = 0; i < count; i++) {
		const std::vector<uint8_t> file = Dds(tile, DXGI_FORMAT_BC7_UNORM_SRGB, side, side, i);
		sections.push_back(std::make_unique<Section>(Write(L"card/made" + std::to_wstring(i) + L".dds", file)));
	}
	auto use = [&] { for (auto &section : sections) section->Use(TextureUse::Material); };
	auto run = [&](const char *what, const std::function<bool()> &until) {
		LARGE_INTEGER start;
		double longest = 0, sum = 0;
		unsigned frames = 0;
		QueryPerformanceCounter(&start);
		for (; frames < 6000 && !until(); frames++) {
			LARGE_INTEGER frame;
			use();
			test_clock += 16;
			QueryPerformanceCounter(&frame);
			Textures::Tick(context.Get());
			const double took = MsSince(frame);
			longest = std::max(longest, took);
			sum += took;
			context->Flush();
			Sleep(8);
		}
		printf("%s: %u frames, each %.3f ms of the thread that renders, %.2f at most; counted %.0f MiB, card %.0f MiB\n", what, frames,
				sum / std::max(frames, 1u), longest, counters.texture_bytes / (double)kMiB, (Used() - empty) / (double)kMiB);
	};
	auto reached = [&](unsigned number) {
		return [&, number] {
			unsigned there = 0;
			for (auto &section : sections)
				there += section->managed.get()->made;
			return there >= number && s.making.empty();
		};
	};
	test_game = 0;
	run("40 textures of 4096x4096 without mips", [&] { static int frames = 0; return ++frames > 300; });
	test_budget = counters.texture_bytes / 2;
	run("Room for half of that", [&] { return counters.texture_bytes < test_budget && s.making.empty(); });
	test_budget = 1ull << 40;
	run("Room again", [&] { return !counters.smaller; });
	Configure("mips=on");
	run("mips=on", reached(count));
	printf("%u made smaller, %u chains, %u not good enough\n", counters.shrunk.load(), counters.chained.load(), counters.refused.load());
	sections.clear();
	Drop();
}

static void MeasureCard()
{
	constexpr int count = 40;
	std::vector<std::wstring> paths;
	std::vector<uint8_t> file = Dds(DXGI_FORMAT_BC7_UNORM, 4096, 4096, 13), flat = Dds(DXGI_FORMAT_BC7_UNORM, 4096, 4096, 1);
	for (int i = 0; i < count; i++) {
		// A quarter of them without mips:
		std::vector<uint8_t> &data = i % 4 == 3 ? flat : file;
		memcpy(&data[148], &i, sizeof(i));
		paths.push_back(Write(L"card/" + std::to_wstring(i) + L".dds", data));
	}
	const uint64_t empty = Used();
	std::vector<std::unique_ptr<Section>> sections;
	auto use = [&](size_t first, size_t last) {
		for (size_t i = first; i < last; i++)
			sections[i]->Use(TextureUse::Material);
	};
	auto line = [&](const char *what) {
		printf("%-64s card %6.0f MiB, counted %6.0f MiB, private %5.0f MiB\n", what, (Used() - empty) / (double)kMiB,
				counters.texture_bytes / (double)kMiB, PrivateMiB());
	};
	LARGE_INTEGER start;

	QueryPerformanceCounter(&start);
	for (const std::wstring &path : paths)
		sections.push_back(std::make_unique<Section>(path));
	printf("%d textures of 4096x4096 BC7 loaded in %.0f ms\n", count, MsSince(start));
	line("All of them, as before");

	// Short of memory with the first ten on screen:
	Frames(30, 1000, [&] { use(0, 10); });
	test_budget = counters.texture_bytes / 2;
	Frames(200, 250, [&] { use(0, 10); });
	line("Budget halved, ten of them on screen");
	Frames(40, 1000, [&] { use(0, 10); });
	test_budget = 10 * sections[0]->managed.get()->BytesAt(0) * 12 / 10;
	test_game = 0;
	Frames(200, 250, [&] { use(0, 10); });
	line("Room for little more than those ten");
	CHECK(counters.texture_bytes <= test_budget);
	{
		Sleep(5000);
		line("  five seconds later");
		QueryPerformanceCounter(&start);
		TrimMemory(device.Get());
		printf("Trim takes %.2f ms\n", MsSince(start));
		line("  trimmed");
	}

	// Another ten come on screen. What each one costs its first draw:
	test_budget = 1ull << 40;
	std::vector<double> quick, whole;
	for (size_t i = 10; i < 20; i++) {
		QueryPerformanceCounter(&start);
		sections[i]->Use(TextureUse::Material);
		(sections[i]->managed.get()->mips > 1 ? quick : whole).push_back(MsSince(start));
	}
	std::sort(quick.begin(), quick.end());
	std::sort(whole.begin(), whole.end());
	printf("Back on screen, the draw waits %.2f ms for a texture with mips (at most %.2f), %.2f ms for one without (at most %.2f)\n",
			quick[quick.size() / 2], quick.back(), whole[whole.size() / 2], whole.back());
	QueryPerformanceCounter(&start);
	Settle([&] { use(0, 20); });
	printf("Those with mips were at full size %.0f ms later, the slowest %.0f ms after it was asked for\n", MsSince(start),
			counters.longest_background_ms.load());
	line("Twenty of them back");
	sections.clear();
	Drop();

	for (const char *limit : { "texture_max_size=off", "texture_max_size=2048", "texture_max_size=1024", "texture_max_size=off",
			"texture_max_size=2048", "texture_max_size=1024" }) {
		TrimMemory(device.Get());
		Configure(limit);
		QueryPerformanceCounter(&start);
		for (const std::wstring &path : paths)
			sections.push_back(std::make_unique<Section>(path));
		printf("%s: loaded in %.0f ms\n", limit, MsSince(start));
		line("  ");
		sections.clear();
		Drop();
	}

	Configure("background_load=on");
	QueryPerformanceCounter(&start);
	for (const std::wstring &path : paths)
		sections.push_back(std::make_unique<Section>(path));
	const double asked = MsSince(start);
	double longest = 0;
	unsigned frames = 0;
	for (; s.outstanding; frames++) {
		LARGE_INTEGER frame;
		QueryPerformanceCounter(&frame);
		use(0, count);
		Frames(1);
		longest = std::max(longest, MsSince(frame));
		Sleep(5);
	}
	printf("background_load=on: the draws wait %.2f ms in all, %.0f ms until everything is there, longest frame of ours %.2f ms\n",
			asked, MsSince(start), longest);
	sections.clear();
	Drop();

	// Buffers: whether the usage changes what is kept, and where.
	for (const D3D11_USAGE usage : { D3D11_USAGE_DEFAULT, D3D11_USAGE_IMMUTABLE }) {
		const uint64_t before = Used();
		const double commit = PrivateMiB();
		std::vector<ComPtr<ID3D11Buffer>> buffers(64);
		{
			std::vector<uint8_t> data(8 * kMiB, 1);
			for (auto &buffer : buffers) {
				const D3D11_BUFFER_DESC desc{ (UINT)data.size(), usage, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_VERTEX_BUFFER };
				const D3D11_SUBRESOURCE_DATA initial{ data.data() };
				CHECK(SUCCEEDED(device->CreateBuffer(&desc, &initial, &buffer)));
			}
		}
		const uint64_t after = Used();
		DXGI_QUERY_VIDEO_MEMORY_INFO shared{};
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> any;
		ComPtr<IDXGIAdapter3> adapter;
		device.As(&dxgi);
		dxgi->GetAdapter(&any);
		any.As(&adapter);
		adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
		printf("512 MiB of %s buffers: %.0f MiB on the card, %.0f MiB of private memory, %.0f MiB shared\n",
				usage == D3D11_USAGE_DEFAULT ? "DEFAULT" : "IMMUTABLE", (after - before) / (double)kMiB, PrivateMiB() - commit,
				shared.CurrentUsage / (double)kMiB);
	}

	// What a binding costs while nothing moves:
	{
		Section section(paths[0]);
		QueryPerformanceCounter(&start);
		constexpr int rounds = 2000000;
		for (int i = 0; i < rounds; i++) {
			ID3D11View *view = nullptr;
			FileTexture *managed = nullptr;
			ID3D11Resource *resource = Textures::Use(section.managed, TextureUse::Material, DXGI_FORMAT_UNKNOWN, &view, &managed);
			view->Release();
			resource->Release();
		}
		const double bound = MsSince(start) * 1e6 / rounds;
		s.read_memory = ReadMemory;
		QueryPerformanceCounter(&start);
		for (int i = 0; i < 100000; i++) {
			test_clock += 16;
			Textures::Tick(context.Get());
		}
		printf("A binding takes %.0f ns, a frame %.0f ns\n", bound, MsSince(start) * 1e6 / 100000);
		s.read_memory = TestMemory;
	}
	Drop();
}

#pragma endregion Card

int main(int argc, char **argv)
{
#ifdef _DEBUG
	_CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_CHECK_EVERY_1024_DF);
#endif
	const bool card = argc > 1 && !strcmp(argv[1], "--card");
	setvbuf(stdout, nullptr, _IONBF, 0);
	LogFile = stdout;
	if (argc > 1 && !strcmp(argv[argc - 1], "--log"))
		gLogVerbosity = LogVerbosity::INFO;
	InitializeCriticalSection(&resource_creation_mode_lock);
	CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
	folder = fs::temp_directory_path() / (L"mira-texture-memory-" + std::to_wstring(GetCurrentProcessId()));
	fs::create_directories(folder);
	CHECK(SUCCEEDED(CreateDevice(card ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP)));

	s.clock = TestClock;
	s.read_memory = TestMemory;
	s.trim_memory = TestTrim;
	Textures::Start(folder.wstring() + L"\\");
	CHECK(Textures::Active() && s.settings.budget && !s.settings.max_size && !s.settings.background_load && s.settings.game_share == 50);
	// The rest does not depend on how long the compiler takes:
	TextureMips::driver_ms = 0;
	for (const DXGI_FORMAT format : { DXGI_FORMAT_BC3_UNORM, DXGI_FORMAT_BC5_UNORM, DXGI_FORMAT_BC7_UNORM }) {
		TextureMips::Answer answer;
		while ((answer = s.mips.Prepare(device.Get(), format)) == TextureMips::Answer::Pending)
			Sleep(1);
		CHECK(answer == TextureMips::Answer::There);
	}
	if (card) {
		MeasureMade();
		MeasureCard();
	} else {
		LeavesThingsAloneWithRoom();
		CHECK(!s.thread); // Nothing has needed it so far
		RestoresEveryShape();
		ReleasesLongestUnusedFirst();
		TakesBackWhatTheDriverKeeps();
		KeepsToTheShareOnScreen();
		LimitsTheSize();
		HandsTexturesOn();
		SurvivesItsFile();
		LoadsBehindTheGame();
		ReloadsWithoutLeaking();
		HoldsUpUnderChurn(false);
		HoldsUpUnderChurn(true);
		IgnoresPredication();
		GoesDownWithoutMips();
		LeavesWhatItWouldSpoil();
		CompletesChains();
		IsInterrupted();
		MadeLevelsHoldUpUnderChurn(false);
		MadeLevelsHoldUpUnderChurn(true);
	}
	std::error_code ignored;
	fs::remove_all(folder, ignored);
	printf("PASS texture memory\n");
	return 0;
}
