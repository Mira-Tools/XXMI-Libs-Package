// A made-up game that draws a skinned mesh through the built runtime, before and after an update that gave the mesh new
// vertices: match_draw.exe <d3d11.dll>. Runs on the software adapter, each scene in a process and on a desktop of its own.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <nmmintrin.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static unsigned failures;
#define CHECK(ok) do { if (!(ok)) { failures++; printf("  FAIL line %d: %s\n", __LINE__, #ok); } } while (0)
static void hr(HRESULT result, const char *what)
{
	if (SUCCEEDED(result))
		return;
	printf("  FAIL %s: %08lx\n", what, result);
	fflush(stdout);
	TerminateProcess(GetCurrentProcess(), 2);
}
#define HR(call) hr((call), #call)

// ---------------------------------------------------------------- what the runtime hashes

static uint32_t crc(uint32_t seed, const void *data, size_t size)
{
	seed = ~seed;
	for (size_t i = 0; i < size; i++)
		seed = _mm_crc32_u8(seed, static_cast<const uint8_t*>(data)[i]);
	return ~seed;
}
static uint32_t buffer_hash(const D3D11_BUFFER_DESC &desc, const void *data) { return crc(data ? crc(0, data, desc.ByteWidth) : 0, &desc, sizeof(desc)); }
static uint64_t shader_hash(ID3DBlob *code)
{
	uint64_t h = 0;
	for (size_t i = 0; i < code->GetBufferSize(); i++)
		h = h * 0x100000001b3 ^ static_cast<const uint8_t*>(code->GetBufferPointer())[i];
	return h;
}

// ---------------------------------------------------------------- the mesh

constexpr UINT SEGMENTS = 5, TILE = 4;
constexpr UINT COUNTS[SEGMENTS] = {6000, 900, 12000, 600, 3000};
constexpr UINT BONES[SEGMENTS] = {104, 7, 57, 1, 201};
constexpr float BEFORE = 0.5f, AFTER = 0.25f, MODDED = 1.0f; // what a mesh is painted with

struct Position { float x, y, paint; };
struct Blend { uint8_t bones[4], weights[4]; };

static std::vector<Position> positions(float paint)
{
	std::vector<Position> out;
	for (UINT s = 0; s < SEGMENTS; s++)
		for (int v = 0; v < 4; v++)
			out.push_back({float(s + (v & 1)), float(v >> 1), paint});
	return out;
}
static std::vector<Blend> blends()
{
	std::vector<Blend> out;
	for (UINT s = 0; s < SEGMENTS; s++)
		for (int v = 0; v < 4; v++)
			out.push_back({{0, uint8_t(v == 2 ? BONES[s] - 1 : 0), 0, 0}, {200, 55, 0, 0}});
	return out;
}
static std::vector<uint16_t> indices()
{
	std::vector<uint16_t> out;
	for (UINT s = 0; s < SEGMENTS; s++)
		for (UINT i = 0; i < COUNTS[s]; i++)
			out.push_back(uint16_t(s * 4 + (i < 6 ? "\0\1\2\2\1\3"[i] : 2)));
	return out;
}
// A mod has a mesh of its own, with indices and bones of its own.
static std::vector<uint32_t> own_indices()
{
	std::vector<uint32_t> out;
	for (UINT s = 0; s < SEGMENTS; s++)
		for (UINT i : {0, 1, 2, 2, 1, 3})
			out.push_back(s * 4 + i);
	return out;
}
static D3D11_BUFFER_DESC position_desc() { return {SEGMENTS * 4 * sizeof(Position), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER}; }
static D3D11_BUFFER_DESC shape_desc() { return {SEGMENTS * 4 * 24, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS}; }

// Unreal's names and formats:
static const char VERTEX_SHADER[] = R"(
cbuffer Bones : register(b4) { float4 Bones[768]; }
struct Out { float4 position : SV_Position; float paint : COLOR0; };
Out main(float3 position : ATTRIBUTE0, uint4 bones : ATTRIBUTE3, float4 weights : ATTRIBUTE4)
{
	Out o;
	o.position = float4(position.x / 5 * 2 - 1, 1 - position.y * 2, 0.5, 1);
	o.paint = position.z + Bones[bones.x * 3].w * weights.x;
	return o;
})";
static const char PIXEL_SHADER[] = "float4 main(float4 p : SV_Position, float paint : COLOR0) : SV_Target { return paint; }";
static const char LOADER_SHADER[] = R"(
cbuffer Keys : register(b0) { uint4 Keys[66]; }
RWBuffer<uint> Out : register(u0);
[numthreads(8, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { Out[id.x] = Keys[id.x].x + Keys[65].y; })";

static ComPtr<ID3DBlob> compile(const char *source, const char *target)
{
	ComPtr<ID3DBlob> code, errors;
	const HRESULT result = D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (errors)
		printf("%s\n", static_cast<const char*>(errors->GetBufferPointer()));
	hr(result, target);
	return code;
}

// ---------------------------------------------------------------- the runtime's folder

static fs::path runtime, folder;
static std::string hex(uint32_t v) { char s[16]; sprintf_s(s, "%08x", v); return s; }
static void write(const fs::path &path, const std::string &text)
{
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << text;
}
static std::string read(const fs::path &path)
{
	const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return "";
	std::string text(GetFileSize(file, nullptr), '\0');
	DWORD n = 0;
	(void)ReadFile(file, text.data(), DWORD(text.size()), &n, nullptr);
	CloseHandle(file);
	return text;
}
static size_t times(const std::string &text, const std::string &what)
{
	size_t n = 0;
	for (size_t i = text.find(what); i != text.npos; i = text.find(what, i + 1))
		n++;
	return n;
}

struct Script {
	UINT wrong_bones = 0;      // added to the number of the third part
	unsigned checksum = 0;     // of the shape keys it replaces
};
static void install(const Script &script)
{
	write(folder / "d3dx.ini", R"([Loader]
target = match_draw.exe
[Include]
include = Core\Framework.ini
include_recursive = Mods
[Hunting]
hunting = 0
reload_config = no_modifiers VK_F10
[System]
load_library_redirect = 0
check_foreground_window = 0
skip_early_includes_load = 1
config_initialization_delay = 0
[Rendering]
shader_hash = 3dmigoto
texture_hash = 1
track_texture_updates = 1
ini_params = 120
recursive_include = 1
[Logging]
show_warnings = 0
calls = 1
unbuffered = 1
)");
	// The parts of WWMI that lead to the sections of a mod:
	write(folder / "Core/Framework.ini", R"(namespace=WWMIv1
[Constants]
global $vg_offset = 0
global $vg_count = 0
global $shapekey_checksum = 0
[ShaderRegexEnableTextureOverrides]
shader_model = vs_5_0
CheckTextureOverride = vb0
[ShaderOverrideShapeKeyLoaderCS]
hash = )" + [] { char s[20]; sprintf_s(s, "%016llx", shader_hash(compile(LOADER_SHADER, "cs_5_0").Get())); return std::string(s); }() + R"(
allow_duplicate_hash = true
filter_index = 3381.3333
if cs-u0 >= 1
	checktextureoverride = cs-u0
endif
)");
	const auto old = positions(BEFORE);
	std::string ini;
	UINT first = 0;
	for (UINT s = 0; s < SEGMENTS; s++) {
		ini += "[TextureOverrideComponent" + std::to_string(s) + "]\nhash = " + hex(buffer_hash(position_desc(), old.data())) + "\nmatch_first_index = " + std::to_string(first)
			+ "\nmatch_index_count = " + std::to_string(COUNTS[s]) + "\n$\\WWMIv1\\vg_offset = 0\n$\\WWMIv1\\vg_count = " + std::to_string(BONES[s] + (s == 2 ? script.wrong_bones : 0)) + R"(
ResourceBypassVB0 = ref vb0
handling = skip
ib = ResourceIndices
vb0 = ResourcePositions
vb4 = ResourceBlend
drawindexed = 6, )" + std::to_string(s * 6) + ", 0\nvb0 = ref ResourceBypassVB0\n";
		first += COUNTS[s];
	}
	if (script.checksum) {
		const auto desc = shape_desc();
		ini += "[Constants]\nglobal $checksum = " + std::to_string(script.checksum) + "\n[TextureOverrideShapeKeyLoaderCallback]\nhash = " + hex(buffer_hash(desc, nullptr))
			+ "\nmatch_priority = 0\nrun = CommandListSetupShapeKeys\n[CommandListSetupShapeKeys]\n$\\WWMIv1\\shapekey_checksum = $checksum\n";
	}
	// Blend indices beyond those of any part. Only the vertex buffer of the positions is put back, as WWMI does it:
	ini += "[ResourceBypassVB0]\n[ResourceIndices]\ntype = Buffer\nformat = R32_UINT\ndata = R32_UINT";
	for (uint32_t i : own_indices())
		ini += " " + std::to_string(i);
	ini += "\n[ResourceBlend]\ntype = Buffer\nformat = R32_UINT\nstride = 8\ndata = R8_UINT";
	for (UINT v = 0; v < SEGMENTS * 4; v++)
		ini += " 255 255 255 255 255 0 0 0";
	ini += "\n[ResourcePositions]\ntype = Buffer\nformat = R32G32B32_FLOAT\nstride = 12\ndata = R32_FLOAT";
	for (const Position &p : positions(MODDED))
		ini += " " + std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.paint);
	write(folder / "Mods/Test/mod.ini", ini + "\n");
}

// ---------------------------------------------------------------- the game

// The runtime leaves the software adapter alone, as other parts of Windows use it. So it gets another name:
static HRESULT (STDMETHODCALLTYPE *adapter_desc)(IDXGIAdapter*, DXGI_ADAPTER_DESC*);
static HRESULT STDMETHODCALLTYPE renamed_desc(IDXGIAdapter *adapter, DXGI_ADAPTER_DESC *desc)
{
	const HRESULT result = adapter_desc(adapter, desc);
	if (SUCCEEDED(result) && desc->VendorId == 0x1414)
		desc->VendorId = 0x10de, desc->DeviceId = 0x2c02;
	return result;
}
static std::atomic<bool> reload_key;
static SHORT WINAPI key_state(int key) { return key == VK_F10 && reload_key ? SHRT_MIN : 0; }

template <class T> static void put(T *slot, T value)
{
	DWORD before;
	VirtualProtect(slot, sizeof(T), PAGE_READWRITE, &before);
	*slot = value;
	VirtualProtect(slot, sizeof(T), before, &before);
}
static void patch_import(HMODULE module, const char *name, void *to)
{
	auto base = reinterpret_cast<uint8_t*>(module);
	auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
	auto import = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; import->Name; import++) {
		auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->OriginalFirstThunk);
		auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->FirstThunk);
		for (; names->u1.AddressOfData; names++, slots++)
			if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, name))
				put(&slots->u1.Function, ULONGLONG(to));
	}
}

struct Game {
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<IDXGISwapChain> swap_chain;
	ComPtr<ID3D11VertexShader> vertex;
	ComPtr<ID3D11PixelShader> pixel;
	ComPtr<ID3D11ComputeShader> loader;
	ComPtr<ID3D11InputLayout> layout;
	ComPtr<ID3D11Buffer> before, after, blend, index, bones, keys, shapes;
	ComPtr<ID3D11UnorderedAccessView> shapes_view;
	ComPtr<ID3D11Texture2D> target, staging;
	ComPtr<ID3D11RenderTargetView> target_view;
	uint32_t digest = 0;

	ComPtr<ID3D11Buffer> buffer(D3D11_BUFFER_DESC desc, const void *data)
	{
		const D3D11_SUBRESOURCE_DATA initial = {data};
		ComPtr<ID3D11Buffer> out;
		HR(device->CreateBuffer(&desc, data ? &initial : nullptr, &out));
		return out;
	}
	template <class T> ComPtr<ID3D11Buffer> buffer(UINT bind, const std::vector<T> &data) { return buffer({UINT(data.size() * sizeof(T)), D3D11_USAGE_DEFAULT, bind}, data.data()); }

	explicit Game(bool with_runtime, unsigned checksum = 0)
	{
		wchar_t system[MAX_PATH];
		GetSystemDirectoryW(system, MAX_PATH);
		auto create_factory = reinterpret_cast<HRESULT (WINAPI *)(REFIID, void**)>(GetProcAddress(LoadLibraryW((std::wstring(system) + L"\\dxgi.dll").c_str()), "CreateDXGIFactory1"));
		ComPtr<IDXGIFactory4> factory;
		ComPtr<IDXGIAdapter> adapter;
		HR(create_factory(IID_PPV_ARGS(&factory)));
		HR(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
		void **table = *reinterpret_cast<void***>(adapter.Get());
		if (table[8] != reinterpret_cast<void*>(renamed_desc)) {
			adapter_desc = reinterpret_cast<decltype(adapter_desc)>(table[8]);
			put(&table[8], reinterpret_cast<void*>(renamed_desc));
		}

		HMODULE library = LoadLibraryW((std::wstring(system) + L"\\d3d11.dll").c_str());
		if (with_runtime) {
			library = LoadLibraryW((folder / "d3d11.dll").c_str());
			if (!library)
				hr(HRESULT_FROM_WIN32(GetLastError()), "load the runtime");
			patch_import(library, "GetAsyncKeyState", reinterpret_cast<void*>(key_state));
		}
		const HWND window = CreateWindowExW(0, L"STATIC", L"match_draw", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
		DXGI_SWAP_CHAIN_DESC desc = {{64, 64, {}, DXGI_FORMAT_R8G8B8A8_UNORM}, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 1, window, TRUE};
		const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
		HR(reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(library, "D3D11CreateDeviceAndSwapChain"))(
			adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &desc, &swap_chain, &device, nullptr, &context));
		if (with_runtime)
			for (int i = 0; i < 3; i++)
				present(); // reads the whole config again after the first

		const auto code = compile(VERTEX_SHADER, "vs_5_0"), pixel_code = compile(PIXEL_SHADER, "ps_5_0"), loader_code = compile(LOADER_SHADER, "cs_5_0");
		HR(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex));
		HR(device->CreatePixelShader(pixel_code->GetBufferPointer(), pixel_code->GetBufferSize(), nullptr, &pixel));
		HR(device->CreateComputeShader(loader_code->GetBufferPointer(), loader_code->GetBufferSize(), nullptr, &loader));
		const D3D11_INPUT_ELEMENT_DESC elements[] = {
			{"ATTRIBUTE", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
			{"ATTRIBUTE", 3, DXGI_FORMAT_R8G8B8A8_UINT, 4, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
			{"ATTRIBUTE", 4, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, D3D11_INPUT_PER_VERTEX_DATA, 0},
		};
		HR(device->CreateInputLayout(elements, 3, code->GetBufferPointer(), code->GetBufferSize(), &layout));
		after = buffer(D3D11_BIND_VERTEX_BUFFER, positions(AFTER));
		blend = buffer(D3D11_BIND_VERTEX_BUFFER, blends());
		index = buffer(D3D11_BIND_INDEX_BUFFER, indices());
		bones = buffer(D3D11_BIND_CONSTANT_BUFFER, std::vector<float>(768 * 4));
		std::vector<uint32_t> constants(80 * 4);
		constants[3] = checksum;
		keys = buffer(D3D11_BIND_CONSTANT_BUFFER, constants);
		shapes = buffer(shape_desc(), nullptr);
		const CD3D11_UNORDERED_ACCESS_VIEW_DESC view(shapes.Get(), DXGI_FORMAT_R32_UINT, 0, shape_desc().ByteWidth / 4);
		HR(device->CreateUnorderedAccessView(shapes.Get(), &view, &shapes_view));
		D3D11_TEXTURE2D_DESC image = {SEGMENTS * TILE, TILE, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
		HR(device->CreateTexture2D(&image, nullptr, &target));
		HR(device->CreateRenderTargetView(target.Get(), nullptr, &target_view));
		image.Usage = D3D11_USAGE_STAGING, image.BindFlags = 0, image.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		HR(device->CreateTexture2D(&image, nullptr, &staging));
	}

	void present()
	{
		HR(swap_chain->Present(0, 0));
		MSG message;
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
	}
	// What each part is painted with, after a frame with this mesh.
	std::vector<float> frame(ID3D11Buffer *mesh, bool move_face = true, bool bind = true)
	{
		if (move_face) {
			context->CSSetShader(loader.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, keys.GetAddressOf());
			context->CSSetUnorderedAccessViews(0, 1, shapes_view.GetAddressOf(), nullptr);
			context->Dispatch(1, 1, 1);
			ID3D11UnorderedAccessView *none = nullptr;
			context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
		}
		const float clear[4] = {};
		context->ClearRenderTargetView(target_view.Get(), clear);
		const D3D11_VIEWPORT viewport = {0, 0, float(SEGMENTS * TILE), float(TILE), 0, 1};
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->IASetInputLayout(layout.Get());
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(pixel.Get(), nullptr, 0);
		context->VSSetConstantBuffers(4, 1, bones.GetAddressOf());
		context->OMSetRenderTargets(1, target_view.GetAddressOf(), nullptr);
		// Like Unreal, which does not bind again what it has bound for the part before:
		const UINT stride = sizeof(Position), blend_stride = sizeof(Blend), zero = 0;
		if (bind) {
			context->IASetIndexBuffer(index.Get(), DXGI_FORMAT_R16_UINT, 0);
			context->IASetVertexBuffers(0, 1, &mesh, &stride, &zero);
			context->IASetVertexBuffers(4, 1, blend.GetAddressOf(), &blend_stride, &zero);
		}
		UINT first = 0;
		for (UINT s = 0; s < SEGMENTS; s++) {
			context->DrawIndexed(COUNTS[s], first, 0);
			first += COUNTS[s];
		}
		context->CopyResource(staging.Get(), target.Get());
		D3D11_MAPPED_SUBRESOURCE mapped;
		HR(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
		std::vector<float> out;
		for (UINT s = 0; s < SEGMENTS; s++)
			out.push_back(static_cast<const float*>(mapped.pData)[s * TILE + 1]);
		for (UINT y = 0; y < TILE; y++)
			digest = crc(digest, static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch, SEGMENTS * TILE * 4);
		context->Unmap(staging.Get(), 0);
		present();
		return out;
	}
	// What a tool gets for a command, while the game goes on.
	std::string ask(const std::string &command)
	{
		std::atomic<bool> done = false;
		std::string reply(1 << 20, '\0');
		std::thread tool([&] {
			const auto name = L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
			HANDLE pipe = INVALID_HANDLE_VALUE;
			for (int i = 0; i < 400 && pipe == INVALID_HANDLE_VALUE; i++, Sleep(5))
				pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
			DWORD mode = PIPE_READMODE_MESSAGE, bytes = 0;
			SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
			const std::string line = "xxmi/1 t " + command;
			if (!WriteFile(pipe, line.data(), DWORD(line.size()), &bytes, nullptr) || !ReadFile(pipe, reply.data(), DWORD(reply.size()), &bytes, nullptr))
				bytes = 0;
			reply.resize(bytes);
			CloseHandle(pipe);
			done = true;
		});
		while (!done) {
			present();
			Sleep(1);
		}
		tool.join();
		return reply;
	}
	void create_before() { before = buffer(D3D11_BIND_VERTEX_BUFFER, positions(BEFORE)); }
	// Frames until all parts change to this paint at once, or -1.
	int until(ID3D11Buffer *mesh, float paint, int limit)
	{
		for (int f = 0; f < limit; f++) {
			const auto shown = frame(mesh);
			for (float s : shown)
				if ((s == paint) != (shown[0] == paint)) {
					CHECK(!"parts change together");
					return -1;
				}
			if (shown[0] == paint)
				return f;
			Sleep(1);
		}
		return -1;
	}
};

static bool all(const std::vector<float> &shown, float paint)
{
	for (float s : shown)
		if (s != paint)
			return false;
	return true;
}
static std::string log_text() { return read(folder / "d3d11_log.txt"); }

// ---------------------------------------------------------------- scenes

struct Scene {
	const char *name;
	const char *after; // runs in the folder this one left
	std::function<void()> run;
};
static const Scene scenes[] = {
	{"update", nullptr, [] {
		install({0, 1415});
		Game game(true, 1415);
		CHECK(all(game.frame(game.after.Get()), AFTER));
		const int waited = game.until(game.after.Get(), MODDED, 60);
		printf("  replaced after %d frames\n", waited + 1);
		CHECK(waited >= 0 && waited < 10);
		const std::string log = log_text();
		CHECK(times(log, "Match: mesh ") == 1 && times(log, "5 of 5 segments and 22500 of 22500 indices are the same, so are the bones; 1 of 1 scripts") == 1);
		for (int i = 0; i < 140; i++)
			CHECK(all(game.frame(game.after.Get()), MODDED));
		// Loading the scripts again changes nothing, and tells what matched:
		reload_key = true;
		game.present();
		reload_key = false;
		CHECK(all(game.frame(game.after.Get()), MODDED));
		CHECK(times(log_text(), "Match: 5 of 5 mesh sections matched, 5 by a new hash, 0 in doubt; 1 of 1 texture sections") == 1);
		CHECK(times(read(folder / "mira-remap.txt"), "\nremap ") == 1);
	}},
	{"next_run", "update", [] {
		Game game(true, 1415);
		CHECK(all(game.frame(game.after.Get()), MODDED)); // from the first frame on
		game.create_before();
		CHECK(all(game.frame(game.before.Get()), MODDED));
		CHECK(all(game.frame(game.before.Get()), MODDED));
		CHECK(all(game.frame(game.after.Get()), AFTER)); // the old mesh is in the game after all
		CHECK(times(log_text(), "any longer: it is in the game itself") == 1);
		for (int i = 0; i < 50; i++)
			CHECK(all(game.frame(game.after.Get()), AFTER) && all(game.frame(game.before.Get()), MODDED));
		for (int i = 0; i < 200 && !times(read(folder / "mira-remap.txt"), "\ndistinct "); i++)
			Sleep(10);
		const std::string record = read(folder / "mira-remap.txt");
		CHECK(!times(record, "\nremap ") && times(record, "\nlive ") == 1 && times(record, "\ndistinct ") == 1);
	}},
	{"after_exit", "next_run", [] {
		// The process before this one ended by itself, which it told in its log:
		CHECK(times(log_text(), "Match: 5 of 5 mesh sections matched, 1 of 1 texture sections") == 1);
		Game game(true, 1415);
		for (int i = 0; i < 20; i++)
			CHECK(all(game.frame(game.after.Get()), AFTER));
	}},
	{"damaged_record", nullptr, [] {
		install({});
		write(folder / "mira-remap.txt", "mira-remap 1\ngame x\nremap zz");
		Game game(true);
		CHECK(game.until(game.after.Get(), MODDED, 60) >= 0);
	}},
	{"other_bones", nullptr, [] {
		install({1});
		Game game(true);
		CHECK(game.until(game.after.Get(), MODDED, 40) < 0);
		CHECK(times(log_text(), "Match: ") == 0);
		reload_key = true;
		game.present();
		CHECK(times(log_text(), "Match: 0 of 5 mesh sections matched, 0 by a new hash, 5 in doubt; 0 of 0 texture sections") == 1);
		reload_key = false;
		// Also when it starts over long after the scripts were parsed, it knows what they say:
		CHECK(times(game.ask("matches forget"), "\"undone\":0}") == 1 && game.until(game.after.Get(), MODDED, 40) < 0);
		CHECK(times(game.ask("matches"), "\"doubt\":\"bones\"") == 1);
	}},
	{"other_shape_keys", nullptr, [] {
		install({0, 1415});
		Game game(true, 1419);
		CHECK(game.until(game.after.Get(), MODDED, 40) < 0);
	}},
	{"other_count", nullptr, [] {
		install({1});
		Game game(true);
		game.create_before();
		for (int i = 0; i < 20; i++, Sleep(5)) // the copies of the mesh take as long as they take
			CHECK(all(game.frame(game.before.Get()), MODDED));
		reload_key = true;
		game.present();
		CHECK(times(log_text(), "Match: bone counts agree for 0 of 1 meshes the scripts know") == 1);
	}},
	{"tool", nullptr, [] {
		install({});
		Game game(true);
		CHECK(game.until(game.after.Get(), MODDED, 60) >= 0);
		// All is forgotten, and then found again. The scripts are not loaded for it:
		const std::string generation = game.ask("status");
		CHECK(times(game.ask("matches"), "\"remapped\":5,") == 2 && times(read(folder / "mira-remap.txt"), "\nremap ") == 1);
		CHECK(times(game.ask("matches forget"), "\"undone\":1}") == 1 && !fs::exists(folder / "mira-remap.txt"));
		CHECK(all(game.frame(game.after.Get()), AFTER) && game.until(game.after.Get(), MODDED, 60) > 0);
		for (int i = 0; i < 5; i++)
			CHECK(times(game.ask("matches forget"), "\"undone\":") == 1);
		CHECK(game.until(game.after.Get(), MODDED, 60) > 0);
		// The settings of a moment, with what was found kept:
		write(folder / "mira-match.ini", "remap = 0\n");
		CHECK(times(game.ask("settings"), "\"read\":[\"match\"") == 1 && times(game.ask("matches"), "\"remap\":false,") == 1);
		for (int i = 0; i < 20; i++)
			CHECK(all(game.frame(game.after.Get()), AFTER));
		write(folder / "mira-match.ini", "remap = 1\n");
		CHECK(times(game.ask("settings"), "\"read\":[\"match\"]") == 1 && all(game.frame(game.after.Get()), MODDED));
		write(folder / "mira-match.ini", "watch = 0\n");
		CHECK(times(game.ask("settings"), "\"read\":[\"match\"]") == 1 && times(game.ask("matches"), "\"disabled\":\"watch\",") == 1);
		// The old mesh comes into the game while nobody watches, which is known afterwards:
		game.create_before();
		CHECK(all(game.frame(game.after.Get()), AFTER) && all(game.frame(game.before.Get()), MODDED));
		fs::remove(folder / "mira-match.ini");
		CHECK(times(game.ask("settings"), "\"read\":[\"match\"]") == 1);
		for (int i = 0; i < 30; i++)
			CHECK(all(game.frame(game.after.Get()), AFTER));
		const auto of = [](const std::string &reply) { return reply.substr(reply.find("\"generation\":"), 16); };
		CHECK(of(game.ask("status")) == of(generation));
		CHECK(times(log_text(), "all that was found out is forgotten") == 6);
	}},
	{"off", nullptr, [] {
		install({});
		write(folder / "mira-match.ini", "remap = 0\n");
		Game game(true);
		Game plain(false);
		game.digest = plain.digest = 0;
		for (int i = 0; i < 60; i++) {
			game.frame(game.after.Get());
			plain.frame(plain.after.Get());
		}
		CHECK(game.digest == plain.digest);
		game.create_before();
		CHECK(all(game.frame(game.before.Get()), MODDED)); // scripts work as ever
		CHECK(!fs::exists(folder / "mira-remap.txt"));
	}},
	{"up_to_date", nullptr, [] {
		install({});
		Game game(true);
		game.create_before();
		// While nothing else is drawn, the game has no reason to bind its mesh again, and the mod's buffers stay. They are not read:
		for (int i = 0; i < 20; i++)
			CHECK(all(game.frame(game.before.Get(), true, !i), MODDED));
		const auto reload = [&] {
			reload_key = true;
			game.present();
			reload_key = false;
			game.present();
		};
		reload();
		CHECK(times(log_text(), "Match: 5 of 5 mesh sections matched, 0 by a new hash, 0 in doubt") == 1 && times(log_text(), "bone counts") == 0);
		for (int i = 0; i < 20; i++, Sleep(5))
			CHECK(all(game.frame(game.before.Get()), MODDED) && all(game.frame(game.after.Get()), AFTER));
		CHECK(times(log_text(), "Match: ") == 1);
		reload(); // the bones of the mesh were counted on the side
		CHECK(times(log_text(), "Match: bone counts agree for 1 of 1 meshes the scripts know") == 1);
		CHECK(times(read(folder / "mira-remap.txt"), "\nbones " + hex(buffer_hash(position_desc(), positions(BEFORE).data())) + " 1") == 1);
	}},
};

int main(int argc, char **argv)
{
	runtime = fs::absolute(argc > 1 ? argv[1] : "d3d11.dll");
	const fs::path work = fs::current_path() / "match_draw.work";
	if (argc > 2) {
		// A user's desktop stays as it is:
		const HDESK desktop = CreateDesktopW((L"MiraMatchDraw" + std::to_wstring(GetCurrentProcessId())).c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
		if (!desktop || !SetThreadDesktop(desktop))
			return printf("  FAIL no desktop: %lu\n", GetLastError()), 2;
		for (const Scene &scene : scenes) {
			if (strcmp(scene.name, argv[2]))
				continue;
			const Scene *first = &scene;
			while (first->after)
				for (const Scene &s : scenes)
					if (!strcmp(s.name, first->after)) {
						first = &s;
						break;
					}
			folder = work / first->name;
			fs::create_directories(folder);
			if (!scene.after)
				fs::copy_file(runtime, folder / "d3d11.dll", fs::copy_options::overwrite_existing);
			scene.run();
			printf("%s %s\n", failures ? "FAIL" : "pass", scene.name);
			fflush(stdout);
			// As a game does, with the device still there:
			ExitProcess(failures != 0);
		}
		return 2;
	}

	std::error_code ignored;
	fs::remove_all(work, ignored);
	std::atomic<bool> failed = false;
	const auto run = [&](const Scene &scene) {
		wchar_t self[MAX_PATH];
		GetModuleFileNameW(nullptr, self, MAX_PATH);
		std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + runtime.wstring() + L"\" " + std::wstring(scene.name, scene.name + strlen(scene.name));
		STARTUPINFOW startup = {sizeof(startup)};
		PROCESS_INFORMATION process;
		if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
			printf("FAIL cannot start %s\n", scene.name);
			failed = true;
			return;
		}
		DWORD code = 1;
		if (WaitForSingleObject(process.hProcess, 120000) != WAIT_OBJECT_0)
			TerminateProcess(process.hProcess, 3), WaitForSingleObject(process.hProcess, INFINITE);
		GetExitCodeProcess(process.hProcess, &code);
		if (code) {
			printf("FAIL %s ended with %lx\n", scene.name, code);
			failed = true;
		}
		CloseHandle(process.hProcess);
		CloseHandle(process.hThread);
	};
	// Side by side, but for the ones that need another before them:
	std::vector<std::thread> threads;
	for (const Scene &scene : scenes)
		if (!scene.after)
			threads.emplace_back([&run, &scene] {
				const Scene *next = &scene;
				while (next) {
					run(*next);
					const Scene *last = next;
					next = nullptr;
					for (const Scene &s : scenes)
						if (s.after && !strcmp(s.after, last->name))
							next = &s;
				}
			});
	for (std::thread &t : threads)
		t.join();
	return failed;
}
