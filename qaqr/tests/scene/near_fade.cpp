// Characters that the camera comes close to, drawn through the runtime: as the game has it, patched by a Mod, and without
// bones.
#include "scene.h"

#include <cstdio>

using namespace scene;

namespace {

const char VERTEX_SHADER[] = R"(
cbuffer Bones : register(b4) { float4 bones[768]; }
struct In { float4 position : ATTRIBUTE0; uint4 indices : ATTRIBUTE3; float4 weights : ATTRIBUTE4; };
struct Out { float4 color : COLOR0; float4 position : SV_Position; };
Out main(In i)
{
	Out o;
	float3x4 m = i.weights.x * float3x4(bones[i.indices.x * 3], bones[i.indices.x * 3 + 1], bones[i.indices.x * 3 + 2]);
	o.color = 1;
	// Everything is two metres away:
	o.position = float4(mul(m, float4(i.position.xy, 0.5, 1)), 1) * 200;
	return o;
}
)";
const char PIXEL_SHADER[] = R"(
cbuffer Material : register(b4) { float4 m[8]; }
struct In { float4 color : COLOR0; float4 position : SV_Position; };
float4 main(In i) : SV_Target0
{
	float opacity;
	[branch] if (m[3].x >= 0.5)
		opacity = saturate((i.position.w - m[4].x) * m[4].y);
	else
		opacity = min(m[5].x, m[5].y);
	float noise = frac(frac(dot(floor(i.position.xy), float2(0.06711056, 0.00583715))) * 52.9829189);
	clip(min(m[6].x > 0.5 ? opacity - noise : 1, i.color.w - 0.3333));
	return float4(0.25, 0.5, 0.75, 1);
}
)";

} // namespace

SCENE_CASE(near_fade)
{
	const std::string settings = "[camera]\nno_fade = on\n";
	game.add_file("mira-camera.ini", {settings.begin(), settings.end()});
	// A Mod that changes what comes out of one of the two shaders:
	game.start("[ShaderRegexPaint]\nshader_model = ps_5_0\n[ShaderRegexPaint.Pattern]\nmov o0\\.xyzw, l\\(0\\.125000,0\\.500000,0\\.750000,1\\.000000\\)\n"
		"[ShaderRegexPaint.Pattern.Replace]\nmov o0.xyzw, l(1.000000,0.500000,0.750000,1.000000)\n");
	ComPtr<ID3DBlob> code;
	game.warm_up(); // the first frame reads the settings, as in the game before a character is loaded
	auto skinned = game.vertex_shader(VERTEX_SHADER, &code);
	std::string rigid_source = VERTEX_SHADER;
	rigid_source.replace(rigid_source.find("uint4 indices : ATTRIBUTE3"), 26, "int4 indices : ATTRIBUTE3 ");
	auto rigid = game.vertex_shader(rigid_source.c_str());
	auto body = game.pixel_shader(PIXEL_SHADER);
	std::string other = PIXEL_SHADER;
	other.replace(other.find("0.25, 0.5"), 9, "0.125, 0.5");
	auto patched = game.pixel_shader(other.c_str());

	const D3D11_INPUT_ELEMENT_DESC elements[] = {{"ATTRIBUTE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0},
		{"ATTRIBUTE", 3, DXGI_FORMAT_R8G8B8A8_UINT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1}, {"ATTRIBUTE", 4, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 4, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
	ComPtr<ID3D11InputLayout> layout;
	EXPECT_HR(game.device->CreateInputLayout(elements, 3, code->GetBufferPointer(), code->GetBufferSize(), &layout));
	const float corners[] = {-1, 1, 0, 1, 3, 1, 0, 1, -1, -3, 0, 1};
	const uint32_t skin[] = {0, 255};
	std::vector<float> identity(768 * 4);
	identity[0] = identity[5] = identity[10] = 1;
	auto vertices = game.buffer(sizeof(corners), D3D11_BIND_VERTEX_BUFFER, corners), skin_buffer = game.buffer(8, D3D11_BIND_VERTEX_BUFFER, skin);
	auto bones = game.buffer(768 * 16, D3D11_BIND_CONSTANT_BUFFER, identity.data()), material = game.buffer(128, D3D11_BIND_CONSTANT_BUFFER, nullptr, true);
	ComPtr<ID3D11RenderTargetView> view;
	auto target = game.target(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, &view);

	bool warm = false; // the Mod's patch, which is to stay, is made in the first draw with a shader
	auto draw = [&](ID3D11VertexShader *vertex, ID3D11PixelShader *pixel, bool camera, float other_opacity) {
		float values[32] = {};
		values[12] = camera;
		values[16] = 150, values[17] = 1 / 200.0f; // whole from 3.5 metres on
		values[20] = 1, values[21] = other_opacity;
		values[24] = 1;
		game.fill(material.Get(), values, sizeof(values));
		ID3D11DeviceContext *context = game.context.Get();
		const float clear[4] = {};
		const D3D11_VIEWPORT viewport = {0, 0, 64, 64, 0, 1};
		ID3D11Buffer *buffers[] = {vertices.Get(), skin_buffer.Get()};
		const UINT strides[] = {16, 8}, offsets[] = {0, 0};
		context->ClearRenderTargetView(view.Get(), clear);
		context->RSSetViewports(1, &viewport);
		context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->IASetInputLayout(layout.Get());
		context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
		context->VSSetShader(vertex, nullptr, 0);
		context->VSSetConstantBuffers(4, 1, bones.GetAddressOf());
		context->PSSetShader(pixel, nullptr, 0);
		context->PSSetConstantBuffers(4, 1, material.GetAddressOf());
		ComPtr<ID3D11PixelShader> before, after;
		context->PSGetShader(&before, nullptr, nullptr);
		context->Draw(3, 0);
		context->PSGetShader(&after, nullptr, nullptr);
		check(after == before || !warm, "the shader is back after the draw");
		const auto pixels = game.read(target.Get(), 4);
		struct { unsigned left = 0, painted = 0; } seen;
		for (size_t i = 0; i < pixels.size(); i += 4) {
			seen.left += pixels[i + 3] != 0;
			seen.painted += pixels[i] > 200;
		}
		return seen;
	};

	constexpr unsigned ALL = 64 * 64;
	draw(skinned.Get(), patched.Get(), true, 1);
	draw(skinned.Get(), body.Get(), true, 1);
	warm = true;
	const auto near_ = draw(skinned.Get(), body.Get(), true, 1), hidden = draw(skinned.Get(), body.Get(), false, 0.5f);
	const auto boneless = draw(rigid.Get(), body.Get(), true, 1), painted = draw(skinned.Get(), patched.Get(), true, 1);
	printf("  of %u pixels: near the camera %u, hidden by something else %u, without bones %u, patched by a Mod %u, %u of them painted\n",
		ALL, near_.left, hidden.left, boneless.left, painted.left, painted.painted);
	check(near_.left == ALL, "a character stays whole near the camera");
	check(hidden.left > ALL / 3 && hidden.left < ALL * 2 / 3, "the other way of hiding it works as before");
	check(boneless.left > ALL / 6 && boneless.left < ALL / 2, "what has no bones dissolves as the game has it");
	check(painted.left == ALL && painted.painted == ALL, "what a Mod changed in the shader stays changed");
	for (int i = 0; i < 130; i++) {
		draw(skinned.Get(), body.Get(), true, 1);
		game.present();
	}
	check(game.log().find("Near fade: 2 shaders of characters draw without it, 0 have it") != std::string::npos, "the log tells");
}
