// Checks the mip levels made on the card against averages made here, block by
// block, and that the context is left as it was. On WARP by default.
//   texture_mips            every check
//   texture_mips --card     what it takes on the graphics card
#include "../../DirectX11/Mira/TextureMips.cpp"
#include "block_pictures.h"

#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "uuid.lib")

using namespace Mira;
using namespace pictures;

#define CHECK(condition) \
	do { if (!(condition)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #condition); exit(1); } } while (0)

static ComPtr<ID3D11Device> device;
static ComPtr<ID3D11DeviceContext> context;

static double Milliseconds()
{
	LARGE_INTEGER now, frequency;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&frequency);
	return now.QuadPart * 1000.0 / frequency.QuadPart;
}

static ComPtr<ID3D11Texture2D> Texture(DXGI_FORMAT format, UINT width, UINT height, UINT levels, const std::vector<uint8_t> *data = nullptr, UINT block = 16)
{
	const D3D11_TEXTURE2D_DESC desc{ width, height, levels, 1, format, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
	const D3D11_SUBRESOURCE_DATA initial{ data ? data->data() : nullptr, width / 4 * block };
	ComPtr<ID3D11Texture2D> texture;
	CHECK(SUCCEEDED(device->CreateTexture2D(&desc, data ? &initial : nullptr, &texture)));
	return texture;
}

// The driver compiles the shader again behind its creation. Nothing here minds
// the wait, but to measure the time of the card:
static void Wait(TextureMips &mips, DXGI_FORMAT format)
{
	TextureMips::Answer answer;
	while ((answer = mips.Prepare(device.Get(), format)) == TextureMips::Answer::Pending)
		Sleep(1);
	CHECK(answer == TextureMips::Answer::There);
}

static void Finish(TextureMips &mips, TextureMips::Job &job)
{
	TextureMips::Answer answer;
	while ((answer = mips.Check(context.Get(), job)) == TextureMips::Answer::Pending) {
		context->Flush();
		Sleep(1);
	}
	CHECK(answer == TextureMips::Answer::There);
}

// One level as it is on the card:
static std::vector<uint8_t> Read(ID3D11Texture2D *texture, UINT level, UINT block)
{
	D3D11_TEXTURE2D_DESC desc;
	ComPtr<ID3D11Texture2D> copy;
	D3D11_MAPPED_SUBRESOURCE map;

	texture->GetDesc(&desc);
	const UINT row = (std::max(desc.Width >> level, 1u) + 3) / 4 * block, rows = (std::max(desc.Height >> level, 1u) + 3) / 4;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &copy)));
	context->CopyResource(copy.Get(), texture);
	CHECK(SUCCEEDED(context->Map(copy.Get(), level, D3D11_MAP_READ, 0, &map)));
	std::vector<uint8_t> data((size_t)row * rows);
	for (UINT y = 0; y < rows; y++)
		memcpy(&data[(size_t)y * row], (const uint8_t*)map.pData + (size_t)y * map.RowPitch, row);
	context->Unmap(copy.Get(), level);
	return data;
}

struct Format { const char *name; int codec; DXGI_FORMAT format; bool srgb; };

static const Format kBc7{ "BC7", 7, DXGI_FORMAT_BC7_UNORM, false }, kBc7Srgb{ "BC7 sRGB", 7, DXGI_FORMAT_BC7_UNORM_SRGB, true };
static const Format kBc1{ "BC1", 1, DXGI_FORMAT_BC1_UNORM, false }, kBc1Srgb{ "BC1 sRGB", 1, DXGI_FORMAT_BC1_UNORM_SRGB, true };
static const Format kBc3{ "BC3 sRGB", 3, DXGI_FORMAT_BC3_UNORM_SRGB, true }, kBc4{ "BC4", 4, DXGI_FORMAT_BC4_UNORM, false }, kBc5{ "BC5", 5, DXGI_FORMAT_BC5_UNORM, false };

struct Case {
	const char *what;
	Kind kind;
	Format format;
	UINT width, height, level, levels;
	// What it has to reach. Color and alpha:
	double color, alpha;
	// And how far a texel may be off in the smallest levels, where a shift
	// or a wrong curve would show:
	float off = 6;
};

static void Makes(TextureMips &mips, const Case &test)
{
	const Picture picture = Make(test.kind, test.width, test.height);
	const UINT block = BlockSize(test.format.codec);
	const std::vector<uint8_t> blocks = Encode(picture, test.format.codec);
	const Picture first = Decode(blocks.data(), test.width / 4 * block, test.width, test.height, test.format.codec);

	CHECK(TextureMips::Levels(device.Get(), test.format.format, test.width, test.height) == test.levels);
	TextureMips::Job job;
	job.from = Texture(test.format.format, test.width, test.height, 1, &blocks, block);
	job.to = Texture(test.format.format, test.width >> test.level, test.height >> test.level, test.levels - test.level);
	job.level = test.level;
	Wait(mips, test.format.format);
	const double start = Milliseconds();
	unsigned runs = 0;
	while (!job.done) {
		CHECK(mips.Run(context.Get(), job, 1));
		runs++;
	}
	Finish(mips, job);
	const double took = Milliseconds() - start;

	if (!test.level)
		CHECK(Read(job.to.Get(), 0, block) == blocks);
	const std::vector<Picture> levels = Levels(first, test.levels, test.format.srgb);
	double color = 0, alpha = 0, texels = 0, worst = 0;
	const int last = test.format.codec == 4 ? 0 : test.format.codec == 5 ? 1 : 2;
	for (UINT level = std::max(test.level, 1u); level < test.levels; level++) {
		const Picture &wanted = levels[level];
		const std::vector<uint8_t> data = Read(job.to.Get(), level - test.level, block);
		const Picture made = Decode(data.data(), (wanted.width + 3) / 4 * block, wanted.width, wanted.height, test.format.codec);
		CHECK(!made.texels.empty());
		const double count = (double)wanted.texels.size();
		color += count / std::pow(10, Psnr(wanted, made, 0, last) / 10);
		alpha += count / std::pow(10, Psnr(wanted, made, 3, 3) / 10);
		texels += count;
		for (size_t i = 0; i < wanted.texels.size() && wanted.width <= 2 && wanted.height <= 2; i++) {
			for (int c = 0; c <= last; c++)
				worst = std::max(worst, (double)std::abs(wanted.texels[i][c] - made.texels[i][c]));
		}
	}
	color = -10 * std::log10(color / texels);
	alpha = -10 * std::log10(alpha / texels);
	printf("%-28s %-8s %4ux%-4u from level %u: color %5.1f dB (it says %5.1f), alpha %5.1f (%5.1f), smallest off by %.1f, %u runs, %.0f ms\n",
			test.what, test.format.name, test.width, test.height, test.level, color, job.color, alpha, job.alpha, worst, runs, took);
	CHECK(color >= test.color && alpha >= test.alpha && worst <= test.off);
	// What the shader says counts only blocks with detail, which here are
	// nearly all. Levels of less than a block count more than once:
	if (test.height >= 256) {
		CHECK(std::abs(color - job.color) < 1.5);
		CHECK(std::abs(alpha - job.alpha) < 0.5 || test.format.codec == 4 || test.format.codec == 5);
	}
}

static TextureMips::Job Done(TextureMips &mips, const std::vector<uint8_t> &blocks, UINT width, UINT height, const Format &format, UINT level)
{
	const UINT levels = TextureMips::Levels(device.Get(), format.format, width, height);
	TextureMips::Job job;
	job.from = Texture(format.format, width, height, 1, &blocks, BlockSize(format.codec));
	job.to = Texture(format.format, width >> level, height >> level, levels - level);
	job.level = level;
	Wait(mips, format.format);
	while (!job.done)
		CHECK(mips.Run(context.Get(), job, ~0ull));
	Finish(mips, job);
	return job;
}

static TextureMips::Job Done(TextureMips &mips, const Picture &picture, const Format &format, UINT level)
{
	return Done(mips, Encode(picture, format.codec), picture.width, picture.height, format, level);
}

// What cannot be compressed is told from what can, also where it is only a
// small part of an otherwise empty texture:
static void Judges(TextureMips &mips)
{
	Picture picture = Make(Kind::Random, 1024, 1024);
	const TextureMips::Job all = Done(mips, picture, kBc7, 0);
	for (UINT y = 0; y < 1024; y++) {
		for (UINT x = 0; x < 1024; x++) {
			if (x >= 256 || y >= 256)
				picture.at(x, y) = { 40, 80, 120, 255 };
		}
	}
	const TextureMips::Job part = Done(mips, picture, kBc7, 1);
	for (Texel &c : picture.texels)
		c = { 40, 80, 120, 255 };
	const TextureMips::Job none = Done(mips, picture, kBc7, 0);
	printf("  random %.1f dB, in a corner of an empty texture %.1f, empty %.1f\n", all.color, part.color, none.color);
	CHECK(all.color < 26 && std::abs(all.color - part.color) < 1.5 && none.color > 50 && none.alpha > 50);

	// Half of the texels of these blocks of BC1 are holes, which it does not encode:
	const uint8_t block[8] = { 0, 0, 0xff, 0xff, 0xff, 0x55, 0xff, 0x55 };
	std::vector<uint8_t> holes(256 * 256 / 2);
	for (size_t i = 0; i < holes.size(); i++)
		holes[i] = block[i % 8];
	CHECK(Done(mips, holes, 256, 256, kBc1, 0).alpha < 10);
	printf("PASS a bad result is known for one\n");
}

// Black and white next to each other are half the light, which is 188 in sRGB:
static void AveragesLight(TextureMips &mips)
{
	Picture picture(256, 256);
	for (UINT y = 0; y < 256; y++) {
		for (UINT x = 0; x < 256; x++)
			picture.at(x, y) = (x + y) % 2 ? Texel{ 255, 255, 255, 255 } : Texel{ 0, 0, 0, 255 };
	}
	for (const Format &format : { kBc7Srgb, kBc7, kBc1Srgb, kBc3 }) {
		const TextureMips::Job job = Done(mips, picture, format, 0);
		const UINT block = BlockSize(format.codec);
		for (UINT level = 1; level < 9; level++) {
			const UINT side = 256u >> level;
			const std::vector<uint8_t> data = Read(job.to.Get(), level, block);
			for (const Texel &c : Decode(data.data(), (side + 3) / 4 * block, side, side, format.codec).texels)
				CHECK(std::abs(c[0] - (format.srgb ? 188 : 127.5)) <= (format.codec == 7 ? 1.5 : 5) && c[3] == 255);
		}
	}
	printf("PASS sRGB is averaged as light\n");
}

// Binds all that a pass binds something else to, with a range of a constant
// buffer and a counter, and predicates the rest away:
static void LeavesTheContextAlone(TextureMips &mips)
{
	static const char source[] = "cbuffer C : register(b0) { uint4 value; } Buffer<uint> t : register(t0);"
			"struct S { uint v; }; AppendStructuredBuffer<S> a : register(u0); RWBuffer<uint> b : register(u1), c : register(u2);"
			"[numthreads(1, 1, 1)] void main() { S s; s.v = value.x + t[0]; a.Append(s); b[0] = value.y; c[0] = value.z; }";
	ComPtr<ID3DBlob> code;
	ComPtr<ID3D11ComputeShader> shader, shader_after;
	ComPtr<ID3D11DeviceContext1> newer;
	ComPtr<ID3D11Buffer> constants, constants_after, buffers[4], count;
	ComPtr<ID3D11ShaderResourceView> view, view_after;
	ID3D11UnorderedAccessView *targets[3] = {}, *targets_after[3] = {};
	const UINT initial[3] = { 5, 0, 0 };
	UINT values[256 * 4 * 2] = {}, first = 64, length = 64;
	D3D11_MAPPED_SUBRESOURCE map;

	CHECK(SUCCEEDED(context.As(&newer)));
	CHECK(SUCCEEDED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, nullptr)));
	CHECK(SUCCEEDED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)));
	values[64 * 4] = 70;
	values[64 * 4 + 1] = 71;
	values[64 * 4 + 2] = 72;
	D3D11_BUFFER_DESC desc{ sizeof(values), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
	D3D11_SUBRESOURCE_DATA data{ values };
	CHECK(SUCCEEDED(device->CreateBuffer(&desc, &data, &constants)));
	const UINT seven = 7;
	data.pSysMem = &seven;
	desc = { 4, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
	CHECK(SUCCEEDED(device->CreateBuffer(&desc, &data, &buffers[3])));
	const D3D11_SHADER_RESOURCE_VIEW_DESC of_view{ DXGI_FORMAT_R32_UINT, D3D11_SRV_DIMENSION_BUFFER, { { { 0 }, { 1 } } } };
	CHECK(SUCCEEDED(device->CreateShaderResourceView(buffers[3].Get(), &of_view, &view)));
	for (UINT i = 0; i < 3; i++) {
		D3D11_UNORDERED_ACCESS_VIEW_DESC of_target{ i ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_UNKNOWN, D3D11_UAV_DIMENSION_BUFFER };
		of_target.Buffer = { 0, 16, i ? 0u : D3D11_BUFFER_UAV_FLAG_APPEND };
		desc = { 64, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, i ? 0u : D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4 };
		CHECK(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &buffers[i])));
		CHECK(SUCCEEDED(device->CreateUnorderedAccessView(buffers[i].Get(), &of_target, &targets[i])));
	}
	ComPtr<ID3D11Predicate> predicate, predicate_after;
	const D3D11_QUERY_DESC query{ D3D11_QUERY_OCCLUSION_PREDICATE, 0 };
	CHECK(SUCCEEDED(device->CreatePredicate(&query, &predicate)));
	context->Begin(predicate.Get());
	context->End(predicate.Get());

	context->CSSetShader(shader.Get(), nullptr, 0);
	newer->CSSetConstantBuffers1(0, 1, constants.GetAddressOf(), &first, &length);
	context->CSSetShaderResources(0, 1, view.GetAddressOf());
	context->CSSetUnorderedAccessViews(0, 3, targets, initial);
	context->SetPredication(predicate.Get(), FALSE);

	const TextureMips::Job job = Done(mips, Make(Kind::Cloth, 1024, 1024), kBc7Srgb, 0);
	CHECK(job.color > 42); // Nothing was skipped

	BOOL value = TRUE;
	context->GetPredication(&predicate_after, &value);
	CHECK(predicate_after == predicate && !value);
	context->SetPredication(nullptr, FALSE);
	first = length = 0;
	context->CSGetShader(&shader_after, nullptr, nullptr);
	newer->CSGetConstantBuffers1(0, 1, &constants_after, &first, &length);
	context->CSGetShaderResources(0, 1, &view_after);
	context->CSGetUnorderedAccessViews(0, 3, targets_after);
	CHECK(shader_after == shader && constants_after == constants && first == 64 && length == 64 && view_after == view);
	for (UINT i = 0; i < 3; i++)
		CHECK(targets_after[i] == targets[i]);
	// And it still does what it is there for, with the counter going on:
	context->Dispatch(1, 1, 1);
	desc = { 64, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ };
	CHECK(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &count)));
	context->CopyStructureCount(count.Get(), 0, targets[0]);
	CHECK(SUCCEEDED(context->Map(count.Get(), 0, D3D11_MAP_READ, 0, &map)));
	CHECK(*(const UINT*)map.pData == 6);
	context->Unmap(count.Get(), 0);
	context->CopyResource(count.Get(), buffers[0].Get());
	CHECK(SUCCEEDED(context->Map(count.Get(), 0, D3D11_MAP_READ, 0, &map)));
	CHECK(((const UINT*)map.pData)[5] == 77);
	context->Unmap(count.Get(), 0);

	// With nothing bound, nothing is afterwards:
	context->ClearState();
	Done(mips, Make(Kind::Cloth, 256, 256), kBc7Srgb, 1);
	for (UINT i = 0; i < 3; i++) {
		targets[i]->Release();
		targets_after[i]->Release();
	}
	context->CSGetUnorderedAccessViews(0, 3, targets);
	CHECK(!targets[0] && !targets[1] && !targets[2]);
	context->CSGetShader(shader.ReleaseAndGetAddressOf(), nullptr, nullptr);
	context->CSGetShaderResources(0, 1, view.ReleaseAndGetAddressOf());
	context->CSGetConstantBuffers(0, 1, constants.ReleaseAndGetAddressOf());
	CHECK(!shader && !view && !constants);
	printf("PASS the context is left as it was\n");
}

// The time of the card itself, and of the calls:
static void Measure(TextureMips &mips, const char *what, DXGI_FORMAT format, UINT side, UINT level, uint64_t texels, ID3D11Texture2D *from, bool first)
{
	ComPtr<ID3D11Query> disjoint, begin, end;
	D3D11_QUERY_DESC query{ D3D11_QUERY_TIMESTAMP_DISJOINT };
	device->CreateQuery(&query, &disjoint);
	query.Query = D3D11_QUERY_TIMESTAMP;
	device->CreateQuery(&query, &begin);
	device->CreateQuery(&query, &end);

	TextureMips::Job job;
	const UINT levels = TextureMips::Levels(device.Get(), format, side, side);
	double longest = 0, sum = 0, start = Milliseconds();
	job.from = from;
	job.to = Texture(format, side >> level, side >> level, levels - level);
	job.level = level;
	const double created = Milliseconds() - start;
	context->Begin(disjoint.Get());
	context->End(begin.Get());
	unsigned runs = 0;
	while (!job.done) {
		start = Milliseconds();
		CHECK(mips.Run(context.Get(), job, texels));
		const double took = Milliseconds() - start;
		longest = std::max(longest, took);
		sum += took;
		runs++;
		if (first) {
			start = Milliseconds();
			context->Flush();
			printf("  the first call took %.1f ms, sending it %.1f ms\n", took, Milliseconds() - start);
			first = false;
		}
	}
	context->End(end.Get());
	context->End(disjoint.Get());
	start = Milliseconds();
	Finish(mips, job);
	const double waited = Milliseconds() - start;
	D3D11_QUERY_DATA_TIMESTAMP_DISJOINT rate;
	UINT64 a = 0, b = 0;
	while (context->GetData(disjoint.Get(), &rate, sizeof(rate), 0) != S_OK) Sleep(0);
	while (context->GetData(begin.Get(), &a, sizeof(a), 0) != S_OK) Sleep(0);
	while (context->GetData(end.Get(), &b, sizeof(b), 0) != S_OK) Sleep(0);
	printf("%-20s %5u from level %u: %6.2f ms on the card, %u runs of %.3f ms at most, %.3f in all, creating %.3f, answer after %.1f; color %.1f dB, alpha %.1f\n",
			what, side, level, (b - a) * 1000.0 / rate.Frequency, runs, longest, sum, created, waited, job.color, job.alpha);
}

static int Card()
{
	TextureMips mips;
	const double start = Milliseconds();
	Wait(mips, DXGI_FORMAT_BC7_UNORM_SRGB);
	printf("Compiled in %.0f ms\n", Milliseconds() - start);
	const Picture picture = Make(Kind::Cloth, 1024, 1024);
	const std::vector<uint8_t> piece = Encode(picture, 7);
	bool first = true;
	for (const UINT side : { 1024u, 2048u, 4096u, 8192u }) {
		std::vector<uint8_t> blocks((size_t)side * side);
		for (UINT y = 0; y < side / 4; y++) {
			for (UINT x = 0; x < side / 1024; x++)
				memcpy(&blocks[(size_t)y * side * 4 + x * 4096], &piece[(size_t)(y % 256) * 4096], 4096);
		}
		const ComPtr<ID3D11Texture2D> from = Texture(DXGI_FORMAT_BC7_UNORM_SRGB, side, side, 1, &blocks);
		for (const UINT level : { 0u, 1u, 2u, 0u, 1u, 2u }) {
			Measure(mips, "BC7 sRGB", DXGI_FORMAT_BC7_UNORM_SRGB, side, level, 4 << 20, from.Get(), first);
			first = false;
		}
	}
	return 0;
}

static int Run()
{
	TextureMips mips;
	const Case cases[] = {
		{ "cloth, whole chain", Kind::Cloth, kBc7Srgb, 1024, 1024, 0, 11, 43, 99 },
		{ "cloth, linear", Kind::Cloth, kBc7, 1024, 1024, 0, 11, 45, 99 },
		{ "cloth, a quarter", Kind::Cloth, kBc7Srgb, 2048, 1024, 2, 12, 41, 99 },
		{ "cloth, several tiles", Kind::Cloth, kBc7Srgb, 4096, 2048, 1, 13, 43, 99 },
		{ "normals", Kind::Normal, kBc7, 1024, 1024, 0, 11, 31.5, 99 },
		{ "mask", Kind::Mask, kBc7, 1024, 1024, 0, 11, 34, 34 },
		{ "cutout", Kind::Cutout, kBc7Srgb, 1024, 1024, 0, 11, 36.5, 38 },
		{ "wide", Kind::Cloth, kBc7Srgb, 2048, 32, 0, 12, 43, 99 },
		{ "one block high", Kind::Cloth, kBc7Srgb, 512, 4, 0, 10, 46, 99 },
		{ "halves three times", Kind::Cloth, kBc7Srgb, 1000, 1000, 0, 4, 43, 99 },
		{ "larger than a tile", Kind::Cloth, kBc7Srgb, 3000, 2056, 0, 4, 43, 99 },
		{ "cloth", Kind::Cloth, kBc1Srgb, 1024, 1024, 0, 11, 38, 99 },
		{ "cloth, linear", Kind::Cloth, kBc1, 1024, 512, 1, 11, 38, 99 },
		{ "cloth", Kind::Cloth, kBc3, 1024, 1024, 1, 11, 38, 99 },
		{ "cutout", Kind::Cutout, kBc3, 1024, 1024, 0, 11, 38, 38.5 },
		{ "mask", Kind::Mask, kBc4, 1024, 1024, 0, 11, 42, 99 },
		{ "normals", Kind::Normal, kBc5, 1024, 1024, 0, 11, 34, 99 },
	};
	for (const Case &test : cases)
		Makes(mips, test);
	printf("PASS every level is the average of the first one\n");
	Judges(mips);
	AveragesLight(mips);
	LeavesTheContextAlone(mips);

	// What is no block compression, or not of whole blocks, is not touched:
	CHECK(TextureMips::Levels(device.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 1024, 1024) == 1);
	CHECK(TextureMips::Levels(device.Get(), DXGI_FORMAT_BC6H_UF16, 1024, 1024) == 1);
	CHECK(TextureMips::Levels(device.Get(), DXGI_FORMAT_BC5_SNORM, 1024, 1024) == 1);
	CHECK(TextureMips::Levels(device.Get(), DXGI_FORMAT_BC7_UNORM, 1022, 1024) == 1);
	CHECK(TextureMips::Levels(device.Get(), DXGI_FORMAT_BC7_UNORM, 1028, 516) == 3);
	mips.Rest();
	Makes(mips, cases[0]);
	printf("PASS texture mips\n");
	return 0;
}

int main(int argc, char **argv)
{
	const bool card = argc > 1 && !strcmp(argv[1], "--card");
	wchar_t path[MAX_PATH];

	setvbuf(stdout, nullptr, _IONBF, 0);
	if (!card)
		TextureMips::driver_ms = 0;
	// The folder this runs in has the runtime just built, under the same name:
	GetSystemDirectoryW(path, MAX_PATH);
	wcscat_s(path, L"\\d3d11.dll");
	const HMODULE module = LoadLibraryW(path);
	const auto create = module ? (PFN_D3D11_CREATE_DEVICE)GetProcAddress(module, "D3D11CreateDevice") : nullptr;
	CHECK(create && SUCCEEDED(create(nullptr, card ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
			D3D11_SDK_VERSION, &device, nullptr, &context)));
	return card ? Card() : Run();
}
