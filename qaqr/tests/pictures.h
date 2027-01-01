#pragma once
// Made-up pictures in the block formats of the game's textures.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using Pixels = std::vector<uint8_t>; // four channels

// A picture with detail at every size, another one for each seed:
inline Pixels picture(uint32_t width, uint32_t height, unsigned seed, float shift = 0)
{
	Pixels out((size_t)width * height * 4);
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			const float u = (x + 0.5f) / width, v = (y + 0.5f) / height;
			for (int c = 0; c < 4; c++) {
				float value = 0;
				for (int k = 1; k <= 5; k++)
					value += std::sin(u * k * (7 + seed % 5) + seed * k * 1.7f + c * 0.3f) * std::cos(v * k * (5 + seed % 7) - seed * 0.9f * k + c * 0.2f) / k;
				out[((size_t)y * width + x) * 4 + c] = (uint8_t)std::clamp(127 + value * 70 + shift, 0.0f, 255.0f);
			}
		}
	}
	return out;
}

inline Pixels half(const Pixels &p, uint32_t width, uint32_t height)
{
	Pixels out((size_t)width / 2 * (height / 2) * 4);
	for (uint32_t y = 0; y < height / 2; y++) {
		for (uint32_t x = 0; x < width / 2; x++) {
			for (int c = 0; c < 4; c++) {
				int sum = 2;
				for (int i = 0; i < 4; i++)
					sum += p[(((size_t)y * 2 + i / 2) * width + x * 2 + i % 2) * 4 + c];
				out[((size_t)y * (width / 2) + x) * 4 + c] = (uint8_t)(sum / 4);
			}
		}
	}
	return out;
}

inline void put_bits(uint8_t *block, unsigned &at, uint32_t value, unsigned bits)
{
	for (unsigned i = 0; i < bits; i++, at++)
		block[at / 8] |= (value >> i & 1) << (at % 8);
}

// Simple encoders, of BC4 (80), BC5 (83) and BC7 (98, 99). dither makes two encodings of one picture different data, as an update of the game does.
inline std::vector<uint8_t> encode(const Pixels &p, uint32_t width, uint32_t height, uint32_t format, int dither = 0)
{
	const uint32_t bytes = format == 80 ? 8 : 16;
	std::vector<uint8_t> out((size_t)width / 4 * (height / 4) * bytes);
	uint8_t *block = out.data();
	for (uint32_t by = 0; by < height; by += 4) {
		for (uint32_t bx = 0; bx < width; bx += 4, block += bytes) {
			int low[4] = {255, 255, 255, 255}, high[4] = {};
			auto texel = [&](int i, int c) { return (int)p[(((size_t)by + i / 4) * width + bx + i % 4) * 4 + c]; };
			for (int i = 0; i < 16; i++) {
				for (int c = 0; c < 4; c++) {
					low[c] = std::min(low[c], texel(i, c));
					high[c] = std::max(high[c], texel(i, c));
				}
			}
			for (int c = 0; c < 4; c++) {
				low[c] = std::clamp(low[c] - dither, 0, 255);
				high[c] = std::clamp(high[c] + dither, 0, 255);
			}
			auto single = [&](uint8_t *to, int c) { // BC4, eight steps
				const int a = high[c], b = std::min(low[c], a);
				to[0] = (uint8_t)a;
				to[1] = (uint8_t)b;
				unsigned at = 16;
				for (int i = 0; i < 16; i++) {
					const int step = a > b ? (int)std::lround((texel(i, c) - b) * 7.0 / (a - b)) : 7;
					put_bits(to, at, step >= 7 ? 0 : step <= 0 ? 1 : 8 - step, 3);
				}
			};
			if (format == 80) {
				single(block, 0);
			} else if (format == 83) {
				single(block, 0);
				single(block + 8, 1);
			} else if (format == 98 || format == 99) { // BC7 mode 6: one pair of ends, sixteen steps
				int span = 0, steps[16];
				for (int c = 0; c < 4; c++)
					span += high[c] - low[c];
				for (int i = 0; i < 16; i++) {
					int along = 0;
					for (int c = 0; c < 4; c++)
						along += texel(i, c) - low[c];
					steps[i] = span ? std::clamp((int)std::lround(along * 15.0 / span), 0, 15) : 0;
				}
				// The first step has a bit less, so it has to be in the lower half:
				const bool swap = steps[0] > 7;
				unsigned at = 0;
				put_bits(block, at, 1 << 6, 7);
				for (int c = 0; c < 4; c++) {
					put_bits(block, at, (swap ? high : low)[c] >> 1, 7);
					put_bits(block, at, (swap ? low : high)[c] >> 1, 7);
				}
				put_bits(block, at, swap ? 1 : 0, 1);
				put_bits(block, at, swap ? 0 : 1, 1);
				for (int i = 0; i < 16; i++)
					put_bits(block, at, swap ? 15 - steps[i] : steps[i], i ? 4 : 3);
			}
		}
	}
	return out;
}
