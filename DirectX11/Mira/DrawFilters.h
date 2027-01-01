#pragma once

#include <d3d11_1.h>
#include <atomic>

#include "DisplaySettings.h"

class HackerContext;
struct DrawCallInfo;

// What is done to single draws of the game for the [hide] and [light] options: left out, or drawn with a changed
// shader. Shaders are recognised by what they do, on their first draw, so an option can be switched on by a reload.
namespace Mira::DrawFilters {
	// Whether any option is on, asked by the caller first. Nothing below runs, and no shader is looked at, without.
	extern std::atomic<bool> active;

	void OnConfigLoaded(const DisplaySettings &settings);
	// The options of single draws, without the scripts being loaded: neither `hud` nor its key.
	void Apply(const DisplaySettings &settings);
	void OnPresent(IDXGISwapChain1 *swap_chain);

	// The whole interface, menus included. A reload returns it to what mira-display.ini says:
	bool InterfaceHidden();
	void HideInterface(bool hide);

	// The address belongs to a new shader now:
	void Forget(ID3D11DeviceChild *shader);

	// What a draw found bound and has to put back. Null: not replaced.
	struct Replaced {
		ID3D11PixelShader *pixel_shader = nullptr;
		ID3D11VertexShader *vertex_shader = nullptr;
		ID3D11RasterizerState *rasterizer = nullptr;
		bool rasterizer_replaced = false; // null is a state too
	};
	// Before anything else is done with a draw. False: it is left out, Mods do not see it either.
	bool BeforeDraw(HackerContext *context, const DrawCallInfo &call, Replaced *replaced);
	void AfterDraw(HackerContext *context, Replaced *replaced);
}
