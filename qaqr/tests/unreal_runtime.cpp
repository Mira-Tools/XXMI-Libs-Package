// The game layer inside the built runtime: this program runs itself once under the name of the game and once under that of
// another one, each time with the made-up engine among its variables, a window like Unreal's and the software adapter, and
// operates the d3d11.dll given as the argument through the control pipe.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp
#include "fake_engine.h"

#include <d3d11.h>
#include <dxgi1_4.h>
#include <tlhelp32.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")

using namespace unreal_test;
namespace fs = std::filesystem;

#define CHECK(...) Check(!!(__VA_ARGS__), #__VA_ARGS__, "line " + std::to_string(__LINE__))
#define REQUIRE(...) do { if (!(__VA_ARGS__)) { Check(false, #__VA_ARGS__, "line " + std::to_string(__LINE__)); return; } } while (0)

static FakeRoots roots;
static volatile DWORD threads[4];
static std::atomic<bool> stopping;
static std::atomic<unsigned> frames;

// The runtime leaves software devices alone, so this one says that it is another.
using GetDesc = HRESULT(STDMETHODCALLTYPE *)(IDXGIAdapter *, DXGI_ADAPTER_DESC *);
static GetDesc real_desc;
static HRESULT STDMETHODCALLTYPE some_vendor(IDXGIAdapter *adapter, DXGI_ADAPTER_DESC *desc)
{
	const HRESULT hr = real_desc(adapter, desc);
	if (SUCCEEDED(hr) && desc->VendorId == 0x1414)
		desc->VendorId = 0x10de;
	return hr;
}

static void write(const fs::path &path, std::string_view text) { std::ofstream(path, std::ios::binary) << text; }
static std::string read(const fs::path &path)
{
	std::ifstream file(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
static bool has(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }
static int thread_count()
{
	int count = 0;
	const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	THREADENTRY32 entry{sizeof(entry)};
	for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
		count += entry.th32OwnerProcessID == GetCurrentProcessId();
	CloseHandle(all);
	return count;
}

struct Pipe {
	HANDLE handle = INVALID_HANDLE_VALUE;
	Pipe()
	{
		const auto name = L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
		for (int tries = 0; tries < 4000 && handle == INVALID_HANDLE_VALUE; ++tries, Sleep(5))
			handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		DWORD mode = PIPE_READMODE_MESSAGE;
		SetNamedPipeHandleState(handle, &mode, nullptr, nullptr);
	}
	~Pipe() { CloseHandle(handle); }
	std::string ask(std::string_view command) const
	{
		const auto line = "xxmi/1 t " + std::string(command);
		DWORD bytes = 0;
		std::string out(1 << 20, '\0');
		if (!WriteFile(handle, line.data(), DWORD(line.size()), &bytes, nullptr) || !ReadFile(handle, out.data(), DWORD(out.size()), &bytes, nullptr))
			return "closed";
		out.resize(bytes);
		return out;
	}
	std::string until(std::string_view command, std::string_view part) const
	{
		std::string reply;
		for (int tries = 0; tries < 6000 && !has(reply = ask(command), part); ++tries)
			Sleep(5);
		return reply;
	}
};

static void operate(const fs::path &root, bool game)
{
	const Pipe pipe;
	CHECK(has(pipe.until("status", "\"ready\":true"), "\"ready\":true"));
	if (!game) {
		// Nothing of it is there, whatever a file says.
		CHECK(!has(pipe.ask("status"), "\"game\"") && has(pipe.ask("game"), "unknown_command") && has(pipe.ask("settings game"), "not_found"));
		const unsigned from = frames;
		while (frames < from + 50)
			Sleep(1);
		CHECK(!fs::exists(root / "mira-game.mark") && !fs::exists(root / "mira-game-report.txt"));
		return;
	}
	CHECK(has(pipe.ask("status"), "\"game\"") && has(pipe.ask("game"), "\"state\":\"off\"") && has(pipe.ask("game find Actor"), "inactive"));
	const int before = thread_count();
	write(root / "mira-game.ini", "[game]\nobjects = on\n");
	CHECK(has(pipe.ask("settings game"), "\"read\":[\"game\"]") && has(pipe.ask("settings game"), "\"unchanged\":[\"game\"]"));
	const std::string status = pipe.until("game", "\"state\":\"ready\"");
	CHECK(has(status, "\"state\":\"ready\",\"objects\":true,\"crashed\":false,\"why\":null,\"missing\":null,\"engine\":\"4.26.2-0+++UE4+Release-4.26\",\"calls\":true,\"thread\":true"));
	CHECK(has(pipe.ask("game find hero"), "\"name\":\"BP_Hero_C_0\"") && has(pipe.ask("game class Actor"), "\"name\":\"RootComponent\",\"type\":\"Object<SceneComponent>\""));
	CHECK(fs::exists(root / "mira-game.mark"));
	// The features of Mira/game are there, each with its section and its command:
	write(root / "mira-game.ini", "[game]\nobjects = on\n[weather]\nbrightness = -1\n[voice]\nlanguage = french\n");
	CHECK(has(pipe.ask("settings game"), "\"read\":[\"game\"]") && has(pipe.until("game", "\"problem\":\"line 6"), "\"problem\":\"line 6: language does not take french\""));
	CHECK(has(pipe.ask("game weather"), "{\"id\":\"brightness\",\"value\":\"-1\"") && has(pipe.ask("game picture"), "{\"id\":\"bloom\",\"value\":\"game\",\"state\":\"game\""));
	for (const char *const feature : {"effects", "hud", "voice", "closeup", "guests", "ground"})
		CHECK(has(pipe.ask("game " + std::string(feature)), "\"ok\":true"));
	CHECK(has(pipe.ask("game guests set key F9"), "\"ok\":true") && has(pipe.ask("game guests"), "\"key\":\"F9\"") && has(pipe.ask("game guests set key F99"), "not_found"));
	write(root / "mira-game.ini", "[game]\nobjects = perhaps\n");
	CHECK(has(pipe.ask("settings game"), "{\"file\":\"mira-game.ini\",\"line\":2,\"problem\":\"objects is on or off\"}") && has(pipe.ask("game"), "\"state\":\"ready\""));
	write(root / "mira-game.ini", "[game]\nobjects = off\n");
	CHECK(has(pipe.ask("settings game"), "\"read\":[\"game\"]") && has(pipe.until("game", "\"state\":\"off\""), "\"state\":\"off\""));
	// The thread that searched has gone. Others come and go in the pool.
	CHECK(thread_count() <= before + 8);
	CHECK(!fs::exists(root / "mira-game.mark") && has(read(root / "mira-game-report.txt"), "known classes: 34 facts agree, 0 differ"));
	// A reload of the scripts reads it too. On again, for the end of the process to clean up after it.
	write(root / "mira-game.ini", "[game]\nobjects = 1\n");
	pipe.ask("reload");
	CHECK(has(pipe.until("game", "\"state\":\"ready\""), "\"state\":\"ready\"") && fs::exists(root / "mira-game.mark"));
}

static void play(const wchar_t *dll, const fs::path &root, bool game)
{
	const HDESK desktop = CreateDesktopW(L"MiraUnrealRuntimeTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	REQUIRE(desktop && SetThreadDesktop(desktop));
	FakeEngine e({}, &roots);
	e.StartGame();
	IDXGIFactory4 *factory{};
	IDXGIAdapter *adapter{};
	REQUIRE(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
	void **slot = *reinterpret_cast<void ***>(adapter) + 8;
	DWORD old = 0;
	VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old);
	real_desc = reinterpret_cast<GetDesc>(std::exchange(*slot, reinterpret_cast<void *>(&some_vendor)));
	REQUIRE(LoadLibraryW((root / L"d3d11.dll").c_str()));
	(void)dll;

	WNDCLASSW type{};
	type.lpfnWndProc = DefWindowProcW;
	type.hInstance = GetModuleHandleW(nullptr);
	type.lpszClassName = L"UnrealWindow";
	RegisterClassW(&type);
	const HWND window = CreateWindowW(type.lpszClassName, L"Client", WS_POPUP | WS_VISIBLE, 0, 0, 64, 64, nullptr, nullptr, type.hInstance, nullptr);
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc = {64, 64, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM};
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 1;
	desc.OutputWindow = window;
	desc.Windowed = TRUE;
	IDXGISwapChain *swap{};
	ID3D11Device *device{};
	ID3D11DeviceContext *context{};
	wchar_t system[MAX_PATH];
	GetSystemDirectoryW(system, MAX_PATH);
	const auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(LoadLibraryW((fs::path(system) / L"d3d11.dll").c_str()), "D3D11CreateDeviceAndSwapChain"));
	REQUIRE(window && create && SUCCEEDED(create(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device, nullptr, &context)));

	// Unreal presents on another thread than the one that takes the messages.
	std::thread tool([&] { operate(root, game); stopping = true; });
	std::thread present([&] {
		SetThreadDesktop(desktop); // where it finds the window
		for (; !stopping; ++frames) {
			swap->Present(0, 0);
			Sleep(2);
		}
	});
	threads[1] = GetCurrentThreadId(), threads[2] = GetThreadId(present.native_handle());
	for (const auto until = GetTickCount64() + 90000; !stopping; Sleep(1)) {
		for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		if (GetTickCount64() > until) {
			Check(false, "the scenario ended in time", "after " + std::to_string(frames) + " frames");
			fflush(stdout);
			TerminateProcess(GetCurrentProcess(), 1);
		}
	}
	tool.join();
	present.join();
}

int wmain(int count, wchar_t **args)
{
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	const fs::path self = exe;
	if (count < 2)
		return 1;
	if (count == 3) {
		const bool game = self.filename() == L"Client-Win64-Shipping.exe";
		play(args[1], self.parent_path(), game);
		const int code = Finish(game ? "unreal_runtime, as the game" : "unreal_runtime, as another program");
		fflush(stdout);
		ExitProcess(UINT(code)); // as a game does
	}
	int failed = 0;
	for (const wchar_t *name : {L"Other-Win64-Shipping.exe", L"Client-Win64-Shipping.exe"}) {
		const fs::path root = self.parent_path() / L"unreal-case" / fs::path(name).stem();
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root);
		fs::copy_file(self, root / name);
		fs::copy_file(args[1], root / L"d3d11.dll");
		write(root / "d3dx.ini", "[Loader]\ntarget = " + fs::path(name).string() + "\n[Logging]\nlog_level = info\nshow_warnings = 0\n[System]\ncheck_foreground_window = 0\nconfig_initialization_delay = 0\nskip_early_includes_load = 1\n[Hunting]\nhunting = 0\n[Present]\n");
		if (name[0] == L'O')
			write(root / "mira-game.ini", "[game]\nobjects = on\n");
		std::wstring line = L"\"" + (root / name).wstring() + L"\" \"" + args[1] + L"\" play";
		STARTUPINFOW start{sizeof(start)};
		PROCESS_INFORMATION process{};
		if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, root.c_str(), &start, &process))
			return 1;
		WaitForSingleObject(process.hProcess, 120000);
		DWORD code = 1;
		GetExitCodeProcess(process.hProcess, &code);
		if (code == STILL_ACTIVE)
			TerminateProcess(process.hProcess, 1);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		if (code) {
			printf("%ls ended with %lx, see %ls\n", name, code, root.c_str());
			failed = 1;
		}
		// What is left behind after an ordinary end:
		if (fs::exists(root / "mira-game.mark")) {
			printf("%ls left its mark\n", name);
			failed = 1;
		}
	}
	return failed;
}
