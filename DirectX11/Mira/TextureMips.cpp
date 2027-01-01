#include "TextureMips.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace Mira {

namespace {

// Levels one pass makes, which is as far as the 64 x 64 texels of a group go:
constexpr UINT kAtOnce = 4, kGroup = 64;
// The side of what one dispatch reads, whole groups and whole blocks in every
// level it makes:
constexpr UINT kTile = 2048;
// The blocks of a tile. The first level is on the left, the others below each
// other on the right, as in the shader:
constexpr UINT kBlocksWide = kTile / 8 * 3 / 2, kBlocksHigh = kTile / 8;
constexpr UINT kSums = 3 * sizeof(uint64_t);
constexpr UINT kPlace[kAtOnce][2] = { { 0, 0 }, { kTile / 8, 0 }, { kTile / 8, kTile / 16 }, { kTile / 8, kTile / 16 + kTile / 32 } };

constexpr char kSource[] = R"(
cbuffer Tile : register(b0)
{
	uint2 origin; // Of this tile
	uint2 size;   // Of the level it is read from
	uint kept;    // Bit n: the level n + 1 below it is wanted
	uint srgb;
	uint onward;  // The averages are needed for the levels after these
	uint unused;
};
Texture2D<float4> Source : register(t0);
RWTexture2D<BLOCK> Blocks : register(u0);
RWTexture2D<float4> Onward : register(u1);
RWByteAddressBuffer Errors : register(u2);

// The averages of the four levels, one after the other. How far off the blocks
// made from them are, in quarters of a squared step of 8 bits, and how many of
// them have anything to get wrong:
groupshared float4 averages[1024 + 256 + 64 + 16];
groupshared uint color_error, alpha_error, detailed;
static const uint kStart[4] = { 0, 1024, 1280, 1344 };
static const uint2 kPlace[4] = { uint2(0, 0), uint2(256, 0), uint2(256, 128), uint2(256, 192) };

static uint2 corner;
static float4 px[16];

uint2 SizeOf(uint level) { return max(size >> (level + 1), 1); }

// A side of one texel stays one, and a block may reach past the end:
float4 Average(uint level, uint2 at)
{
	at = min(at, SizeOf(level) - 1 - min(corner >> (level + 1), SizeOf(level) - 1));
	return averages[kStart[level] + at.y * (32u >> level) + at.x];
}

float Curve(float c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 1 / 2.4) - 0.055; }

float4 Stored(float4 c)
{
	c = saturate(c);
	if (srgb)
		c.rgb = float3(Curve(c.r), Curve(c.g), Curve(c.b));
	return c * 255;
}

// How the channels of the texels change together:
float4x4 Spread(float4 mean)
{
	float4x4 spread = 0;
	[loop] for (uint i = 0; i < 16; i++) {
		const float4 d = px[i] - mean;
		spread[0] += d.x * d;
		spread[1] += d.y * d;
		spread[2] += d.z * d;
		spread[3] += d.w * d;
	}
	return spread;
}

// The direction that most of that is along. Of the channels given:
float4 Along(float4x4 spread, float4 used)
{
	const float4 on_its_own = float4(spread[0].x, spread[1].y, spread[2].z, spread[3].w) * used;
	const float most = max(max(on_its_own.x, on_its_own.y), max(on_its_own.z, on_its_own.w));
	// From the channel that changes most, so that the signs are right:
	float4 along = (most == on_its_own.x ? spread[0] : most == on_its_own.y ? spread[1] : most == on_its_own.z ? spread[2] : spread[3]) * used;
	[unroll] for (uint i = 0; i < 4; i++) {
		along = mul(along, spread) * used;
		along *= rsqrt(max(dot(along, along), 1e-20));
	}
	return along;
}

// The ends of the line through the texels in that direction:
void Ends(float4 mean, float4 along, out float4 first, out float4 last)
{
	float low = 0, high = 0;
	[loop] for (uint i = 0; i < 16; i++) {
		const float t = dot(px[i] - mean, along);
		low = min(low, t);
		high = max(high, t);
	}
	first = mean + along * low;
	last = mean + along * high;
}

float4 Mean()
{
	float4 mean = 0;
	[loop] for (uint i = 0; i < 16; i++)
		mean += px[i] / 16;
	return mean;
}

// Least squares: the ends that suit the weights the texels got.
struct Fit { float aa, ab, bb; float4 a, b; };

void Add(inout Fit fit, float weight, float4 c)
{
	fit.aa += (1 - weight) * (1 - weight);
	fit.ab += (1 - weight) * weight;
	fit.bb += weight * weight;
	fit.a += (1 - weight) * c;
	fit.b += weight * c;
}

void Solve(Fit fit, inout float4 first, inout float4 last)
{
	const float det = fit.aa * fit.bb - fit.ab * fit.ab;
	if (abs(det) > 1e-4) {
		first = (fit.bb * fit.a - fit.ab * fit.b) / det;
		last = (fit.aa * fit.b - fit.ab * fit.a) / det;
	}
}

#if FORMAT == 7

// 7 bits and one they share, which decides whether alpha can be 0 or 255.
// Where it is that throughout, it stays exactly that:
void Quantize(float4 c, float solid, out float4 steps, out uint shared_bit)
{
	c = clamp(c, 0, 255);
	const float4 even = clamp(round(c / 2), 0, 127), odd = clamp(round((c - 1) / 2), 0, 127);
	const float4 from_even = even * 2 - c, from_odd = odd * 2 + 1 - c;
	shared_bit = solid == 255 ? 1 : solid == 0 ? 0 : dot(from_odd, from_odd) < dot(from_even, from_even) ? 1 : 0;
	steps = shared_bit ? odd : even;
}

float4 Between(float4 first, float4 last, float weight) { return floor(((64 - weight) * first + weight * last + 32) / 64); }

// In 64ths, what the format gives for 16 and for 4 steps, without tables:
float Weight(float step) { return floor((step * 64 + 7) / 15); }
float WeightOfFour(float step) { return floor((step * 64 + 1) / 3); }

// Mode 6: one line through color and alpha, with 16 steps on it.
void Together(float4 mean, float4x4 spread, inout uint4 best, inout float2 error)
{
	float4 first, last;
	Ends(mean, Along(spread, 1), first, last);
	const float solid = mean.a > 254.99 ? 255 : mean.a < 0.01 ? 0 : 1;

	[loop] for (uint turn = 0; turn < 2; turn++) {
		float4 from, to;
		uint p, q;
		Quantize(first, solid, from, p);
		Quantize(last, solid, to, q);
		const float4 start = from * 2 + p, end = to * 2 + q;
		const float length_ = max(dot(end - start, end - start), 1e-6);
		uint2 steps = 0;
		float2 off = 0;
		Fit fit = (Fit)0;
		[loop] for (uint i = 0; i < 16; i++) {
			const float t = saturate(dot(px[i] - start, end - start) / length_) * 64;
			float step = floor(t * 15 / 64);
			if (step < 15 && Weight(step + 1) + Weight(step) < 2 * t)
				step++;
			const float weight = Weight(step);
			const float4 d = Between(start, end, weight) - px[i];
			off += float2(dot(d.rgb, d.rgb), d.a * d.a);
			Add(fit, weight / 64, px[i]);
			if (i < 8)
				steps.x |= (uint)step << i * 4;
			else
				steps.y |= (uint)step << (i - 8) * 4;
		}
		if (off.x + off.y < error.x + error.y) {
			error = off;
			uint4 a = (uint4)from, b = (uint4)to;
			// The highest bit of the first step is not stored, so it has to be 0:
			if (steps.x & 8) {
				a = (uint4)to; b = (uint4)from;
				const uint r = p;
				p = q; q = r;
				steps = ~steps;
			}
			best.x = 0x40 | a.r << 7 | b.r << 14 | a.g << 21 | b.g << 28;
			best.y = b.g >> 4 | a.b << 3 | b.b << 10 | a.a << 17 | b.a << 24 | p << 31;
			best.z = q | (steps.x & 7) << 1 | (steps.x & 0xfffffff0);
			best.w = steps.y;
		}
		Solve(fit, first, last);
	}
}

// Mode 5: one channel by itself and the other three along a line, with four
// steps each. For what goes two ways at once, such as the slopes of a relief.
void Apart(uint channel, float4 mean, float4x4 spread, inout uint4 best, inout float2 error)
{
	const float4 alone = float4(channel == 0, channel == 1, channel == 2, channel == 3);
	float4 first, last;
	Ends(mean, Along(spread, 1 - alone), first, last);
	float4 low = 255, high = 0; // Only the channel counts
	[loop] for (uint k = 0; k < 16; k++) {
		low = min(low, px[k]);
		high = max(high, px[k]);
	}

	[loop] for (uint turn = 0; turn < 2; turn++) {
		const float4 from = round(clamp(first, 0, 255) * 127 / 255), to = round(clamp(last, 0, 255) * 127 / 255);
		const float4 start = (from * 2 + floor(from / 64)) * (1 - alone), end = (to * 2 + floor(to / 64)) * (1 - alone);
		const float4 least = round(clamp(low, 0, 255)) * alone, most = round(clamp(high, 0, 255)) * alone;
		const float length_ = max(dot(end - start, end - start), 1e-6), range = dot(most - least, 1);
		uint2 steps = 0;
		float2 off = 0;
		Fit fit = (Fit)0, own = (Fit)0;
		[loop] for (uint i = 0; i < 16; i++) {
			const float step = round(saturate(dot(px[i] - start, end - start) / length_) * 3);
			const float own_step = range ? round(saturate(dot(px[i] - least, alone) / range) * 3) : 0;
			const float weight = WeightOfFour(step), own_weight = WeightOfFour(own_step);
			const float4 d = Between(start, end, weight) + Between(least, most, own_weight) - px[i];
			off += float2(dot(d.rgb, d.rgb), d.a * d.a);
			Add(fit, weight / 64, px[i]);
			Add(own, own_weight / 64, px[i]);
			steps |= uint2(step, own_step) << i * 2;
		}
		if (off.x + off.y < error.x + error.y) {
			error = off;
			// The channel is stored in the place of alpha, and alpha in its place:
			uint4 a = (uint4)from, b = (uint4)to;
			a.rgb = alone.rgb ? a.aaa : a.rgb;
			b.rgb = alone.rgb ? b.aaa : b.rgb;
			a.a = (uint)dot(least, 1);
			b.a = (uint)dot(most, 1);
			if (steps.x & 2) {
				const uint3 c = a.rgb;
				a.rgb = b.rgb; b.rgb = c;
				steps.x = ~steps.x;
			}
			if (steps.y & 2) {
				const uint c = a.a;
				a.a = b.a; b.a = c;
				steps.y = ~steps.y;
			}
			steps = (steps & 1) | (steps >> 1 & ~1u);
			best.x = 0x20 | (channel + 1 & 3) << 6 | a.r << 8 | b.r << 15 | a.g << 22 | b.g << 29;
			best.y = b.g >> 3 | a.b << 4 | b.b << 11 | a.a << 18 | b.a << 26;
			best.z = b.a >> 6 | steps.x << 2;
			best.w = steps.x >> 30 | steps.y << 1;
		}
		Solve(fit, first, last);
		Solve(own, low, high);
	}
}

uint4 Encode(out float2 error)
{
	const float4 mean = Mean();
	const float4x4 spread = Spread(mean);
	const float4 on_its_own = float4(spread[0].x, spread[1].y, spread[2].z, spread[3].w);
	uint4 best = 0;

	error = 1e30;
	Together(mean, spread, best, error);

	// What would be left with each channel apart, if the texels were spread
	// evenly along the line. The best of them is tried if it may be better:
	float least = 1e30;
	uint channel = 0;
	[loop] for (uint i = 0; i < 4; i++) {
		const float4 used = float4(i != 0, i != 1, i != 2, i != 3), along = Along(spread, used);
		const float left = dot(on_its_own, used) - dot(mul(along, spread), along) * 8 / 9 + dot(on_its_own, 1 - used) / 9;
		if (left < least) {
			least = left;
			channel = i;
		}
	}
	if (least < error.x + error.y)
		Apart(channel, mean, spread, best, error);
	return best;
}

#else

// Eight steps between the least and the most of a channel:
uint2 Channel(uint channel, inout float error)
{
	float low = 255, high = 0;
	uint i;
	[loop] for (i = 0; i < 16; i++) {
		low = min(low, px[i][channel]);
		high = max(high, px[i][channel]);
	}
	low = round(low);
	high = round(high);
	uint2 block = uint2((uint)high | (uint)low << 8, 0);
	[unroll] for (i = 0; i < 16; i++) {
		const float step = clamp(round((px[i][channel] - low) * 7 / max(high - low, 1)), 0, 7);
		const float d = low + (high - low) * step / 7 - px[i][channel];
		const uint code = high == low || step == 7 ? 0 : step == 0 ? 1 : 8 - (uint)step;
		const uint at = 16 + i * 3;
		block[at / 32] |= code << at % 32;
		if (at % 32 > 29)
			block[1] |= code >> (32 - at % 32);
		error += d * d;
	}
	return block;
}

// Four steps between two colors of 5, 6 and 5 bits. Without alpha:
uint2 Color(inout float error)
{
	const float3 top = float3(31, 63, 31);
	const float4 mean = Mean();
	float4 first, last;
	Ends(mean, Along(Spread(mean), float4(1, 1, 1, 0)), first, last);

	uint2 best = 0;
	float best_off = 1e30;
	[loop] for (uint turn = 0; turn < 2; turn++) {
		const float3 from = round(clamp(first.rgb, 0, 255) / 255 * top), to = round(clamp(last.rgb, 0, 255) / 255 * top);
		const float3 start = from * float3(8, 4, 8) + floor(from / float3(4, 16, 4));
		const float3 along = to * float3(8, 4, 8) + floor(to / float3(4, 16, 4)) - start;
		const float length_ = max(dot(along, along), 1e-6);
		uint codes = 0;
		float off = 0;
		Fit fit = (Fit)0;
		[loop] for (uint i = 0; i < 16; i++) {
			const float step = round(saturate(dot(px[i].rgb - start, along) / length_) * 3);
			const float3 d = start + along * step / 3 - px[i].rgb;
			off += dot(d, d);
			Add(fit, step / 3, px[i]);
			codes |= (step == 0 ? 0 : step == 3 ? 1 : (uint)step + 1) << i * 2;
		}
		if (off < best_off) {
			best_off = off;
			uint a = (uint)from.r << 11 | (uint)from.g << 5 | (uint)from.b, b = (uint)to.r << 11 | (uint)to.g << 5 | (uint)to.b;
			// The larger one first, or the fourth color is black:
			if (a < b) {
				const uint c = a;
				a = b; b = c;
				codes ^= 0x55555555;
			}
			best = uint2(a | b << 16, a == b ? 0 : codes);
		}
		Solve(fit, first, last);
	}
	error += best_off;
	return best;
}

BLOCK Encode(out float2 error)
{
	error = 0;
#if FORMAT == 1
	// Its alpha is not encoded. A texture that has any does not pass:
	[loop] for (uint i = 0; i < 16; i++)
		error.y += (255 - px[i].a) * (255 - px[i].a);
	return Color(error.x);
#elif FORMAT == 3
	const uint2 alpha = Channel(3, error.y);
	return uint4(alpha, Color(error.x));
#elif FORMAT == 4
	return Channel(0, error.x);
#else
	const uint2 red = Channel(0, error.x);
	return uint4(red, Channel(1, error.x));
#endif
}

#endif

void Count(uint at, uint value)
{
	uint before;
	Errors.InterlockedAdd(at, value, before);
	if (before + value < before)
		Errors.InterlockedAdd(at + 4, 1);
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 id : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint i, level;

	corner = origin + group.xy * 64;
	if (!index)
		color_error = alpha_error = detailed = 0;
	[loop] for (i = 0; i < 16; i++) {
		const uint2 at = id.xy * 4 + uint2(i % 4, i / 4);
		const uint2 from = corner + at * 2;
		averages[at.y * 32 + at.x] = (Source.Load(int3(min(from, size - 1), 0))
				+ Source.Load(int3(min(from + uint2(1, 0), size - 1), 0))
				+ Source.Load(int3(min(from + uint2(0, 1), size - 1), 0))
				+ Source.Load(int3(min(from + uint2(1, 1), size - 1), 0))) / 4;
	}
	GroupMemoryBarrierWithGroupSync();
	[unroll] for (level = 1; level < 4; level++) {
		const uint side = 32 >> level;
		for (i = index; i < side * side; i += 64) {
			const uint2 from = uint2(i % side, i / side) * 2;
			averages[kStart[level] + i] = (Average(level - 1, from) + Average(level - 1, from + uint2(1, 0))
					+ Average(level - 1, from + uint2(0, 1)) + Average(level - 1, from + uint2(1, 1))) / 4;
		}
		GroupMemoryBarrierWithGroupSync();
	}

	// The first level has a block for every thread, the others 21 together:
	[loop] for (uint turn = 0; turn < 2; turn++) {
		uint number = index;
		level = 0;
		if (turn) {
			if (index > 20)
				break;
			level = index < 16 ? 1 : index < 20 ? 2 : 3;
			number -= index < 16 ? 0 : index < 20 ? 16 : 20;
		}
		const uint across = 8u >> level;
		const uint2 block = uint2(number % across, number / across);
		const uint2 at = (corner - origin >> (level + 3)) + block;
		if (!(kept >> level & 1) || any((corner >> (level + 1)) + block * 4 >= SizeOf(level)))
			continue;
		float4 low = 255, high = 0;
		[loop] for (i = 0; i < 16; i++) {
			px[i] = Stored(Average(level, block * 4 + uint2(i % 4, i / 4)));
			low = min(low, px[i]);
			high = max(high, px[i]);
		}
		float2 error;
		Blocks[kPlace[level] + at] = Encode(error);
		InterlockedAdd(color_error, (uint)(error.x * 4 + 0.5));
		InterlockedAdd(alpha_error, (uint)(error.y * 4 + 0.5));
		InterlockedAdd(detailed, any(high - low > 2) || error.x + error.y > 64 ? 1 : 0);
	}
	GroupMemoryBarrierWithGroupSync();
	if (!index) {
		Count(0, color_error);
		Count(8, alpha_error);
		Count(16, detailed);
	}
	if (onward && index < 16)
		Onward[(corner >> 4) + uint2(index % 4, index / 4)] = averages[kStart[3] + index];
}
)";

struct Constants {
	UINT origin[2], size[2], kept, srgb, onward, unused;
};

struct Codec {
	const char *name; // Of the format in the shader
	unsigned color, alpha; // The channels it keeps
	UINT bytes;
	DXGI_FORMAT linear, srgb;
};

constexpr Codec kCodecs[] = {
	{ "7", 3, 1, 16, DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_BC7_UNORM_SRGB },
	{ "1", 3, 1, 8, DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_BC1_UNORM_SRGB },
	{ "3", 3, 1, 16, DXGI_FORMAT_BC3_UNORM, DXGI_FORMAT_BC3_UNORM_SRGB },
	{ "4", 1, 0, 8, DXGI_FORMAT_BC4_UNORM, DXGI_FORMAT_BC4_UNORM },
	{ "5", 2, 0, 16, DXGI_FORMAT_BC5_UNORM, DXGI_FORMAT_BC5_UNORM },
};

int CodecOf(DXGI_FORMAT format)
{
	for (int i = 0; i < (int)std::size(kCodecs); i++) {
		if (format == kCodecs[i].linear || format == kCodecs[i].srgb)
			return i;
	}
	return -1;
}

UINT Side(UINT side, UINT level)
{
	return std::max(side >> level, 1u);
}

// What the game has bound where a pass binds its own, and a predicate, which
// would skip it:
class Borrowed {
public:
	explicit Borrowed(ID3D11DeviceContext *context) : context(context)
	{
		context->GetPredication(&predicate, &value);
		if (predicate)
			context->SetPredication(nullptr, FALSE);
		context->CSGetShader(&shader, instances, &count);
		context->CSGetShaderResources(0, 1, &view);
		context->CSGetUnorderedAccessViews(0, 3, targets);
		if (SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&newer))))
			newer->CSGetConstantBuffers1(0, 1, &buffer, &first, &length);
		else
			context->CSGetConstantBuffers(0, 1, &buffer);
	}

	~Borrowed()
	{
		ID3D11UnorderedAccessView *const none[3] = {};
		const UINT keep[3] = { (UINT)-1, (UINT)-1, (UINT)-1 };

		context->CSSetUnorderedAccessViews(0, 3, none, keep);
		context->CSSetShaderResources(0, 1, view.GetAddressOf());
		context->CSSetUnorderedAccessViews(0, 3, targets, keep);
		// A range only where there was one, as not every driver has them:
		if (newer && buffer && (first || length != 4096))
			newer->CSSetConstantBuffers1(0, 1, buffer.GetAddressOf(), &first, &length);
		else
			context->CSSetConstantBuffers(0, 1, buffer.GetAddressOf());
		context->CSSetShader(shader.Get(), instances, count);
		if (predicate)
			context->SetPredication(predicate.Get(), value);
		for (ID3D11UnorderedAccessView *target : targets) {
			if (target)
				target->Release();
		}
		for (UINT i = 0; i < count; i++) {
			if (instances[i])
				instances[i]->Release();
		}
	}

	Borrowed(const Borrowed&) = delete;
	Borrowed& operator=(const Borrowed&) = delete;

private:
	ID3D11DeviceContext *context;
	ComPtr<ID3D11DeviceContext1> newer;
	ComPtr<ID3D11Predicate> predicate;
	BOOL value = FALSE;
	ComPtr<ID3D11ComputeShader> shader;
	ID3D11ClassInstance *instances[256] = {};
	UINT count = 256;
	ComPtr<ID3D11ShaderResourceView> view;
	ID3D11UnorderedAccessView *targets[3] = {};
	ComPtr<ID3D11Buffer> buffer;
	UINT first = 0, length = 4096;
};

} // namespace

struct TextureMips::Shader {
	std::atomic<Answer> answer{ Answer::Pending };
	ComPtr<ID3D11ComputeShader> shader;
};

UINT TextureMips::Levels(ID3D11Device *device, DXGI_FORMAT format, UINT width, UINT height)
{
	UINT levels = 1;

	if (CodecOf(format) < 0 || width % 4 || height % 4 || device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0
			|| (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED))
		return 1;
	while ((width > 1 || height > 1) && (width == 1 || !(width % 2)) && (height == 1 || !(height % 2))) {
		width = Side(width, 1);
		height = Side(height, 1);
		levels++;
	}
	return levels;
}

void TextureMips::Use(ID3D11Device *to)
{
	ComPtr<IUnknown> other;

	if (to == last)
		return;
	to->QueryInterface(IID_PPV_ARGS(&other));
	if (identity != other) {
		const unsigned next = generation + 1;
		*this = TextureMips();
		generation = next;
		identity = other;
		device = to;
	}
	last = to;
}

TextureMips::Answer TextureMips::Prepare(ID3D11Device *from, DXGI_FORMAT format)
{
	const int codec = CodecOf(format);

	if (codec < 0)
		return Answer::Failed;
	Use(from);
	std::shared_ptr<Shader> &shader = shaders[codec];
	if (shader)
		return shader->answer;
	shader = std::make_shared<Shader>();

	// The thread has no way out, so neither has the module it runs in:
	HMODULE module;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)&kCodecs, &module);
	std::thread([shader, codec, from = device] {
		const D3D_SHADER_MACRO macros[] = { { "FORMAT", kCodecs[codec].name },
				{ "BLOCK", kCodecs[codec].bytes == 8 ? "uint2" : "uint4" }, {} };
		ComPtr<ID3DBlob> code, messages;

		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		HRESULT hr = D3DCompile(kSource, sizeof(kSource) - 1, "TextureMips", macros, nullptr, "main", "cs_5_0", 0, 0, &code, &messages);
		if (SUCCEEDED(hr))
			hr = from->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader->shader);
		else if (messages)
			OutputDebugStringA((const char*)messages->GetBufferPointer());
		if (SUCCEEDED(hr))
			Sleep(driver_ms);
		shader->answer = SUCCEEDED(hr) ? Answer::There : Answer::Failed;
	}).detach();
	return Answer::Pending;
}

// A place for averages of at least this size:
bool TextureMips::Room(Averages &to, UINT width, UINT height)
{
	if (to.target && to.width >= width && to.height >= height)
		return true;
	width = std::max(width, to.width);
	height = std::max(height, to.height);
	to = {};
	const D3D11_TEXTURE2D_DESC desc{ width, height, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT,
			D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS };
	if (FAILED(device->CreateTexture2D(&desc, nullptr, &to.texture))
			|| FAILED(device->CreateShaderResourceView(to.texture.Get(), nullptr, &to.view))
			|| FAILED(device->CreateUnorderedAccessView(to.texture.Get(), nullptr, &to.target)))
		return false;
	to.width = width;
	to.height = height;
	return true;
}

bool TextureMips::Begin(ID3D11DeviceContext *context, Job &job)
{
	constexpr UINT none[4] = {};
	ComPtr<ID3D11Device> from;

	job.from->GetDevice(&from);
	Use(from.Get());
	job.from->GetDesc(&job.desc);
	const int codec = CodecOf(job.desc.Format);
	job.levels = Levels(device.Get(), job.desc.Format, job.desc.Width, job.desc.Height);
	if (codec < 0 || job.level >= job.levels || !shaders[codec] || shaders[codec]->answer != Answer::There)
		return false;

	if (!constants) {
		const D3D11_BUFFER_DESC desc{ sizeof(Constants), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE };
		if (FAILED(device->CreateBuffer(&desc, nullptr, &constants)))
			return false;
	}
	if (!errors_target) {
		const D3D11_BUFFER_DESC desc{ kSums, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS };
		D3D11_UNORDERED_ACCESS_VIEW_DESC view{ DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER };
		view.Buffer = { 0, kSums / 4, D3D11_BUFFER_UAV_FLAG_RAW };
		errors.Reset();
		if (FAILED(device->CreateBuffer(&desc, nullptr, &errors))
				|| FAILED(device->CreateUnorderedAccessView(errors.Get(), &view, &errors_target)))
			return false;
	}
	Blocks &place = blocks[kCodecs[codec].bytes == 16];
	if (!place.target) {
		const D3D11_TEXTURE2D_DESC desc{ kBlocksWide, kBlocksHigh, 1, 1,
				kCodecs[codec].bytes == 16 ? DXGI_FORMAT_R32G32B32A32_UINT : DXGI_FORMAT_R32G32_UINT,
				{ 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS };
		if (FAILED(device->CreateTexture2D(&desc, nullptr, &place.texture))
				|| FAILED(device->CreateUnorderedAccessView(place.texture.Get(), nullptr, &place.target)))
			return false;
	}
	for (UINT base = kAtOnce; base + 1 < job.levels; base += kAtOnce) {
		if (!Room(averages[base / kAtOnce - 1], Side(job.desc.Width, base), Side(job.desc.Height, base)))
			return false;
	}
	if (answers.empty()) {
		const D3D11_BUFFER_DESC desc{ kSums, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ };
		if (FAILED(device->CreateBuffer(&desc, nullptr, &job.answer)))
			return false;
	} else {
		job.answer = std::move(answers.back());
		answers.pop_back();
	}
	if (FAILED(device->CreateShaderResourceView(job.from.Get(), nullptr, &job.view)))
		return false;
	job.generation = generation;
	context->ClearUnorderedAccessViewUint(errors_target.Get(), none);
	return true;
}

// Reads one tile of the level `base` and makes the next four:
bool TextureMips::Pass(ID3D11DeviceContext *context, Job &job, ID3D11ShaderResourceView *source, UINT width, UINT height)
{
	const int codec = CodecOf(job.desc.Format);
	const Blocks &place = blocks[kCodecs[codec].bytes == 16];
	const UINT across = std::min(kTile, width - job.x), down = std::min(kTile, height - job.y);
	const bool onward = job.base + kAtOnce + 1 < job.levels;
	D3D11_MAPPED_SUBRESOURCE map;
	Constants values{ { job.x, job.y }, { width, height } };

	for (UINT i = 0; i < kAtOnce; i++) {
		const UINT level = job.base + 1 + i;
		values.kept |= (UINT)(level >= job.level && level < job.levels) << i;
	}
	// The averages are in linear light from the first pass on:
	values.srgb = job.desc.Format == kCodecs[codec].srgb && kCodecs[codec].srgb != kCodecs[codec].linear;
	values.onward = onward;
	if (FAILED(context->Map(constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
		return false;
	memcpy(map.pData, &values, sizeof(values));
	context->Unmap(constants.Get(), 0);

	ID3D11UnorderedAccessView *const targets[3] = { place.target.Get(), onward ? averages[job.base / kAtOnce].target.Get() : nullptr, errors_target.Get() };
	const UINT keep[3] = { (UINT)-1, (UINT)-1, (UINT)-1 };
	context->CSSetUnorderedAccessViews(0, 3, targets, keep);
	context->CSSetShaderResources(0, 1, &source);
	context->Dispatch((across + kGroup - 1) / kGroup, (down + kGroup - 1) / kGroup, 1);

	for (UINT i = 0; i < kAtOnce; i++) {
		if (!(values.kept >> i & 1))
			continue;
		const UINT blocks_wide = (Side(across, i + 1) + 3) / 4, blocks_high = (Side(down, i + 1) + 3) / 4;
		const D3D11_BOX box{ kPlace[i][0], kPlace[i][1], 0, kPlace[i][0] + blocks_wide, kPlace[i][1] + blocks_high, 1 };
		context->CopySubresourceRegion(job.to.Get(), job.base + 1 + i - job.level, job.x >> (i + 1), job.y >> (i + 1), 0, place.texture.Get(), 0, &box);
	}
	if (!job.level && !job.base) {
		const D3D11_BOX box{ job.x, job.y, 0, job.x + across, job.y + down, 1 };
		context->CopySubresourceRegion(job.to.Get(), 0, job.x, job.y, 0, job.from.Get(), 0, &box);
	}
	return true;
}

uint64_t TextureMips::Run(ID3D11DeviceContext *context, Job &job, uint64_t texels)
{
	uint64_t read = 0;
	const Borrowed state(context);

	if (job.view ? job.generation != generation : !Begin(context, job))
		return 0;
	context->CSSetShader(shaders[CodecOf(job.desc.Format)]->shader.Get(), nullptr, 0);
	context->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
	while (!job.done && read < texels) {
		const UINT width = Side(job.desc.Width, job.base), height = Side(job.desc.Height, job.base);
		ID3D11ShaderResourceView *const source = job.base ? averages[job.base / kAtOnce - 1].view.Get() : job.view.Get();

		if (!Pass(context, job, source, width, height))
			return 0;
		read += (uint64_t)std::min(kTile, width - job.x) * std::min(kTile, height - job.y);
		job.x += kTile;
		if (job.x < width)
			continue;
		job.x = 0;
		job.y += kTile;
		if (job.y < height)
			continue;
		job.y = 0;
		job.base += kAtOnce;
		job.done = job.base + 1 >= job.levels;
	}
	if (job.done)
		context->CopyResource(job.answer.Get(), errors.Get());
	return read;
}

TextureMips::Answer TextureMips::Check(ID3D11DeviceContext *context, Job &job)
{
	const Codec &codec = kCodecs[CodecOf(job.desc.Format)];
	D3D11_MAPPED_SUBRESOURCE map;
	uint64_t sums[3];

	const HRESULT hr = context->Map(job.answer.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
	if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
		return Answer::Pending;
	if (FAILED(hr))
		return Answer::Failed;
	memcpy(sums, map.pData, sizeof(sums));
	context->Unmap(job.answer.Get(), 0);
	answers.push_back(std::move(job.answer));

	static_assert(sizeof(sums) == kSums);
	auto decibels = [&](uint64_t sum, unsigned channels) {
		return sum && sums[2] ? 10 * std::log10(255.0 * 255.0 * 4 * 16 * sums[2] * channels / sum) : 99.0;
	};
	job.color = decibels(sums[0], codec.color);
	job.alpha = decibels(sums[1], codec.alpha);
	return Answer::There;
}

void TextureMips::Rest()
{
	blocks = {};
	averages = {};
	answers.clear();
}

} // namespace Mira
