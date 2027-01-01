#pragma once
// Shows a video in an ordinary Texture2D of a D3D11 device, or of anything that behaves like one:
// a device whose card cannot share textures gets CreateTexture2D and UpdateSubresource, nothing else.
#include "MediaVideo.h"

namespace Mira {
struct SurfaceOptions {
	bool srgb = true;
	UINT mips = 1; // 0 for the whole chain
	UINT bind_flags = 0; // more than a shader resource needs
};

// What scripts get their surfaces from. A port with an interface of its own puts its own maker here.
extern std::unique_ptr<VideoSurface> (*create_video_surface)(ID3D11Device *device, const SurfaceOptions &options);

class D3D11Surface final : public VideoSurface {
	const ComPtr<ID3D11Device> device;
	ID3D11DeviceContext *context{}; // of the current call
	const DXGI_FORMAT format;
	const UINT bind_flags, mips;
	ComPtr<ID3D11Texture2D> texture;
	ComPtr<ID3D11ShaderResourceView> view;
	uint32_t width{}, height{};
	struct Opened {
		uint64_t id{};
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11Query> read;
		bool pending{};
	} opened[2];
	bool Ensure(uint32_t width, uint32_t height);
	void Finish();
public:
	D3D11Surface(ID3D11Device *device, const SurfaceOptions &options);
	void Use(ID3D11DeviceContext *current) override { context = current; }
	ID3D11Resource *Texture() const override { return texture.Get(); }
	ID3D11ShaderResourceView *View() const override { return view.Get(); }
	bool Upload(const VideoPicture &picture) override;
	ComPtr<IDXGIAdapter> Adapter() override;
	bool Copy(const SharedPicture &picture) override;
	bool Copied(uint32_t place) override;
};
}
