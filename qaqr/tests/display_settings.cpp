// mira-display.ini: what it accepts, and that a mistake leaves the last valid settings alone.
#include <iostream>
#include "../../DirectX11/Mira/DisplaySettings.cpp"

using Mira::DisplaySettings;

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

int main()
{
	DisplaySettings defaults;
	check(defaults.copies == DisplaySettings::Copies::ON && defaults.mips && !defaults.look
			&& !defaults.uid && !defaults.outlines && defaults.outline_width == 100 && !defaults.hud && defaults.hud_key.empty() && !defaults.character_lights, "no file changes nothing but the two fixes");

	DisplaySettings s;
	std::string error;
	check(ParseDisplaySettings("", &s, &error) && s.look && s.mips && !s.uid, "an empty file is valid, and matches by look");
	check(ParseDisplaySettings(
			"\xef\xbb\xbf; comment\r\n[Skeleton]\r\ncopies = one\r\n\r\n[textures]\nlook=off\nimport=D:\\Some Folder\\cache\n"
			"[hide]\nuid=ON\noutlines=1\nhud=on\nhud_key=VK_F7\n[outlines]\nwidth=62.5\n[light]\ncharacters=on\nbrightness=0.5\n", &s, &error), "every option");
	check(s.copies == DisplaySettings::Copies::ONE && !s.look && s.mips && s.import == "D:\\Some Folder\\cache"
			&& s.uid && s.outlines && s.hud && s.hud_key == "VK_F7" && s.outline_width == 62.5f && s.character_lights && s.character_brightness == 0.5f, "values arrive");
	check(ParseDisplaySettings("[hide]\nhud_key=off\n", &s, &error) && s.hud_key.empty() && !s.uid && s.outline_width == 100, "options left out return to their defaults");

	const char *mistakes[] = {
		"[hide]\nuid=maybe\n", "[hide]\nuid\n", "[hide\nuid=on\n", "[hide]\nuid=on\nuid=off\n", "[hide]\nuids=on\n",
		"uid=on\n", "[light]\nbrightness=-1\n", "[light]\nbrightness=1x\n", "[light]\nbrightness=nan\n", "[hide]\nhud_key=;rm\n",
		"[outlines]\nwidth=0\n", "[outlines]\nwidth=24\n", "[outlines]\nwidth=301\n", "[outlines]\nwidth=150%\n", "[hide]\nwidth=100\n",
	};
	check(ParseDisplaySettings("[hide]\nuid=on\n", &s, &error), "valid again");
	for (const char *text : mistakes) {
		error.clear();
		check(!ParseDisplaySettings(text, &s, &error) && !error.empty() && s.uid, text);
	}
	check(!ParseDisplaySettings(std::string(4097, ' '), &s, &error), "too large");

	if (!failures)
		std::cout << "PASS display settings\n";
	return failures != 0;
}
