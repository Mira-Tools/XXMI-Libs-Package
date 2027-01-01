#pragma once

#include <cstdint>

// How the DXGI_FORMATs of material textures lie in memory, 0 for what is not such a format.

namespace Mira {

constexpr uint32_t BlockBytes(uint32_t format)
{
	if ((format >= 70 && format <= 72) || (format >= 79 && format <= 81)) // BC1, BC4
		return 8;
	if ((format >= 73 && format <= 78) || (format >= 82 && format <= 84) || (format >= 94 && format <= 99)) // BC2, BC3, BC5, BC6H, BC7
		return 16;
	return 0;
}

constexpr uint32_t PixelBytes(uint32_t format)
{
	if (format >= 1 && format <= 4)
		return 16;
	if (format >= 9 && format <= 18)
		return 8;
	if ((format >= 23 && format <= 43) || format == 67 || format == 87 || format == 88 || (format >= 90 && format <= 93))
		return 4;
	if ((format >= 48 && format <= 59) || format == 85 || format == 86 || format == 115)
		return 2;
	if (format >= 60 && format <= 65)
		return 1;
	return 0;
}

} // namespace Mira
