#pragma once
// Videos for scripts: decoded on a thread of their own, only as far as pictures are asked for.
// What a graphics interface has to do is behind VideoSurface; the decoder knows none of them.
#include "MediaFoundation.h"
#include <d3d11.h>
#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace Mira {
struct VideoColor {
	bool bt601 = false;      // else BT.709
	bool full_range = false; // else 16 to 235
};

// One picture in memory, valid during VideoSurface::Upload().
struct VideoPicture {
	uint32_t width{}, height{};
	const uint8_t *rows{};   // BGRA with alpha 255, or the luma of NV12
	uint32_t pitch{};
	const uint8_t *chroma{}; // NV12 only: half as many rows of interleaved U and V, null for BGRA
	uint32_t chroma_pitch{};
	VideoColor color;        // NV12 only
};

// A picture another D3D11 device of the same card has finished, as a B8G8R8A8_UNORM texture.
struct SharedPicture {
	uint32_t width{}, height{};
	HANDLE texture{};  // for ID3D11Device::OpenSharedResource
	uint64_t id{};     // new for every texture, unlike the handle
	uint32_t place{};  // 0 or 1
};

// The texture a video is shown in. Implemented once per graphics interface and used on the render
// thread alone. Upload() is all an implementation needs; the other half saves the way through memory.
class VideoSurface {
public:
	virtual ~VideoSurface() = default;
	virtual ID3D11Resource *Texture() const = 0; // null until there is a picture
	virtual ID3D11ShaderResourceView *View() const { return nullptr; } // of all of it, so that nobody else has to keep one
	virtual bool Upload(const VideoPicture &picture) = 0;
	virtual bool WantsNv12() const { return false; }
	virtual void Use(ID3D11DeviceContext *) {} // for the calls that follow, in every frame that shows the video

	// The card, when its textures can be shared. Null asks for pictures in memory.
	virtual ComPtr<IDXGIAdapter> Adapter() { return nullptr; }
	virtual bool Copy(const SharedPicture &) { return false; }
	virtual bool Copied(uint32_t /*place*/) { return true; } // the card is done with the last Copy() from there
};

struct VideoOptions {
	std::wstring path;
	bool loop = false;
	bool hardware = true;
	uint32_t width = 0, height = 0; // 0 keeps the proportions, both 0 the size
	uint32_t longest = 0;           // neither side is made longer than this when it is set
};

class VideoPlayer {
public:
	explicit VideoPlayer(VideoOptions options);
	~VideoPlayer(); // the decoder ends in the background
	VideoPlayer(const VideoPlayer &) = delete;

	const VideoOptions options;

	// Right before the texture is bound: puts the picture for this time in it if it is another one and
	// ready. Never waits. The first call opens the file, so the first picture takes a few frames.
	void Show(double seconds, VideoSurface &surface);
	void Close(); // lets go of decoder and file; Show() opens them again
	bool Open() const { return !!session; }

	double Seconds() const;     // length, 0 while unknown
	std::string Error();        // once; there will be no picture
	std::string Description();  // once after opening, for the log
	struct Counts { uint32_t decoded{}, delivered{}, seeks{}; bool hardware{}; };
	Counts Count() const;

private:
	struct Session;
	std::shared_ptr<Session> session;
	bool failed = false, share = true;
	Counts before; // of closed sessions
};

// Set by the DX11 runtime, whose own hooks would wrap a device made the ordinary way.
// Null leaves decoding to the processor.
extern HRESULT (*create_video_device)(IDXGIAdapter *adapter, ID3D11Device **device);

void Nv12ToBgra(const VideoPicture &nv12, uint8_t *bgra, uint32_t pitch);
}
