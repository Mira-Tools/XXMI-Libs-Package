// The lines and section names of commands: the same texts as a wide string each, in less memory.
#include <iostream>
#include <thread>
#include <vector>
#include "../../DirectX11/Mira/CommandText.h"

using Mira::CommandText;

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

static size_t live, bytes;
void *operator new(size_t size)
{
	size_t *block = static_cast<size_t*>(malloc(size + 16));
	*block = size;
	live++;
	bytes += size;
	return reinterpret_cast<char*>(block) + 16;
}
void operator delete(void *p) noexcept
{
	if (!p)
		return;
	size_t *block = reinterpret_cast<size_t*>(static_cast<char*>(p) - 16);
	live--;
	bytes -= *block;
	free(block);
}
void operator delete(void *p, size_t) noexcept { operator delete(p); }

static bool is(const CommandText &text, const std::wstring &expected)
{
	return text.str() == expected && text.c_str() == expected && text.c_str() == text.c_str() && text.empty() == expected.empty();
}

static void texts()
{
	const std::wstring names[] = { L"", L"Present", L"TextureOverride\\Mods\\Some Mod\\mod.ini\\Body", L"CommandList\\Mods\\\u4e2d\u6587\\mod.ini\\\U0001f600", L"Key\\Mods\\M\u00fcller\\mod.ini\\\u00ff" };

	for (const std::wstring &name : names) {
		const CommandText section = name;
		check(is(section, name), "a name");
		check(is(CommandText::Line(section, L"endif"), L"[" + name + L"] endif"), "a line");
		check(is(CommandText::Line(section, L"ps-t0", L"ref Resource\u4e2d"), L"[" + name + L"] ps-t0 = ref Resource\u4e2d"), "a line with a value");
		check(is(CommandText::Line(section, L"x", L""), L"[" + name + L"] x = "), "a line with an empty value");
		check(is(CommandText::Line(section, L"if $a") + L" <else>", L"[" + name + L"] if $a <else>"), "one with more behind it");
		check(is(section + L".Match" + std::to_wstring(3), name + L".Match3"), "a name with more behind it");

		CommandText copy = section, other = L"other";
		other = copy;
		copy = CommandText::Line(copy, L"itself");
		check(is(other, name) && is(copy, L"[" + name + L"] itself"), "copies");
		CommandText moved = std::move(copy);
		check(copy.empty() && is(moved, L"[" + name + L"] itself"), "moves");
		moved = moved;
		check(is(moved, L"[" + name + L"] itself"), "into itself");
		moved = {};
		check(moved.empty() && !*moved.c_str(), "nothing");
	}
}

int main()
{
	texts();
	const size_t before = live;
	texts();
	check(live == before, "nothing is left behind");

	{
		// The section stays for its lines, and is there once:
		const std::wstring name(100, L'n'), line(40, L'l');
		const size_t others = bytes;
		std::vector<CommandText> lines;
		{
			const CommandText section = name;
			for (int i = 0; i < 1000; i++)
				lines.push_back(CommandText::Line(section, line));
		}
		check(bytes - others - lines.capacity() * sizeof(CommandText) < 1000 * 80 + 200, "a line takes little more than its characters");

		// Any thread may ask for it:
		std::vector<std::thread> threads;
		std::atomic<int> wrong = 0;
		for (int t = 0; t < 4; t++) {
			threads.emplace_back([&] {
				for (const CommandText &text : lines) {
					const CommandText copy = text;
					wrong += copy.c_str() != L"[" + name + L"] " + line;
				}
			});
		}
		for (std::thread &thread : threads)
			thread.join();
		check(!wrong, "from several threads at once");
	}

	if (failures)
		return 1;
	std::cout << "command texts: all checks passed\n";
	return 0;
}
