// The bytecode kept for every shader of the game has to come back as it was, from any thread,
// and the same code given twice is to be kept once.
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <thread>
#include "../../DirectX11/ShaderBytecode.h"

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

static bool model(const void*, size_t size, std::string *out) { *out = "ps_5_0"; return size != 77; }

static std::vector<BYTE> shader(int i)
{
	char source[2000];
	sprintf_s(source, "Texture2D t[%d] : register(t0); SamplerState s; cbuffer c { float4 k[%d]; };"
		"float4 main(float4 p : SV_Position, float2 uv : TEXCOORD0) : SV_Target { float4 o = k[%d] * %d.5;"
		" [unroll] for (int i = 0; i < %d; i++) o += t[i].Sample(s, uv * k[i].xy + i * 0.%d) * k[i + 1]; return o; }",
		2 + i % 7, 16 + i, i % 16, i, 2 + i % 7, i + 1);
	ComPtr<ID3DBlob> code, errors;
	if (FAILED(D3DCompile(source, strlen(source), "test", nullptr, nullptr, "main", "ps_5_0", 0, 0, &code, &errors))) {
		printf("FAIL compile: %s\n", errors ? (char*)errors->GetBufferPointer() : "?");
		exit(1);
	}
	auto p = (const BYTE*)code->GetBufferPointer();
	return { p, p + code->GetBufferSize() };
}

int main()
{
	std::vector<std::vector<BYTE>> codes;
	for (int i = 0; i < 40; i++) codes.push_back(shader(i));
	// What compression does not make any smaller, and odd sizes:
	srand(1);
	for (size_t size : { 1, 5, 77, 300, 5000, 70000 }) {
		std::vector<BYTE> noise(size);
		for (auto &b : noise) b = (BYTE)(rand() >> 3);
		codes.push_back(noise);
	}
	codes.push_back(std::vector<BYTE>(200000, 0));

	std::atomic<int> wrong = 0;
	std::vector<std::thread> threads;
	for (int t = 0; t < 8; t++) threads.emplace_back([&, t] {
		for (int round = 0; round < 20; round++) for (size_t n = 0; n < codes.size(); n++) {
			size_t i = (n * 7 + t) % codes.size();
			auto kept = ShaderBytecode::Keep(i, codes[i].data(), codes[i].size(), model);
			auto code = kept.Unpack();
			if (!kept || !code || code->GetBufferSize() != codes[i].size() || memcmp(code->GetBufferPointer(), codes[i].data(), codes[i].size())) wrong++;
			if (kept.Model() != (codes[i].size() == 77 ? "" : "ps_5_0")) wrong++;
		}
	});
	for (auto &t : threads) t.join();

	// Two codes of one hash are two codes:
	auto a = ShaderBytecode::Keep(1000, codes[0].data(), codes[0].size(), model);
	auto b = ShaderBytecode::Keep(1000, codes[1].data(), codes[1].size(), model);
	if (a.Unpack()->GetBufferSize() != codes[0].size() || b.Unpack()->GetBufferSize() != codes[1].size()) wrong++;

	// None at all:
	ShaderBytecode none;
	if (none || none.Unpack() || !none.Model().empty()) wrong++;

	printf(wrong ? "FAIL %d of the codes came back different\n" : "PASS shader bytecode\n", (int)wrong);
	return wrong ? 1 : 0;
}
