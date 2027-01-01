#pragma once

// The picture options of mira-display.ini, read beside the runtime DLL at start and on every config reload.
// No D3D and no engine headers here: qaqr/tests/display_settings.cpp compiles this on its own.

#include <string>
#include <string_view>

namespace Mira {

struct DisplaySettings {
	// [skeleton]
	// Two copies of a character each keep a merged skeleton. ONE draws every copy with the main copy's.
	enum class Copies { OFF, ON, ONE };
	Copies copies = Copies::ON;

	// [textures]
	bool mips = true;     // proven: the texture is a lower mip of one a Mod names
	bool look = false;    // a guess from the picture; on by default once the file exists, as in wwmi-dx12
	std::string cache;    // folder of the learned matches, relative to the runtime; empty: mira-textures
	std::string import;   // folder of another cache or of shipped matches, only read

	// [hide]
	bool uid = false;
	bool outlines = false;
	bool hud = false;     // hidden from the start
	std::string hud_key;  // empty: no key

	// [outlines]
	float outline_width = 100; // percent of the game's own, which 100 leaves as it is; hide.outlines goes first

	// [light]
	bool character_lights = false;
	float character_brightness = 1.0f;
};

// Reads the whole file into settings. On a mistake it returns false, says why in error and leaves settings alone,
// so a typo keeps the last valid choice.
bool ParseDisplaySettings(std::string_view text, DisplaySettings *settings, std::string *error);

} // namespace Mira
