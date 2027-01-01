// What the bench draws and what the generated scripts match, derived from the same seeds.
#pragma once
#include <d3d11_1.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "crc32c.h"

static const UINT CHAR_VB_BYTES = 12 * 1024, TEXTURE_SIZE = 16, TEXTURE_BYTES = TEXTURE_SIZE * TEXTURE_SIZE * 4, RT_SIZE = 128;

struct Scene {
	int chars = 40, vis = 3, comps = 8, texs = 4, bgvb = 200, vs = 60, ps = 40;
	void Load(const char *path)
	{
		FILE *f = nullptr;
		fopen_s(&f, path, "r");
		if (!f) return;
		char key[32]; int value;
		while (fscanf_s(f, "%31s %d", key, 32, &value) == 2) Set(key, value);
		fclose(f);
	}
	void Set(const std::string &k, int v)
	{
		if (k == "chars") chars = v; else if (k == "vis") vis = v; else if (k == "comps") comps = v; else if (k == "texs") texs = v;
		else if (k == "bgvb") bgvb = v; else if (k == "vs") vs = v; else if (k == "ps") ps = v;
	}
	void Save(const char *path) const
	{
		FILE *f = nullptr;
		fopen_s(&f, path, "w");
		fprintf(f, "chars %d\nvis %d\ncomps %d\ntexs %d\nbgvb %d\nvs %d\nps %d\n", chars, vis, comps, texs, bgvb, vs, ps);
		fclose(f);
	}
};

static int CharVbSeed(int c) { return 1000 + c; }
static int BgVbSeed(int i) { return 50000 + i; }
static int TextureSeed(int c, int t) { return 100000 + c * 64 + t; }
static int BgTextureSeed(int t) { return 900000 + t; }
static int ComponentCount(int k) { return 60 + 30 * k; }
static int ComponentFirst(int k) { int n = 0; for (int i = 0; i < k; i++) n += ComponentCount(i); return n; }

static std::vector<uint8_t> SeededBytes(int seed, size_t n)
{
	std::vector<uint8_t> v(n);
	uint32_t x = (uint32_t)seed * 2654435761u + 12345;
	for (auto &b : v) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; b = (uint8_t)(x >> 11); }
	return v;
}
static std::vector<uint8_t> IndexBytes(const Scene &s)
{
	int n = ComponentFirst(s.comps + 1);
	std::vector<uint8_t> v(n * 2);
	for (int i = 0; i < n; i++) ((uint16_t*)v.data())[i] = (uint16_t)((i * 37) % 1000);
	return v;
}
static D3D11_BUFFER_DESC BufferDesc(UINT bytes, UINT bind, D3D11_USAGE usage)
{
	D3D11_BUFFER_DESC d = {};
	d.ByteWidth = bytes; d.Usage = usage; d.BindFlags = bind;
	return d;
}
static D3D11_BUFFER_DESC ShapeOutDesc() { return BufferDesc(4096, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT); }
static D3D11_TEXTURE2D_DESC TextureDesc()
{
	D3D11_TEXTURE2D_DESC d = {};
	d.Width = d.Height = TEXTURE_SIZE; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
	d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	return d;
}
static uint32_t HashBuffer(const std::vector<uint8_t> &data, const D3D11_BUFFER_DESC &desc)
{
	return crc32c_append(crc32c_append(0, data.data(), data.size()), (const uint8_t*)&desc, sizeof(desc));
}
static uint32_t CharHash(int c) { return HashBuffer(SeededBytes(CharVbSeed(c), CHAR_VB_BYTES), BufferDesc(CHAR_VB_BYTES, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DEFAULT)); }
static uint32_t ShapeOutHash() { auto d = ShapeOutDesc(); return crc32c_append(0, (const uint8_t*)&d, sizeof(d)); }
static uint32_t TextureHash(int seed)
{
	auto data = SeededBytes(seed, TEXTURE_BYTES);
	auto desc = TextureDesc();
	return crc32c_append(crc32c_append(0, data.data(), data.size()), (const uint8_t*)&desc, sizeof(desc));
}

static std::string VertexShaderSource(int i)
{
	char s[900];
	sprintf_s(s, R"(
cbuffer Bones : register(b4) { float4 Bones[768]; };
cbuffer Own : register(b0) { float4 Own[16]; };
struct Out { float4 pos : SV_Position; float4 color : COLOR0; };
Out main(uint id : SV_VertexID, float3 p : POSITION, float4 t : TEXCOORD0)
{
	Out o;
	o.pos = float4(t.xy * 2 - 1, t.z * 0.5 + 0.25, 1);
	o.pos.xy += 0.25 * saturate(Bones[(id * 3) %% 96].xy) * %d / 100.0;
	o.color = t + %d / 255.0;
	return o;
})", i % 17, i);
	return s;
}
static std::string PixelShaderSource(int i)
{
	char s[900];
	sprintf_s(s, R"(
Texture2D<float4> A : register(t0); Texture2D<float4> B : register(t1); Texture2D<float4> C : register(t3);
struct In { float4 pos : SV_Position; float4 color : COLOR0; };
float4 main(In i) : SV_Target
{
	int3 at = int3(i.pos.xy, 0) %% 16; at.z = 0;
	return A.Load(at) * 0.5 + B.Load(at) * 0.25 + C.Load(at) * 0.125 + i.color * %d / 400.0;
})", 10 + i);
	return s;
}
static std::string ComputeShaderSource(int i)
{
	char s[300];
	sprintf_s(s, "RWBuffer<uint> o : register(u0); [numthreads(8,1,1)] void main(uint3 id : SV_DispatchThreadID) { o[id.x + %d] = o[id.x] * 3 + id.x + %d; }", 8 * i, i + 1);
	return s;
}
