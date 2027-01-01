#pragma once

// Keeps the textures Mods load from files within the video memory the game
// leaves them. While there is room, every texture stays exactly as its file
// has it. When the card runs short, the ones unused for longest go down to a
// smaller mip level, then out, and come back from their file when they are used
// again. Levels the file does not have are made on the card, for that or, if
// asked for, for the picture. See qaqr/docs/video-memory.md.
//
// Everything here runs on the thread that renders and presents, except for
// GetStats() and the thread that reads files. Nothing runs before Start(),
// which only the DX11 runtime calls: an engine embedded elsewhere keeps the
// textures it loaded.

#include <d3d11_1.h>
#include <cstdint>
#include <memory>
#include <string>

#include "../ResourceLoading.h"

namespace Mira {

class FileTexture;

// Member of a CustomResource whose resource pointer is a texture that may be
// swapped for a smaller one or released. The pointer is kept up to date.
class TextureHolder
{
public:
	explicit TextureHolder(ID3D11Resource **resource) : resource(resource) {}
	~TextureHolder() { if (texture) Reset(); }
	TextureHolder(const TextureHolder&) = delete;
	TextureHolder& operator=(const TextureHolder&) = delete;

	explicit operator bool() const { return texture != nullptr; }
	FileTexture* get() const { return texture.get(); }
	// Leave the resource pointer to the caller:
	void Set(std::shared_ptr<FileTexture> to);
	void Set(FileTexture *to);
	void Reset();

private:
	friend class FileTexture;
	ID3D11Resource **resource;
	std::shared_ptr<FileTexture> texture;
	size_t index = 0;
};

enum class TextureUse {
	// Every texel counts, or it is not known what the resource is for:
	Full,
	// The same, bound to a shader:
	View,
	// Bound for a pixel shader of the game's own, which samples it by
	// texture coordinates. A smaller or later copy will do:
	Material,
	// Handed on to another custom resource, not used by itself:
	Reference,
	// Only its size and format are asked for, which it knows at any size:
	Describe,
};

// What CustomResource::LoadFromFile() creates a texture from and with:
struct TextureFile
{
	std::wstring path;
	bool dds = false;
	UINT bind_flags = 0;
	UINT misc_flags = 0;
	// DDS_LOADER_FLAGS or WIC_LOADER_FLAGS:
	UINT load_flags = 0;
};

struct TextureStats
{
	// On the card now:
	uint64_t texture_bytes = 0;
	uint64_t buffer_bytes = 0;
	unsigned textures = 0;
	unsigned smaller = 0;
	unsigned out = 0;
	// Since the start:
	unsigned reduced = 0;
	unsigned released = 0;
	unsigned restored = 0;
	unsigned loaded_later = 0;
	// Made on the card: textures that were `reduced` to levels their file does
	// not have and what that freed, those that got such levels below their own
	// and what those took, and those left alone as it would show:
	unsigned shrunk = 0;
	unsigned chained = 0;
	unsigned refused = 0;
	uint64_t shrunk_bytes = 0;
	uint64_t chained_bytes = 0;
	// The longest a draw waited for one to come back, and the longest one
	// took to come back behind the scenes:
	float longest_restore_ms = 0;
	float longest_background_ms = 0;
	// The card, as Windows reports it for this process. 0 when not read:
	uint64_t budget = 0;
	uint64_t used = 0;
};

namespace Textures {

// Reads mira-video.ini from the directory, which ends in a backslash:
void Start(const std::wstring &directory);
bool Active();
// Whether textures may be loaded by another thread the first time too:
bool LoadsLater();
// Reads it again, before the config is reloaded:
void Configure();
// Once per frame, on the immediate context:
void Tick(ID3D11DeviceContext *context);
TextureStats GetStats();

// Loading. The size to pass to CreateDDSTextureFromMemoryEx() so that it
// starts at the first stored mip level within texture_max_size, or 0:
size_t SizeLimit(TextureUse use, const uint8_t *data, size_t size);
// Manages a texture just created from the data, with the size given above.
// Returns nothing for one that is better left alone, which it only counts:
std::shared_ptr<FileTexture> Adopt(const TextureFile &file, ID3D11Device *device, ID3D11Resource *resource,
		const uint8_t *data, size_t size, size_t limit, const FileIdentity *identity, bool may_move);
// With background_load=on, has a texture read and created by another thread.
// Until then Use() returns nothing for it, with *managed set:
std::shared_ptr<FileTexture> LoadLater(TextureUse use, const TextureFile &file, ID3D11Device *device, const SharedResourceKey *share);
// Something may write to the texture, copy it whole or keep a view of its own
// on it: brings it back to full size, and leaves it alone from now on.
void Pin(TextureHolder &holder);

// The resource for a use, with a reference for the caller, brought back first
// if need be. Bound to a shader it comes with a view, also with a reference.
// *managed is set for a Reference, to be handed on, and along with a null
// return for a texture still being loaded:
ID3D11Resource* Use(TextureHolder &holder, TextureUse use, DXGI_FORMAT format, ID3D11View **view, FileTexture **managed);
// The view Use() would come with, without a reference for the caller, for a
// texture that is there and needs nothing done to it. Null otherwise:
ID3D11View* Held(const TextureHolder &holder, TextureUse use, DXGI_FORMAT format);

// A texture reports the size, mips and identity it would have if it had been
// left alone. Both do nothing for any other resource:
void OriginalDesc(ID3D11Resource *resource, D3D11_TEXTURE2D_DESC *desc);
const void* Identity(ID3D11Resource *resource);

// Counts a buffer created from a file until it is destroyed:
void CountBuffer(ID3D11Resource *buffer, uint64_t bytes);

} // namespace Textures
} // namespace Mira
