#include "DisplaySettings.h"

#include <cctype>
#include <charconv>
#include <cstdint>
#include <set>

namespace Mira {

static constexpr size_t MAX_SETTINGS_BYTES = 4096;

static std::string_view trim(std::string_view text)
{
	while (!text.empty() && isspace((unsigned char)text.front()))
		text.remove_prefix(1);
	while (!text.empty() && isspace((unsigned char)text.back()))
		text.remove_suffix(1);
	return text;
}

static std::string lower(std::string_view text)
{
	std::string out(text);
	for (char &c : out)
		c = (char)tolower((unsigned char)c);
	return out;
}

static bool parse_switch(std::string_view value, bool *out)
{
	std::string v = lower(value);
	if (v != "on" && v != "off" && v != "1" && v != "0")
		return false;
	*out = v == "on" || v == "1";
	return true;
}

static bool parse_copies(std::string_view value, DisplaySettings::Copies *out)
{
	std::string v = lower(value);
	bool on;
	if (v == "one")
		*out = DisplaySettings::Copies::ONE;
	else if (parse_switch(value, &on))
		*out = on ? DisplaySettings::Copies::ON : DisplaySettings::Copies::OFF;
	else
		return false;
	return true;
}

static bool parse_number(std::string_view value, float low, float high, float *out)
{
	float number;
	auto result = std::from_chars(value.data(), value.data() + value.size(), number);
	if (result.ec != std::errc() || result.ptr != value.data() + value.size() || !(number >= low && number <= high))
		return false;
	*out = number;
	return true;
}

// A key name is checked where it is bound; only what could never be one is refused here.
static bool parse_key(std::string_view value, std::string *out)
{
	for (char c : value) {
		if (!isalnum((unsigned char)c) && c != '_' && c != ' ')
			return false;
	}
	*out = lower(value) == "off" ? std::string() : std::string(value);
	return true;
}

static bool parse_value(const std::string &key, std::string_view value, DisplaySettings *s)
{
	if (key == "skeleton.copies") return parse_copies(value, &s->copies);
	if (key == "textures.mips") return parse_switch(value, &s->mips);
	if (key == "textures.look") return parse_switch(value, &s->look);
	if (key == "textures.cache") return s->cache = value, true;
	if (key == "textures.import") return s->import = value, true;
	if (key == "hide.uid") return parse_switch(value, &s->uid);
	if (key == "hide.outlines") return parse_switch(value, &s->outlines);
	if (key == "hide.hud") return parse_switch(value, &s->hud);
	if (key == "hide.hud_key") return parse_key(value, &s->hud_key);
	if (key == "outlines.width") return parse_number(value, 25.0f, 300.0f, &s->outline_width);
	if (key == "light.characters") return parse_switch(value, &s->character_lights);
	if (key == "light.brightness") return parse_number(value, 0.0f, 10.0f, &s->character_brightness);
	return false;
}

bool ParseDisplaySettings(std::string_view text, DisplaySettings *settings, std::string *error)
{
	DisplaySettings read;
	std::set<std::string> seen;
	std::string section;
	unsigned line_number = 0;

	read.look = true;

	if (text.size() > MAX_SETTINGS_BYTES) {
		*error = "the file is larger than 4096 bytes";
		return false;
	}
	if (text.substr(0, 3) == "\xef\xbb\xbf")
		text.remove_prefix(3);

	while (!text.empty()) {
		size_t end = text.find('\n');
		std::string_view line = trim(text.substr(0, end));
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
		line_number++;

		if (line.empty() || line.front() == ';' || line.front() == '#')
			continue;

		std::string where = "line " + std::to_string(line_number) + ": ";
		if (line.front() == '[') {
			if (line.back() != ']') {
				*error = where + "the section name is not closed";
				return false;
			}
			section = lower(trim(line.substr(1, line.size() - 2)));
			continue;
		}

		size_t equals = line.find('=');
		if (equals == std::string_view::npos) {
			*error = where + "expected key = value";
			return false;
		}
		std::string key = section + "." + lower(trim(line.substr(0, equals)));
		if (!seen.insert(key).second) {
			*error = where + key + " is set twice";
			return false;
		}
		if (!parse_value(key, trim(line.substr(equals + 1)), &read)) {
			*error = where + "unknown option or value: " + std::string(line);
			return false;
		}
	}

	*settings = read;
	return true;
}

} // namespace Mira
