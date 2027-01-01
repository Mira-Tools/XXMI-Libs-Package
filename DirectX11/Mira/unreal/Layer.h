#pragma once

// The game layer as a whole: its settings, the search on a thread of its own, and the work on the game's thread. Nothing
// of it exists until mira-game.ini says so, and then it goes step by step. Each step only begins when the one before
// proved right, and whatever does not leaves the game as it is:
//
//   waiting    for the game's window
//   searching  a thread reads the program's variables and works out where things are (Discover.h)
//   proving    the first functions are called, which only calculate something, and have to return what is known
//   ready      features may change what they are there for; or `limited`, where objects are only looked at
//
// The game's thread is reached through its messages: a window of our own that nobody sees belongs to it, and the engine
// takes that window's messages between two frames as it does with its own. No code of the game is changed for it, and
// nothing is posted from the game's thread, so its message loop always comes to its end.
//
// The host calls Frame, Command and ReadSettings on the thread that presents. Runtime.cpp connects it with the runtime.

#include "Discover.h"
#include "Feature.h"
#include "Inspect.h"
#include "../Control.h"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace Mira::Unreal {

// What the host says, and what tests have otherwise.
struct Environment {
	std::filesystem::path folder; // for the settings, the report and the mark
	std::string version;          // of the runtime
	std::function<void(const std::string &)> log;
	const wchar_t *window_class = L"UnrealWindow";
	uint32_t steady_ms = 60000;   // after that long a new step counts as survived
	std::vector<uint32_t> attempts_ms = {3000, 10000, 20000, 40000, 60000}; // the wait before each, as a game that starts up has no tables yet
	uint32_t look_ms = 500;       // between two looks for the window and for a world
};

class Layer {
public:
	explicit Layer(Environment environment);
	~Layer() { Shutdown(); }

	static constexpr wchar_t SettingsFile[] = L"mira-game.ini", ReportFile[] = L"mira-game-report.txt", MarkFile[] = L"mira-game.mark", CacheFile[] = L"mira-game-cache.txt";

	void Add(std::unique_ptr<Feature> feature); // before the first frame

	// Returns what is wrong with the file, as "line 3: ...", and keeps what was set before.
	std::string ReadSettings();
	// True while there is nothing to do in a frame, which then need not come here.
	bool Resting() const { return resting.load(std::memory_order_relaxed); }
	void Frame();
	std::optional<Control::Reply> Command(const Control::Call &call);
	// Gives everything back and waits for that. For a host that is unloaded.
	void Shutdown();
	// The process ends as it should. Touches nothing but the mark, as it runs while the last thread unloads.
	void Exit();

	enum class State : uint8_t { Off, Stopped, Waiting, Searching, Entering, Proving, Ready, Limited, Failed, Closing };
	State Now() const { return state.load(); }
	// How much was started, for tests: nothing while it is off.
	struct Counts { int threads = 0, hooks = 0, ticks = 0; };
	Counts Done() const { return {threads, hooks, ticks}; }

private:
	struct Slot {
		std::unique_ptr<Feature> feature;
		std::vector<FeatureSetting> settings; // applied
		std::string problem;                  // with them
		uint64_t last_ms = 0;
		bool started = false, busy = false, new_map = true, disabled = false;
		int faults = 0;
		double cost = 0, most = 0;            // microseconds, on average and at the most
	};
	struct Job {
		std::string id;
		std::vector<std::string> words;
		uint64_t since = 0;
		std::unique_ptr<Inspection> inspection;
		std::optional<Control::Reply> reply;
		bool done = false;
	};

	// ---- The thread that presents
	void Look(uint64_t now);
	void Enter(uint64_t now);
	void Leave();
	void WriteReport();
	std::string StatusReply(std::string_view id);

	// ---- The mark that shows a crash to the next start
	bool CrashedBefore();
	// Before something is done for the first time. False when it cannot be written down.
	bool Arm();
	// The same for the game's thread: false until it is written, so ask again in the next tick.
	bool Armed();
	void Disarm();
	std::string Stamp() const;

	// ---- Files. A virus scanner can hold one up for a tenth of a second, so neither the game's thread nor the one that
	// presents writes them. The process's pool does.
	void WantFiles();
	void Files();
	void SyncMark();

	// ---- The thread that searches
	void Search(DWORD game_thread);
	bool Attempt(DWORD game_thread, const Rest &rest, bool last);

	// ---- The game's thread
	static LRESULT CALLBACK Hook(int code, WPARAM removed, LPARAM message);
	static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wp, LPARAM lp);
	void Tick();
	void Prove(uint64_t now);
	void RunJobs(const Deadline &share);
	void RunFeatures(const Deadline &share, uint64_t now);
	void ApplySettings();
	void Finish(bool calls);
	template <class Work> bool Guard(Slot &slot, const char *what, Work &&work);
	void Compose(bool describe);
	uint64_t NextDue(uint64_t now);
	void End(Slot &slot, bool calls);

	void Say(const std::string &line) { if (env.log) env.log(line); }
	void Become(State to, std::string why = {});

	const Environment env;
	std::atomic<State> state = State::Off;
	std::atomic<bool> resting = false;
	std::atomic<int> threads = 0, hooks = 0, ticks = 0;

	// The thread that presents:
	bool on = false;
	HHOOK hook = nullptr;
	uint64_t look_at = 0;
	std::thread searcher;
	std::atomic<bool> cancel = false, searched = false;
	std::condition_variable waits; // with lock, between two attempts

	// Any:
	std::atomic<HWND> main = nullptr, window = nullptr;
	std::atomic<DWORD> thread = 0;
	std::atomic<bool> posted = false, stop = false;
	std::atomic<uint64_t> due = 0;
	std::atomic<bool> settings_changed = false;

	std::mutex file_lock;
	std::atomic<bool> mark_wanted = false, mark_there = false, mark_ever = false, mark_failed = false, files_pending = false;
	std::atomic<int> files_running = 0;
	std::atomic<uint64_t> armed_at = 0;
	std::wstring mark_path;

	mutable std::mutex lock; // what follows
	std::map<std::string, std::vector<FeatureSetting>> settings; // by section
	Discovery discovery;
	Findings findings;
	std::string engine_version, why; // why it is not ready
	std::vector<std::shared_ptr<Job>> jobs;
	std::vector<std::string> feature_lines;  // of the report
	std::string feature_status;              // as JSON, without the brackets
	bool crashed = false;
	std::atomic<bool> report = false;        // is to be put together
	std::string report_text;                 // and to be written
	std::atomic<int32_t> object_count = 0;

	// The game's thread, and before it is entered the one that searches:
	Bridge bridge;
	UeEngine engine{bridge};
	bool may_prove = false, inside = false;
	UeWeakObjectHandle world;
	std::vector<Slot> slots;
	size_t next_slot = 0;
	uint64_t prove_at = 0, composed_at = 0;
	std::vector<uint64_t> describe_at; // features find what they need little by little
};

const char *NameOf(Layer::State state);

}
