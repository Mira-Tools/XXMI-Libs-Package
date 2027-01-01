#include "ScriptFiles.h"

#include <emmintrin.h>

#include <algorithm>
#include <cstring>

namespace Mira {

// ------------------------------------------------------ The text ------------------------------------------------------

std::wstring DecodeScript(std::string &&bytes)
{
	// As reading it in text mode does:
	if (const void *end = memchr(bytes.data(), 0x1a, bytes.size()))
		bytes.resize(static_cast<const char*>(end) - bytes.data());

	char *const begin = bytes.data(), *const end = begin + bytes.size();
	char *to = begin;
	for (char *from = begin; from < end; ) {
		char *stop = static_cast<char*>(memchr(from, '\r', end - from));
		const bool newline = stop && stop + 1 < end && stop[1] == '\n';
		if (!stop)
			stop = end;
		else if (!newline)
			stop++; // One of its own stays
		if (to != from)
			memmove(to, from, stop - from);
		to += stop - from;
		from = newline ? stop + 1 : stop;
	}

	const char *first = begin;
	if (to - first >= 3 && !memcmp(first, "\xef\xbb\xbf", 3))
		first += 3;
	if (first == to)
		return {};

	// A character of ASCII is the same in both. The rest is left to Windows:
	const size_t size = to - first;
	std::wstring text;
	size_t plain = 0;
	while (plain + 16 <= size && !_mm_movemask_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(first + plain))))
		plain += 16;
	const int rest = plain < size ? MultiByteToWideChar(CP_UTF8, 0, first + plain, int(size - plain), nullptr, 0) : 0;
	text.resize(plain + std::max(rest, 0));
	for (size_t i = 0; i < plain; i += 16) {
		const __m128i chars = _mm_loadu_si128(reinterpret_cast<const __m128i*>(first + i));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(&text[i]), _mm_unpacklo_epi8(chars, _mm_setzero_si128()));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(&text[i + 8]), _mm_unpackhi_epi8(chars, _mm_setzero_si128()));
	}
	if (rest > 0)
		MultiByteToWideChar(CP_UTF8, 0, first + plain, int(size - plain), &text[plain], rest);
	return text;
}

bool ReadScript(const wchar_t *path, std::wstring *text)
{
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return false;

	LARGE_INTEGER size = {};
	GetFileSizeEx(file, &size);
	std::string bytes(size_t(std::clamp<LONGLONG>(size.QuadPart, 0, INT_MAX)), '\0');
	size_t used = 0;
	for (DWORD read; used < bytes.size() && ReadFile(file, &bytes[used], DWORD(bytes.size() - used), &read, nullptr) && read; )
		used += read;
	CloseHandle(file);

	bytes.resize(used);
	*text = DecodeScript(std::move(bytes));
	return true;
}

// ------------------------------------------------------ Ahead of it ------------------------------------------------------

void ScriptFiles::File::Run(ScriptFiles &)
{
	read = ReadScript(path.c_str(), &text);
}

void ScriptFiles::Folder::Run(ScriptFiles &reader)
{
	WIN32_FIND_DATAW data;
	HANDLE find = FindFirstFileExW((path + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
	if (find == INVALID_HANDLE_VALUE)
		return;

	found = true;
	do {
		const std::wstring_view name = data.cFileName;
		Kind kind = Kind::OTHER;
		if (reader.excluded(data.cFileName))
			kind = Kind::EXCLUDED;
		else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			kind = Kind::FOLDER;
		else if (name.ends_with(L".ini"))
			kind = Kind::SCRIPT;
		kinds.push_back(kind);
		names.append(name).append(1, L'\0');
	} while (FindNextFileW(find, &data));
	FindClose(find);

	// The names stay where they are from here on:
	std::vector<Work*> more;
	const auto add = [&](auto &list, std::wstring_view name) {
		auto &work = list.emplace_back(std::make_unique<typename std::decay_t<decltype(list)>::value_type::element_type>());
		work->path.reserve(path.size() + 1 + name.size());
		work->path.append(path).append(1, L'\\').append(name);
		work->name = name;
		more.push_back(work.get());
	};
	const wchar_t *at = names.c_str();
	for (const Kind kind : kinds) {
		const std::wstring_view name = at;
		at += name.size() + 1;
		if (kind == Kind::SCRIPT)
			add(files, name);
		else if (kind == Kind::FOLDER && name != L"." && name != L"..")
			add(folders, name);
	}
	reader.Add(more);
}

ScriptFiles::ScriptFiles(std::wstring path, Excluded excluded) :
	excluded(std::move(excluded))
{
	pool = CreateThreadpoolWork(Thread, this, nullptr);
	root.path = std::move(path);
	Finish(root);
}

ScriptFiles::~ScriptFiles()
{
	{
		std::lock_guard lock(mutex);
		waiting.clear();
	}
	if (pool) {
		// Those that have not started do not, so this waits for no thread that cannot start:
		WaitForThreadpoolWorkCallbacks(pool, TRUE);
		CloseThreadpoolWork(pool);
	}
}

bool ScriptFiles::Take(Work &work)
{
	int waiting = Work::WAITING;
	return work.state.compare_exchange_strong(waiting, Work::TAKEN, std::memory_order_acq_rel);
}

void ScriptFiles::Do(Work &work)
{
	work.Run(*this);
	work.state.store(Work::DONE, std::memory_order_release);
	work.state.notify_all();
}

void ScriptFiles::Finish(Work &work)
{
	if (Take(work)) {
		Do(work);
		return;
	}
	for (int state; (state = work.state.load(std::memory_order_acquire)) != Work::DONE; )
		work.state.wait(state, std::memory_order_acquire);
}

void ScriptFiles::Add(const std::vector<Work*> &more)
{
	int start = 0;
	{
		std::lock_guard lock(mutex);
		waiting.insert(waiting.end(), more.begin(), more.end());
		for (; pool && threads < THREADS && size_t(threads) < waiting.size(); threads++)
			start++;
	}
	for (; start; start--)
		SubmitThreadpoolWork(pool);
}

void CALLBACK ScriptFiles::Thread(PTP_CALLBACK_INSTANCE, void *files, PTP_WORK)
{
	ScriptFiles &self = *static_cast<ScriptFiles*>(files);

	for (;;) {
		Work *work;
		{
			std::lock_guard lock(self.mutex);
			if (self.waiting.empty()) {
				self.threads--;
				return;
			}
			work = self.waiting.front();
			self.waiting.pop_front();
		}
		if (Take(*work))
			self.Do(*work);
	}
}

} // namespace Mira
