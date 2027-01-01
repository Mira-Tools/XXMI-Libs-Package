// The game streams a texture in at growing and shrinking sizes, the way Unreal does under D3D11: a new texture each
// time, whose lower mips are copied from the one before. The Mod only knows the largest.
#include "scene.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "../pictures.h"

using namespace scene;

namespace {

constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_BC7_UNORM_SRGB;
constexpr UINT FULL = 1024;

struct Asset {
	std::vector<std::vector<uint8_t>> mips; // from 1024 down to 4
	explicit Asset(unsigned seed, int dither = 0)
	{
		Pixels p = picture(FULL, FULL, seed);
		for (UINT size = FULL; size >= 4; p = half(p, size, size), size /= 2)
			mips.push_back(encode(p, size, size, FORMAT, dither));
	}
};

D3D11_TEXTURE2D_DESC describe(UINT size)
{
	UINT mips = 0;
	for (UINT s = size; s >= 4; s /= 2)
		mips++;
	return {size, size, mips, 1, FORMAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
}

struct Streaming {
	Game &game;
	ComPtr<ID3D11VertexShader> vertex;
	ComPtr<ID3D11PixelShader> pixel;
	ComPtr<ID3D11SamplerState> sampler;
	ComPtr<ID3D11Texture2D> target;
	ComPtr<ID3D11RenderTargetView> target_view;

	explicit Streaming(Game &game) : game(game)
	{
		vertex = game.vertex_shader("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }");
		pixel = game.pixel_shader("Texture2D T : register(t0); SamplerState S : register(s0); float4 main(float4 p : SV_Position) : SV_Target { return T.SampleLevel(S, p.xy / 16, 0); }");
		target = game.target(16, 16, DXGI_FORMAT_R8G8B8A8_UNORM, &target_view);
	}

	// Data for the first `given` mips and zeros for the rest, which are copied from the texture it replaces:
	ComPtr<ID3D11Texture2D> create(const Asset &asset, UINT size, UINT given, ID3D11Texture2D *from = nullptr)
	{
		static const std::vector<uint8_t> zeros(FULL * FULL);
		const D3D11_TEXTURE2D_DESC desc = describe(size);
		const UINT first = (UINT)asset.mips.size() - desc.MipLevels;
		std::vector<D3D11_SUBRESOURCE_DATA> data;
		for (UINT m = 0; m < desc.MipLevels; m++)
			data.push_back({m < given ? asset.mips[first + m].data() : zeros.data(), std::max(1u, (size >> m) / 4) * 16});
		ComPtr<ID3D11Texture2D> texture;
		EXPECT_HR(game.device->CreateTexture2D(&desc, data.data(), &texture));
		if (from) {
			D3D11_TEXTURE2D_DESC other;
			from->GetDesc(&other);
			const UINT shared = std::min(desc.MipLevels, other.MipLevels);
			for (UINT m = 0; m < shared; m++)
				game.context->CopySubresourceRegion(texture.Get(), desc.MipLevels - shared + m, 0, 0, 0, from, other.MipLevels - shared + m, nullptr);
		}
		return texture;
	}

	bool modded(ID3D11Texture2D *texture)
	{
		ComPtr<ID3D11ShaderResourceView> view;
		EXPECT_HR(game.device->CreateShaderResourceView(texture, nullptr, &view));
		const D3D11_VIEWPORT viewport = {0, 0, 16, 16, 0, 1};
		ID3D11DeviceContext *context = game.context.Get();
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->OMSetRenderTargets(1, target_view.GetAddressOf(), nullptr);
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(pixel.Get(), nullptr, 0);
		context->PSSetShaderResources(0, 1, view.GetAddressOf());
		context->Draw(3, 0);
		auto pixels = game.read(target.Get(), 4);
		// The Mod's texture is this colour all over, which no picture is:
		for (size_t i = 0; i < pixels.size(); i += 4) {
			if (pixels[i] != 255 || pixels[i + 1] != 0 || pixels[i + 2] != 255)
				return false;
		}
		return true;
	}
};

std::vector<uint8_t> magenta_dds()
{
	uint32_t header[32] = {0x20534444, 124, 0x100f, 4, 4, 16};
	header[7] = 1;
	header[19] = 32;
	header[20] = 0x41;
	header[22] = 32;
	header[23] = 0xff;
	header[24] = 0xff00;
	header[25] = 0xff0000;
	header[26] = 0xff000000;
	header[27] = 0x1000;
	std::vector<uint8_t> file(reinterpret_cast<uint8_t*>(header), reinterpret_cast<uint8_t*>(header + 32));
	for (int i = 0; i < 16; i++)
		file.insert(file.end(), {255, 0, 255, 255});
	return file;
}

std::string mod_ini(const Asset &asset)
{
	char hash[16];
	snprintf(hash, sizeof(hash), "%08x", texture_hash(describe(FULL), asset.mips[0].data(), asset.mips[0].size()));
	return std::string("[ShaderRegexTextures]\nshader_model = ps_5_0\nCheckTextureOverride = ps-t0\n"
		"[TextureOverrideColour]\nhash = ") + hash + "\nmatch_priority = 0\nthis = ResourceColour\n[ResourceColour]\nfilename = colour.dds\n";
}

} // namespace

SCENE_CASE(texture_mips)
{
	const Asset asset(1), other(2);
	game.add_file("Mods/Test/colour.dds", magenta_dds());
	game.start(mod_ini(asset));
	Streaming s(game);
	game.warm_up();

	auto lower = s.create(asset, 256, 99);
	check(!s.modded(lower.Get()), "nothing is known of a small one yet");
	auto middle = s.create(asset, 512, 1, lower.Get());
	auto full = s.create(asset, FULL, 1, middle.Get());
	check(s.modded(full.Get()), "the one the Mod names");
	check(s.modded(middle.Get()) && s.modded(lower.Get()), "what it was made from, once that is known");
	auto lower_again = s.create(asset, 256, 99);
	check(s.modded(lower_again.Get()), "the same data in another texture");

	// Down: all zeros, then filled from the larger one
	auto down = s.create(asset, 256, 0, full.Get());
	check(s.modded(down.Get()), "streamed down");
	auto further = s.create(asset, 128, 0, down.Get());
	check(s.modded(further.Get()), "and further");

	// Until something else is put into it:
	const D3D11_BOX corner = {0, 0, 0, 4, 4, 1};
	game.context->UpdateSubresource(further.Get(), 0, &corner, other.mips[0].data(), 32, 0);
	check(!s.modded(further.Get()), "not when written to in part");

	// Others go the same way and stay what they are, although their zeros have the same hash:
	auto other_full = s.create(other, FULL, 99);
	auto other_down = s.create(other, 256, 0, other_full.Get());
	check(!s.modded(other_full.Get()) && !s.modded(other_down.Get()) && !s.modded(s.create(other, 256, 99).Get()), "another texture is not touched");
	check(!s.modded(s.create(other, 256, 0).Get()), "nor one that is still empty");

	// A whole mip chain at once, and one written after creation:
	const Asset third(1, 1); // the picture of the first, in other data
	check(!s.modded(s.create(third, FULL, 99).Get()), "another encoding is no proof");
	D3D11_TEXTURE2D_DESC desc = describe(128);
	ComPtr<ID3D11Texture2D> written;
	EXPECT_HR(game.device->CreateTexture2D(&desc, nullptr, &written));
	for (UINT m = 0; m < desc.MipLevels; m++)
		game.context->UpdateSubresource(written.Get(), m, nullptr, asset.mips[asset.mips.size() - desc.MipLevels + m].data(), std::max(1u, (128u >> m) / 4) * 16, 0);
	auto all_mips = s.create(asset, FULL, 99);
	check(s.modded(written.Get()), "written after creation, known from the full one's own mips");
	EXPECT_HR(game.device->CreateTexture2D(&desc, nullptr, &written));
	check(!s.modded(written.Get()), "not while it is empty");

	// Written now and then, and what it was is not lost with a hash of zeros:
	const auto file = game.folder / "mira-textures/lod_tex_cache.lodcache";
	for (int i = 0; i < 1500 && !std::filesystem::exists(file); i++)
		game.present();
	Sleep(200);
	std::ifstream saved(file);
	const std::string text((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
	check(text.find("mip=1 exact=1") != std::string::npos && text.find("mip=2 exact=1") != std::string::npos && text.find("mip=3 exact=1") != std::string::npos, "the matches are saved");
	check(!std::filesystem::exists(game.folder / "mira-textures/tex_look.bin"), "and nothing was looked at");
}

SCENE_CASE(texture_realloc)
{
	// Unreal's other way up: an empty texture, the shared mips copied first, and the new ones written after that
	const Asset asset(1), other(2);
	game.add_file("Mods/Test/colour.dds", magenta_dds());
	game.start(mod_ini(asset));
	Streaming s(game);
	game.warm_up();

	auto grow = [&](const Asset &a, UINT size, ID3D11Texture2D *from) {
		const D3D11_TEXTURE2D_DESC desc = describe(size);
		D3D11_TEXTURE2D_DESC other_desc;
		from->GetDesc(&other_desc);
		ComPtr<ID3D11Texture2D> texture;
		EXPECT_HR(game.device->CreateTexture2D(&desc, nullptr, &texture));
		const UINT added = desc.MipLevels - other_desc.MipLevels, first = (UINT)a.mips.size() - desc.MipLevels;
		for (UINT m = added; m < desc.MipLevels; m++)
			game.context->CopySubresourceRegion(texture.Get(), m, 0, 0, 0, from, m - added, nullptr);
		for (UINT m = added; m-- > 0; )
			game.context->UpdateSubresource(texture.Get(), m, nullptr, a.mips[first + m].data(), std::max(1u, (size >> m) / 4) * 16, 0);
		return texture;
	};
	auto lower = s.create(asset, 128, 99), middle = grow(asset, 256, lower.Get()), full = grow(asset, FULL, middle.Get());
	check(s.modded(full.Get()), "the one the Mod names");
	check(s.modded(middle.Get()) && s.modded(lower.Get()), "both it was made from");
	check(s.modded(s.create(asset, 512, 99).Get()), "the size in between, written on the way");

	// What waited for a texture that never got its first mip is not taken for another's at the same address:
	for (int i = 0; i < 32; i++) {
		const D3D11_TEXTURE2D_DESC desc = describe(512);
		ComPtr<ID3D11Texture2D> never;
		EXPECT_HR(game.device->CreateTexture2D(&desc, nullptr, &never));
		game.context->UpdateSubresource(never.Get(), 1, nullptr, other.mips[2].data(), 64 * 16, 0);
		never.Reset();
		auto again = s.create(asset, 512, 99);
	}
	check(!s.modded(s.create(other, 256, 99).Get()), "another texture is not touched");
}

SCENE_CASE(texture_import)
{
	// A match from wwmi-dx12, for a texture whose full size is never loaded:
	const Asset asset(1);
	char line[128];
	snprintf(line, sizeof(line), "%08x = %08x mip=2 exact=1 chain=0\n", texture_hash(describe(FULL), asset.mips[0].data(), asset.mips[0].size()),
			texture_hash(describe(256), asset.mips[2].data(), asset.mips[2].size()));
	const std::string text = line;
	game.add_file("other/lod_tex_cache.lodcache", {text.begin(), text.end()});
	game.add_file("Mods/Test/colour.dds", magenta_dds());
	game.start(mod_ini(asset), "[textures]\nlook = off\nimport = " + (work_folder / "other").string() + "\n");
	Streaming s(game);
	game.warm_up();
	check(s.modded(s.create(asset, 256, 99).Get()), "known from another program's cache");
	check(!s.modded(s.create(asset, 512, 99).Get()), "only what is in it");
}

SCENE_CASE(texture_look)
{
	const Asset asset(1), updated(1, 1), other(2);
	game.add_file("Mods/Test/colour.dds", magenta_dds());
	game.start(mod_ini(asset), "[textures]\n");
	Streaming s(game);
	game.warm_up();
	auto full = s.create(asset, FULL, 99); // seen once, so there is something to compare with
	auto changed = s.create(updated, FULL, 99), smaller = s.create(updated, 512, 99), unrelated = s.create(other, FULL, 99);
	bool known = false;
	for (int i = 0; i < 500 && !known; i++) {
		game.present();
		Sleep(2);
		known = s.modded(changed.Get()) && s.modded(smaller.Get());
	}
	check(known, "the picture in other data and another size");
	check(s.modded(full.Get()) && !s.modded(unrelated.Get()), "and no other");
	check(game.log().find("looks like") != std::string::npos, "the log tells");
}

SCENE_CASE(texture_mips_off)
{
	const Asset asset(1);
	game.add_file("Mods/Test/colour.dds", magenta_dds());
	game.start(mod_ini(asset), "[textures]\nmips = off\n");
	Streaming s(game);
	game.warm_up();
	auto lower = s.create(asset, 256, 99), full = s.create(asset, FULL, 99);
	check(s.modded(full.Get()) && !s.modded(lower.Get()) && !s.modded(s.create(asset, 256, 0, full.Get()).Get()), "off is as it was");
	check(!std::filesystem::exists(game.folder / "mira-textures"), "and leaves no files");
}

// What creating textures costs, the Mod naming none of them. Compare runtimes with it.
SCENE_CASE(texture_cost)
{
	const Asset asset(1), other(2);
	game.add_file("Mods/Test/colour.dds", magenta_dds());
	game.start(mod_ini(asset));
	Streaming s(game);
	game.warm_up();
	std::vector<double> times;
	LARGE_INTEGER frequency, start, end;
	QueryPerformanceFrequency(&frequency);
	for (int i = 0; i < 300; i++) {
		QueryPerformanceCounter(&start);
		auto lower = s.create(other, 256, 99);
		auto full = s.create(other, FULL, 2, lower.Get());
		QueryPerformanceCounter(&end);
		times.push_back((end.QuadPart - start.QuadPart) * 1e6 / frequency.QuadPart);
		if (i % 10 == 0)
			game.present();
	}
	std::sort(times.begin(), times.end());
	printf("  us for a small and a full texture: median %.0f, 10%% %.0f\n", times[times.size() / 2], times[times.size() / 10]);
}
