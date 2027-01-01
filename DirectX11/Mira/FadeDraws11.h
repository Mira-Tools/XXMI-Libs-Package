#pragma once

#include <d3d11_1.h>
#include <atomic>

class HackerContext;

// Draws characters without the way they dissolve near the camera, for no_fade of mira-camera.ini (Camera.h). The shaders
// that do it are recognised by FadeShader.h on their first draw with a skinned mesh.
namespace Mira::FadeDraws {
	// The settings may want it at some time: the game's shaders are to be kept from their creation.
	extern std::atomic<bool> watched;
	// They want it now. Nothing below the next two runs without.
	extern std::atomic<bool> active;

	void OnPresent();
	// ShaderRegex made another shader out of the game's, which draws in its place from now on.
	void Patched(ID3D11DeviceChild *original, ID3D11DeviceChild *patched, const void *code, size_t size);
	// The address belongs to a new shader now:
	void Forget(ID3D11DeviceChild *shader);

	// What to draw with instead of the pixel shader that is bound, or null. G->mCriticalSection is held.
	ID3D11PixelShader *Instead(HackerContext *hacker, ID3D11DeviceContext1 *context, ID3D11Device *device);
}
