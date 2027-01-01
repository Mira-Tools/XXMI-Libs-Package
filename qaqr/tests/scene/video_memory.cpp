// A Mod's texture without mips through the whole runtime and the graphics card: it gets them with mips=on, and goes down a
// level on screen when the card is short. What the game draws with it tells.
#include "scene.h"

#include <cmath>
#include <cstdio>

#include "../block_pictures.h"

using namespace scene;

namespace {

constexpr UINT SIDE = 64; // of what is drawn

// A DDS with one level, of blocks of 256 x 256 texels over and over:
std::vector<uint8_t> plain_dds(const pictures::Picture &tile, UINT side)
{
	const std::vector<uint8_t> blocks = pictures::Encode(tile, 7);
	const UINT row = tile.width / 4 * 16;
	uint32_t header[37] = {0x20534444, 124, 0x1007, side, side, 0, 0, 1};
	header[19] = 32;
	header[20] = 4;
	header[21] = 0x30315844;
	header[27] = 0x1000;
	header[32] = DXGI_FORMAT_BC7_UNORM_SRGB;
	header[33] = D3D11_RESOURCE_DIMENSION_TEXTURE2D;
	header[35] = 1;
	std::vector<uint8_t> file(reinterpret_cast<uint8_t*>(header), reinterpret_cast<uint8_t*>(header + 37));
	file.reserve(file.size() + (size_t)side * side);
	for (UINT y = 0; y < side / 4; y++) {
		const uint8_t *from = &blocks[(size_t)(y % (tile.height / 4)) * row];
		for (UINT x = 0; x < side / tile.width; x++)
			file.insert(file.end(), from, from + row);
	}
	return file;
}

struct Seen {
	float width;
	double first, last; // How far the first and the last level are from what they should be at worst, 1 for white
};

struct Drawing {
	Game &game;
	ComPtr<ID3D11VertexShader> vertex;
	ComPtr<ID3D11PixelShader> pixel;
	ComPtr<ID3D11Texture2D> texture, target;
	ComPtr<ID3D11ShaderResourceView> view;
	ComPtr<ID3D11RenderTargetView> target_view;
	pictures::Picture tile;
	std::vector<pictures::Picture> levels;

	Drawing(Game &game, UINT side, const char *settings) : game(game), tile(pictures::Make(pictures::Kind::Cloth, 256, 256))
	{
		static const uint8_t own[16] = {1, 2, 3, 4};
		const D3D11_TEXTURE2D_DESC desc = {4, 4, 1, 1, DXGI_FORMAT_BC7_UNORM_SRGB, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
		const D3D11_SUBRESOURCE_DATA data = {own, 16};
		const std::vector<uint8_t> file = plain_dds(tile, side);
		char hash[16];
		snprintf(hash, sizeof(hash), "%08x", texture_hash(desc, own, sizeof(own)));
		game.add_file("Mods/Test/plain.dds", file);
		const std::string text = settings;
		game.add_file("mira-video.ini", {text.begin(), text.end()});
		game.start(std::string("[ShaderRegexTextures]\nshader_model = ps_5_0\nCheckTextureOverride = ps-t0\n[TextureOverrideColour]\nhash = ") + hash
			+ "\nmatch_priority = 0\nthis = ResourceColour\n[ResourceColour]\nfilename = plain.dds\n");
		EXPECT_HR(game.device->CreateTexture2D(&desc, &data, &texture));
		EXPECT_HR(game.device->CreateShaderResourceView(texture.Get(), nullptr, &view));
		// Texel for texel from the first level, or of the level below where it starts at that, next to the last level there is:
		vertex = game.vertex_shader("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }");
		pixel = game.pixel_shader("Texture2D T : register(t0); SamplerState S : register(s0); float4 main(float4 p : SV_Position) : SV_Target {"
			" uint w, h, n; T.GetDimensions(0, w, h, n); uint2 at = p.xy;"
			" return float4(at.x < 64 ? T.Load(uint3(at, 0)).rgb : T.SampleLevel(S, 0.5, 20).rgb, w); }");
		target = game.target(SIDE * 2, SIDE, DXGI_FORMAT_R32G32B32A32_FLOAT, &target_view);
		const std::vector<uint8_t> blocks = pictures::Encode(tile, 7);
		levels = pictures::Levels(pictures::Decode(blocks.data(), tile.width / 4 * 16, tile.width, tile.height, 7), 9, true);
	}

	void draw()
	{
		const D3D11_VIEWPORT viewport = {0, 0, SIDE * 2, SIDE, 0, 1};
		ID3D11DeviceContext *context = game.context.Get();
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->OMSetRenderTargets(1, target_view.GetAddressOf(), nullptr);
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(pixel.Get(), nullptr, 0);
		context->PSSetShaderResources(0, 1, view.GetAddressOf());
		context->Draw(3, 0);
	}

	Seen look(UINT side)
	{
		draw();
		const auto bytes = game.read(target.Get(), 16);
		const float *pixels = reinterpret_cast<const float*>(bytes.data());
		Seen seen = {pixels[3], 0, 0};
		const UINT level = seen.width < side ? (UINT)std::lround(std::log2(side / seen.width)) : 0;
		for (UINT y = 0; y < SIDE; y++) {
			for (UINT x = 0; x < SIDE * 2; x++) {
				const pictures::Texel &wanted = x < SIDE ? levels[level].at(x, y) : levels.back().at(0, 0);
				double &off = x < SIDE ? seen.first : seen.last;
				for (int c = 0; c < 3; c++)
					off = std::max(off, (double)std::abs(pixels[(y * SIDE * 2 + x) * 4 + c] - pictures::ToLinear(wanted[c])));
			}
		}
		return seen;
	}
};

} // namespace

SCENE_CASE(memory_chain)
{
	Drawing drawing(game, 2048, "[VideoMemory]\nmips = on\n");
	game.warm_up([&] { drawing.draw(); });
	Seen seen = drawing.look(2048);
	check(seen.width == 2048 && seen.first < 0.002, "the Mod's texture is there as it is: width %.0f, off by %.4f", seen.width, seen.first);
	const double before = seen.last;
	int frames = 0;
	for (; frames < 3000 && seen.last > 0.01; frames++) {
		game.present();
		Sleep(5);
		seen = drawing.look(2048);
		check(seen.width == 2048 && seen.first < 0.002, "its first level stays: width %.0f, off by %.4f", seen.width, seen.first);
	}
	printf("  the last level was off by %.3f, and by %.4f after %d frames\n", before, seen.last, frames);
	check(before > 0.02 && seen.last < 0.01, "it has a last level, which is the average of all of it");
}

SCENE_CASE(memory_short)
{
	// A made-up card that is always short. The texture alone takes more than what is left to Mods:
	Drawing drawing(game, 4096, "[VideoMemory]\ncard_limit = 16\n");
	game.warm_up([&] { drawing.draw(); });
	Seen seen = drawing.look(4096);
	check(seen.width == 4096 && seen.first < 0.002, "the Mod's texture is there as it is: width %.0f, off by %.4f", seen.width, seen.first);
	int frames = 0;
	for (; frames < 3000 && seen.width == 4096; frames++) {
		game.present();
		Sleep(5);
		seen = drawing.look(4096);
	}
	printf("  one level down after %d frames, off by %.4f\n", frames, seen.first);
	check(seen.width == 2048 && seen.first < 0.05, "it goes down one level, made from the whole: width %.0f, off by %.4f", seen.width, seen.first);
	// A line of the log comes every 10 seconds at most:
	bool told = false;
	for (int i = 0; i < 3000 && !told; i++) {
		game.present();
		Sleep(5);
		drawing.draw();
		told = i % 100 == 99 && game.log().find("made on the card since the start: 1 smaller") != std::string::npos;
	}
	check(told, "the log tells");
	seen = drawing.look(4096);
	check(seen.width == 2048, "and it goes no further, as the rest is its share: width %.0f", seen.width);
}
