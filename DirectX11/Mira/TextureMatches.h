#pragma once

#include <d3d11_1.h>
#include <atomic>

#include "DisplaySettings.h"

class HackerDevice;

// A Mod names a texture by the hash of the game's full picture. The game also streams it in smaller, encodes it again
// in an update or ships it in a UHD package, and each has a hash of its own that no Mod knows. Here such a texture gets
// the sections of the one it is known to be: MatchCache for what the game's own data proves, TextureLook for what only
// looks the same.
//
// Uploads and copies teach, on whichever thread they happen. A draw asks once per texture.
namespace Mira::TextureMatches {
	// Whether any section names a hash and matching is on, asked by the caller first:
	extern std::atomic<bool> active;

	void OnConfigLoaded(const DisplaySettings &settings);
	void OnPresent();

	// A texture the runtime has just hashed, with the data it was created with:
	void OnCreate(ID3D11Texture2D *texture, const D3D11_TEXTURE2D_DESC &desc, const D3D11_SUBRESOURCE_DATA *data);
	// A subresource written by the processor, as a whole or only in part. The hash of a first mip is up to date:
	void OnUpload(ID3D11Resource *resource, UINT subresource, const void *data, UINT row_pitch, bool whole);
	// A copy from one subresource to another, as a whole or only of or to a part:
	void OnCopy(ID3D11Resource *to, UINT to_subresource, ID3D11Resource *from, UINT from_subresource, bool whole);
}
