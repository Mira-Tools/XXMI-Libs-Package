#include "MediaSurface.h"

namespace Mira {
std::unique_ptr<VideoSurface> (*create_video_surface)(ID3D11Device *, const SurfaceOptions &) =
	[](ID3D11Device *device, const SurfaceOptions &options) -> std::unique_ptr<VideoSurface> {
		return std::make_unique<D3D11Surface>(device, options);
	};

D3D11Surface::D3D11Surface(ID3D11Device *device, const SurfaceOptions &options) :
	device(device), format(options.srgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM),
	bind_flags(D3D11_BIND_SHADER_RESOURCE | (options.mips != 1 ? UINT(D3D11_BIND_RENDER_TARGET) : options.bind_flags & D3D11_BIND_RENDER_TARGET)),
	mips(options.mips)
{
}

bool D3D11Surface::Ensure(uint32_t wanted_width, uint32_t wanted_height)
{
	if (texture && width == wanted_width && height == wanted_height)
		return true;
	view.Reset();
	texture.Reset();
	const D3D11_TEXTURE2D_DESC desc{wanted_width, wanted_height, mips, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, bind_flags, 0,
		mips == 1 ? 0u : UINT(D3D11_RESOURCE_MISC_GENERATE_MIPS)};
	if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)))
		return false;
	if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view))) {
		texture.Reset();
		return false;
	}
	width = wanted_width;
	height = wanted_height;
	return true;
}

void D3D11Surface::Finish()
{
	if (mips != 1)
		context->GenerateMips(view.Get());
}

bool D3D11Surface::Upload(const VideoPicture &picture)
{
	if (!Ensure(picture.width, picture.height))
		return false;
	context->UpdateSubresource(texture.Get(), 0, nullptr, picture.rows, picture.pitch, picture.pitch * picture.height);
	Finish();
	return true;
}

ComPtr<IDXGIAdapter> D3D11Surface::Adapter()
{
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	if (SUCCEEDED(device.As(&dxgi)) && dxgi)
		dxgi->GetAdapter(&adapter);
	return adapter;
}

bool D3D11Surface::Copy(const SharedPicture &picture)
{
	Opened &from = opened[picture.place];
	if (from.id != picture.id) {
		from = {};
		const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT};
		if (FAILED(device->OpenSharedResource(picture.texture, IID_PPV_ARGS(&from.texture))) || FAILED(device->CreateQuery(&query, &from.read)))
			return false;
		from.id = picture.id;
	}
	if (!Ensure(picture.width, picture.height))
		return false;
	context->CopySubresourceRegion(texture.Get(), 0, 0, 0, 0, from.texture.Get(), 0, nullptr);
	// The decoder may not write there again before the card has read it. Asking later costs less than
	// a keyed mutex, which would make the driver submit the frame's work right here.
	context->End(from.read.Get());
	from.pending = true;
	Finish();
	return true;
}

bool D3D11Surface::Copied(uint32_t place)
{
	Opened &from = opened[place];
	if (from.pending && context->GetData(from.read.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_FALSE)
		return false;
	from.pending = false;
	return true;
}
}
