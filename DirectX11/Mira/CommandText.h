#pragma once

#include <atomic>
#include <cstring>
#include <initializer_list>
#include <new>
#include <string>
#include <string_view>
#include <utility>

// The line of a script a command was made from, or the name of a section or command list. They are only read for the
// log, a frame analysis and profiling, and there is one for every command, so they are kept small: a section once for
// all of its commands, and a byte for a character as long as all of them fit.
//
// c_str() puts the text together the first time it is asked for, and keeps it from then on.
namespace Mira {

class CommandText {
	enum class Kind : unsigned char {
		WHOLE,    // the text
		LINE,     // [before] text
		APPENDED, // before, text
	};
	struct Text {
		std::atomic<int> users = 1;
		unsigned size = 0;
		Kind kind;
		bool wide;
		Text *before;
		std::atomic<const std::wstring*> whole = nullptr;
		// followed by the characters
	};
	Text *text = nullptr;

	explicit CommandText(Text *text) : text(text) {}

	static void *Characters(const Text *text) { return const_cast<Text*>(text + 1); }

	static CommandText Make(Kind kind, const CommandText &before, std::initializer_list<std::wstring_view> pieces)
	{
		size_t size = 0;
		wchar_t all = 0;
		for (std::wstring_view piece : pieces) {
			size += piece.size();
			for (wchar_t c : piece)
				all |= c;
		}
		const bool wide = all > 0xff;
		Text *text = new (::operator new(sizeof(Text) + size * (wide ? sizeof(wchar_t) : 1))) Text{ .size = (unsigned)size, .kind = kind, .wide = wide, .before = before.text };
		if (before.text)
			before.text->users.fetch_add(1, std::memory_order_relaxed);

		char *narrow = static_cast<char*>(Characters(text));
		wchar_t *characters = static_cast<wchar_t*>(Characters(text));
		for (std::wstring_view piece : pieces) {
			if (wide) {
				memcpy(characters, piece.data(), piece.size() * sizeof(wchar_t));
				characters += piece.size();
			} else {
				for (wchar_t c : piece)
					*narrow++ = (char)c;
			}
		}
		return CommandText(text);
	}

	static void Append(std::wstring *out, const Text *text)
	{
		if (!text)
			return;
		if (text->kind == Kind::LINE)
			out->append(1, L'[');
		Append(out, text->before);
		if (text->kind == Kind::LINE)
			out->append(L"] ");
		if (text->wide)
			out->append(static_cast<const wchar_t*>(Characters(text)), text->size);
		else
			out->append(static_cast<const unsigned char*>(Characters(text)), static_cast<const unsigned char*>(Characters(text)) + text->size);
	}

	static void Release(Text *text)
	{
		while (text && text->users.fetch_sub(1, std::memory_order_acq_rel) == 1) {
			Text *before = text->before;
			delete text->whole.load(std::memory_order_relaxed);
			text->~Text();
			::operator delete(text);
			text = before;
		}
	}

public:
	CommandText() noexcept = default;
	CommandText(std::wstring_view whole) { if (!whole.empty()) *this = Make(Kind::WHOLE, {}, { whole }); }
	CommandText(const std::wstring &whole) : CommandText(std::wstring_view(whole)) {}
	CommandText(const wchar_t *whole) : CommandText(std::wstring_view(whole)) {}
	CommandText(const CommandText &other) noexcept : text(other.text)
	{
		if (text)
			text->users.fetch_add(1, std::memory_order_relaxed);
	}
	CommandText(CommandText &&other) noexcept : text(std::exchange(other.text, nullptr)) {}
	CommandText &operator=(CommandText other) noexcept { std::swap(text, other.text); return *this; }
	~CommandText() { Release(text); }

	// [section] line, and [section] key = value
	static CommandText Line(const CommandText &section, std::wstring_view line) { return Make(Kind::LINE, section, { line }); }
	static CommandText Line(const CommandText &section, std::wstring_view key, std::wstring_view value) { return Make(Kind::LINE, section, { key, L" = ", value }); }

	CommandText operator+(std::wstring_view more) const { return Make(Kind::APPENDED, *this, { more }); }

	bool empty() const { return !text; }

	std::wstring str() const
	{
		std::wstring out;
		Append(&out, text);
		return out;
	}

	// From any thread, and good for as long as the text is.
	const wchar_t *c_str() const
	{
		if (!text)
			return L"";
		const std::wstring *whole = text->whole.load(std::memory_order_acquire);
		if (!whole) {
			const std::wstring *made = new std::wstring(str());
			if (text->whole.compare_exchange_strong(whole, made, std::memory_order_acq_rel))
				whole = made;
			else
				delete made;
		}
		return whole->c_str();
	}
};

} // namespace Mira
