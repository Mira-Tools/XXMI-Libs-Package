#pragma once
// A made-up game that runs the built d3d11.dll in a process of its own, on a desktop of its own, so nothing shows up on
// the user's. The runtime does not wrap software devices, so this needs a graphics card.
//
//   scene.exe <d3d11.dll> <WWMI folder with Core> <empty work folder> <case>

#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

#define EXPECT_HR(call) scene::expect_hr((call), #call, __LINE__)

namespace scene {

extern unsigned failures;
extern std::filesystem::path work_folder; // the runtime's, for this case
void expect_hr(HRESULT hr, const char *what, int line);
void check(bool ok, const char *format, ...);

// The hashes [TextureOverride] sections go by, of a buffer and of a texture the game creates with these:
uint32_t buffer_hash(const D3D11_BUFFER_DESC &desc, const void *data = nullptr);
uint32_t texture_hash(const D3D11_TEXTURE2D_DESC &desc, const void *data, size_t size);

struct Game {
	std::filesystem::path folder; // the runtime's
	HWND window = nullptr;
	UINT width = 0, height = 0;
	ComPtr<IDXGISwapChain> swap_chain;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<ID3D11Texture2D> back_buffer;
	ComPtr<ID3D11RenderTargetView> back_buffer_view;
	unsigned frame = 0;

	// A file for the Mod, before start:
	void add_file(const std::string &path, const std::vector<uint8_t> &bytes);
	// Writes the runtime folder, with mod as the only Mod and settings as mira-display.ini, and starts the runtime in it:
	void start(const std::string &mod, const std::string &settings = "", UINT width = 256, UINT height = 256,
			DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM);
	void present();
	// Presents until the runtime has read its whole config:
	void warm_up(const std::function<void()> &draw_frame = {});
	// The reply of the control pipe. The game goes on with frame, which has to present, until it is there:
	std::string ask(const std::string &command, const std::function<void()> &frame = {});
	// Another mira-display.ini while the game runs, read again as the control pipe's `settings` does. The reply:
	std::string change_settings(const std::string &settings);

	ComPtr<ID3D11Buffer> buffer(UINT bytes, UINT bind, const void *data = nullptr, bool dynamic = false);
	void fill(ID3D11Buffer *buffer, const void *data, UINT bytes);
	ComPtr<ID3D11VertexShader> vertex_shader(const char *source, ComPtr<ID3DBlob> *code = nullptr);
	ComPtr<ID3D11PixelShader> pixel_shader(const char *source, ComPtr<ID3DBlob> *code = nullptr);
	ComPtr<ID3D11Texture2D> target(UINT width, UINT height, DXGI_FORMAT format, ComPtr<ID3D11RenderTargetView> *view);
	std::vector<uint8_t> read(ID3D11Texture2D *texture, UINT bytes_per_pixel);
	std::string log();
};

ComPtr<ID3DBlob> compile(const char *source, const char *target);

struct Case {
	const char *name;
	void (*run)(Game &game);
};
void register_case(const char *name, void (*run)(Game &game));

#define SCENE_CASE(id) \
	static void id(scene::Game &game); \
	static const bool id##_registered = (scene::register_case(#id, id), true); \
	static void id(scene::Game &game)

} // namespace scene
