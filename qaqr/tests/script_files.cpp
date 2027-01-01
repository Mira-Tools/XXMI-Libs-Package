// The text of a script, against the C runtime's text mode, and the folders of the scripts, against a plain walk.
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <share.h>
#include <psapi.h>
#include "../../DirectX11/Mira/ScriptFiles.cpp"
#include "../../DirectX11/Mira/LoadMemory.h"

namespace fs = std::filesystem;
using Mira::ScriptFiles;

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

static Mira::LoadMemory memory;

static const fs::path folder = fs::absolute("script_files");

static void write(const fs::path &path, const std::string &bytes)
{
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << bytes;
}

// How scripts were read before:
static std::wstring reference(const fs::path &path)
{
	std::string bytes;
	FILE *f = _wfsopen(path.c_str(), L"rt", _SH_DENYNO);
	char buf[4096];
	for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0; )
		bytes.append(buf, n);
	fclose(f);
	size_t bom = bytes.starts_with("\xef\xbb\xbf") ? 3 : 0;
	std::wstring text(MultiByteToWideChar(CP_UTF8, 0, bytes.data() + bom, int(bytes.size() - bom), nullptr, 0), 0);
	MultiByteToWideChar(CP_UTF8, 0, bytes.data() + bom, int(bytes.size() - bom), text.data(), int(text.size()));
	return text;
}

static void texts()
{
	std::mt19937 random(7);
	const std::string parts[] = { "\r\n", "\r\n", "\r\n", "\n", "\r", "a", "[Section]", "key = value and more of it", " ", "\xe4\xb8\xad", "\xf0\x9f\x98\x80", "\xff", "\xe4", std::string(1, '\0'), "\xef\xbb\xbf" };
	const fs::path path = folder / "text.ini";
	std::string buffer;
	size_t different = 0;

	for (int i = 0; i < 3000; i++) {
		std::string bytes = i % 3 ? "" : "\xef\xbb\xbf";
		// Around the size of the buffers it used to be read in:
		if (i % 5 == 0)
			bytes += std::string(4096 - random() % 12, 'x');
		for (unsigned n = random() % 30; n; n--)
			bytes += parts[random() % std::size(parts)];
		if (i % 7 == 0)
			bytes.insert(random() % (bytes.size() + 1), 1, '\x1a');
		write(path, bytes);
		std::wstring_view text;
		different += !Mira::ReadScript(path.c_str(), &memory, &buffer, &text) || text != reference(path) || text.data()[text.size()];
	}
	check(!different, "the text is that of a file read in text mode");

	std::wstring_view text = L"kept";
	check(!Mira::ReadScript((folder / "none.ini").c_str(), &memory, &buffer, &text) && text == L"kept", "a file that is not there");
	write(path, "");
	check(Mira::ReadScript(path.c_str(), &memory, &buffer, &text) && text.empty(), "an empty one");
}

static bool excluded(const wchar_t *name) { return !wcsncmp(name, L"DISABLED", 8); }

static void walk(const fs::path &path, std::set<std::wstring> *out)
{
	for (const auto &entry : fs::directory_iterator(path)) {
		const std::wstring name = entry.path().filename();
		if (excluded(name.c_str())) {
			out->insert(L"excluded " + entry.path().wstring());
		} else if (entry.is_directory()) {
			walk(entry.path(), out);
		} else if (name.ends_with(L".ini")) {
			out->insert(L"script " + entry.path().wstring() + L" " + reference(entry.path()));
		} else {
			out->insert(L"other " + entry.path().wstring());
		}
	}
}

static void visit(ScriptFiles &files, ScriptFiles::Folder &at, std::set<std::wstring> *out)
{
	check(at.found, "a folder is found");
	const wchar_t *name = at.names.c_str();
	for (ScriptFiles::Kind kind : at.kinds) {
		if (kind == ScriptFiles::Kind::EXCLUDED)
			out->insert(L"excluded " + at.path + L"\\" + name);
		if (kind == ScriptFiles::Kind::OTHER)
			out->insert(L"other " + at.path + L"\\" + name);
		name += wcslen(name) + 1;
	}
	check(name == at.names.data() + at.names.size(), "as many names as kinds");
	for (auto &file : at.files) {
		files.Ready(*file);
		check(file->read && file->path == at.path + L"\\" + std::wstring(file->name), "a script is read");
		out->insert(L"script " + file->path + L" " + std::wstring(file->text));
	}
	for (auto &inner : at.folders)
		visit(files, files.Ready(*inner), out);
}

static void folders()
{
	std::mt19937 random(3);
	const fs::path root = folder / "Mods";
	size_t scripts = 0;
	for (int i = 0; i < 120; i++) {
		fs::path at = root / ("Mod " + std::to_string(i));
		for (unsigned depth = random() % 4; depth; depth--)
			at /= depth % 2 ? "Inner" : "DISABLED inner";
		for (unsigned n = random() % 4; n; n--, scripts++)
			write(at / (std::to_string(n) + ".ini"), "[Section" + std::to_string(i * 10 + n) + "]\r\nkey = value\r\n");
		write(at / "Texture.dds", "");
		write(at / "DISABLED.ini", "");
		write(at / "upper.INI", "");
	}

	std::set<std::wstring> expected, actual;
	walk(root, &expected);
	for (int i = 0; i < 20; i++) {
		actual.clear();
		ScriptFiles files(root.wstring(), excluded, &memory);
		visit(files, files.Root(), &actual);
		check(actual == expected, "every folder and file is there once");
	}
	check(scripts > 100, "enough of them to take several threads");

	// Given up in the middle:
	for (int i = 0; i < 200; i++) {
		ScriptFiles files(root.wstring(), excluded, &memory);
		if (i % 2)
			files.Ready(*files.Root().folders[i % files.Root().folders.size()]);
	}

	ScriptFiles none((folder / "none").wstring(), excluded, &memory);
	check(!none.Root().found && none.Root().names.empty(), "a folder that is not there");
}

static void blocks()
{
	struct Piece { char *at; size_t size; char fill; };
	std::mt19937 random(5);
	std::vector<Piece> pieces;
	Mira::LoadMemory::Blocks first;
	for (int i = 0; i < 4000; i++) {
		if (i == 2000)
			first = memory.Renew();
		const size_t size = i % 100 ? random() % 3000 + 1 : random() % 3000000 + 1, alignment = size_t(1) << random() % 7;
		char *at = static_cast<char*>(memory.allocate(size, alignment));
		check(!(uintptr_t(at) & (alignment - 1)), "memory is aligned");
		memset(at, char(i), size);
		pieces.push_back({ at, size, char(i) });
	}
	check(std::all_of(pieces.begin(), pieces.end(), [](const Piece &p) { return std::all_of(p.at, p.at + p.size, [&](char c) { return c == p.fill; }); }), "no piece is part of another");

	PROCESS_MEMORY_COUNTERS_EX before = {}, after = {};
	GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&before, sizeof(before));
	first = {};
	(void)memory.Renew();
	GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&after, sizeof(after));
	check(after.PrivateUsage + 50000000 < before.PrivateUsage, "it goes back to Windows");
}

int main()
{
	fs::remove_all(folder);
	texts();
	folders();
	blocks();
	fs::remove_all(folder);
	if (failures)
		return 1;
	std::cout << "script files: all checks passed\n";
	return 0;
}
