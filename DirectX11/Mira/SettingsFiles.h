#pragma once

// The settings files that can be read again while the game runs, without the
// scripts. Each module names its own once and says when it reads them, so that
// a tool can have a change applied at once (`settings`, qaqr/docs/control.md)
// while modules whose files stayed the same are left alone.
//
// Only the thread that presents comes here, besides static initialisation.
// Everything is in this header: a module that is compiled on its own needs no
// other source for it.

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace Mira::SettingsFiles {

struct Problem {
	std::string file;
	unsigned line{}; // zero when it is not known
	std::string what;
};
struct Outcome {
	std::vector<Problem> problems; // nothing of the files is used then, and the settings before stay
	bool reload = false;           // some of it only takes effect with the next load of the scripts

	// `why` may begin with "line 3: ", as the parsers have it.
	void refuse(std::string file, std::string_view why)
	{
		Problem p{std::move(file)};
		if (why.starts_with("line ")) {
			const auto read = std::from_chars(why.data() + 5, why.data() + why.size(), p.line);
			if (const auto rest = why.substr(size_t(read.ptr - why.data())); rest.starts_with(": "))
				why = rest.substr(2);
			else
				p.line = 0;
		}
		p.what = why;
		problems.push_back(std::move(p));
	}
};

struct Module {
	std::string name;
	// What read() reads, the settings file first. Nothing while the module has no use for them.
	std::vector<std::filesystem::path> (*files)();
	void (*read)(); // as for a reload, but on its own. Calls Begin().
	uint64_t stamp{};
	Outcome outcome; // of the last time
};

inline std::vector<std::unique_ptr<Module>> &Modules()
{
	static auto &modules = *new std::vector<std::unique_ptr<Module>>;
	return modules;
}

inline bool Add(std::string name, std::vector<std::filesystem::path> (*files)(), void (*read)())
{
	auto &modules = Modules();
	const auto at = std::find_if(modules.begin(), modules.end(), [&](const auto &m) { return m->name >= name; });
	if (at != modules.end() && (*at)->name == name)
		return false;
	modules.insert(at, std::make_unique<Module>(Module{std::move(name), files, read}));
	return true;
}

// Changes with the size, the time or the existence of any of the files.
inline uint64_t Stamp(const Module &module)
{
	uint64_t h = 0xcbf29ce484222325;
	const auto add = [&](const void *data, size_t size) {
		for (size_t i = 0; i < size; ++i)
			h = (h ^ static_cast<const uint8_t *>(data)[i]) * 0x100000001b3;
	};
	for (const auto &file : module.files()) {
		WIN32_FILE_ATTRIBUTE_DATA now{};
		const bool there = GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &now);
		add(file.c_str(), file.native().size() * sizeof(wchar_t));
		add(&there, sizeof(there));
		add(&now.nFileSizeLow, sizeof(now.nFileSizeLow));
		add(&now.nFileSizeHigh, sizeof(now.nFileSizeHigh));
		add(&now.ftLastWriteTime, sizeof(now.ftLastWriteTime));
	}
	return h | 1;
}

// A module calls this right before it reads its files, for whatever reason, and
// reports what came of it. The place stays valid.
inline Outcome &Begin(std::string_view name)
{
	static Outcome nobody;
	for (const auto &m : Modules())
		if (m->name == name) {
			m->stamp = Stamp(*m);
			m->outcome = {};
			return m->outcome;
		}
	return nobody = {};
}

struct Changes {
	std::vector<std::string> read, unchanged; // names
	std::vector<Problem> failed;              // also the ones from before, while the file is as it was
	bool reload = false;
	bool news = false;                        // anything was read or tried
};
// Of these modules, or of all when none is named.
inline Changes ReadChanged(std::span<const std::string> only = {})
{
	Changes out;
	for (const auto &m : Modules()) {
		if (!only.empty() && std::find(only.begin(), only.end(), m->name) == only.end())
			continue;
		const auto files = m->files();
		if (files.empty())
			continue;
		const bool changed = Stamp(*m) != m->stamp;
		if (changed) {
			out.news = true;
			// A file that somebody else has open for writing looks like one that is not there to most readers:
			const HANDLE file = CreateFileW(files.front().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
			const DWORD error = file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
			if (!error)
				CloseHandle(file);
			if (error && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
				m->outcome = {};
				m->outcome.refuse(files.front().filename().string(), "it cannot be read");
				m->stamp = 0; // the next time may be luckier
			} else {
				m->read();
			}
		}
		if (m->outcome.problems.empty())
			(changed ? out.read : out.unchanged).push_back(m->name);
		out.failed.insert(out.failed.end(), m->outcome.problems.begin(), m->outcome.problems.end());
		out.reload |= m->outcome.reload;
	}
	return out;
}

}
