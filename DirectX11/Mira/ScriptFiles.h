#pragma once

#include <windows.h>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// The folders and files of the scripts, read ahead of the parser. Opening files and folders is most of what loading a
// large library waits for, more so with a virus scanner looking on, and hardly any of it is the processor's time of
// the caller. The threads are the ones Windows keeps for such work, only while the scripts are loaded, and never
// waited for before they have started on something: what none of them has got to, the caller reads itself.
//
// Knows nothing of the engine: qaqr/tests/script_files.cpp runs it.
namespace Mira {

// The text of a script, as the C runtime reads a text file: a line ends with a newline alone, Ctrl+Z ends the text.
// Without the byte order mark of UTF-8, and with a null character behind it. False when the file cannot be read.
// The bytes of the file go through the buffer, to be used again for the next one.
bool ReadScript(const wchar_t *path, std::pmr::memory_resource *memory, std::string *buffer, std::wstring_view *text);

class ScriptFiles {
public:
	// Whether a file or folder of this name is left out. Asked from several threads at once.
	using Excluded = std::function<bool(const wchar_t *name)>;

	enum class Kind : unsigned char { EXCLUDED, FOLDER, SCRIPT, OTHER };

	class Work {
		friend ScriptFiles;
		enum : int { WAITING, TAKEN, DONE };
		std::atomic<int> state = WAITING;
		virtual void Run(ScriptFiles &files, std::string *buffer) = 0;
	public:
		virtual ~Work() = default;
	};

	struct File final : Work {
		std::wstring path;
		std::wstring_view name; // in the names of its folder
		bool read = false;
		std::wstring_view text; // in the memory given
	private:
		void Run(ScriptFiles &files, std::string *buffer) override;
	};

	struct Folder final : Work {
		std::wstring path; // without a backslash at the end
		std::wstring_view name;
		bool found = false;
		// What is in it, in the order of the file system. Every name ends with a null character.
		std::wstring names;
		std::vector<Kind> kinds;
		std::vector<std::unique_ptr<File>> files;     // the scripts
		std::vector<std::unique_ptr<Folder>> folders; // without . and ..
	private:
		void Run(ScriptFiles &files, std::string *buffer) override;
	};

	// Begins with a folder and goes on with all folders in it.
	ScriptFiles(std::wstring path, Excluded excluded, std::pmr::memory_resource *memory);
	~ScriptFiles();
	ScriptFiles(const ScriptFiles&) = delete;
	ScriptFiles &operator=(const ScriptFiles&) = delete;

	// Nothing of a folder or file may be looked at before this has been given it:
	template <class T> T &Ready(T &work)
	{
		Finish(work);
		return work;
	}
	Folder &Root() { return Ready(root); }

private:
	static constexpr int THREADS = 3;

	void Finish(Work &work);
	static bool Take(Work &work);
	void Do(Work &work, std::string *buffer);
	void Add(const std::vector<Work*> &more);
	static void CALLBACK Thread(PTP_CALLBACK_INSTANCE, void *files, PTP_WORK);

	Excluded excluded;
	std::pmr::memory_resource *memory;
	std::string buffer; // of the caller, every thread has its own
	PTP_WORK pool = nullptr;
	std::mutex mutex;
	std::deque<Work*> waiting;
	int threads = 0;
	Folder root;
};

} // namespace Mira
