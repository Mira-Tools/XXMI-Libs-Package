#pragma once

#include <d3d11_1.h>
#include <atomic>

#include "DisplaySettings.h"

class HackerDevice;
class HackerContext;

// Two copies of one character on screen (an idle pose, an ultimate's clone) run the same Mod, and the Mod merges the
// bones of both into one buffer, so parts of either follow the other. Here each copy gets its own set of the Mod's
// skeleton resources and merge flags, exchanged with the ini's while the Mod's component runs, without the Mod knowing.
// SkeletonMatch.h decides which copy a draw belongs to.
//
// Only a component drawn twice in a frame with different objects and different bones starts any of that. Until then a
// modded draw costs one comparison, and no constant buffer is looked into.
namespace Mira::SkeletonCopies {
	// Finds the Mods that merge a skeleton, every section having been parsed:
	void OnConfigLoaded(DisplaySettings::Copies mode);
	// After the [Present] list, in which the Mods turn what they merged this frame into what they draw with next:
	void OnPresent(HackerDevice *device, HackerContext *context);

	// Whether anything below is wanted, asked by the caller first:
	extern std::atomic<bool> capturing;
	// Hands the game memory of ours to fill, so its bones can be read without touching write-combined memory. Not for a
	// deferred context: another could map the same buffer at the same time.
	void OnMap(ID3D11DeviceContext *context, ID3D11Resource *resource, UINT subresource, D3D11_MAP type, D3D11_MAPPED_SUBRESOURCE *mapped);
	void OnUnmap(ID3D11DeviceContext *context, ID3D11Resource *resource, UINT subresource);
	// The whole of a buffer, from its creation or an UpdateSubresource:
	void OnWrite(ID3D11Resource *resource, const void *data);
}
