#include "Options.h"

#include <algorithm>

namespace Mira {

std::string plain_chord(std::string_view text)
{
	std::string raw(text);
	for (char &c : raw)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	std::string out;
	for (size_t at = 0; at < raw.size();) {
		const auto start = raw.find_first_not_of(" \t", at);
		if (start == raw.npos)
			break;
		at = std::min(raw.find_first_of(" \t", start), raw.size());
		std::string_view token(raw.data() + start, at - start);
		if (!out.empty())
			out += ' ';
		if (token.starts_with("no_vk_")) {
			out += "no_";
			token.remove_prefix(6);
		} else if (token.starts_with("vk_")) {
			token.remove_prefix(3);
		}
		out += token;
	}
	return out;
}

std::vector<std::string> pressed_keys(std::string_view chord)
{
	std::vector<std::string> out;
	while (!chord.empty()) {
		const auto end = chord.find(' ');
		const auto token = chord.substr(0, end);
		if (!token.empty() && !token.starts_with("no_"))
			out.emplace_back(token);
		chord.remove_prefix(end == chord.npos ? chord.size() : end + 1);
	}
	return out;
}

}
