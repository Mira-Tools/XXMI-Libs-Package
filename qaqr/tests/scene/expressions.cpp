// The functions of several values in ini expressions, through the engine's own parser. What they come to is read from
// IniParams by a shader.
#include "scene.h"

#include <cmath>
#include <cstdio>

using namespace scene;

SCENE_CASE(expressions)
{
	struct Expression { const char *text; float value; };
	const Expression expressions[] = {
		{"min(3, 2)", 2}, {"max(3, 2)", 3}, {"clamp(5, 0, 4)", 4}, {"clamp(-5, 0, 4)", 0}, {"clamp(2, 0, 4)", 2},
		{"min($a, $b, 1, 7)", 1}, {"max($a, $b, 1, 7)", 7}, {"min($a + 1, $b * 2)", 4}, {"max(-1, -$a)", -1},
		{"max(min(9, $a), min(8, $b))", 5}, {"clamp(max($a, 10), 0, min(20, $b))", 5}, {"2 * max(1, 2) + 1", 5}, {"-min(1, 2)", -1},
		{"min(1, 2) < max(1, 2) && 1", 1}, {"saturate(max($a, 0.25) / 6)", 0.5f}, {"min($a == 3, 5)", 1}, {"max(1, 2) ** 2", 4},
		{"(1 + 2) * min((3), (4))", 9},
		// With mistakes the line is left out, and the value stays:
		{"min(1)", -7}, {"clamp(1, 2)", -7}, {"clamp(1, 2, 3, 4)", -7}, {"min(1, 2", -7}, {"min(, 2)", -7}, {"(1, 2)", -7}, {"abs(1, 2)", -7},
	};
	constexpr int COUNT = ARRAYSIZE(expressions);

	std::string ini = "[Constants]\nglobal $a = 3\nglobal $b = 5\n";
	for (int i = 0; i < COUNT; i++)
		ini += "x" + std::to_string(i + 1) + " = -7\n";
	ini += "[Present]\n";
	for (int i = 0; i < COUNT; i++)
		ini += "x" + std::to_string(i + 1) + " = " + expressions[i].text + "\n";
	// The commas of a draw's arguments and those of a function in them:
	ini += "[ShaderRegexTriangle]\nshader_model = ps_5_0\nif $a\n  handling = skip\n  draw = max(3, min($a, 1)), min(0, $b)\nendif\n";
	game.start(ini);
	auto vertex = game.vertex_shader("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }");
	auto pixel = game.pixel_shader("Texture1D<float4> IniParams : register(t120); float4 main(float4 p : SV_Position) : SV_Target { return IniParams.Load(int2(p.x, 0)).x; }");
	ComPtr<ID3D11RenderTargetView> view;
	auto target = game.target(COUNT + 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, &view);
	game.warm_up();

	const D3D11_VIEWPORT viewport = {0, 0, COUNT + 1, 1, 0, 1};
	const float clear[4] = {-99, 0, 0, 0};
	ID3D11DeviceContext *context = game.context.Get();
	context->ClearRenderTargetView(view.Get(), clear);
	context->RSSetViewports(1, &viewport);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
	context->VSSetShader(vertex.Get(), nullptr, 0);
	context->PSSetShader(pixel.Get(), nullptr, 0);
	context->Draw(300, 0); // replaced by the ini's three
	const auto pixels = game.read(target.Get(), 16);
	for (int i = 0; i < COUNT; i++) {
		const float value = reinterpret_cast<const float*>(pixels.data())[(i + 1) * 4];
		check(std::abs(value - expressions[i].value) < 1e-6f, "%s is %g, not %g", expressions[i].text, expressions[i].value, value);
	}
}
