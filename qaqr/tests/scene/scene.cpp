#include "scene.h"

#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <nmmintrin.h>
#include <atomic>
#include <thread>

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "user32.lib")

namespace scene {

unsigned failures;

std::filesystem::path work_folder;
static std::filesystem::path runtime_dll, wwmi_folder;

static std::vector<Case> &cases()
{
	static std::vector<Case> list;
	return list;
}

void register_case(const char *name, void (*run)(Game &game))
{
	cases().push_back({name, run});
}

void check(bool ok, const char *format, ...)
{
	if (ok || failures++ >= 12)
		return;
	va_list args;
	va_start(args, format);
	printf("  FAIL ");
	vprintf(format, args);
	printf("\n");
	va_end(args);
}

void expect_hr(HRESULT hr, const char *what, int line)
{
	if (SUCCEEDED(hr))
		return;
	printf("  FAIL line %d: %s returned %08lx\n", line, what, hr);
	fflush(stdout);
	ExitProcess(2);
}

static uint32_t crc32c(uint32_t crc, const void *data, size_t size)
{
	const uint8_t *bytes = static_cast<const uint8_t*>(data);
	crc = ~crc;
	for (; size >= 8; size -= 8, bytes += 8)
		crc = (uint32_t)_mm_crc32_u64(crc, *reinterpret_cast<const uint64_t*>(bytes));
	for (; size; size--)
		crc = _mm_crc32_u8(crc, *bytes++);
	return ~crc;
}

uint32_t buffer_hash(const D3D11_BUFFER_DESC &desc, const void *data)
{
	return crc32c(data ? crc32c(0, data, desc.ByteWidth) : 0, &desc, sizeof(desc));
}

uint32_t texture_hash(const D3D11_TEXTURE2D_DESC &desc, const void *data, size_t size)
{
	return crc32c(data ? crc32c(0, data, size) : 0, &desc, sizeof(desc));
}

static void write_file(const std::filesystem::path &path, const std::string &text)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << text;
}

static const char D3DX_INI[] = R"([Loader]
target = scene.exe
[Include]
include = Core\WWMI\WuWa-Model-Importer.ini
include_recursive = Mods
[Hunting]
hunting = 0
[System]
load_library_redirect = 0
check_foreground_window = 0
skip_early_includes_load = 1
config_initialization_delay = 0
[Rendering]
shader_hash = 3dmigoto
texture_hash = 1
override_directory = ShaderFixes
cache_directory = ShaderCache
track_texture_updates = 1
ini_params = 120
assemble_signature_comments = 1
disassemble_undecipherable_custom_data = 1
patch_assembly_cb_offsets = 1
recursive_include = 1
[Logging]
calls = 1
input = 0
debug = 0
show_warnings = 0
)";

void Game::add_file(const std::string &path, const std::vector<uint8_t> &bytes)
{
	write_file(work_folder / path, std::string(bytes.begin(), bytes.end()));
}

void Game::start(const std::string &mod, const std::string &settings, UINT new_width, UINT new_height, DXGI_FORMAT format)
{
	folder = work_folder;
	width = new_width;
	height = new_height;
	std::filesystem::create_directories(folder);
	std::filesystem::copy(wwmi_folder / "Core", folder / "Core", std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
	std::filesystem::copy_file(runtime_dll, folder / "d3d11.dll", std::filesystem::copy_options::overwrite_existing);
	write_file(folder / "d3dx.ini", D3DX_INI);
	write_file(folder / "Mods/Test/mod.ini", mod);
	if (!settings.empty())
		write_file(folder / "mira-display.ini", settings);

	WNDCLASSW window_class = {};
	window_class.lpfnWndProc = DefWindowProcW;
	window_class.lpszClassName = L"scene";
	RegisterClassW(&window_class);
	window = CreateWindowW(L"scene", L"scene", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, nullptr, nullptr);

	HMODULE module = LoadLibraryW((folder / "d3d11.dll").c_str());
	if (!module) {
		printf("  FAIL cannot load the runtime, error %lu\n", GetLastError());
		ExitProcess(2);
	}
	auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(module, "D3D11CreateDeviceAndSwapChain"));

	DXGI_SWAP_CHAIN_DESC desc = {};
	desc.BufferDesc.Width = width;
	desc.BufferDesc.Height = height;
	desc.BufferDesc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 1;
	desc.OutputWindow = window;
	desc.Windowed = TRUE;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	EXPECT_HR(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &desc, &swap_chain, &device, nullptr, &context));
	EXPECT_HR(swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer)));
	EXPECT_HR(device->CreateRenderTargetView(back_buffer.Get(), nullptr, &back_buffer_view));
}

void Game::present()
{
	EXPECT_HR(swap_chain->Present(0, 0));
	frame++;

	MSG message;
	while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

void Game::warm_up(const std::function<void()> &draw_frame)
{
	for (int i = 0; i < 10; i++) {
		if (draw_frame)
			draw_frame();
		present();
	}
}

std::string Game::change_settings(const std::string &settings)
{
	write_file(folder / "mira-display.ini", settings);
	return ask("settings display");
}

std::string Game::ask(const std::string &command, const std::function<void()> &frame)
{
	std::atomic<bool> done = false;
	std::string reply = "no pipe";
	std::thread tool([&] {
		const std::wstring name = L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
		HANDLE pipe = INVALID_HANDLE_VALUE;
		for (int tries = 0; tries < 500 && pipe == INVALID_HANDLE_VALUE; tries++, Sleep(5))
			pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		DWORD mode = PIPE_READMODE_MESSAGE, bytes = 0;
		const std::string request = "xxmi/1 scene " + command;
		if (SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) && WriteFile(pipe, request.data(), (DWORD)request.size(), &bytes, nullptr)) {
			reply.assign(65536, '\0');
			reply.resize(ReadFile(pipe, reply.data(), (DWORD)reply.size(), &bytes, nullptr) ? bytes : 0);
		}
		CloseHandle(pipe);
		done = true;
	});
	while (!done)
		frame ? frame() : present();
	tool.join();
	return reply;
}

ComPtr<ID3D11Buffer> Game::buffer(UINT bytes, UINT bind, const void *data, bool dynamic)
{
	D3D11_BUFFER_DESC desc = {bytes, dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT, bind, dynamic ? D3D11_CPU_ACCESS_WRITE : 0u};
	D3D11_SUBRESOURCE_DATA initial = {data};
	ComPtr<ID3D11Buffer> result;
	EXPECT_HR(device->CreateBuffer(&desc, data ? &initial : nullptr, &result));
	return result;
}

void Game::fill(ID3D11Buffer *target, const void *data, UINT bytes)
{
	D3D11_MAPPED_SUBRESOURCE mapped;
	EXPECT_HR(context->Map(target, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
	memcpy(mapped.pData, data, bytes);
	context->Unmap(target, 0);
}

ComPtr<ID3DBlob> compile(const char *source, const char *target)
{
	ComPtr<ID3DBlob> code, errors;
	HRESULT hr = D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(hr))
		printf("%s\n", errors ? (const char*)errors->GetBufferPointer() : "compile failed");
	expect_hr(hr, target, 0);
	return code;
}

ComPtr<ID3D11VertexShader> Game::vertex_shader(const char *source, ComPtr<ID3DBlob> *code)
{
	ComPtr<ID3DBlob> blob = compile(source, "vs_5_0");
	ComPtr<ID3D11VertexShader> shader;
	EXPECT_HR(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &shader));
	if (code)
		*code = blob;
	return shader;
}

ComPtr<ID3D11PixelShader> Game::pixel_shader(const char *source, ComPtr<ID3DBlob> *code)
{
	ComPtr<ID3DBlob> blob = compile(source, "ps_5_0");
	ComPtr<ID3D11PixelShader> shader;
	EXPECT_HR(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &shader));
	if (code)
		*code = blob;
	return shader;
}

ComPtr<ID3D11Texture2D> Game::target(UINT target_width, UINT target_height, DXGI_FORMAT format, ComPtr<ID3D11RenderTargetView> *view)
{
	D3D11_TEXTURE2D_DESC desc = {target_width, target_height, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
	ComPtr<ID3D11Texture2D> texture;
	EXPECT_HR(device->CreateTexture2D(&desc, nullptr, &texture));
	if (view)
		EXPECT_HR(device->CreateRenderTargetView(texture.Get(), nullptr, view->ReleaseAndGetAddressOf()));
	return texture;
}

std::vector<uint8_t> Game::read(ID3D11Texture2D *texture, UINT bytes_per_pixel)
{
	D3D11_TEXTURE2D_DESC desc;
	texture->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.MiscFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

	ComPtr<ID3D11Texture2D> staging;
	EXPECT_HR(device->CreateTexture2D(&desc, nullptr, &staging));
	context->CopyResource(staging.Get(), texture);

	D3D11_MAPPED_SUBRESOURCE mapped;
	EXPECT_HR(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
	std::vector<uint8_t> pixels((size_t)desc.Width * desc.Height * bytes_per_pixel);
	for (UINT y = 0; y < desc.Height; y++)
		memcpy(&pixels[(size_t)y * desc.Width * bytes_per_pixel], (const uint8_t*)mapped.pData + (size_t)y * mapped.RowPitch, (size_t)desc.Width * bytes_per_pixel);
	context->Unmap(staging.Get(), 0);
	return pixels;
}

std::string Game::log()
{
	// Written once a frame, and still open in the runtime:
	present();
	HANDLE file = CreateFileW((folder / "d3d11_log.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return "";
	std::string text(GetFileSize(file, nullptr), '\0');
	DWORD read = 0;
	ReadFile(file, text.data(), (DWORD)text.size(), &read, nullptr);
	CloseHandle(file);
	return text;
}

} // namespace scene

int main(int argc, char **argv)
{
	using namespace scene;

	if (argc < 5) {
		printf("scene.exe <d3d11.dll> <WWMI folder with Core> <empty work folder> <case>, one of:");
		for (const Case &c : cases())
			printf(" %s", c.name);
		printf("\n");
		return 2;
	}
	runtime_dll = std::filesystem::absolute(argv[1]);
	wwmi_folder = std::filesystem::absolute(argv[2]);
	work_folder = std::filesystem::absolute(argv[3]);

	HDESK desktop = CreateDesktopW(L"MiraRuntimeScene", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	if (!desktop || !SetThreadDesktop(desktop)) {
		printf("  FAIL cannot use a desktop of its own, error %lu\n", GetLastError());
		return 2;
	}

	for (const Case &c : cases()) {
		if (strcmp(c.name, argv[4]))
			continue;
		Game *game = new Game; // left to the process: the runtime does not expect to be torn down
		c.run(*game);
		printf("%s %s\n", failures ? "FAIL" : "PASS", c.name);
		fflush(stdout);
		TerminateProcess(GetCurrentProcess(), failures != 0);
	}
	printf("no case %s\n", argv[4]);
	return 2;
}
