// What the [hide] options leave out, and that nothing else changes with it.
#include "scene.h"

#include <array>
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

namespace {

const char OUTLINE_VERTEX_SHADER[] = R"(
cbuffer Settings : register(b0) { float4 width; }
cbuffer Bones : register(b4) { float4 bones[768]; }
struct In { float4 position : ATTRIBUTE0; float4 normal : ATTRIBUTE2; uint4 indices : ATTRIBUTE3; float4 weights : ATTRIBUTE4; };
struct Out { float4 b : TEXCOORD11_centroid; float4 previous : VELOCITY_PREV_POS; float4 position : SV_Position; };
Out main(In i)
{
	Out o;
	float3x4 m = 0;
	for (int k = 0; k < 4; k++)
		m += i.weights[k] * float3x4(bones[i.indices[k] * 3], bones[i.indices[k] * 3 + 1], bones[i.indices[k] * 3 + 2]);
	float3 world = mul(m, float4(i.position.xyz, 1)), normal = normalize(mul((float3x3)m, i.normal.xyz));
	world += normal * width.x;
	o.position = float4(world.xy, world.z * 0.25 + 0.5, 1);
	o.previous = o.position;
	o.b = float4(normal, 1);
	return o;
}
)";
const char GBUFFER_SHADER[] = R"(
cbuffer Material : register(b0) { float4 m[4]; }
struct In { float4 b : TEXCOORD11_centroid; float4 previous : VELOCITY_PREV_POS; float4 position : SV_Position; bool front : SV_IsFrontFace; };
struct Out { float4 o0 : SV_Target0; float4 o1 : SV_Target1; float4 o2 : SV_Target2; float4 o3 : SV_Target3; float4 o4 : SV_Target4; float4 o5 : SV_Target5; float4 o6 : SV_Target6; };
Out main(In i)
{
	Out o;
	float3 n = i.b.xyz * (i.front ? 1 : -1);
	o.o1 = float4(n.xy, 1, m[1].x);
	o.o2 = m[1];
	o.o3 = float4(m[2].rgb, 0);
	o.o4 = float4(i.previous.xy / i.previous.w - i.position.xy, m[3].xy);
	o.o5 = 0;
	o.o6 = 0;
#ifdef BODY
	o.o0 = float4(0, 0, 1, m[0].x);
	o.o5 = m[3];
#else
	o.o0 = float4(m[0].rgb + float3(1, 0, 0), 0);
#endif
	return o;
}
)";

struct Box {
	std::vector<float> vertices;
	std::vector<uint16_t> indices;
	explicit Box(int open_side) // -1 towards the camera, 1 away from it, 0 for none
	{
		for (int axis = 0; axis < 3; axis++) {
			for (int side = -1; side <= 1; side += 2) {
				if (axis == 2 && side == open_side)
					continue;
				const uint16_t first = (uint16_t)(vertices.size() / 8);
				for (int corner = 0; corner < 4; corner++) {
					float p[3], n[3] = {};
					p[axis] = side * 0.5f;
					p[(axis + 1) % 3] = (corner & 1) - 0.5f;
					p[(axis + 2) % 3] = (corner >> 1) - 0.5f;
					// A rotation in the plane of the screen and a tilt, so that every side shows:
					auto turn = [](float *v) {
						const float a = 0.5f, b = 0.4f, x = v[0] * std::cos(a) - v[1] * std::sin(a), y = v[0] * std::sin(a) + v[1] * std::cos(a);
						const float y2 = y * std::cos(b) - v[2] * std::sin(b), z = y * std::sin(b) + v[2] * std::cos(b);
						v[0] = x; v[1] = y2; v[2] = z;
					};
					n[axis] = (float)side;
					turn(p);
					turn(n);
					vertices.insert(vertices.end(), {p[0], p[1], p[2], 1, n[0], n[1], n[2], 0});
				}
				// Clockwise from outside, on a screen with y up and z into it:
				const uint16_t outwards[] = {0, 1, 2, 2, 1, 3}, turned[] = {0, 2, 1, 1, 2, 3};
				for (uint16_t i : side > 0 ? outwards : turned)
					indices.push_back(first + i);
			}
		}
	}
};

} // namespace

// Draws boxes with their outline, before and after a change of the settings.
static void draw_outlines(Game &game, const std::string &settings, const std::function<void(const std::function<std::array<unsigned, 3>(const Box&, bool)>&, bool)> &look)
{
	game.start("", settings);
	ComPtr<ID3DBlob> code;
	auto shell = game.vertex_shader(OUTLINE_VERTEX_SHADER, &code);
	// The same shell for something without bones, by the types of its input, is not a character's:
	std::string rigid_source = OUTLINE_VERTEX_SHADER;
	rigid_source.replace(rigid_source.find("uint4 indices : ATTRIBUTE3"), 26, "int4 indices : ATTRIBUTE3 ");
	auto rigid = game.vertex_shader(rigid_source.c_str());
	auto outline = game.pixel_shader(GBUFFER_SHADER);
	auto body = game.pixel_shader((std::string("#define BODY\n") + GBUFFER_SHADER).c_str());

	const D3D11_INPUT_ELEMENT_DESC elements[] = {
		{"ATTRIBUTE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0}, {"ATTRIBUTE", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16},
		{"ATTRIBUTE", 3, DXGI_FORMAT_R8G8B8A8_UINT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1}, {"ATTRIBUTE", 4, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 4, D3D11_INPUT_PER_INSTANCE_DATA, 1},
	};
	ComPtr<ID3D11InputLayout> layout;
	EXPECT_HR(game.device->CreateInputLayout(elements, 4, code->GetBufferPointer(), code->GetBufferSize(), &layout));
	const uint32_t skin[] = {0, 255};
	auto skin_buffer = game.buffer(8, D3D11_BIND_VERTEX_BUFFER, skin);
	std::vector<float> identity(256 * 12);
	for (int b = 0; b < 256; b++)
		identity[b * 12] = identity[b * 12 + 5] = identity[b * 12 + 10] = 1;
	auto bones = game.buffer(256 * 48, D3D11_BIND_CONSTANT_BUFFER, identity.data());
	const float widths[2][4] = {{0}, {0.1f}};
	ComPtr<ID3D11Buffer> flat = game.buffer(16, D3D11_BIND_CONSTANT_BUFFER, widths[0]), wide = game.buffer(16, D3D11_BIND_CONSTANT_BUFFER, widths[1]);
	const std::vector<float> none(16);
	auto material = game.buffer(64, D3D11_BIND_CONSTANT_BUFFER, none.data());

	ComPtr<ID3D11RenderTargetView> views[7];
	ComPtr<ID3D11Texture2D> targets[7];
	for (int t = 0; t < 7; t++)
		targets[t] = game.target(256, 256, DXGI_FORMAT_R8G8B8A8_UNORM, &views[t]);
	D3D11_TEXTURE2D_DESC depth_desc = {256, 256, 1, 1, DXGI_FORMAT_D32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL};
	ComPtr<ID3D11Texture2D> depth;
	ComPtr<ID3D11DepthStencilView> depth_view;
	EXPECT_HR(game.device->CreateTexture2D(&depth_desc, nullptr, &depth));
	EXPECT_HR(game.device->CreateDepthStencilView(depth.Get(), nullptr, &depth_view));

	for (bool reversed : {false, true}) {
		// The usual test, and Unreal's, where nearer is larger. The same scene is then seen from its other side:
		D3D11_DEPTH_STENCIL_DESC test = {TRUE, D3D11_DEPTH_WRITE_MASK_ALL, reversed ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL};
		ComPtr<ID3D11DepthStencilState> depth_state;
		EXPECT_HR(game.device->CreateDepthStencilState(&test, &depth_state));
		D3D11_RASTERIZER_DESC raster = {D3D11_FILL_SOLID, D3D11_CULL_BACK, FALSE, 0, 0, 0, TRUE};
		ComPtr<ID3D11RasterizerState> front_faces, back_faces;
		EXPECT_HR(game.device->CreateRasterizerState(&raster, &front_faces));
		raster.CullMode = D3D11_CULL_FRONT;
		EXPECT_HR(game.device->CreateRasterizerState(&raster, &back_faces));

		auto draw = [&](const Box &box, ID3D11VertexShader *shell_shader) {
			auto vertices = game.buffer((UINT)box.vertices.size() * 4, D3D11_BIND_VERTEX_BUFFER, box.vertices.data());
			auto indices = game.buffer((UINT)box.indices.size() * 2, D3D11_BIND_INDEX_BUFFER, box.indices.data());
			ID3D11DeviceContext *context = game.context.Get();
			const float clear[4] = {};
			ID3D11RenderTargetView *rtvs[7];
			for (int t = 0; t < 7; t++) {
				rtvs[t] = views[t].Get();
				context->ClearRenderTargetView(rtvs[t], clear);
			}
			context->ClearDepthStencilView(depth_view.Get(), D3D11_CLEAR_DEPTH, reversed ? 0.0f : 1.0f, 0);
			const D3D11_VIEWPORT viewport = {0, 0, 256, 256, 0, 1};
			context->RSSetViewports(1, &viewport);
			context->OMSetRenderTargets(7, rtvs, depth_view.Get());
			context->OMSetDepthStencilState(depth_state.Get(), 0);
			context->OMSetBlendState(nullptr, nullptr, ~0u);
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			context->IASetInputLayout(layout.Get());
			context->IASetIndexBuffer(indices.Get(), DXGI_FORMAT_R16_UINT, 0);
			ID3D11Buffer *vbs[] = {vertices.Get(), skin_buffer.Get()};
			const UINT strides[] = {32, 8}, offsets[] = {0, 0};
			context->IASetVertexBuffers(0, 2, vbs, strides, offsets);
			context->VSSetConstantBuffers(4, 1, bones.GetAddressOf());
			context->PSSetConstantBuffers(0, 1, material.GetAddressOf());

			context->RSSetState((reversed ? back_faces : front_faces).Get());
			context->VSSetShader(shell.Get(), nullptr, 0);
			context->VSSetConstantBuffers(0, 1, flat.GetAddressOf());
			context->PSSetShader(body.Get(), nullptr, 0);
			context->DrawIndexed((UINT)box.indices.size(), 0, 0);
			auto alone = game.read(targets[0].Get(), 4);

			context->OMSetRenderTargets(7, rtvs, depth_view.Get());
			context->RSSetState((reversed ? front_faces : back_faces).Get());
			context->VSSetShader(shell_shader, nullptr, 0);
			context->VSSetConstantBuffers(0, 1, wide.GetAddressOf());
			context->PSSetShader(outline.Get(), nullptr, 0);
			context->DrawIndexed((UINT)box.indices.size(), 0, 0);

			ComPtr<ID3D11VertexShader> after;
			ComPtr<ID3D11RasterizerState> state_after;
			context->VSGetShader(&after, nullptr, nullptr);
			context->RSGetState(&state_after);
			check(after.Get() == shell_shader && state_after == (reversed ? front_faces : back_faces), "the game's state is back after the draw");

			std::array<unsigned, 3> seen = {}; // the outline beside the body, over the body, and the body
			auto both = game.read(targets[0].Get(), 4);
			for (size_t i = 0; i < both.size(); i += 4) {
				const bool red = both[i] > 128, was_body = alone[i + 2] > 128;
				seen[0] += red && !was_body;
				seen[1] += red && was_body;
				seen[2] += was_body;
			}
			return seen;
		};
		look([&](const Box &box, bool skinned) { return draw(box, skinned ? shell.Get() : rigid.Get()); }, reversed);
	}
}

SCENE_CASE(hide_outlines)
{
	draw_outlines(game, "[hide]\noutlines = on\n[outlines]\nwidth = 300\n", [&](const auto &draw, bool reversed) {
		const auto a = draw(Box(0), true), b = draw(Box(reversed ? 1 : -1), true), c = draw(Box(0), false);
		printf("  %s: closed %u of %u pixels outside the mesh and %u on it, open %u and %u, without bones %u outside\n", reversed ? "greater" : "less", a[0], a[2], a[1], b[0], b[1], c[0]);
		check(!a[0] && !a[1], "a closed mesh shows nothing of its outline");
		// What the camera sees through the missing face is now the back of the others, which the body's draw culls:
		check(b[0] > 500, "an open mesh still has its inside");
		check(c[0] > 500, "what has no bones keeps its outline");
	});
	check(game.log().find("lays them on the mesh now") != std::string::npos, "the log tells");
}

// The same outline at other widths, each set while the game runs.
SCENE_CASE(outline_width)
{
	draw_outlines(game, "[outlines]\nwidth = 50\n", [&](const auto &draw, bool reversed) {
		const Box closed(0);
		const unsigned rigid = draw(closed, false)[0];
		auto at = [&](const std::string &settings) {
			const std::string reply = game.change_settings(settings);
			check(reply.find("\"ok\":true") != std::string::npos && reply.find("\"failed\":[]") != std::string::npos && reply.find("\"reload\":false") != std::string::npos, "read again: %s", reply.c_str());
			check(draw(closed, false)[0] == rigid, "what has no bones keeps its outline");
			return draw(closed, true)[0];
		};
		const unsigned half = at("[outlines]\nwidth = 50.0\n"), full = at("[outlines]\nwidth = 100\n"), twice = at("[outlines]\nwidth = 200\n"), none = at("[hide]\noutlines = on\n");
		const unsigned back = at("[outlines]\nwidth = 50\n");
		printf("  %s: %u pixels at half the width, %u at the game's, %u at twice that, %u hidden\n", reversed ? "greater" : "less", half, full, twice, none);
		check(full == rigid, "at 100 it is the game's own, %u and %u", full, rigid);
		check(half > full * 4 / 10 && half < full * 6 / 10 && back == half, "half the width is half the outline");
		// The faces of the box have normals of their own, so a wider shell leaves gaps at its edges:
		check(twice > full * 17 / 10 && twice < full * 21 / 10, "twice the width is nearly twice the outline, %u and %u", twice, full);
		check(!none, "hiding goes first");
	});
	const std::string log = game.log();
	check(log.find("draws them at 50% now") != std::string::npos && log.find("draws them at 200% now") != std::string::npos, "the log tells");
}

SCENE_CASE(light_characters)
{
	game.start("", "[light]\ncharacters = on\nbrightness = 3\n");
	auto vertex = game.vertex_shader("float4 main(uint i : SV_VertexID) : SV_Position { i %= 3; return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }");
	auto lamp = game.pixel_shader(R"(
cbuffer View : register(b1) { float4 v[8]; }
Texture2D A : register(t0);
Texture2D B : register(t1);
Texture2D C : register(t2);
float4 main(float4 position : SV_Position) : SV_Target0
{
	int3 at = int3(position.xy, 0);
	uint kind = uint(B.Load(at).a * 255 + 0.5) & 15;
	bool character = (kind & 12) == 12;
	uint model = character ? (C.Load(at).x > 0.5 ? 13 : 12) : kind;
	float4 total = 0;
	[branch] if (model == 1)
		total = float4(A.Load(at).rgb, 0.5) * v[1];
	return total;
}
)");
	auto constant = [&](float x, float y, float z, float w) {
		std::vector<float> data;
		for (int i = 0; i < 64; i++)
			data.insert(data.end(), {x, y, z, w});
		const D3D11_TEXTURE2D_DESC desc = {8, 8, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
		const D3D11_SUBRESOURCE_DATA initial = {data.data(), 8 * 16};
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11ShaderResourceView> view;
		EXPECT_HR(game.device->CreateTexture2D(&desc, &initial, &texture));
		EXPECT_HR(game.device->CreateShaderResourceView(texture.Get(), nullptr, &view));
		return view;
	};
	auto albedo = constant(0.2f, 0.4f, 0.6f, 1), character = constant(0, 0, 0, 12 / 255.0f), ordinary = constant(0, 0, 0, 1 / 255.0f), zero = constant(0, 0, 0, 0);
	const std::vector<float> ones(32, 1.0f);
	auto view_constants = game.buffer(128, D3D11_BIND_CONSTANT_BUFFER, ones.data());
	std::vector<uint16_t> twelve = {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2};
	auto indices = game.buffer(24, D3D11_BIND_INDEX_BUFFER, twelve.data());
	ComPtr<ID3D11RenderTargetView> target_view;
	auto target = game.target(8, 8, DXGI_FORMAT_R32G32B32A32_FLOAT, &target_view);
	game.warm_up();

	auto draw = [&](ID3D11ShaderResourceView *kind, UINT count) {
		ID3D11DeviceContext *context = game.context.Get();
		const D3D11_VIEWPORT viewport = {0, 0, 8, 8, 0, 1};
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->IASetIndexBuffer(indices.Get(), DXGI_FORMAT_R16_UINT, 0);
		context->OMSetRenderTargets(1, target_view.GetAddressOf(), nullptr);
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(lamp.Get(), nullptr, 0);
		ID3D11ShaderResourceView *views[] = {albedo.Get(), kind, zero.Get()};
		context->PSSetShaderResources(0, 3, views);
		context->PSSetConstantBuffers(1, 1, view_constants.GetAddressOf());
		context->DrawIndexed(count, 0, 0);
		ComPtr<ID3D11PixelShader> after;
		context->PSGetShader(&after, nullptr, nullptr);
		check(after == lamp, "the game's shader is back after the draw");
		const auto bytes = game.read(target.Get(), 16);
		const float *pixel = reinterpret_cast<const float*>(bytes.data());
		return std::vector<float>(pixel, pixel + 4);
	};
	const auto surface = draw(ordinary.Get(), 12), lit = draw(character.Get(), 12), sun = draw(character.Get(), 6);
	printf("  a surface %.3f %.3f, a character %.3f %.3f, the sun on it %.3f\n", surface[1], surface[3], lit[1], lit[3], sun[1]);
	check(surface == std::vector<float>{0.2f, 0.4f, 0.6f, 0.5f}, "surfaces are lit as before");
	check(std::abs(lit[1] - 0.4f * 3 * 0.3334f) < 1e-4f && lit[3] == 0, "characters are lit, at the brightness set");
	check(sun == std::vector<float>(4, 0.0f), "not by what covers the screen");
	check(game.log().find("light characters too") != std::string::npos, "the log tells");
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
