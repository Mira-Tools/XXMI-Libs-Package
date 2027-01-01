// Only in the DX11 runtime: makes the device videos are decoded with past the runtime's own hooks,
// which would otherwise wrap it like one of the game's.
#include "MediaVideo.h"

extern thread_local bool g_in_dxgi_runtime;

namespace Mira {
static HRESULT CreateUnwrapped(IDXGIAdapter *adapter, ID3D11Device **device)
{
	static const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
	const bool before = g_in_dxgi_runtime;
	g_in_dxgi_runtime = true;
	const HRESULT result = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, device, nullptr, nullptr);
	g_in_dxgi_runtime = before;
	return result;
}

static const bool installed = (create_video_device = CreateUnwrapped, true);
}
