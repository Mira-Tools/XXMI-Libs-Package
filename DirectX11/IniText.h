#pragma once

#include <algorithm>
#include <string>
#include <string_view>

// Every line up to a newline, and whatever follows the last one, as
// std::getline() splits a stream. Stops early once parse_line returns false.
template <class ParseLine>
inline void ForEachIniLine(std::wstring_view text, ParseLine parse_line)
{
	size_t start = 0, end;

	while (start < text.size()) {
		end = text.find(L'\n', start);
		if (end == std::wstring_view::npos)
			end = text.size();
		if (!parse_line(text.data() + start, end - start))
			return;
		start = end + 1;
	}
}

// A pattern for file names of plain characters with a star at its end, as in
// DISABLED*, or none, which is what nearly all of them are. Gives the answer
// PCRE does for it, without a buffer of 20 KB for each of the thousands of names
// a library has. Anything else is not for this and left to PCRE.
class PlainFilePattern {
	std::string text;
	bool open_ended = false;

	static char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

public:
	bool Parse(std::wstring_view pattern)
	{
		open_ended = pattern.ends_with(L'*');
		if (open_ended)
			pattern.remove_suffix(1);

		text.clear();
		for (wchar_t c : pattern) {
			if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' || c == L'.' || c == L' '))
				return false;
			text += lower((char)c);
		}
		return !text.empty();
	}

	bool Matches(const wchar_t *name) const
	{
		for (char c : text) {
			if (*name > 0x7f || lower((char)*name) != c)
				return false;
			name++;
		}
		return open_ended || !*name;
	}
};
