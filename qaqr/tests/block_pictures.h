#pragma once

// Made-up textures for the tests: pictures, the block compression they are
// stored with, and what such a block decodes to. Only what the runtime itself
// writes is read: modes 5 and 6 of BC7, and the order with the most steps of the rest.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <random>
#include <vector>

namespace pictures {

using Texel = std::array<float, 4>; // 0 to 255

struct Picture {
	uint32_t width = 0, height = 0;
	std::vector<Texel> texels;

	Picture() = default;
	Picture(uint32_t width, uint32_t height) : width(width), height(height), texels((size_t)width * height) {}
	Texel& at(uint32_t x, uint32_t y) { return texels[(size_t)y * width + x]; }
	const Texel& at(uint32_t x, uint32_t y) const { return texels[(size_t)y * width + x]; }
};

// Smooth noise of several sizes, the same for the same seed:
inline float Noise(uint32_t seed, float x, float y)
{
	auto value = [&](int ix, int iy) {
		uint32_t h = seed * 0x9e3779b1u ^ (uint32_t)ix * 0x85ebca6bu ^ (uint32_t)iy * 0xc2b2ae35u;
		h = (h ^ h >> 15) * 0x2c1b3c6du;
		h = (h ^ h >> 12) * 0x297a2d39u;
		return (float)((h ^ h >> 15) & 0xffff) / 65535;
	};
	float sum = 0, scale = 0.5f;
	for (int octave = 0; octave < 5; octave++, x *= 2.03f, y *= 2.03f, scale *= 0.5f) {
		const int ix = (int)std::floor(x), iy = (int)std::floor(y);
		float fx = x - ix, fy = y - iy;
		fx *= fx * (3 - 2 * fx);
		fy *= fy * (3 - 2 * fy);
		sum += scale * ((value(ix, iy) * (1 - fx) + value(ix + 1, iy) * fx) * (1 - fy)
				+ (value(ix, iy + 1) * (1 - fx) + value(ix + 1, iy + 1) * fx) * fy);
	}
	return sum / 0.97f;
}

enum class Kind {
	Cloth, // Colors with a weave, seams and a pattern. Opaque
	Normal, // The slopes of a relief, with blue left at 1
	Mask, // Four channels that have nothing to do with each other, with hard edges
	Cutout, // Colors with holes
	Random, // A color of its own for every block, so that nothing can compress the smaller levels
};

inline Picture Make(Kind kind, uint32_t width, uint32_t height, uint32_t seed = 1)
{
	Picture picture(width, height);
	std::mt19937 random(seed);

	auto relief = [&](float x, float y) {
		return Noise(seed, x / 90, y / 90) * 40 + 1.2f * std::sin(x * 0.8f) * std::sin(y * 0.8f);
	};
	for (uint32_t iy = 0; iy < height; iy++) {
		for (uint32_t ix = 0; ix < width; ix++) {
			const float x = (float)ix, y = (float)iy;
			Texel &c = picture.at(ix, iy);
			switch (kind) {
			case Kind::Cloth:
			case Kind::Cutout: {
				const float shade = 0.55f + 0.5f * Noise(seed, x / 200, y / 200) + 0.05f * std::sin(x * 1.3f) * std::sin(y * 1.3f);
				const bool pattern = Noise(seed + 7, x / 60, y / 60) > 0.56f, seam = (ix + iy) % 223 < 3;
				const Texel base = pattern ? Texel{ 190, 64, 72, 255 } : Texel{ 72, 88, 148, 255 };
				for (int i = 0; i < 3; i++)
					c[i] = seam ? 30.f : base[i] * shade;
				c[3] = kind == Kind::Cutout && Noise(seed + 3, x / 40, y / 40) > 0.6f ? 0.f : 255.f;
				break;
			}
			case Kind::Normal: {
				const float dx = relief(x + 1, y) - relief(x - 1, y), dy = relief(x, y + 1) - relief(x, y - 1);
				const float length = std::sqrt(dx * dx / 4 + dy * dy / 4 + 1);
				c = { 127.5f - dx / 2 / length * 127.5f, 127.5f - dy / 2 / length * 127.5f, 255, 255 };
				break;
			}
			case Kind::Mask:
				for (int i = 0; i < 4; i++) {
					const float n = Noise(seed + 11 * i, x / 70, y / 70);
					c[i] = n > 0.55f ? 230.f : 255 * n;
				}
				break;
			case Kind::Random:
				if (ix % 4 || iy % 4) {
					c = picture.at(ix & ~3u, iy & ~3u);
				} else {
					for (float &v : c)
						v = (float)(random() & 0xff);
				}
				break;
			}
			for (float &v : c)
				v = std::clamp(v, 0.f, 255.f);
		}
	}
	return picture;
}

inline float ToLinear(float v)
{
	v /= 255;
	return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
inline float FromLinear(float v)
{
	return 255 * (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f);
}

// A picture and the levels below it, as many as asked for. Every texel is the
// average of those of the first one it stands for, in linear light for sRGB:
inline std::vector<Picture> Levels(const Picture &first, unsigned count, bool srgb)
{
	std::vector<Picture> levels{ first };
	Picture light = first;

	for (Texel &c : light.texels) {
		for (int i = 0; srgb && i < 3; i++)
			c[i] = ToLinear(c[i]);
	}
	while (levels.size() < count) {
		Picture next(std::max(light.width / 2, 1u), std::max(light.height / 2, 1u));
		for (uint32_t y = 0; y < next.height; y++) {
			for (uint32_t x = 0; x < next.width; x++) {
				const uint32_t right = std::min(x * 2 + 1, light.width - 1), below = std::min(y * 2 + 1, light.height - 1);
				for (int i = 0; i < 4; i++)
					next.at(x, y)[i] = (light.at(x * 2, y * 2)[i] + light.at(right, y * 2)[i] + light.at(x * 2, below)[i] + light.at(right, below)[i]) / 4;
			}
		}
		light = next;
		for (Texel &c : next.texels) {
			for (int i = 0; srgb && i < 3; i++)
				c[i] = FromLinear(c[i]);
		}
		levels.push_back(std::move(next));
	}
	return levels;
}

// In decibels, over the channels from first to last:
inline double Psnr(const Picture &a, const Picture &b, int first, int last)
{
	double sum = 0;
	for (size_t i = 0; i < a.texels.size(); i++) {
		for (int c = first; c <= last; c++)
			sum += (double)(a.texels[i][c] - b.texels[i][c]) * (a.texels[i][c] - b.texels[i][c]);
	}
	return sum ? 10 * std::log10(255.0 * 255.0 * a.texels.size() * (last - first + 1) / sum) : 99.0;
}

inline uint32_t Bits(const uint8_t *block, unsigned at, unsigned count)
{
	uint32_t value = 0;
	for (unsigned i = 0; i < count; i++)
		value |= (uint32_t)(block[(at + i) / 8] >> (at + i) % 8 & 1) << i;
	return value;
}
inline void Put(uint8_t *block, unsigned at, unsigned count, uint32_t value)
{
	for (unsigned i = 0; i < count; i++)
		block[(at + i) / 8] |= (value >> i & 1) << (at + i) % 8;
}

constexpr uint32_t kWeights[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

// Modes 5 and 6, or false for another one:
inline bool DecodeBc7(const uint8_t *block, Texel *texels)
{
	uint32_t ends[2][4];
	if (Bits(block, 0, 6) == 0x20) {
		constexpr uint32_t weights[4] = { 0, 21, 43, 64 };
		const uint32_t rotation = Bits(block, 6, 2);
		for (unsigned i = 0; i < 6; i++) {
			const uint32_t value = Bits(block, 8 + 7 * i, 7);
			ends[i % 2][i / 2] = value << 1 | value >> 6;
		}
		ends[0][3] = Bits(block, 50, 8);
		ends[1][3] = Bits(block, 58, 8);
		for (unsigned i = 0; i < 16; i++) {
			const uint32_t color = weights[i ? Bits(block, 65 + 2 * i, 2) : Bits(block, 66, 1)];
			const uint32_t alpha = weights[i ? Bits(block, 96 + 2 * i, 2) : Bits(block, 97, 1)];
			for (unsigned c = 0; c < 4; c++) {
				const uint32_t weight = c == 3 ? alpha : color;
				texels[i][c] = (float)(((64 - weight) * ends[0][c] + weight * ends[1][c] + 32) >> 6);
			}
			if (rotation)
				std::swap(texels[i][3], texels[i][rotation - 1]);
		}
		return true;
	}
	if (Bits(block, 0, 7) != 0x40)
		return false;
	for (unsigned i = 0; i < 8; i++)
		ends[i % 2][i / 2] = Bits(block, 7 + 7 * i, 7) << 1 | Bits(block, 63 + i % 2, 1);
	for (unsigned i = 0; i < 16; i++) {
		const uint32_t weight = kWeights[i ? Bits(block, 64 + 4 * i, 4) : Bits(block, 65, 3)];
		for (unsigned c = 0; c < 4; c++)
			texels[i][c] = (float)(((64 - weight) * ends[0][c] + weight * ends[1][c] + 32) >> 6);
	}
	return true;
}

inline void DecodeChannel(const uint8_t *block, Texel *texels, int channel)
{
	const float a = block[0], b = block[1];
	for (unsigned i = 0; i < 16; i++) {
		const uint32_t code = Bits(block, 16 + 3 * i, 3);
		texels[i][channel] = code == 0 ? a : code == 1 ? b : a > b ? ((8 - code) * a + (code - 1) * b) / 7
				: code == 6 ? 0.f : code == 7 ? 255.f : ((6 - code) * a + (code - 1) * b) / 5;
	}
}

inline void DecodeColor(const uint8_t *block, Texel *texels, bool always_four)
{
	const uint32_t ends[2] = { Bits(block, 0, 16), Bits(block, 16, 16) };
	float colors[4][3];
	for (int i = 0; i < 2; i++) {
		const uint32_t r = ends[i] >> 11, g = ends[i] >> 5 & 63, b = ends[i] & 31;
		colors[i][0] = (float)(r << 3 | r >> 2);
		colors[i][1] = (float)(g << 2 | g >> 4);
		colors[i][2] = (float)(b << 3 | b >> 2);
	}
	const bool four = always_four || ends[0] > ends[1];
	for (int c = 0; c < 3; c++) {
		colors[2][c] = four ? (2 * colors[0][c] + colors[1][c]) / 3 : (colors[0][c] + colors[1][c]) / 2;
		colors[3][c] = four ? (colors[0][c] + 2 * colors[1][c]) / 3 : 0;
	}
	for (unsigned i = 0; i < 16; i++) {
		const uint32_t code = Bits(block, 32 + 2 * i, 2);
		for (int c = 0; c < 3; c++)
			texels[i][c] = colors[code][c];
		if (!always_four)
			texels[i][3] = !four && code == 3 ? 0.f : 255.f;
	}
}

// Compresses simply, along the larger diagonal of the channels:
inline void EncodeBc7(const Texel *texels, uint8_t *block)
{
	Texel low = texels[0], high = texels[0], mean{};
	for (unsigned i = 0; i < 16; i++) {
		for (int c = 0; c < 4; c++) {
			low[c] = std::min(low[c], texels[i][c]);
			high[c] = std::max(high[c], texels[i][c]);
			mean[c] += texels[i][c] / 16;
		}
	}
	int widest = 0;
	for (int c = 1; c < 4; c++) {
		if (high[c] - low[c] > high[widest] - low[widest])
			widest = c;
	}
	for (int c = 0; c < 4; c++) {
		float together = 0;
		for (unsigned i = 0; i < 16; i++)
			together += (texels[i][c] - mean[c]) * (texels[i][widest] - mean[widest]);
		if (together < 0)
			std::swap(low[c], high[c]);
	}
	const Texel *const ends[2] = { &low, &high };
	uint32_t stored[2][4], whole[2][4], shared[2];
	for (int e = 0; e < 2; e++) {
		shared[e] = (*ends[e])[3] >= 128;
		for (int c = 0; c < 4; c++) {
			stored[e][c] = (uint32_t)std::clamp(std::lround(((*ends[e])[c] - shared[e]) / 2), 0l, 127l);
			whole[e][c] = stored[e][c] << 1 | shared[e];
		}
	}
	uint32_t steps[16];
	for (unsigned i = 0; i < 16; i++) {
		float least = 1e30f;
		for (uint32_t k = 0; k < 16; k++) {
			float off = 0;
			for (int c = 0; c < 4; c++) {
				const float d = ((64 - kWeights[k]) * whole[0][c] + kWeights[k] * whole[1][c]) / 64.f - texels[i][c];
				off += d * d;
			}
			if (off < least) {
				least = off;
				steps[i] = k;
			}
		}
	}
	const bool swap = steps[0] > 7;
	memset(block, 0, 16);
	Put(block, 0, 7, 0x40);
	for (unsigned i = 0; i < 8; i++)
		Put(block, 7 + 7 * i, 7, stored[i % 2 ^ (unsigned)swap][i / 2]);
	Put(block, 63, 1, shared[swap]);
	Put(block, 64, 1, shared[!swap]);
	for (unsigned i = 0; i < 16; i++)
		Put(block, i ? 64 + 4 * i : 65, i ? 4 : 3, swap ? 15 - steps[i] : steps[i]);
}

inline void EncodeChannel(const Texel *texels, int channel, uint8_t *block)
{
	float low = 255, high = 0;
	for (unsigned i = 0; i < 16; i++) {
		low = std::min(low, texels[i][channel]);
		high = std::max(high, texels[i][channel]);
	}
	const uint32_t a = (uint32_t)std::lround(high), b = (uint32_t)std::lround(low);
	memset(block, 0, 8);
	Put(block, 0, 8, a);
	Put(block, 8, 8, b);
	for (unsigned i = 0; i < 16 && a != b; i++) {
		const long step = std::clamp(std::lround((texels[i][channel] - b) * 7 / (a - b)), 0l, 7l);
		Put(block, 16 + 3 * i, 3, step == 7 ? 0 : step == 0 ? 1 : 8 - step);
	}
}

inline void EncodeColor(const Texel *texels, uint8_t *block)
{
	// The darkest and the lightest texel:
	unsigned dark = 0, light = 0;
	auto weight = [&](unsigned i) { return texels[i][0] + 2 * texels[i][1] + texels[i][2]; };
	for (unsigned i = 1; i < 16; i++) {
		dark = weight(i) < weight(dark) ? i : dark;
		light = weight(i) > weight(light) ? i : light;
	}
	auto packed = [&](unsigned i) {
		return (uint32_t)std::lround(texels[i][0] / 255 * 31) << 11 | (uint32_t)std::lround(texels[i][1] / 255 * 63) << 5
				| (uint32_t)std::lround(texels[i][2] / 255 * 31);
	};
	const uint32_t a = std::max(packed(light), packed(dark)), b = std::min(packed(light), packed(dark));
	Texel decoded[16];
	uint8_t probe[8];
	memset(block, 0, 8);
	Put(block, 0, 16, a);
	Put(block, 16, 16, b);
	memcpy(probe, block, 8);
	probe[4] = 0xe4; // One texel of each color
	DecodeColor(probe, decoded, true);
	for (unsigned i = 0; i < 16 && a != b; i++) {
		uint32_t best = 0;
		float least = 1e30f;
		for (uint32_t k = 0; k < 4; k++) {
			float off = 0;
			for (int c = 0; c < 3; c++)
				off += (decoded[k][c] - texels[i][c]) * (decoded[k][c] - texels[i][c]);
			if (off < least) {
				least = off;
				best = k;
			}
		}
		Put(block, 32 + 2 * i, 2, best);
	}
}

// BC1, 3, 4, 5 and 7 by their number:
inline uint32_t BlockSize(int codec) { return codec == 1 || codec == 4 ? 8 : 16; }

inline std::vector<uint8_t> Encode(const Picture &picture, int codec)
{
	const uint32_t size = BlockSize(codec), wide = (picture.width + 3) / 4, high = (picture.height + 3) / 4;
	std::vector<uint8_t> blocks((size_t)wide * high * size);
	uint8_t *block = blocks.data();

	for (uint32_t y = 0; y < high; y++) {
		for (uint32_t x = 0; x < wide; x++, block += size) {
			Texel texels[16];
			for (uint32_t i = 0; i < 16; i++)
				texels[i] = picture.at(std::min(x * 4 + i % 4, picture.width - 1), std::min(y * 4 + i / 4, picture.height - 1));
			switch (codec) {
			case 1: EncodeColor(texels, block); break;
			case 3: EncodeChannel(texels, 3, block); EncodeColor(texels, block + 8); break;
			case 4: EncodeChannel(texels, 0, block); break;
			case 5: EncodeChannel(texels, 0, block); EncodeChannel(texels, 1, block + 8); break;
			case 7: EncodeBc7(texels, block); break;
			}
		}
	}
	return blocks;
}

// `row` bytes from one row of blocks to the next. Empty if a block is of a
// mode that is not known here:
inline Picture Decode(const uint8_t *data, size_t row, uint32_t width, uint32_t height, int codec)
{
	Picture picture(width, height);
	for (uint32_t y = 0; y < height; y += 4) {
		for (uint32_t x = 0; x < width; x += 4) {
			const uint8_t *block = data + y / 4 * row + (size_t)x / 4 * BlockSize(codec);
			Texel texels[16];
			for (Texel &c : texels)
				c = { 0, 0, 0, 255 };
			switch (codec) {
			case 1: DecodeColor(block, texels, false); break;
			case 3: DecodeColor(block + 8, texels, true); DecodeChannel(block, texels, 3); break;
			case 4: DecodeChannel(block, texels, 0); break;
			case 5: DecodeChannel(block, texels, 0); DecodeChannel(block + 8, texels, 1); break;
			case 7:
				if (!DecodeBc7(block, texels))
					return Picture();
				break;
			}
			for (uint32_t i = 0; i < 16; i++) {
				if (x + i % 4 < width && y + i / 4 < height)
					picture.at(x + i % 4, y + i / 4) = texels[i];
			}
		}
	}
	return picture;
}

} // namespace pictures
