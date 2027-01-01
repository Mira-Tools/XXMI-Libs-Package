// What the [hide] options leave out, and that nothing else changes with it.
#include "scene.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>

using namespace scene;

namespace {

constexpr UINT WIDTH = 1280, HEIGHT = 720;

const char QUAD_SHADER[] = R"(
cbuffer Quad : register(b0) { float4 rect; float4 tint; }
struct Out {
	float4 a : TEXCOORD10_centroid; float4 b : TEXCOORD11_centroid; float4 color : COLOR0; float2 uv : TEXCOORD0;
	#ifdef MORE
	float4 more : TEXCOORD1;
	#endif
	float4 position : SV_Position;
};
Out main(uint i : SV_VertexID)
{
	Out o = (Out)0;
	float2 corner = float2(i & 1, i >> 1);
	o.position = float4(lerp(rect.xy, rect.zw, corner) / float2(1280, 720) * float2(2, -2) + float2(-1, 1), 0, 1);
	o.color = tint;
	o.uv = corner;
	return o;
}
)";
const char SCENE_SHADER[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(p.x / 1280, p.y / 720, frac(p.x / 16), 1); }";
const char TEXT_SHADER[] = R"(
cbuffer Globals : register(b0) { float4 g[4]; }
cbuffer View : register(b1) { float4 v[8]; }
cbuffer Primitive : register(b2) { float4 p[20]; }
cbuffer Material : register(b3) { float4 m[3]; }
Texture2D Font : register(t0);
Texture2D Noise : register(t1);
SamplerState S0 : register(s0);
SamplerState S1 : register(s1);
struct In {
	float4 a : TEXCOORD10_centroid; float4 b : TEXCOORD11_centroid; float4 color : COLOR0; float2 uv : TEXCOORD0;
	#ifdef MORE
	float4 more : TEXCOORD1;
	#endif
	float4 position : SV_Position; bool front : SV_IsFrontFace;
};
float4 main(In i) : SV_Target0
{
	float edge = Font.Sample(S0, i.uv).r + Noise.Sample(S1, i.uv * v[7].xy).r + g[3].x + p[19].y;
	return float4(i.color.rgb + m[2].x, i.color.a * saturate(edge + 1));
}
)";

struct Interface {
	Game &game;
	ComPtr<ID3D11VertexShader> quad, quad_more;
	ComPtr<ID3D11PixelShader> scene, text, text_more;
	ComPtr<ID3D11Buffer> constants, zeros;
	ComPtr<ID3D11BlendState> blended;

	explicit Interface(Game &game) : game(game)
	{
		quad = game.vertex_shader(QUAD_SHADER);
		quad_more = game.vertex_shader((std::string("#define MORE\n") + QUAD_SHADER).c_str());
		scene = game.pixel_shader(SCENE_SHADER);
		text = game.pixel_shader(TEXT_SHADER);
		// The same picture from a shader that is not the interface's text:
		text_more = game.pixel_shader((std::string("#define MORE\n") + TEXT_SHADER).c_str());
		constants = game.buffer(32, D3D11_BIND_CONSTANT_BUFFER, nullptr, true);
		const std::vector<float> none(20 * 4);
		zeros = game.buffer(20 * 16, D3D11_BIND_CONSTANT_BUFFER, none.data());

		D3D11_BLEND_DESC desc = {};
		desc.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
		EXPECT_HR(game.device->CreateBlendState(&desc, &blended));
	}

	void draw_quad(float x0, float y0, float x1, float y1, float r, float g, float b, float a)
	{
		const float data[] = {x0, y0, x1, y1, r, g, b, a};
		game.fill(constants.Get(), data, sizeof(data));
		game.context->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
		game.context->Draw(4, 0);
	}

	void draw(bool other_shader, ID3D11RenderTargetView *target = nullptr)
	{
		ID3D11DeviceContext *context = game.context.Get();
		const D3D11_VIEWPORT viewport = {0, 0, (float)WIDTH, (float)HEIGHT, 0, 1};
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		context->OMSetRenderTargets(1, target ? &target : game.back_buffer_view.GetAddressOf(), nullptr);

		context->OMSetBlendState(nullptr, nullptr, ~0u);
		context->VSSetShader(quad.Get(), nullptr, 0);
		context->PSSetShader(scene.Get(), nullptr, 0);
		draw_quad(0, 0, WIDTH, HEIGHT, 0, 0, 0, 0);

		ID3D11Buffer *cbs[] = {zeros.Get(), zeros.Get(), zeros.Get(), zeros.Get()};
		context->OMSetBlendState(blended.Get(), nullptr, ~0u);
		context->VSSetShader(other_shader ? quad_more.Get() : quad.Get(), nullptr, 0);
		context->PSSetShader(other_shader ? text_more.Get() : text.Get(), nullptr, 0);
		context->PSSetConstantBuffers(0, 4, cbs);
		draw_quad(1000, 690, 1270, 718, 1, 1, 1, 1);           // the number, and other white text that begins outside its box
		draw_quad(1150, 706, 1260, 716, 0, 0, 0, 1);           // its shadow
		draw_quad(1150, 706, 1260, 716, 0.5f, 0.2f, 0.1f, 1);  // something coloured there
		draw_quad(300, 300, 500, 340, 1, 1, 1, 1);             // text in the middle
		draw_quad(10, 660, 380, 700, 0.9098f, 0.9098f, 0.9098f, 1); // coordinates
		draw_quad(10, 710, 200, 718, 1, 1, 1, 1);              // the time
	}
};

} // namespace

SCENE_CASE(hide_uid)
{
	game.start("", "[hide]\nuid = on\n", WIDTH, HEIGHT);
	Interface interface_(game);
	game.warm_up([&] { interface_.draw(false); });

	interface_.draw(true);
	auto plain = game.read(game.back_buffer.Get(), 4);
	interface_.draw(false);
	auto cut = game.read(game.back_buffer.Get(), 4);
	const float clear[4] = {};
	ComPtr<ID3D11RenderTargetView> view;
	auto scene_only = game.target(WIDTH, HEIGHT, DXGI_FORMAT_R8G8B8A8_UNORM, &view);
	game.context->ClearRenderTargetView(view.Get(), clear);

	auto pixel = [](const std::vector<uint8_t> &p, UINT x, UINT y) { return *reinterpret_cast<const uint32_t*>(&p[(y * WIDTH + x) * 4]); };
	unsigned outside = 0, number = 0, time = 0, coordinates = 0;
	const float ui = (float)WIDTH / 1920;
	for (UINT y = 0; y < HEIGHT; y++) {
		for (UINT x = 0; x < WIDTH; x++) {
			if (pixel(plain, x, y) == pixel(cut, x, y))
				continue;
			// The boxes of UidCuts, and those of a 64:27 cutscene's picture in the middle of the screen:
			const bool right = x + 1 >= WIDTH - 270.72f * ui, left = x < 672 * ui;
			if (right && y + 1 >= HEIGHT - 22.68f * ui)
				number++;
			else if (left && y + 1 >= HEIGHT - 23.76f * ui)
				time++;
			else if (left && y + 1 >= HEIGHT - 108 * ui)
				coordinates++;
			else
				outside++;
		}
	}
	printf("  pixels changed: number %u, time %u, coordinates %u, elsewhere %u\n", number, time, coordinates, outside);
	check(number > 1000 && time > 1000 && coordinates > 10000, "the three are gone");
	check(!outside, "nothing else is");
	check(pixel(cut, 1200, 710) == pixel(plain, 1200, 710), "something coloured in the number's place stays");
	const uint8_t *background = &cut[(713 * WIDTH + 1268) * 4];
	check(std::abs(background[0] / 255.0f - 1268.5f / WIDTH) < 0.01f && std::abs(background[1] / 255.0f - 713.5f / HEIGHT) < 0.01f, "the scene shows in the number's place");
	check(game.log().find("the interface's text is cut for 1280x720") != std::string::npos, "the log tells");
}

SCENE_CASE(hide_interface)
{
	game.start("", "[hide]\nhud = on\n", WIDTH, HEIGHT);
	Interface interface_(game);
	game.warm_up([&] { interface_.draw(false); });
	interface_.draw(false);
	auto hidden = game.read(game.back_buffer.Get(), 4);

	unsigned wrong = 0;
	for (UINT y = 0; y < HEIGHT; y++) {
		for (UINT x = 0; x < WIDTH; x++) {
			const uint8_t *p = &hidden[(y * WIDTH + x) * 4];
			wrong += std::abs(p[0] / 255.0f - (x + 0.5f) / WIDTH) > 0.01f || std::abs(p[1] / 255.0f - (y + 0.5f) / HEIGHT) > 0.01f;
		}
	}
	check(!wrong, "only the scene is left, %u other pixels", wrong);

	// Blending in the scene's own targets is the scene's:
	ComPtr<ID3D11RenderTargetView> view;
	auto target = game.target(WIDTH, HEIGHT, DXGI_FORMAT_R8G8B8A8_UNORM, &view);
	interface_.draw(false, view.Get());
	auto elsewhere = game.read(target.Get(), 4);
	const uint8_t *white = &elsewhere[(320 * WIDTH + 400) * 4];
	check(white[2] > 200 && white[0] > 200, "blended draws to other targets stay");
}

// The same frames under two runtimes have to be the same to the last bit, see run.ps1.
SCENE_CASE(picture)
{
	game.start("", "", WIDTH, HEIGHT);
	Interface interface_(game);
	game.warm_up([&] { interface_.draw(false); });
	interface_.draw(false);
	const auto pixels = game.read(game.back_buffer.Get(), 4);
	std::ofstream(game.folder / "picture.raw", std::ios::binary).write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
}
