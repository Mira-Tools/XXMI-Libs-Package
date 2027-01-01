// Recognising and changing the game's shaders, on shaders written after what is known of them and compiled as the game's
// are. What the changed ones draw is looked at on the software device.
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include "../../DirectX11/Mira/Dxbc.cpp"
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

// ----------------------------------------------------- Containers -----------------------------------------------------

static void test_containers()
{
	ComPtr<ID3DBlob> code = compile(text_shader(), "ps_5_0", false);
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
			CutText(broken, UidCuts(1920, 1080), &why);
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
	if (!failures)
		std::cout << "PASS shader edits\n";
	return failures != 0;
}
