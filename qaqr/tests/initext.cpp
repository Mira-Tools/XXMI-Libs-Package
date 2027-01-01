// Check the INI line splitter against the standard stream on already-decoded text.
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#define PCRE2_CODE_UNIT_WIDTH 8
#define PCRE2_STATIC
#include "../../vcpkg-installed/x64-windows-static/include/pcre2.h"
#include "../../DirectX11/IniText.h"
#pragma comment(lib, "pcre2-8.lib")

// What a pattern for file names meant before the plain ones had a way of their own:
static bool pcre_matches(const std::string &glob, const std::string &name)
{
	PCRE2_UCHAR *converted = nullptr;
	PCRE2_SIZE length = 0, at;
	int error;
	pcre2_pattern_convert((PCRE2_SPTR)glob.c_str(), glob.size(), PCRE2_CONVERT_GLOB, &converted, &length, nullptr);
	pcre2_code *regex = pcre2_compile(converted, length, PCRE2_CASELESS, &error, &at, nullptr);
	pcre2_converted_pattern_free(converted);
	pcre2_match_data *data = pcre2_match_data_create_from_pattern(regex, nullptr);
	const int found = pcre2_match(regex, (PCRE2_SPTR)name.c_str(), PCRE2_ZERO_TERMINATED, 0, 0, data, nullptr);
	pcre2_match_data_free(data);
	pcre2_code_free(regex);
	return found > 0;
}

static bool patterns()
{
	const char *globs[] = { "DISABLED*", "desktop.ini", "a", "a*", "Some Mod-1_x.ini", "0*", "*", "?a", "*.ini", "[ab]c", "a*b", "", "a\\b", "a{1}", "caf\xc3\xa9" };
	const char *names[] = { "DISABLED", "disabled Mod", "DISABLE", "Disabled\xe4\xb8\xad", "xDISABLED", "desktop.ini", "DESKTOP.INI", "desktopxini", "desktop.ini2", "a", "A", "ab", "b", "", ".", "..",
		"some mod-1_X.INI", "0", "00", "9", "\xe4\xb8\xad", "\xc3\xa1", "a\xc3\xa9", "[", "{", "@", "`" };
	int plain_ones = 0;

	for (const char *glob : globs) {
		PlainFilePattern pattern;
		const std::string narrow = glob;
		if (!pattern.Parse(std::wstring(narrow.begin(), narrow.end())))
			continue;
		plain_ones++;
		for (const std::string name : names) {
			// Only names of characters within ASCII can be widened like this, so others are spelled out:
			std::wstring wide;
			for (size_t i = 0; i < name.size(); i++) {
				const unsigned char c = name[i];
				if (c < 0x80) wide += c;
				else if ((c & 0xe0) == 0xc0) wide += wchar_t((c & 0x1f) << 6 | (name[i + 1] & 0x3f)), i += 1;
				else wide += wchar_t((c & 0xf) << 12 | (name[i + 1] & 0x3f) << 6 | (name[i + 2] & 0x3f)), i += 2;
			}
			if (pattern.Matches(wide.c_str()) != pcre_matches(glob, name)) {
				std::cout << "FAIL " << glob << " against " << name << "\n";
				return false;
			}
		}
	}
	return plain_ones == 6;
}

int main()
{
	const std::wstring cases[] = {
		L"", L"a", L"\n", L"a\n", L"\na\n\nb", L"a\rb\n", std::wstring(L"a\0b\nc", 5),
		L"\u4e2d\u6587\n\U0001f600"
	};
	for (const auto &text : cases) {
		std::wistringstream stream(text);
		std::wstring line;
		std::vector<std::wstring> expected, actual;
		while (std::getline(stream, line))
			expected.push_back(line);
		ForEachIniLine(text, [&](const wchar_t *data, size_t size) {
			actual.emplace_back(data, size);
			return true;
		});
		if (actual != expected)
			return 1;
	}
	unsigned seen = 0;
	ForEachIniLine(L"first\nsecond", [&](const wchar_t *, size_t) { ++seen; return false; });
	if (seen != 1)
		return 1;
	if (!patterns())
		return 1;
	std::cout << "PASS ini line splitting and file patterns\n";
}
