#pragma once

// Writes one JSON value at a time. Adapted from EFMR, src/control/protocol.cpp
// (MIT License, Copyright (c) 2026 QAQ-Revival).

#include <charconv>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Mira {

class JsonWriter {
	std::string out;
	size_t limit;
	bool comma = false;

	void separate()
	{
		if (comma)
			out += ',';
		comma = true;
	}

	// Invalid UTF-8 becomes U+FFFD.
	void quote(std::string_view s)
	{
		constexpr std::string_view hex = "0123456789abcdef";
		out += '"';
		for (size_t i = 0; i < s.size() && out.size() <= limit;) {
			const auto c = uint8_t(s[i]);
			if (c < 0x80) {
				if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
				else if (c < 0x20) { out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
				else out += char(c);
				++i;
				continue;
			}
			const size_t n = c >= 0xf5 ? 0 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 ? 2 : 0;
			bool valid = n && i + n <= s.size();
			for (size_t k = 1; valid && k < n; ++k)
				valid = (uint8_t(s[i + k]) & 0xc0) == 0x80;
			if (valid && n > 2) {
				const auto d = uint8_t(s[i + 1]);
				valid = !(c == 0xe0 && d < 0xa0) && !(c == 0xed && d >= 0xa0) && !(c == 0xf0 && d < 0x90) && !(c == 0xf4 && d >= 0x90);
			}
			if (!valid) { out += "\\ufffd"; ++i; continue; }
			out.append(s.substr(i, n));
			i += n;
		}
		out += '"';
	}

public:
	// Text past `limit` bytes is cut short. Callers that care check size().
	explicit JsonWriter(size_t limit = SIZE_MAX) : limit(limit) {}

	struct Mark { size_t size; bool comma; };
	Mark mark() const { return {out.size(), comma}; }
	void rewind(Mark m) { out.resize(m.size); comma = m.comma; }

	JsonWriter &open(char brace) { separate(); out += brace; comma = false; return *this; }
	JsonWriter &close(char brace) { out += brace; comma = true; return *this; }
	JsonWriter &key(std::string_view name) { separate(); quote(name); out += ':'; comma = false; return *this; }
	JsonWriter &text(std::string_view value) { separate(); quote(value); return *this; }
	JsonWriter &null() { separate(); out += "null"; return *this; }
	JsonWriter &boolean(bool value) { separate(); out += value ? "true" : "false"; return *this; }

	JsonWriter &integer(int64_t value)
	{
		separate();
		char buffer[24];
		out.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), value).ptr);
		return *this;
	}

	JsonWriter &number(float value)
	{
		if (!std::isfinite(value))
			return null();
		separate();
		char buffer[32];
		out.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), value).ptr);
		return *this;
	}

	JsonWriter &number(double value, int precision)
	{
		if (!std::isfinite(value))
			return null();
		separate();
		char buffer[400];
		out.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed, precision).ptr);
		return *this;
	}

	template <class T> JsonWriter &field(std::string_view name, T value)
	{
		key(name);
		if constexpr (std::is_same_v<T, bool>) return boolean(value);
		else if constexpr (std::is_same_v<T, float>) return number(value);
		else if constexpr (std::is_convertible_v<T, std::string_view>) return text(value);
		else return integer(int64_t(value));
	}

	size_t size() const { return out.size(); }
	std::string take() { return std::move(out); }
};

}
