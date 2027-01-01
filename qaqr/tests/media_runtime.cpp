// Sounds and videos in the built runtime: loads the d3d11.dll given as the argument with a made-up
// script and draws with it in a hidden window on a desktop of its own. What the script binds and what
// its variables hold is read back from the picture. Runs on the software adapter; "card" takes the real one.
// The sound is silence.
//
// The runtime leaves software devices alone, so this program gives the adapter another vendor. It also
// answers GetAsyncKeyState itself. The way to do both is that of runtime.cpp.
// alone
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

static int failures = 0;
#define CHECK(x, ...) do { if (!(x)) { ++failures; printf("media_runtime line %d: %s  ", __LINE__, #x); printf("" __VA_ARGS__); printf("\n"); } } while (0)
#define REQUIRE(x) do { if (!(x)) { ++failures; printf("media_runtime line %d: %s (error %lu)\n", __LINE__, #x, GetLastError()); return; } } while (0)

// Ninety pictures at thirty a second, each with its number in eight blocks. Runs in a process of its own,
// so that the one under test has no Media Foundation unless the runtime loads it.
static bool MakeVideo(const wchar_t *path)
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const HMODULE platform = LoadLibraryW(L"mfplat.dll"), writers = LoadLibraryW(L"mfreadwrite.dll");
	if (!platform || !writers)
		return false;
	const auto startup = reinterpret_cast<decltype(&MFStartup)>(GetProcAddress(platform, "MFStartup"));
	const auto new_type = reinterpret_cast<decltype(&MFCreateMediaType)>(GetProcAddress(platform, "MFCreateMediaType"));
	const auto new_sample = reinterpret_cast<decltype(&MFCreateSample)>(GetProcAddress(platform, "MFCreateSample"));
	const auto new_buffer = reinterpret_cast<decltype(&MFCreateMemoryBuffer)>(GetProcAddress(platform, "MFCreateMemoryBuffer"));
	const auto open = reinterpret_cast<decltype(&MFCreateSinkWriterFromURL)>(GetProcAddress(writers, "MFCreateSinkWriterFromURL"));
	constexpr UINT32 width = 640, height = 360, luma = width * height;
	ComPtr<IMFSinkWriter> writer;
	ComPtr<IMFMediaType> input, output;
	DWORD stream = 0;
	if (FAILED(startup(MF_VERSION, MFSTARTUP_FULL)) || FAILED(open(path, nullptr, nullptr, &writer)))
		return false;
	for (ComPtr<IMFMediaType> *const type : {std::addressof(output), std::addressof(input)}) {
		new_type(type->GetAddressOf());
		(*type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		(*type)->SetGUID(MF_MT_SUBTYPE, type == std::addressof(output) ? MFVideoFormat_H264 : MFVideoFormat_NV12);
		(*type)->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
		(*type)->SetUINT32(MF_MT_AVG_BITRATE, 4000000);
		MFSetAttributeSize(type->Get(), MF_MT_FRAME_SIZE, width, height);
		MFSetAttributeRatio(type->Get(), MF_MT_FRAME_RATE, 30, 1);
		MFSetAttributeRatio(type->Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
	}
	if (FAILED(writer->AddStream(output.Get(), &stream)) || FAILED(writer->SetInputMediaType(stream, input.Get(), nullptr)) || FAILED(writer->BeginWriting()))
		return false;
	for (int i = 0; i < 90; ++i) {
		ComPtr<IMFMediaBuffer> buffer;
		ComPtr<IMFSample> sample;
		BYTE *data = nullptr;
		new_buffer(luma * 3 / 2, &buffer);
		buffer->Lock(&data, nullptr, nullptr);
		for (UINT32 at = 0; at < luma; ++at)
			data[at] = i >> (at % width * 8 / width) & 1 ? 235 : 16;
		memset(data + luma, 128, luma / 2);
		buffer->Unlock();
		buffer->SetCurrentLength(luma * 3 / 2);
		new_sample(&sample);
		sample->AddBuffer(buffer.Get());
		sample->SetSampleTime(LONGLONG(i) * 10000000 / 30);
		sample->SetSampleDuration(10000000 / 30);
		if (FAILED(writer->WriteSample(stream, sample.Get())))
			return false;
	}
	return SUCCEEDED(writer->Finalize());
}

static void MakeSilence(const fs::path &path)
{
	const uint32_t size = 48000 * 2 * 60, riff = size + 36, sixteen = 16, rate = 48000, bytes = rate * 2;
	const uint16_t one = 1, two = 2, bits = 16;
	std::ofstream file(path, std::ios::binary);
	const auto put = [&](const void *value, size_t count) { file.write(static_cast<const char *>(value), std::streamsize(count)); };
	put("RIFF", 4); put(&riff, 4); put("WAVEfmt ", 8); put(&sixteen, 4); put(&one, 2); put(&one, 2); put(&rate, 4); put(&bytes, 4); put(&two, 2); put(&bits, 2);
	put("data", 4); put(&size, 4); put(std::vector<char>(size).data(), size);
}

static void Write(const fs::path &path, const std::string &text)
{
	std::ofstream(path, std::ios::binary) << text;
}

static unsigned Threads()
{
	const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	THREADENTRY32 entry{sizeof(entry)};
	unsigned count = 0;
	for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
		count += entry.th32OwnerProcessID == GetCurrentProcessId();
	CloseHandle(all);
	return count;
}

static int held_key;
static SHORT WINAPI Pressed(int key) { return key && key == held_key ? SHRT_MIN : SHORT(0); }

using GetDesc = HRESULT(STDMETHODCALLTYPE *)(IDXGIAdapter *, DXGI_ADAPTER_DESC *);
static GetDesc real_desc;
static HRESULT STDMETHODCALLTYPE SomeVendor(IDXGIAdapter *adapter, DXGI_ADAPTER_DESC *desc)
{
	const HRESULT hr = real_desc(adapter, desc);
	if (SUCCEEDED(hr) && desc->VendorId == 0x1414)
		desc->VendorId = 0x10de;
	return hr;
}

static void *Replace(void **slot, void *with)
{
	DWORD old = 0;
	VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old);
	void *before = *slot;
	*slot = with;
	VirtualProtect(slot, sizeof(*slot), old, &old);
	return before;
}

static bool ReplaceImport(HMODULE module, const char *name, void *with)
{
	auto *base = reinterpret_cast<BYTE *>(module);
	const auto &nt = *reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
	auto *entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; entry->Name; ++entry) {
		auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->OriginalFirstThunk);
		auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->FirstThunk);
		for (; names->u1.AddressOfData; ++names, ++slots)
			if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name, name)) {
				Replace(reinterpret_cast<void **>(&slots->u1.Function), with);
				return true;
			}
	}
	return false;
}

// F17 uses the media, F18 moves the clock, F19 plays the sound, F20 stops it, F21 plays and pauses a track, F10 reloads.
static void WriteScripts(const fs::path &root, const std::string &exe)
{
	Write(root / "d3dx.ini", "[Loader]\ntarget = " + exe + R"(
[Logging]
log_level = info
show_warnings = 0
[System]
check_foreground_window = 0
config_initialization_delay = 0
[Hunting]
hunting = 2
reload_config = no_modifiers VK_F10
[Include]
include = case.ini
)");
	Write(root / "case.ini", R"(namespace = case
[Constants]
global $use = 0
global persist $clock = 0
global $where = -1
global $followed = -1
global $own = 0
global $phase = 0
[ResourceScreen]
type = Video
filename = Screen.mp4
loop = 1
time = $Clock
[ResourceRunning]
type = Video
filename = Screen.mp4
loop = 1
speed = $own
[ResourceVoice]
type = Audio
filename = Silence.wav
loop = 1
offset = 0.5
[ResourceStep]
type = Audio
filename = Silence.wav
[ResourceWrong]
type = Video
filename = case.ini
[KeyUse]
key = VK_F17
type = cycle
$use = 0, 1
[KeyClock]
key = VK_F18
type = cycle
$clock = 0.51, 1.51, 2.51, 0.21, 300.91
[KeyPlay]
key = VK_F19
run = CommandListPlay
[KeyStop]
key = VK_F20
run = CommandListStop
[CommandListPlay]
sound_play = ResourceVoice, 0.5, 1, 20 + 1
sound.play = NativeSoundClick
sound.play = NativeSoundBroken
[CommandListNever]
sound.play = NativeSoundNothing
sound.play = ResourceVoice
[NativeSoundClick]
files = Silence.wav, silence.wav
pick = in_order
bus = voice
spatial = on
bone = Bip001_Head
loop = on
duck_music = on
[NativeSoundBroken]
file = case.ini
cooldown = 100
[NativeSoundOdd]
file = Silence.wav
echo = 1
[CommandListOdd]
sound.stop = NativeSoundOdd
[CommandListStop]
sound_stop = ResourceVoice
sound.stop = NativeSoundClick
[NativeAnimationStep]
duration = 50
default_playing = false
phase = $phase
sound = ResourceStep
sound_gain = 0.5
[ShaderRegexScreen]
shader_model = ps_5_0
if $use == 1
  $own = 1
  ps-t0 = ResourceScreen
  ps-t1 = ResourceRunning
  sound_follow = ResourceStep, time, 1, 1
  sound_position = $where, ResourceVoice
  sound_position = $followed, ResourceStep
  x = $where / 100
  y = $followed / 100
  z = time % 60 / 100
  ps-t2 = ResourceWrong
endif
[ShaderRegexScreen.Pattern]
ps_5_0
)");
	Write(root / "mira-binds.ini", "[BindStep]\nkey = VK_F21\nfile = case.ini\n");
}

static void Play(const fs::path &root, bool real)
{
	const fs::path dll = root / L"d3d11.dll";
	ComPtr<IDXGIFactory4> factory;
	ComPtr<IDXGIAdapter> adapter;
	REQUIRE(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
	REQUIRE(SUCCEEDED(real ? factory->EnumAdapters(0, &adapter) : factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
	real_desc = reinterpret_cast<GetDesc>(Replace(*reinterpret_cast<void ***>(adapter.Get()) + 8, SomeVendor));
	const HMODULE runtime = LoadLibraryW(dll.c_str());
	REQUIRE(runtime && ReplaceImport(runtime, "GetAsyncKeyState", Pressed));

	WNDCLASSW type{};
	type.lpfnWndProc = DefWindowProcW;
	type.hInstance = GetModuleHandleW(nullptr);
	type.lpszClassName = L"MiraMediaTest";
	RegisterClassW(&type);
	const HWND window = CreateWindowW(type.lpszClassName, L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, type.hInstance, nullptr);
	REQUIRE(window);
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc = {64, 64, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM};
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 1;
	desc.OutputWindow = window;
	desc.Windowed = TRUE;
	ComPtr<IDXGISwapChain> swap;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	REQUIRE(SUCCEEDED(D3D11CreateDeviceAndSwapChain(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device, nullptr, &context)));

	// Two pictures above each other, and the first three parameters of the script as shades below.
	constexpr char shaders[] = R"(
Texture2D shown : register(t0); Texture2D running : register(t1); Texture1D<float4> parameters : register(t120);
float4 v(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }
float4 look(Texture2D from, float x) { uint w, h; from.GetDimensions(w, h); return from.Load(int3(x * w / 64, h / 4, 0)); }
float4 p(float4 at : SV_Position) : SV_Target {
	if (at.y < 16) return look(shown, at.x);
	if (at.y < 32) return look(running, at.x);
	float value = parameters.Load(int2(0, 0))[uint(at.x) / 16] * 256; // two bytes of it
	return float4(floor(value) / 255, floor(frac(value) * 256) / 255, 0, 1); })";
	ComPtr<ID3DBlob> vs_code, ps_code;
	REQUIRE(SUCCEEDED(D3DCompile(shaders, sizeof(shaders) - 1, nullptr, nullptr, nullptr, "v", "vs_5_0", 0, 0, &vs_code, nullptr)) &&
		SUCCEEDED(D3DCompile(shaders, sizeof(shaders) - 1, nullptr, nullptr, nullptr, "p", "ps_5_0", 0, 0, &ps_code, nullptr)));
	ComPtr<ID3D11VertexShader> vs;
	ComPtr<ID3D11PixelShader> ps;
	ComPtr<ID3D11Texture2D> back, copy;
	ComPtr<ID3D11RenderTargetView> target;
	device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), nullptr, &vs);
	device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), nullptr, &ps);
	swap->GetBuffer(0, IID_PPV_ARGS(&back));
	device->CreateRenderTargetView(back.Get(), nullptr, &target);
	const D3D11_TEXTURE2D_DESC staging{64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
	device->CreateTexture2D(&staging, nullptr, &copy);
	REQUIRE(vs && ps && target && copy);

	int shown = 0, running = 0;
	double where = 0, followed = 0, time = 0;
	const auto frame = [&] {
		for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
			DispatchMessageW(&message);
		const D3D11_VIEWPORT view{0, 0, 64, 64, 0, 1};
		ID3D11ShaderResourceView *const none[3]{};
		context->RSSetViewports(1, &view);
		context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->PSSetShaderResources(0, 3, none);
		context->VSSetShader(vs.Get(), nullptr, 0);
		context->PSSetShader(ps.Get(), nullptr, 0);
		context->Draw(3, 0);
		context->CopyResource(copy.Get(), back.Get());
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (SUCCEEDED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
			const auto pixel = [&](int x, int y) { return static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch + x * 4; };
			shown = running = 0;
			for (int bit = 0; bit < 8; ++bit) {
				shown |= (pixel(bit * 8 + 4, 8)[1] > 128) << bit;
				running |= (pixel(bit * 8 + 4, 24)[1] > 128) << bit;
			}
			const auto value = [&](int index) { return (pixel(index * 16 + 8, 48)[0] + pixel(index * 16 + 8, 48)[1] / 256.) / 256 * 100; };
			where = value(0);
			followed = value(1);
			time = value(2);
			context->Unmap(copy.Get(), 0);
		}
		swap->Present(0, 0);
		Sleep(4);
	};
	const auto until = [&](int milliseconds, const std::function<bool()> &done) {
		for (const auto end = GetTickCount64() + ULONGLONG(milliseconds); GetTickCount64() < end;) {
			frame();
			if (done())
				return true;
		}
		return false;
	};
	const auto tap = [&](int key) {
		held_key = key;
		for (int i = 0; i < 3; ++i) frame();
		held_key = 0;
		for (int i = 0; i < 3; ++i) frame();
	};

	// Sections alone load nothing and start nothing.
	for (int i = 0; i < 40; ++i)
		frame();
	const unsigned threads = Threads();
	CHECK(!GetModuleHandleW(L"mfplat.dll") && !GetModuleHandleW(L"mfreadwrite.dll"));

	tap(VK_F17);
	CHECK(until(15000, [&] { return running > 3 && running < 60; }), "%d", running); // the first device on a card can take seconds
	CHECK(GetModuleHandleW(L"mfplat.dll"));
	int moved = 0, expected = 99;
	for (int tries = 0; tries < 3 && std::abs(moved - expected) > 5; ++tries) { // a busy computer leaves frames out
		const int first = running;
		const auto begin = GetTickCount64();
		until(700, [] { return false; });
		moved = (running - first + 90) % 90;
		expected = int(double(GetTickCount64() - begin) * .03);
	}
	CHECK(std::abs(moved - expected) <= 5, "%d pictures on instead of %d", moved, expected);
	for (const int number : {15, 45, 75, 6, 27}) {
		tap(VK_F18);
		CHECK(until(4000, [&] { return shown == number; }), "%d instead of %d", shown, number);
	}
	CHECK(until(3000, [&] { return followed > 0 && std::abs(std::remainder(followed - time, 60)) < .1; }), "%g at %g", followed, time);

	tap(VK_F19);
	CHECK(until(3000, [&] { return where > 21.1 && where < 24; }), "%g", where);
	tap(VK_F20);
	frame();
	CHECK(until(1000, [&] { return where < .5; }), "%g", where); // -1, of which a picture shows nothing

	// Not drawn any more: everything goes, but the device of the card's decoder stays for half a minute.
	tap(VK_F17);
	until(6500, [] { return false; });
	CHECK(until(6000, [&] { return Threads() <= threads + (real ? 24 : 12); }), "%u threads, %u before", Threads(), threads);
	const unsigned resting = Threads();

	// Reloads in the middle of it all
	for (int i = 0; i < 6; ++i) {
		tap(VK_F17);
		CHECK(until(5000, [&] { return shown == 27 && running > 1 && followed > 0; }), "round %d: %d %d %g", i, shown, running, followed);
		tap(VK_F19);
		tap(VK_F10);
	}
	until(6500, [] { return false; });
	CHECK(until(6000, [&] { return Threads() <= resting + 1; }), "%u threads, %u before the reloads", Threads(), resting);
	const unsigned kept = Threads();
	if (real)
		CHECK(until(40000, [&] { return Threads() + 4 <= kept; }), "%u threads, %u with the device", Threads(), kept);

	// A track of script animation has a voice of its own, which ends with the playback:
	const unsigned silent = Threads();
	tap(VK_F21);
	CHECK(until(5000, [&] { return Threads() > silent; }), "%u threads while the track plays, %u before", Threads(), silent);
	tap(VK_F21);
	CHECK(until(16000, [&] { return Threads() <= silent; }), "%u threads after the track, %u before", Threads(), silent);
	printf("  threads: %u at first, %u after use, %u after reloads, %u in the end\n", threads, resting, kept, Threads());
}

int wmain(int count, wchar_t **args)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	if (count == 3 && !wcscmp(args[1], L"make"))
		return MakeVideo(args[2]) ? 0 : 1;
	if (count < 2) {
		printf("SKIP media_runtime: needs the path of d3d11.dll\n");
		return 0;
	}
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	const auto root = fs::path(exe).parent_path() / "media-case";
	std::error_code ignored;
	fs::remove_all(root, ignored);
	fs::create_directories(root);
	WriteScripts(root, fs::path(exe).filename().string());
	MakeSilence(root / "Silence.wav");
	fs::copy_file(args[1], root / "d3d11.dll");
	std::wstring command = L"\"" + std::wstring(exe) + L"\" make \"" + (root / "Screen.mp4").wstring() + L"\"";
	STARTUPINFOW start{sizeof(start)};
	PROCESS_INFORMATION maker{};
	DWORD code = 1;
	if (CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &maker)) {
		WaitForSingleObject(maker.hProcess, 60000);
		GetExitCodeProcess(maker.hProcess, &code);
	}
	CHECK(code == 0, "no video could be made");
	const HDESK desktop = CreateDesktopW(L"MiraMediaTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	if (!desktop || !SetThreadDesktop(desktop)) {
		printf("media_runtime: no desktop, error %lu\n", GetLastError());
		return 1;
	}
	Play(root, count > 2 && !wcscmp(args[2], L"card"));
	std::ifstream in(root / "d3d11_log.txt", std::ios::binary);
	const std::string log{std::istreambuf_iterator<char>(in), {}};
	const auto line = log.find("Mira video: ");
	CHECK(line != log.npos && log.find("Cannot show ") != log.npos && log.find("sound needs a resource") == log.npos && log.find("mira-binds.ini: ") == log.npos);
	const auto count_of = [&](std::string_view text) { int n = 0; for (auto at = log.find(text); at != log.npos; at = log.find(text, at + 1)) ++n; return n; };
	CHECK(count_of("plays from no place") >= 1 && count_of("there is no such section") >= 1 && count_of("sound.play needs a [NativeSound...] section: ") >= 1 && count_of("unknown setting echo") >= 1);
	CHECK(count_of("Cannot play ") >= 1 && log.find("case.ini: ", log.find("Cannot play ")) != log.npos, "the sound of the key was never played");
	if (line != log.npos)
		printf("  %s\n", log.substr(line, log.find('\n', line) - line).c_str());
	printf(failures ? "FAILED media_runtime: %d checks, see %s\n" : "PASS media_runtime\n", failures, (root / "d3d11_log.txt").string().c_str());
	// The runtime does not unload its hooks for this.
	fflush(stdout);
	TerminateProcess(GetCurrentProcess(), failures ? 1 : 0);
	return 0;
}
