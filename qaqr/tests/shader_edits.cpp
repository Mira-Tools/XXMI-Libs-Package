// Recognising and changing the game's shaders, on shaders written after what is known of them and compiled as the game's
// are. What the changed ones draw is looked at on the software device.
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include "../../DirectX11/Mira/Dxbc.cpp"
#include "../../DirectX11/Mira/DxbcFlow.cpp"
#include "../../DirectX11/Mira/FadeShader.cpp"
#include "../../DirectX11/Mira/LampShader.cpp"
#include "../../DirectX11/Mira/OutlineShader.cpp"
#include "../../DirectX11/Mira/UidShader.cpp"

#pragma comment(lib, "d3dcompiler.lib")

using namespace Mira;
using Microsoft::WRL::ComPtr;

static int failures;

static void check(bool ok, const std::string &what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

static ComPtr<ID3D11Device> device;
static ComPtr<ID3D11DeviceContext> context;

static ComPtr<ID3DBlob> compile(const std::string &source, const char *target, bool strip = true)
{
	ComPtr<ID3DBlob> code, errors, stripped;
	if (FAILED(D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
		std::cout << (errors ? (const char*)errors->GetBufferPointer() : "cannot compile") << "\n";
		exit(1);
	}
	// As the game's shaders are shipped: without names of anything but inputs and outputs
	if (strip && SUCCEEDED(D3DStripShader(code->GetBufferPointer(), code->GetBufferSize(), D3DCOMPILER_STRIP_REFLECTION_DATA | D3DCOMPILER_STRIP_DEBUG_INFO, &stripped)))
		return stripped;
	return code;
}

static Dxbc load(const ComPtr<ID3DBlob> &code)
{
	Dxbc shader;
	check(shader.Load(code->GetBufferPointer(), code->GetBufferSize()), "a compiled shader can be read");
	return shader;
}

static Dxbc load_bytes(const std::vector<uint8_t> &code)
{
	Dxbc shader;
	check(shader.Load(code.data(), code.size()), "a changed shader can be read");
	return shader;
}

static std::string disassemble(const std::vector<uint8_t> &code)
{
	ComPtr<ID3DBlob> text;
	if (FAILED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)))
		return "cannot be disassembled";
	return (const char*)text->GetBufferPointer();
}

template <typename T>
static ComPtr<ID3D11Buffer> buffer(const std::vector<T> &data, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT access = 0)
{
	D3D11_BUFFER_DESC desc = {(UINT)(data.size() * sizeof(T)), usage, bind, access};
	D3D11_SUBRESOURCE_DATA initial = {data.data()};
	ComPtr<ID3D11Buffer> out;
	device->CreateBuffer(&desc, usage == D3D11_USAGE_STAGING ? nullptr : &initial, &out);
	return out;
}

// ------------------------------------------------------- Text -------------------------------------------------------

static std::string text_shader(const std::string &extra_input = "", const std::string &material_rows = "3", const std::string &body = "")
{
	return R"(
cbuffer Globals : register(b0) { float4 g[4]; }
cbuffer View : register(b1) { float4 v[300]; }
cbuffer Primitive : register(b2) { float4 p[20]; }
cbuffer Material : register(b3) { float4 m[)" + material_rows + R"(]; }
Texture2D Font : register(t0);
Texture2D Noise : register(t1);
SamplerState S0 : register(s0);
SamplerState S1 : register(s1);
struct In {
	float4 a : TEXCOORD10_centroid;
	float4 b : TEXCOORD11_centroid;
	float4 color : COLOR0;
	float2 uv : TEXCOORD0;
	)" + extra_input + R"(
	float4 position : SV_Position;
	bool front : SV_IsFrontFace;
};
float4 main(In i) : SV_Target0
{
	)" + body + R"(
	float edge = Font.Sample(S0, i.uv).r + Noise.Sample(S1, i.uv * v[299].xy).r + g[3].x + p[19].y;
	return float4(i.color.rgb * m[)" + material_rows + R"(-1].x, i.color.a * saturate(edge * 1000 + 1));
}
)";
}

static void test_text()
{
	const std::string interface_text = text_shader();
	check(IsTextShader(load(compile(interface_text, "ps_5_0"))), "the interface's text");
	check(IsTextShader(load(compile(text_shader("", "3", "clip(i.position.x);"), "ps_5_0"))), "text that uses its position");
	check(!IsTextShader(load(compile(text_shader("", "4"), "ps_5_0"))), "another material");
	check(!IsTextShader(load(compile(text_shader("float4 more : TEXCOORD1;"), "ps_5_0"))), "another vertex layout");
	check(!IsTextShader(load(compile("float4 main(float4 p : SV_Position, float4 c : COLOR0, float2 u : TEXCOORD0) : SV_Target { return c; }", "ps_5_0"))), "a plain colour");
	check(!IsTextShader(load(compile("float4 main(float4 p : POSITION) : SV_Position { return p; }", "vs_5_0"))), "a vertex shader");

	// Two boxes, one of which only takes white:
	constexpr UINT SIZE = 64;
	const std::vector<TextCut> cuts = {
		{40, 50, 64, 64, {0.99f, 0.99f, 0.99f}, {3.4e38f, 3.4e38f, 3.4e38f}},
		{0, 0, 10, 5, {0, 0, 0}, {0, 0, 0}},
	};
	const char *variants[] = {"", "clip(i.position.y + 1);", "if (i.position.x > 1e6) return 0;"};
	for (const char *variant : variants) {
		ComPtr<ID3DBlob> code = compile(text_shader("", "3", variant), "ps_5_0");
		std::string why;
		std::vector<uint8_t> cut = CutText(load(code), cuts, &why);
		check(!cut.empty(), "text can be cut: " + why);

		ComPtr<ID3D11PixelShader> original, changed;
		device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &original);
		HRESULT hr = device->CreatePixelShader(cut.data(), cut.size(), nullptr, &changed);
		check(SUCCEEDED(hr), "the runtime accepts it");
		Dxbc again;
		check(again.Load(cut.data(), cut.size()) && IsTextShader(again), "it is still that shader");
		if (FAILED(hr)) {
			std::cout << disassemble(cut);
			return;
		}

		ComPtr<ID3DBlob> vertex_code = compile(R"(
cbuffer C : register(b0) { float4 tint; }
struct Out { float4 a : TEXCOORD10_centroid; float4 b : TEXCOORD11_centroid; float4 color : COLOR0; float2 uv : TEXCOORD0; float4 position : SV_Position; };
Out main(uint i : SV_VertexID) { Out o = (Out)0; o.position = float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); o.color = tint; return o; })", "vs_5_0");
		ComPtr<ID3D11VertexShader> vertex;
		device->CreateVertexShader(vertex_code->GetBufferPointer(), vertex_code->GetBufferSize(), nullptr, &vertex);

		D3D11_TEXTURE2D_DESC desc = {SIZE, SIZE, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
		ComPtr<ID3D11Texture2D> target, staging;
		ComPtr<ID3D11RenderTargetView> view;
		device->CreateTexture2D(&desc, nullptr, &target);
		device->CreateRenderTargetView(target.Get(), nullptr, &view);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		device->CreateTexture2D(&desc, nullptr, &staging);

		std::vector<float> constants(300 * 4, 1.0f);
		auto cb = buffer(constants, D3D11_BIND_CONSTANT_BUFFER);
		ID3D11Buffer *cbs[] = {cb.Get(), cb.Get(), cb.Get(), cb.Get()};
		context->PSSetConstantBuffers(0, 4, cbs);
		const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1};
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vertex.Get(), nullptr, 0);

		for (float tint : {1.0f, 0.5f, 0.0f, 1.5f}) {
			auto tint_buffer = buffer(std::vector<float>(4, tint), D3D11_BIND_CONSTANT_BUFFER);
			context->VSSetConstantBuffers(0, 1, tint_buffer.GetAddressOf());
			std::vector<float> pictures[2];
			for (int changed_one = 0; changed_one < 2; changed_one++) {
				const float clear[4] = {-1, -1, -1, -1};
				context->ClearRenderTargetView(view.Get(), clear);
				context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
				context->PSSetShader(changed_one ? changed.Get() : original.Get(), nullptr, 0);
				context->Draw(3, 0);
				context->CopyResource(staging.Get(), target.Get());
				D3D11_MAPPED_SUBRESOURCE mapped;
				context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
				for (UINT y = 0; y < SIZE; y++) {
					const float *row = (const float*)((const uint8_t*)mapped.pData + y * mapped.RowPitch);
					pictures[changed_one].insert(pictures[changed_one].end(), row, row + SIZE * 4);
				}
				context->Unmap(staging.Get(), 0);
			}
			unsigned wrong = 0;
			for (UINT y = 0; y < SIZE; y++) {
				for (UINT x = 0; x < SIZE; x++) {
					const bool gone = (x >= 40 && y >= 50 && tint >= 0.99f) || (x < 10 && y < 5 && tint == 0);
					for (int c = 0; c < 4; c++) {
						const size_t at = (y * SIZE + x) * 4 + c;
						wrong += pictures[1][at] != (gone ? -1.0f : pictures[0][at]) || pictures[0][at] == -1.0f;
					}
				}
			}
			check(!wrong, "cut text differs only where it was cut, tint " + std::to_string(tint) + ", wrong " + std::to_string(wrong));
		}
	}
	check(UidCuts(1920, 1080).size() == 8 && UidCuts(3440, 1440).size() == 6, "letterboxed cutscenes have places of their own");
	const TextCut corner = UidCuts(3840, 2160)[0];
	check(corner.x1 == 3840 && corner.y1 == 2160 && std::abs(corner.x0 - (3840 - 541.44f)) < 0.01f, "places scale with the screen");
}

// ------------------------------------------------------ Outline ------------------------------------------------------

static std::string outline_pixel_shader(const std::string &targets)
{
	return R"(
cbuffer View : register(b0) { float4 v[200]; }
Texture2D T : register(t0);
SamplerState S : register(s0);
struct In { float4 a : TEXCOORD10_centroid; float4 b : TEXCOORD11_centroid; float2 uv : TEXCOORD0; float4 previous : VELOCITY_PREV_POS; float4 position : SV_Position; bool front : SV_IsFrontFace; };
struct Out { float4 o0 : SV_Target0; float4 o1 : SV_Target1; float4 o2 : SV_Target2; float4 o3 : SV_Target3; float4 o4 : SV_Target4; float4 o5 : SV_Target5; float4 o6 : SV_Target6; };
Out main(In i)
{
	Out o;
	float4 t = T.Sample(S, i.uv);
	float3 n = normalize(i.b.xyz) * (i.front ? 1 : -1);
	o.o0 = float4(t.rgb * v[0].rgb, 0);
	o.o1 = float4(n.xy * 0.5 + 0.5, 1, v[1].x);
	o.o2 = float4(t.a, v[2].x, v[3].y, i.uv.x);
	o.o3 = float4(t.rgb * v[4].y, 0);
	o.o4 = float4(i.previous.xy / i.previous.w - i.position.xy, v[5].xy);
	o.o5 = 0;
	o.o6 = 0;
	)" + targets + R"(
	return o;
}
)";
}

static const char OUTLINE_VERTEX_SHADER[] = R"(
cbuffer View : register(b0) { row_major float4x4 view_projection; row_major float4x4 previous_view_projection; float4 camera; float4 settings; }
cbuffer Primitive : register(b1) { row_major float4x4 local_to_world; row_major float4x4 previous_local_to_world; }
cbuffer Previous : register(b3) { float4 previous_bones[96]; }
cbuffer Bones : register(b4) { float4 bones[96]; }
struct In {
	float4 position : ATTRIBUTE0;
	float3 tangent : ATTRIBUTE1;
	float4 normal : ATTRIBUTE2;
	uint4 indices : ATTRIBUTE3;
	float4 weights : ATTRIBUTE4;
	float2 uv : ATTRIBUTE5;
	float4 color : ATTRIBUTE13;
};
struct Out { float4 a : TEXCOORD10_centroid; float4 b : TEXCOORD11_centroid; float2 uv : TEXCOORD0; float4 previous : VELOCITY_PREV_POS; float4 position : SV_Position; };
float3x4 blend(float4 rows[96], uint4 i, float4 w)
{
	float3x4 m = 0;
	for (int k = 0; k < 4; k++)
		m += w[k] * float3x4(rows[i[k] * 3], rows[i[k] * 3 + 1], rows[i[k] * 3 + 2]);
	return m;
}
Out main(In i)
{
	Out o;
	float3x4 m = blend(bones, i.indices, i.weights), p = blend(previous_bones, i.indices, i.weights);
	float3 local = mul(m, float4(i.position.xyz, 1)), previous_local = mul(p, float4(i.position.xyz, 1));
	float3 normal = normalize(mul((float3x3)local_to_world, mul((float3x3)m, i.normal.xyz * 2 - 1)));
	float3 tangent = normalize(mul((float3x3)m, i.tangent * 2 - 1));
	float3 world = mul(float4(local, 1), local_to_world).xyz;
	float3 previous_world = mul(float4(previous_local, 1), previous_local_to_world).xyz;
	float width = settings.x * i.color.a * clamp(length(world - camera.xyz) * settings.y, settings.z, settings.w);
#ifdef SCALE
	width *= SCALE;
#endif
	#ifdef TWO_STEPS
	world += normal * width * 0.5;
	world += normal * width * 0.5;
	#elif defined(ADDED)
	// An addition of its own, and with the push in front:
	precise float3 push = normal * width;
	precise float3 pushed = -push.zxy * -1 + world.zxy;
	world = pushed.yzx;
	#else
	world += normal * width;
	#endif
	previous_world += normal * width;
	o.position = mul(float4(world, 1), view_projection);
	o.previous = mul(float4(previous_world, 1), previous_view_projection);
	o.a = float4(tangent, 0);
	o.b = float4(normal, i.normal.w);
	o.uv = i.uv;
	return o;
}
)";

// The positions a vertex shader gives some vertices, now and in the frame before:
static std::vector<float> run_vertex_shader(const void *code, size_t size)
{
	constexpr UINT VERTICES = 60;
	ComPtr<ID3D11VertexShader> shader;
	ComPtr<ID3D11GeometryShader> stream;
	const D3D11_SO_DECLARATION_ENTRY entries[] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "VELOCITY_PREV_POS", 0, 0, 4, 0}, {0, "TEXCOORD", 11, 0, 4, 0}};
	const UINT stride = 48;
	if (FAILED(device->CreateVertexShader(code, size, nullptr, &shader))
			|| FAILED(device->CreateGeometryShaderWithStreamOutput(code, size, entries, 3, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &stream)))
		return {};

	struct Vertex { float position[4], tangent[3], normal[4]; uint32_t indices[4]; float weights[4], uv[2], color[4]; };
	std::vector<Vertex> vertices(VERTICES);
	for (UINT i = 0; i < VERTICES; i++) {
		auto wave = [&](float k) { return std::sin(i * k + k); };
		vertices[i] = {{wave(1.3f) * 30, wave(0.7f) * 60, wave(2.1f) * 90, 1}, {wave(0.2f), 0.4f, 0.9f}, {wave(0.9f) * 0.5f + 0.5f, 0.8f, wave(0.4f) * 0.5f + 0.5f, 1},
			{i % 4, (i + 1) % 8, 2, 3}, {0.5f, 0.3f, 0.2f, 0}, {0, 0}, {1, 1, 1, 0.75f}};
	}
	std::vector<float> view(40), primitive(32), rows(96 * 4);
	for (size_t i = 0; i < rows.size(); i++)
		rows[i] = std::sin(i * 0.37f) * (i % 4 == 3 ? 20 : 1);
	for (int i = 0; i < 16; i++) {
		view[i] = std::cos(i * 1.1f) + (i % 5 == 0);
		view[16 + i] = view[i] * 1.01f;
		primitive[i] = primitive[16 + i] = i % 5 == 0 ? 1.0f : i >= 12 ? i * 7.0f : 0.1f;
	}
	const float rest[] = {100, 200, 300, 0, /* width */ 2.5f, 0.01f, 0.2f, 4};
	std::copy(std::begin(rest), std::end(rest), view.begin() + 32);

	const D3D11_INPUT_ELEMENT_DESC elements[] = {
		{"ATTRIBUTE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0}, {"ATTRIBUTE", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 16}, {"ATTRIBUTE", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 28},
		{"ATTRIBUTE", 3, DXGI_FORMAT_R32G32B32A32_UINT, 0, 44}, {"ATTRIBUTE", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 60}, {"ATTRIBUTE", 5, DXGI_FORMAT_R32G32_FLOAT, 0, 76},
		{"ATTRIBUTE", 13, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 84},
	};
	ComPtr<ID3D11InputLayout> layout;
	device->CreateInputLayout(elements, ARRAYSIZE(elements), code, size, &layout);
	auto vertex_buffer = buffer(vertices, D3D11_BIND_VERTEX_BUFFER);
	auto out = buffer(std::vector<float>(VERTICES * stride / 4), D3D11_BIND_STREAM_OUTPUT);
	auto staging = buffer(std::vector<float>(VERTICES * stride / 4), 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
	auto view_buffer = buffer(view, D3D11_BIND_CONSTANT_BUFFER), primitive_buffer = buffer(primitive, D3D11_BIND_CONSTANT_BUFFER), bones = buffer(rows, D3D11_BIND_CONSTANT_BUFFER);
	ID3D11Buffer *cbs[] = {view_buffer.Get(), primitive_buffer.Get(), nullptr, bones.Get(), bones.Get()};
	const UINT vertex_stride = sizeof(Vertex), zero = 0;

	context->ClearState();
	context->IASetInputLayout(layout.Get());
	context->IASetVertexBuffers(0, 1, vertex_buffer.GetAddressOf(), &vertex_stride, &zero);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
	context->VSSetShader(shader.Get(), nullptr, 0);
	context->VSSetConstantBuffers(0, 5, cbs);
	context->GSSetShader(stream.Get(), nullptr, 0);
	context->SOSetTargets(1, out.GetAddressOf(), &zero);
	context->Draw(VERTICES, 0);
	context->ClearState();
	context->CopyResource(staging.Get(), out.Get());

	D3D11_MAPPED_SUBRESOURCE mapped;
	context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
	std::vector<float> result((const float*)mapped.pData, (const float*)mapped.pData + VERTICES * stride / 4);
	context->Unmap(staging.Get(), 0);
	return result;
}

static float largest_difference(const std::vector<float> &a, const std::vector<float> &b)
{
	float largest = a.empty() || a.size() != b.size() ? INFINITY : 0;
	for (size_t i = 0; i < std::min(a.size(), b.size()); i++)
		largest = std::max(largest, std::abs(a[i] - b[i]) / std::max(1.0f, std::abs(b[i])));
	return largest;
}

static void test_outline()
{
	auto outline = [](const std::string &targets) { return IsOutlinePixelShader(load(compile(outline_pixel_shader(targets), "ps_5_0"))); };
	check(outline(""), "the outline's pixel shader");
	check(outline("o.o0.rgb = pow(o.o0.rgb, 2.2) * (t.a > v[7].x ? v[8].rgb : v[9].rgb);"), "another material's outline");
	check(outline("if (v[9].x > 0) { o.o0.rgb *= v[10].rgb; o.o2.x = t.g; }"), "an outline with a branch");
	check(!outline("o.o5.x = t.r;"), "a character has custom data");
	check(!outline("o.o0.w = v[1].x;"), "a character has occlusion");
	check(!outline("o.o1.z = 0.5;"), "another constant");
	check(!outline("o.o2.y = 0;"), "a constant more");
	check(!IsOutlinePixelShader(load(compile("float4 main(float4 p : SV_Position) : SV_Target { return 0; }", "ps_5_0"))), "one target");

	// What is asked for is what the same source gives with its width multiplied, in this frame and in the one before:
	const auto scaled_source = [](float width) { return "#define SCALE " + std::to_string(width) + "\n" + OUTLINE_VERTEX_SHADER; };
	for (std::string kind : {"", "#define TWO_STEPS\n", "#define ADDED\n"}) {
		ComPtr<ID3DBlob> code = compile(kind + OUTLINE_VERTEX_SHADER, "vs_5_0");
		const Dxbc shader = load(code);
		check(IsSkinnedVertexShader(shader), "a skinned vertex shader");
		const auto before = run_vertex_shader(code->GetBufferPointer(), code->GetBufferSize());
		for (float width : {0.0f, 0.25f, 0.6f, 1.0f, 1.5f, 3.0f}) {
			const std::string name = kind + std::to_string(width) + ": ";
			ComPtr<ID3DBlob> wanted_code = compile(scaled_source(width), "vs_5_0");
			std::string why;
			const std::vector<uint8_t> changed = ScaleOutline(shader, width, &why);
			check(!changed.empty(), name + "the push is found: " + why);
			if (changed.empty())
				continue;
			const auto after = run_vertex_shader(changed.data(), changed.size());
			const auto wanted = run_vertex_shader(wanted_code->GetBufferPointer(), wanted_code->GetBufferSize());
			check(!after.empty(), name + "the runtime accepts it");
			check(!before.empty() && (largest_difference(before, wanted) > 0.01f || width == 1), name + "the game draws it at another width");
			check(largest_difference(after, wanted) < 1e-5f, name + "off by " + std::to_string(largest_difference(after, wanted)));
			check(load_bytes(changed).Temps() == shader.Temps() + (width ? 1 : 0), name + "one register more at most");
		}
	}

	std::string why;
	for (float width : {0.0f, 2.0f}) {
		why.clear();
		check(ScaleOutline(load(compile(scaled_source(0), "vs_5_0")), width, &why).empty() && !why.empty(), "nothing to change");
		check(ScaleOutline(load(compile("float4 main(float4 p : ATTRIBUTE0) : SV_Position { return p; }", "vs_5_0")), width, &why).empty(), "no normal");
	}
	// What is pushed along is itself moved by the normal. Scaling both would be too much:
	const char NESTED[] = R"(
cbuffer B : register(b0) { float4 v[4]; }
float4 main(float4 p : ATTRIBUTE0, float4 n : ATTRIBUTE2, out float4 previous : VELOCITY_PREV_POS) : SV_Position
{
	precise float3 inner = p.yzx * v[2].xyz + n.xyz;
	precise float3 outer = p.xyz + inner * v[1].xyz;
	previous = float4(inner, 1);
	return float4(outer, 1);
}
)";
	check(ScaleOutline(load(compile(NESTED, "vs_5_0")), 2, &why).empty() && why.find("twice") != std::string::npos, "a push within a push: " + why);
}

// -------------------------------------------------------- Lamps --------------------------------------------------------

static std::string lamp_shader(bool list, const std::string &character = "(kind & 12) == 12", const std::string &kinds = "c.x > 0.5 ? 13 : 12")
{
	return std::string(list ? "#define LIST\n" : "") + R"(
cbuffer View : register(b1) { float4 v[200]; }
cbuffer Light : register(b2) { float4 light[8]; }
Texture2D A : register(t0);
Texture2D B : register(t1);
Texture2D C : register(t2);
Texture2D D : register(t3);
#ifdef LIST
Buffer<float4> lights : register(t4);
#endif
float4 main(float4 position : SV_Position) : SV_Target0
{
	int3 at = int3(position.xy, 0);
	float3 n = normalize(A.Load(at).xyz * 2 - 1);
	float4 b = B.Load(at), c = C.Load(at), albedo = D.Load(at);
	uint kind = uint(b.a * 255 + 0.5) & 15;
	bool character = )" + character + R"(;
	uint model = character ? ()" + kinds + R"() : kind;
	float4 total = 0;
#ifdef LIST
	[loop] for (uint i = 0; i < (uint)light[0].x; i++) {
		float4 l = lights[i];
#else
	{
		float4 l = light[1];
#endif
		float3 to = l.xyz - float3(position.xy, 0);
		float falloff = l.w / (1 + dot(to, to));
		[branch] if (model == 1)
			total += float4(albedo.rgb * saturate(dot(n, normalize(to))) * falloff, falloff);
		else if (model == 5)
			total += float4(albedo.rgb * falloff, 0);
	}
	return total * v[199].x;
}
)";
}

static void test_lamps()
{
	auto find = [](const std::string &source) { return FindLamp(load(compile(source, "ps_5_0"))).kind; };
	check(find(lamp_shader(false)) == LampShader::ONE, "a single light");
	check(find(lamp_shader(true)) == LampShader::MANY, "a list of lights");
	check(find(lamp_shader(false, "(kind & 8) == 8")) == LampShader::NONE, "another question");
	check(find(lamp_shader(false, "(kind & 12) == 12", "c.x > 0.5 ? 14 : 13")) == LampShader::NONE, "other answers");
	check(find(text_shader()) == LampShader::NONE, "no lamp at all");

	constexpr UINT SIZE = 16;
	auto texture = [&](auto value) {
		std::vector<float> data;
		for (UINT i = 0; i < SIZE * SIZE; i++) {
			for (float f : value(i))
				data.push_back(f);
		}
		D3D11_TEXTURE2D_DESC desc = {SIZE, SIZE, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
		D3D11_SUBRESOURCE_DATA initial = {data.data(), SIZE * 16};
		ComPtr<ID3D11Texture2D> t;
		ComPtr<ID3D11ShaderResourceView> view;
		device->CreateTexture2D(&desc, &initial, &t);
		device->CreateShaderResourceView(t.Get(), nullptr, &view);
		return view;
	};
	// Rows of surfaces: ordinary, a character of either kind, one that lights itself, and an unknown one
	auto kind_at = [](UINT i) { constexpr uint32_t kinds[] = {1, 12, 15, 5}; return kinds[i / SIZE % 4]; };
	using Four = std::array<float, 4>;
	ComPtr<ID3D11ShaderResourceView> views[] = {
		texture([](UINT i) { return Four{0.5f, 0.6f, 0.9f, 0}; }), texture([&](UINT i) { return Four{0, 0, 0, kind_at(i) / 255.0f}; }),
		texture([](UINT i) { return Four{i % 2 ? 1.0f : 0.0f, 0, 0, 0}; }), texture([](UINT i) { return Four{0.2f + i % SIZE * 0.05f, 0.5f, 0.7f, 1}; }),
	};
	const std::vector<float> lights = {5, 5, 20, 300, 12, 3, 10, 100};
	auto light_buffer = buffer(lights, D3D11_BIND_SHADER_RESOURCE);
	D3D11_SHADER_RESOURCE_VIEW_DESC view_desc = {DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_SRV_DIMENSION_BUFFER};
	view_desc.Buffer.NumElements = 2;
	ComPtr<ID3D11ShaderResourceView> light_view;
	device->CreateShaderResourceView(light_buffer.Get(), &view_desc, &light_view);
	std::vector<float> light_constants(32), view_constants(800, 1.0f);
	light_constants[0] = 2;
	std::copy(lights.begin(), lights.begin() + 4, light_constants.begin() + 4);
	auto light = buffer(light_constants, D3D11_BIND_CONSTANT_BUFFER), view_buffer = buffer(view_constants, D3D11_BIND_CONSTANT_BUFFER);
	auto vertex_code = compile("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }", "vs_5_0");
	ComPtr<ID3D11VertexShader> vertex;
	device->CreateVertexShader(vertex_code->GetBufferPointer(), vertex_code->GetBufferSize(), nullptr, &vertex);

	auto draw = [&](const void *code, size_t size) {
		std::vector<float> out;
		ComPtr<ID3D11PixelShader> pixel;
		if (FAILED(device->CreatePixelShader(code, size, nullptr, &pixel)))
			return out;
		D3D11_TEXTURE2D_DESC desc = {SIZE, SIZE, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
		ComPtr<ID3D11Texture2D> target, staging;
		ComPtr<ID3D11RenderTargetView> target_view;
		device->CreateTexture2D(&desc, nullptr, &target);
		device->CreateRenderTargetView(target.Get(), nullptr, &target_view);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		device->CreateTexture2D(&desc, nullptr, &staging);
		context->ClearState();
		const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1};
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->OMSetRenderTargets(1, target_view.GetAddressOf(), nullptr);
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(pixel.Get(), nullptr, 0);
		ID3D11ShaderResourceView *srvs[] = {views[0].Get(), views[1].Get(), views[2].Get(), views[3].Get(), light_view.Get()};
		ID3D11Buffer *cbs[] = {view_buffer.Get(), light.Get()};
		context->PSSetShaderResources(0, 5, srvs);
		context->PSSetConstantBuffers(1, 2, cbs);
		context->Draw(3, 0);
		context->CopyResource(staging.Get(), target.Get());
		D3D11_MAPPED_SUBRESOURCE mapped;
		context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
		for (UINT y = 0; y < SIZE; y++) {
			const float *row = (const float*)((const uint8_t*)mapped.pData + y * mapped.RowPitch);
			out.insert(out.end(), row, row + SIZE * 4);
		}
		context->Unmap(staging.Get(), 0);
		return out;
	};

	for (bool list : {false, true}) {
		// The same surfaces lit as the shader lights ordinary ones:
		ComPtr<ID3DBlob> code = compile(lamp_shader(list), "ps_5_0"), as_ordinary = compile(lamp_shader(list, "(kind & 12) == 12", "1"), "ps_5_0");
		const Dxbc shader = load(code);
		std::string why;
		const std::vector<uint8_t> changed = LightCharacters(shader, FindLamp(shader), 0.25f, &why);
		const auto before = draw(code->GetBufferPointer(), code->GetBufferSize()), after = draw(changed.data(), changed.size());
		const auto ordinary = draw(as_ordinary->GetBufferPointer(), as_ordinary->GetBufferSize());
		check(!after.empty(), "the runtime accepts it: " + why);
		if (after.empty()) {
			std::cout << disassemble(changed);
			continue;
		}
		unsigned wrong = 0, lit = 0;
		for (UINT i = 0; i < SIZE * SIZE; i++) {
			const bool character = (kind_at(i) & 12) == 12;
			for (int c = 0; c < 4; c++) {
				const float want = !character ? before[i * 4 + c] : c == 3 ? 0 : ordinary[i * 4 + c] * 0.25f;
				wrong += std::abs(after[i * 4 + c] - want) > 1e-5f;
			}
			lit += character && after[i * 4 + 2] > 0 && before[i * 4 + 2] == 0;
		}
		check(!wrong && lit == SIZE * SIZE / 2, "characters are lit, and nothing else changes: wrong " + std::to_string(wrong) + ", lit " + std::to_string(lit));
	}
}

// ------------------------------------------------------- Fading -------------------------------------------------------

// A character's pixel shader after what is known of it: m[3].x chooses between the lesser of two constants and an opacity
// that knows the camera. What is left out against a pattern depends on m[6].x, and on a mask in the vertices.
static std::string fade_shader(const std::string &camera, const std::string &share, const std::string &how = "[branch]", const std::string &rest = "", const std::string &target = "c")
{
	return R"(
cbuffer View : register(b0) { float4 v[300]; }
cbuffer Object : register(b2) { float4 p[20]; }
cbuffer Material : register(b4) { float4 m[20]; }
struct In { float4 color : COLOR0; float2 uv : TEXCOORD0; float4 position : SV_Position; };
float share(float x) { return )" + share + R"(; }
float4 main(In i) : SV_Target0
{
	float extra = 1, opacity;
	)" + how + R"( if (m[3].x >= 0.5) {
		)" + camera + R"(
	} else
		opacity = min(m[5].x, m[5].y);
	float noise = frac(frac(dot(floor(i.position.xy) + v[150].x, float2(0.06711056, 0.00583715))) * 52.9829189);
	float dissolved = m[6].x > 0.5 ? opacity - noise : 1;
	clip(min(dissolved, i.color.w - 0.3333));
	)" + rest + R"(
	float4 c = float4(i.color.rgb * extra, 1);
	return )" + target + R"(;
}
)";
}

static void test_fade()
{
	static const std::string SHARE = "saturate(x)", DEPTH = "share((i.position.w - m[4].x) * m[4].y)",
		WORLD = "float3 w = mul(float4(i.position.xyz, 1), float4x4(v[44], v[45], v[46], v[47])).xyz / i.position.w; ",
		OBJECT = "float d = length(p[5].xyz - v[67].xyz); ";
	struct Case { const char *name; std::string camera; std::string share = SHARE; };
	const Case known[] = {
		{"the depth of the pixel", "opacity = " + DEPTH + ";"},
		{"the depth, and a constant on top", "opacity = min(" + DEPTH + ", m[5].y);"},
		{"the way to the pixel, smoothed", WORLD + "float t = share((length(w) - m[8].x) / (m[8].y - m[8].x)); opacity = t * t * (3 - 2 * t) * m[5].z;"},
		{"the way to the character, from the other end", OBJECT + "opacity = 1 - share((m[8].y - d) * m[8].z);"},
		{"the way to the character, bent", OBJECT + "opacity = pow(share(d / m[4].x), m[4].w) * m[5].y;", "clamp(x, 0, 1)"},
		{"from a least opacity on", "opacity = lerp(m[4].z, 1, " + DEPTH + ");"},
		{"only for some", "float e = 1; [branch] if (m[7].x > 0) e = " + DEPTH + "; opacity = min(e, m[5].y);"},
	};

	auto vertex_code = compile("struct V { float4 color : COLOR0; float2 uv : TEXCOORD0; float4 p : SV_Position; };"
		"V main(uint i : SV_VertexID) { float2 at = float2(i == 1 ? 3 : -1, i == 2 ? -3 : 1); float w = i == 0 ? 20 : i == 1 ? 900 : 300;"
		"V o; o.color = float4(0.3, 0.6, 0.9, i == 2 ? 0 : 1); o.uv = at; o.p = float4(at, 0.5, 1) * w; return o; }", "vs_5_0");
	ComPtr<ID3D11VertexShader> vertex;
	device->CreateVertexShader(vertex_code->GetBufferPointer(), vertex_code->GetBufferSize(), nullptr, &vertex);
	constexpr UINT SIZE = 48;
	// The pixels that are left, by what the constants ask for
	struct Ask { float chooses, way, near_end, far_end, first, second; };
	auto draw = [&](const void *code, size_t size, const Ask &ask) {
		std::vector<float> out;
		ComPtr<ID3D11PixelShader> pixel;
		if (FAILED(device->CreatePixelShader(code, size, nullptr, &pixel)))
			return out;
		std::vector<float> view(1200), object(80), material(80);
		for (int k = 0; k < 4; k++)
			view[(44 + k) * 4 + k] = 1;
		view[150 * 4] = 3;
		object[20] = ask.way;
		material[12] = ask.chooses;
		const float scale = 1 / (ask.far_end - ask.near_end);
		const float places[] = {ask.near_end, scale, 0.25f, 2};
		std::copy(places, places + 4, &material[16]);
		material[20] = ask.first, material[21] = ask.second, material[22] = 1;
		material[24] = 1, material[28] = 1;
		material[32] = ask.near_end, material[33] = ask.far_end, material[34] = scale;
		auto b0 = buffer(view, D3D11_BIND_CONSTANT_BUFFER), b2 = buffer(object, D3D11_BIND_CONSTANT_BUFFER), b4 = buffer(material, D3D11_BIND_CONSTANT_BUFFER);
		D3D11_TEXTURE2D_DESC desc = {SIZE, SIZE, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
		ComPtr<ID3D11Texture2D> target, staging;
		ComPtr<ID3D11RenderTargetView> target_view;
		device->CreateTexture2D(&desc, nullptr, &target);
		device->CreateRenderTargetView(target.Get(), nullptr, &target_view);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		device->CreateTexture2D(&desc, nullptr, &staging);
		context->ClearState();
		const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1};
		const float clear[4] = {};
		context->ClearRenderTargetView(target_view.Get(), clear);
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->OMSetRenderTargets(1, target_view.GetAddressOf(), nullptr);
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(pixel.Get(), nullptr, 0);
		ID3D11Buffer *cbs[] = {b0.Get(), nullptr, b2.Get(), nullptr, b4.Get()};
		context->PSSetConstantBuffers(0, 5, cbs);
		context->Draw(3, 0);
		context->CopyResource(staging.Get(), target.Get());
		D3D11_MAPPED_SUBRESOURCE mapped;
		context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
		for (UINT y = 0; y < SIZE; y++) {
			const float *row = (const float*)((const uint8_t*)mapped.pData + y * mapped.RowPitch);
			out.insert(out.end(), row, row + SIZE * 4);
		}
		context->Unmap(staging.Get(), 0);
		return out;
	};
	auto left = [](const std::vector<float> &picture) {
		size_t n = 0;
		for (size_t i = 3; i < picture.size(); i += 4)
			n += picture[i] != 0;
		return n;
	};
	const Ask asks[] = {
		{1, 120, 100, 400, 1, 1}, {1, 20, 100, 400, 1, 1},     // the camera is near, and next to it
		{1, 120, 100, 400, 1, 0.5f}, {1, 120, 100, 400, 0.3f, 1}, // and the character is hidden by a skill
		{0, 120, 100, 400, 1, 0.5f}, {0, 120, 100, 400, 0.3f, 1}, {0, 120, 100, 400, 1, 1}, // the other side
	};
	for (const char *how : {"[branch]", "[flatten]"}) {
		for (const Case &c : known) {
			if (how[1] == 'f' && c.camera.find("[branch]") != c.camera.npos)
				continue;
			const std::string name = std::string(how) + " " + c.name;
			auto code = compile(fade_shader(c.camera, c.share, how), "ps_5_0");
			// The same one in which that share is what it is far away
			const bool falls = c.camera.find("1 - share") != c.camera.npos;
			auto wanted_code = compile(fade_shader(c.camera, falls ? "0" : "1", how), "ps_5_0");
			const Dxbc shader = load(code);
			const FadeFinding fade = FindNearFade(shader);
			check(fade.kind == FadeFinding::FOUND && fade.shares.size() == 1, name + " is found: " + fade.why);
			const std::vector<uint8_t> changed = ClearNearFade(shader, fade);
			size_t came_back = 0;
			for (const Ask &ask : asks) {
				const auto before = draw(code->GetBufferPointer(), code->GetBufferSize(), ask), after = draw(changed.data(), changed.size(), ask);
				const auto wanted = draw(wanted_code->GetBufferPointer(), wanted_code->GetBufferSize(), ask);
				if (after.empty() || after != wanted) {
					check(false, name + " draws like one without it");
					std::cout << disassemble(changed);
					break;
				}
				if (!ask.chooses)
					check(after == before, name + " leaves the other side alone");
				came_back += left(after) - left(before);
			}
			check(came_back > SIZE * SIZE / 4, name + " hid something before: " + std::to_string(came_back));
		}
	}

	// Not certain enough, each for its reason:
	const std::pair<const char*, std::string> unsure[] = {
		{"a constant alone", fade_shader("opacity = m[5].z;", SHARE)},
		{"a distance without a share", fade_shader("opacity = (i.position.w - m[4].x) * m[4].y;", SHARE)},
		{"the pattern in the same place", fade_shader("opacity = " + DEPTH + " - frac(i.position.x * 0.37) * 0.5;", SHARE)},
		{"another use of the distance", fade_shader("float t = " + DEPTH + "; opacity = t; extra = t;", SHARE)},
		{"more than a distance can hide", fade_shader("opacity = " + DEPTH + " * 0.5;", SHARE)},
	};
	for (const auto &[name, source] : unsure) {
		const FadeFinding fade = FindNearFade(load(compile(source, "ps_5_0")));
		check(fade.kind == FadeFinding::LEFT && !fade.why.empty() && fade.shares.empty(), std::string("left alone: ") + name);
	}
	// No such choice:
	std::string other_half = fade_shader("opacity = " + DEPTH + ";", SHARE);
	other_half.replace(other_half.find(">= 0.5"), 6, ">= 0.7");
	std::string other_side = fade_shader("opacity = " + DEPTH + ";", SHARE);
	other_side.replace(other_side.find("min(m[5].x, m[5].y)"), 19, "min(m[5].x, i.uv.x)");
	for (const std::string &source : {text_shader(), lamp_shader(false), lamp_shader(true), other_half, other_side}) {
		auto code = compile(source, "ps_5_0");
		const Dxbc shader = load(code);
		const FadeFinding fade = FindNearFade(shader);
		const std::vector<uint8_t> same = ClearNearFade(shader, fade);
		check(fade.kind == FadeFinding::NONE && same.size() == code->GetBufferSize() && !memcmp(same.data(), code->GetBufferPointer(), same.size()), "a shader without the choice stays as it is");
	}
}

// ----------------------------------------------------- Containers -----------------------------------------------------

static void test_containers()
{
	ComPtr<ID3DBlob> code = compile(OUTLINE_VERTEX_SHADER, "vs_5_0", false);
	const Dxbc shader = load(code);
	const std::vector<uint8_t> same = shader.Save(shader.tokens);
	check(same.size() == code->GetBufferSize() && !memcmp(same.data(), code->GetBufferPointer(), same.size()), "writing back unchanged is the same file, checksum included");

	// Every length of the last block, by what the checksum covers:
	for (int n = 0; n < 24; n++) {
		std::string source = "float4 main(float4 p : A" + std::string(n, 'x') + ") : SV_Position { return p; }";
		ComPtr<ID3DBlob> small_code = compile(source, "vs_5_0", n % 2);
		const Dxbc small_shader = load(small_code);
		check(small_shader.Save(small_shader.tokens) == std::vector<uint8_t>((uint8_t*)small_code->GetBufferPointer(), (uint8_t*)small_code->GetBufferPointer() + small_code->GetBufferSize()), "checksum with padding " + std::to_string(n));
	}

	// Anything cut off or bent is refused, not read past:
	std::vector<uint8_t> bytes((uint8_t*)code->GetBufferPointer(), (uint8_t*)code->GetBufferPointer() + code->GetBufferSize());
	Dxbc broken;
	for (size_t size = 0; size < bytes.size(); size += 7)
		check(!broken.Load(bytes.data(), size), "a cut off file");
	uint32_t seed = 1;
	for (int n = 0; n < 3000; n++) {
		std::vector<uint8_t> bent = bytes;
		for (int k = 0; k < 3; k++) {
			seed = seed * 1664525 + 1013904223;
			bent[32 + (seed >> 8) % (bent.size() - 32)] = (uint8_t)seed;
		}
		if (broken.Load(bent.data(), bent.size())) {
			std::string why;
			IsTextShader(broken);
			IsOutlinePixelShader(broken);
			FindLamp(broken);
			FindNearFade(broken);
			ScaleOutline(broken, 0, &why);
			ScaleOutline(broken, 1.5f, &why);
		}
	}
}

int main()
{
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	// Not the d3d11.dll just built, which may be beside this program:
	auto create = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "D3D11CreateDevice");
	if (!create || FAILED(create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context))) {
		std::cout << "FAIL no software device\n";
		return 1;
	}
	test_containers();
	test_text();
	test_outline();
	test_lamps();
	test_fade();
	if (!failures)
		std::cout << "PASS shader edits\n";
	return failures != 0;
}
