#include "Layer.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace Mira::Unreal {
namespace {

constexpr int ShareOfFrame = 500;              // microseconds of the game's thread in one tick
constexpr uint64_t ComposeMs = 500, JobMs = 60000;
constexpr size_t MostSettings = 64 * 1024;
constexpr UINT TickMessage = WM_APP + 0x4d;
constexpr wchar_t WindowClass[] = L"Mira.Game.Layer";

constexpr const char *NoMark = "nothing can be written beside the runtime, so a crash could not be remembered";

std::atomic<Layer *> entering = nullptr; // the one whose window the hook makes

std::string_view trim(std::string_view s)
{
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
	return s;
}

std::string read_file(const std::filesystem::path &path, size_t most)
{
	std::ifstream file(path, std::ios::binary);
	std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	if (text.size() > most)
		text.resize(most);
	return text;
}

bool write_file(const std::filesystem::path &path, std::string_view text)
{
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	file.write(text.data(), std::streamsize(text.size()));
	file.close();
	return !file.fail();
}

uint64_t whole(const FILETIME &time) { return uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime; }

// Of a process, so that its number is not taken for that of another one. Zero when it is not running.
uint64_t began(DWORD process)
{
	const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
	if (!handle)
		return 0;
	FILETIME created{}, ended{}, kernel{}, user{};
	DWORD code = 0;
	const bool runs = GetExitCodeProcess(handle, &code) && code == STILL_ACTIVE && GetProcessTimes(handle, &created, &ended, &kernel, &user);
	CloseHandle(handle);
	return runs ? whole(created) : 0;
}

std::filesystem::path program()
{
	wchar_t path[1024];
	return std::wstring(path, GetModuleFileNameW(nullptr, path, DWORD(std::size(path))));
}

// Its size and time, by which the places in it are remembered.
std::string program_stamp()
{
	WIN32_FILE_ATTRIBUTE_DATA now{};
	GetFileAttributesExW(program().c_str(), GetFileExInfoStandard, &now);
	return std::to_string(uint64_t(now.nFileSizeHigh) << 32 | now.nFileSizeLow) + ' ' + std::to_string(whole(now.ftLastWriteTime));
}

HMODULE own_module()
{
	HMODULE module = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t *>(&own_module), &module);
	return module;
}

// An error in code of ours, or in the game's below it. Objects on the stack are left as they are, which may lose some memory.
DWORD guarded(void (*work)(void *), void *context)
{
	DWORD code = 0;
	__try {
		work(context);
		return 0;
	} __except ((code = GetExceptionCode()) >= 0xc0000000 && code != 0xe06d7363 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		return code;
	}
}

// A message box of the engine takes messages too, in the middle of whatever went wrong.
bool in_message_box()
{
	GUITHREADINFO info{sizeof(info)};
	wchar_t type[16]{};
	return GetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndActive && GetClassNameW(info.hwndActive, type, int(std::size(type))) && !wcscmp(type, L"#32770");
}

double microseconds(LARGE_INTEGER from)
{
	static const double each = [] {
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		return 1e6 / double(frequency.QuadPart);
	}();
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return double(now.QuadPart - from.QuadPart) * each;
}

}

const char *NameOf(Layer::State state)
{
	static constexpr const char *names[] = {"off", "stopped", "waiting", "searching", "entering", "proving", "ready", "limited", "failed", "closing"};
	return names[size_t(state)];
}

Layer::Layer(Environment environment) : env(std::move(environment))
{
	bridge.OnLog([this](const std::string &line) { Say(line); });
}

void Layer::Add(std::unique_ptr<Feature> feature)
{
	slots.emplace_back().feature = std::move(feature);
}

void Layer::Become(State to, std::string reason)
{
	if (!reason.empty())
		Say("Game layer: " + std::string(NameOf(to)) + ": " + reason);
	else if (to == State::Ready)
		Say("Game layer: ready");
	std::lock_guard hold(lock);
	state = to;
	why = std::move(reason);
	report = true;
}

// ---- Settings

std::string Layer::ReadSettings()
{
	const std::string text = read_file(env.folder / SettingsFile, MostSettings + 1);
	if (text.size() > MostSettings)
		return "the file is larger than 64 KiB";
	std::map<std::string, std::vector<FeatureSetting>> read;
	std::string section;
	std::string_view rest = text;
	if (rest.starts_with("\xef\xbb\xbf"))
		rest.remove_prefix(3);
	bool wanted = false;
	for (unsigned line = 1; !rest.empty(); ++line) {
		const size_t end = std::min(rest.find('\n'), rest.size());
		std::string_view s = rest.substr(0, end);
		// A comment behind a value begins with a blank.
		for (const char *comment : {" ;", "\t;"})
			s = s.substr(0, s.find(comment));
		s = trim(s);
		rest.remove_prefix(std::min(end + 1, rest.size()));
		const std::string at = "line " + std::to_string(line) + ": ";
		if (s.empty() || s.front() == ';' || s.front() == '#')
			continue;
		if (s.front() == '[') {
			if (s.back() != ']')
				return at + "the section name is not closed";
			section = Lower(trim(s.substr(1, s.size() - 2)));
			continue;
		}
		const size_t equals = s.find('=');
		if (equals == s.npos || !equals)
			return at + "expected key = value";
		FeatureSetting setting{Lower(trim(s.substr(0, equals))), std::string(trim(s.substr(equals + 1))), line};
		if (section != "game") {
			read[section].push_back(std::move(setting));
			continue;
		}
		const std::string value = Lower(setting.value);
		if (setting.key != "objects")
			return at + "[game] does not know " + setting.key;
		if (value != "on" && value != "off" && value != "1" && value != "0")
			return at + "objects is on or off";
		wanted = value == "on" || value == "1";
	}
	{
		std::lock_guard hold(lock);
		settings = std::move(read);
	}
	settings_changed = true;
	due = 0;

	const State now = state;
	if (!wanted) {
		if (std::exchange(on, false) || now == State::Stopped || now == State::Failed)
			Leave();
	} else if (now == State::Off || now == State::Stopped || now == State::Failed) {
		on = true;
		mark_path = env.folder / MarkFile;
		if (CrashedBefore()) {
			Become(State::Stopped, "the last time it was on, the game ended before it had run well for a minute. Save mira-game.ini again to try once more");
		} else {
			look_at = 0;
			Become(State::Waiting);
		}
	} else {
		on = true;
	}
	resting = !on && state == State::Off;
	return {};
}

void Layer::Leave()
{
	const State now = state;
	if (now == State::Off || now == State::Closing)
		return;
	look_at = 0;
	{
		std::lock_guard hold(lock); // or a wait that is about to begin would not hear of it
		cancel = true;
	}
	waits.notify_all();
	stop = true;
	due = 0;
	Become(State::Closing);
}

// ---- The mark

std::string Layer::Stamp() const
{
	WIN32_FILE_ATTRIBUTE_DATA now{};
	GetFileAttributesExW((env.folder / SettingsFile).c_str(), GetFileExInfoStandard, &now);
	return std::to_string(now.nFileSizeLow) + '-' + std::to_string(whole(now.ftLastWriteTime));
}

bool Layer::CrashedBefore()
{
	const std::string text = read_file(mark_path, 256);
	char word[16]{}, stamp[64]{};
	unsigned long process = 0;
	unsigned long long created = 0;
	const std::string now = Stamp();
	bool stay = false;
	if (sscanf_s(text.c_str(), "stopped %63s", stamp, unsigned(sizeof(stamp))) == 1) {
		stay = stamp == now;
	} else if (sscanf_s(text.c_str(), "%15s %lu %llu", word, unsigned(sizeof(word)), &process, &created) == 3 && !strcmp(word, "running")) {
		// One that is still there is another game that runs beside this one.
		stay = began(process) != created;
		if (stay)
			write_file(mark_path, "stopped " + now + "\n");
	}
	if (!stay && text.starts_with("stopped"))
		DeleteFileW(mark_path.c_str());
	std::lock_guard hold(lock);
	crashed = stay;
	return stay;
}

bool Layer::Arm()
{
	armed_at = GetTickCount64();
	mark_wanted = true;
	std::lock_guard hold(file_lock);
	SyncMark();
	return mark_there;
}

bool Layer::Armed()
{
	armed_at = GetTickCount64();
	if (mark_there && mark_wanted)
		return true;
	mark_wanted = true;
	WantFiles();
	return false;
}

void Layer::Disarm()
{
	if (mark_wanted.exchange(false) || mark_there)
		WantFiles();
}

void Layer::Exit()
{
	// Without a lock, as a thread that has one may be gone.
	if (mark_ever)
		DeleteFileW(mark_path.c_str());
}

// ---- Files

void Layer::WantFiles()
{
	if (files_pending.exchange(true))
		return;
	++files_running;
	if (!TrySubmitThreadpoolCallback([](PTP_CALLBACK_INSTANCE, void *self) { static_cast<Layer *>(self)->Files(); }, this, nullptr))
		Files();
}

void Layer::Files()
{
	files_pending = false; // whatever is wanted from here on asks anew
	{
		std::lock_guard hold(file_lock);
		SyncMark();
		std::string text;
		{
			std::lock_guard shared(lock);
			text.swap(report_text);
		}
		if (!text.empty())
			write_file(env.folder / ReportFile, text);
	}
	--files_running;
}

// With the file lock.
void Layer::SyncMark()
{
	const bool wanted = mark_wanted;
	if (wanted && !mark_there) {
		const DWORD process = GetCurrentProcessId();
		mark_ever = true;
		mark_there = write_file(mark_path, "running " + std::to_string(process) + ' ' + std::to_string(began(process)) + "\n");
		mark_failed = !mark_there;
		if (mark_failed)
			mark_wanted = false;
	} else if (!wanted && mark_there) {
		DeleteFileW(mark_path.c_str());
		mark_there = false;
	}
}

// ---- The thread that presents

void Layer::Frame()
{
	if (resting)
		return;
	const uint64_t now = GetTickCount64();
	if (mark_wanted && now - armed_at >= env.steady_ms)
		Disarm();
	if (report.exchange(false))
		WriteReport();
	if (searched && searcher.joinable())
		searcher.join();
	switch (state) {
	case State::Waiting:
		Look(now);
		break;
	case State::Searching:
		break;
	case State::Entering:
		Enter(now);
		break;
	case State::Proving:
	case State::Ready:
	case State::Limited:
		// Once per tick, and only from here: posting from the game's thread could keep its message loop from ending.
		if (now >= due && !posted.exchange(true) && !PostMessageW(window, TickMessage, 0, 0)) {
			posted = false;
			Become(State::Closing, "the game's window is gone");
		}
		break;
	case State::Closing:
		if (hook) {
			// It may be at work right now, and then the window is there in a moment.
			UnhookWindowsHookEx(std::exchange(hook, nullptr));
			look_at = now + 100;
		}
		if (searcher.joinable() || now < look_at)
			break;
		if (const HWND own = window; own && IsWindow(own)) {
			if (!posted.exchange(true) && !PostMessageW(own, TickMessage, 0, 0))
				posted = false;
			break;
		}
		window = nullptr;
		cancel = searched = stop = posted = false;
		Disarm();
		if (on && (!main || IsWindow(main))) {
			Become(State::Waiting);
		} else {
			Become(State::Off);
		}
		break;
	default:
		resting = !mark_wanted && !mark_there && !report && !files_running;
	}
}

// The window of the game, which tells its thread.
void Layer::Look(uint64_t now)
{
	if (now < look_at)
		return;
	look_at = now + env.look_ms;
	struct Largest { const wchar_t *name; HWND best; int64_t size; } search{env.window_class, nullptr, 0};
	EnumWindows([](HWND at, LPARAM into) -> BOOL {
		auto &s = *reinterpret_cast<Largest *>(into);
		DWORD process = 0;
		wchar_t name[64]{};
		RECT area{};
		if (GetWindowThreadProcessId(at, &process) && process == GetCurrentProcessId() && IsWindowVisible(at) && GetClassNameW(at, name, int(std::size(name))) &&
				!wcscmp(name, s.name) && GetWindowRect(at, &area))
			if (const int64_t size = int64_t(area.right - area.left) * (area.bottom - area.top); size >= s.size) {
				s.best = at;
				s.size = size;
			}
		return TRUE;
	}, reinterpret_cast<LPARAM>(&search));
	if (!search.best)
		return;
	main = search.best;
	thread = GetWindowThreadProcessId(search.best, nullptr);
	cancel = searched = false;
	Become(State::Searching);
	++threads;
	searcher = std::thread([this, game = thread.load()] { Search(game); });
}

// A window of our own on the game's thread. Only that thread can make one, so it is asked for the length of one message.
void Layer::Enter(uint64_t now)
{
	if (window) {
		if (hook)
			UnhookWindowsHookEx(std::exchange(hook, nullptr));
		due = 0;
		std::string reason;
		{
			std::lock_guard hold(lock);
			reason = why;
		}
		Become(may_prove ? State::Proving : State::Limited, may_prove ? std::string() : reason);
		return;
	}
	if (now < look_at)
		return;
	look_at = now + env.look_ms;
	entering = this;
	if (!hook) {
		// A hook for one thread of this process, which needs no module.
		hook = SetWindowsHookExW(WH_GETMESSAGE, Hook, nullptr, thread);
		++hooks;
		if (!hook)
			return Become(State::Failed, "the game's thread does not let itself be reached, error " + std::to_string(GetLastError()));
	}
	PostThreadMessageW(thread, WM_NULL, 0, 0);
}

LRESULT CALLBACK Layer::Hook(int code, WPARAM removed, LPARAM message)
{
	if (Layer *const layer = code == HC_ACTION ? entering.load() : nullptr; layer && !layer->window && GetCurrentThreadId() == layer->thread) {
		entering = nullptr;
		WNDCLASSEXW type{sizeof(type)};
		type.lpfnWndProc = Procedure;
		type.hInstance = own_module();
		type.lpszClassName = WindowClass;
		RegisterClassExW(&type);
		layer->window = CreateWindowExW(0, WindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, layer);
	}
	return CallNextHookEx(nullptr, code, removed, message);
}

LRESULT CALLBACK Layer::Procedure(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
	if (message == WM_NCCREATE)
		SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<const CREATESTRUCTW *>(lp)->lpCreateParams));
	auto *const layer = reinterpret_cast<Layer *>(GetWindowLongPtrW(window, GWLP_USERDATA));
	if (layer && message == TickMessage) {
		layer->Tick();
		return 0;
	}
	if (layer && message == WM_NCDESTROY) {
		SetWindowLongPtrW(window, GWLP_USERDATA, 0);
		layer->window = nullptr;
	}
	return DefWindowProcW(window, message, wp, lp);
}

// ---- The thread that searches. It only reads.

void Layer::Search(DWORD game_thread)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	Deadline slice(2000);
	const Rest rest = [&] {
		if (cancel)
			throw Cancelled();
		if (slice.Over()) {
			Sleep(1);
			slice = Deadline(2000);
		}
	};
	try {
		for (size_t i = 0; i < env.attempts_ms.size(); ++i) {
			{
				std::unique_lock hold(lock);
				if (waits.wait_for(hold, std::chrono::milliseconds(env.attempts_ms[i]), [&] { return cancel.load(); }))
					throw Cancelled();
			}
			// From here on something of the game is touched, if only to read it.
			if (!Arm()) {
				Become(State::Failed, NoMark);
				break;
			}
			if (Attempt(game_thread, rest, i + 1 == env.attempts_ms.size()))
				break;
			std::string missing;
			{
				std::lock_guard hold(lock);
				missing = findings.missing;
			}
			if (i + 1 == env.attempts_ms.size())
				Become(State::Failed, "this game is not understood, as this was not found: " + missing);
		}
	} catch (const Cancelled &) {
	} catch (const std::exception &e) {
		if (!cancel)
			Become(State::Failed, std::string("the search ended with ") + e.what());
	}
	searched = true;
}

// True when there is no reason to try again.
bool Layer::Attempt(DWORD game_thread, const Rest &rest, bool last)
{
	const Image image = Image::OfProgram();
	const std::filesystem::path cache = env.folder / CacheFile;
	const std::string stamp = program_stamp();
	Memory memory;
	Discovery found;
	Findings say;
	Spots hint;
	if (const std::string text = read_file(cache, 1024); text.starts_with(stamp + '\n'))
		sscanf_s(text.c_str() + stamp.size(), " names=%x objects=%x thread=%x", &hint.names, &hint.objects, &hint.thread);

	LARGE_INTEGER from;
	QueryPerformanceCounter(&from);
	bool understood = image.size && FindTables(memory, image, game_thread, hint, rest, say, found) && FindOffsets(memory, image, rest, say, found);
	bool proven = false;
	if (understood) {
		char text[128];
		snprintf(text, sizeof(text), "\nnames=%x\nobjects=%x\nthread=%x\n", found.spots.names, found.spots.objects, found.spots.thread);
		write_file(cache, stamp + text);
		Unreal::Bind(bridge, found, rest);
		proven = CheckFacts(bridge, say) && FindEvent(bridge, image, found.types, rest, say);
		// A lock has the number of a thread too, but only for a moment.
		memory.Renew();
		found.thread = found.thread && memory.At<uint32_t>(image.begin + found.spots.thread) == game_thread;
		if (proven && !found.thread)
			proven = say.Stop("the game's thread");
	}
	say.Say("the search took %.0f ms beside the game", microseconds(from) / 1000);
	const std::string missing = say.missing;
	// What is not there yet may come while the game starts up. What is otherwise stays so.
	const bool settled = proven || say.differ || last;
	{
		std::lock_guard hold(lock);
		discovery = std::move(found);
		findings = std::move(say);
		report = true;
		may_prove = proven;
		object_count = understood ? bridge.ObjectCount() : 0;
	}
	if (!understood || !settled)
		return false;
	rest(); // which ends here if it was switched off meanwhile
	Become(State::Entering, proven ? std::string() : "objects can be looked at, but nothing is changed, as this was not found: " + missing);
	return true;
}

// ---- The game's thread

void Layer::Tick()
{
	// A function of the game that waits by taking messages would come here again.
	if (std::exchange(inside, true))
		return;
	if (!stop && in_message_box()) {
		due = GetTickCount64() + 200;
		inside = posted = false;
		return;
	}
	++ticks;
	struct Context { Layer *layer; std::string error; } context{this};
	const DWORD code = guarded([](void *p) {
		auto &[self, error] = *static_cast<Context *>(p);
		try {
			const Deadline share(ShareOfFrame);
			const uint64_t now = GetTickCount64();
			self->bridge.memory.Renew();
			if (self->stop || !IsWindow(self->main)) {
				self->Finish(self->stop);
				return;
			}
			if (self->state == State::Proving && now >= self->prove_at)
				self->Prove(now);
			self->RunJobs(share);
			if (self->state == State::Ready) {
				if (self->settings_changed.exchange(false))
					self->ApplySettings();
				self->RunFeatures(share, now);
				if (self->bridge.CallsEnded() || self->mark_failed) {
					for (Slot &slot : self->slots)
						self->End(slot, !self->bridge.CallsEnded());
					self->bridge.Limit(Tier::Read);
					self->Become(State::Limited, self->mark_failed ? NoMark : "too many functions of the game failed, so none is called any more");
				}
			}
			if (self->bridge.Searching() && !share.Over())
				self->bridge.Search(share);
			if (now - self->composed_at >= ComposeMs)
				self->Compose(false);
			self->due = self->NextDue(now);
		} catch (const std::exception &e) {
			error = e.what();
		}
	}, &context);
	if (code || !context.error.empty()) {
		char text[16];
		snprintf(text, sizeof(text), "%08lx", code);
		for (Slot &slot : slots)
			End(slot, false);
		bridge.Limit(Tier::None);
		due = UINT64_MAX;
		Become(State::Failed, "an error of its own, " + (code ? std::string(text) : context.error));
	}
	inside = false;
	posted = false;
}

// The first calls. They only calculate, and the answers are known.
void Layer::Prove(uint64_t now)
{
	// Before there is a world the engine is still starting.
	if (GetCurrentThreadId() != thread || !engine.World()) {
		prove_at = now + env.look_ms;
		return;
	}
	if (!Armed()) {
		if (mark_failed)
			Become(State::Limited, NoMark);
		return;
	}
	bridge.Allow();
	std::string failed, version;
	for (const auto &[a, b] : {std::pair{2, 3}, {-7, 7}, {100000, 23}}) {
		UeCall add = engine.Library("KismetMathLibrary", "Add_IntInt");
		if (!add.Set("A", a).Set("B", b).Run() || add.Number() != a + b)
			failed = "Add_IntInt";
	}
	if (failed.empty()) {
		UeCall grow = engine.Library("KismetMathLibrary", "Multiply_VectorFloat");
		const bool ran = grow.Set("A", UeVector{1, -2, 0.5}).Set("B", 4.0).Run();
		if (const UeVector v = grow.Vector(); !ran || v.x != 4 || v.y != -8 || v.z != 2)
			failed = "Multiply_VectorFloat";
	}
	if (failed.empty()) {
		UeCall ask = engine.Library("KismetSystemLibrary", "GetEngineVersion");
		version = ask.Run() ? ask.Text() : std::string();
		if (!version.starts_with("4."))
			failed = "GetEngineVersion";
	}
	if (failed.empty()) {
		const void *const actor = bridge.FindClass("Actor");
		const UeFName name = engine.Name("Actor"), numbered = engine.Name("Actor_7");
		if (!(name == bridge.NameOf(actor)) || numbered.comparison_index != name.comparison_index || numbered.number != 8)
			failed = "Conv_StringToName";
	}
	{
		std::lock_guard hold(lock);
		engine_version = version;
	}
	if (!failed.empty()) {
		bridge.Limit(Tier::Read);
		return Become(State::Limited, "objects can be looked at, but nothing is changed, as the game gave a wrong answer: " + failed);
	}
	settings_changed = true;
	describe_at = {now + 5000, now + 60000};
	Become(State::Ready);
}

template <class Work> bool Layer::Guard(Slot &slot, const char *what, Work &&work)
{
	struct Context { Work *work; std::string error; } context{&work};
	const DWORD code = guarded([](void *p) {
		auto &[run, error] = *static_cast<Context *>(p);
		try {
			(*run)();
		} catch (const std::exception &e) {
			error = e.what();
		} catch (...) {
			error = "an exception";
		}
	}, &context);
	if (!code && context.error.empty())
		return true;
	char text[16];
	snprintf(text, sizeof(text), "%08lx", code);
	++slot.faults;
	Say("Game layer: " + std::string(slot.feature->Name()) + " failed in " + what + ": " + (code ? text : context.error) + (slot.faults == 2 ? ", it stays off until the next start" : ""));
	if (slot.faults == 2)
		End(slot, true);
	return false;
}

// Gives back what a feature changed.
void Layer::End(Slot &slot, bool calls)
{
	slot.disabled = slot.faults >= 2;
	composed_at = 0;
	if (!std::exchange(slot.started, false))
		return;
	++slot.faults; // so that an error in here does not lead here again
	Guard(slot, "Stop", [&] { slot.feature->Stop(engine, calls); });
	--slot.faults;
	slot.busy = false;
	slot.settings.clear();
}

void Layer::ApplySettings()
{
	std::map<std::string, std::vector<FeatureSetting>> read;
	{
		std::lock_guard hold(lock);
		read = settings;
	}
	for (Slot &slot : slots) {
		if (slot.disabled)
			continue;
		const auto &lines = read[slot.feature->Name()];
		const auto same = [](const FeatureSetting &a, const FeatureSetting &b) { return a.key == b.key && a.value == b.value && a.line == b.line; };
		if (slot.started && lines.size() == slot.settings.size() && std::equal(lines.begin(), lines.end(), slot.settings.begin(), same))
			continue;
		slot.started = true;
		slot.settings = lines;
		std::string problem;
		Guard(slot, "ApplySettings", [&] { problem = slot.feature->ApplySettings(lines); });
		if (!problem.empty() && problem != slot.problem)
			Say("Game layer: mira-game.ini, " + std::string(slot.feature->Name()) + ": " + problem);
		slot.problem = std::move(problem);
	}
	Compose(false);
}

void Layer::RunFeatures(const Deadline &share, uint64_t now)
{
	const bool any = std::any_of(slots.begin(), slots.end(), [](const Slot &slot) { return !slot.disabled && slot.started && slot.feature->IntervalMs(); });
	void *const present = any ? engine.World() : nullptr;
	if (!present)
		return;
	if (engine.Alive(world) != present) {
		world = engine.Weak(present);
		engine.ForgetMap();
		for (Slot &slot : slots)
			slot.new_map = true;
	}
	// Whoever did not get a turn is the first one in the next tick.
	for (size_t i = 0; i < slots.size(); ++i) {
		const size_t at = (next_slot + i) % slots.size();
		Slot &slot = slots[at];
		const uint32_t interval = slot.disabled || !slot.started ? 0 : slot.feature->IntervalMs();
		if (!interval) {
			slot.busy = false;
			continue;
		}
		if (interval > 1 && now < slot.last_ms + interval)
			continue;
		if (share.Over()) {
			next_slot = at;
			return;
		}
		// The first time that it does anything is a step like those before.
		if (!slot.busy && !Armed())
			continue;
		slot.busy = true;
		FeatureTick tick;
		tick.now_ms = now;
		tick.dt = slot.last_ms ? std::min(double(now - slot.last_ms) / 1000.0, 0.1) : 0.0;
		tick.map_changed = std::exchange(slot.new_map, false);
		slot.last_ms = now;
		LARGE_INTEGER from;
		QueryPerformanceCounter(&from);
		Guard(slot, "Tick", [&] { slot.feature->Tick(engine, tick); });
		const double cost = microseconds(from);
		slot.cost += (cost - slot.cost) * 0.05;
		slot.most = std::max(slot.most, cost);
	}
}

uint64_t Layer::NextDue(uint64_t now)
{
	uint64_t next = UINT64_MAX;
	const State s = state;
	if (s == State::Proving)
		next = prove_at;
	{
		std::lock_guard hold(lock);
		if (std::any_of(jobs.begin(), jobs.end(), [](const auto &job) { return !job->done; }))
			return 0;
	}
	if (settings_changed && s == State::Ready)
		return 0;
	if (bridge.Searching())
		return 0;
	if (s == State::Ready) {
		for (const Slot &slot : slots)
			if (const uint32_t interval = slot.disabled || !slot.started ? 0 : slot.feature->IntervalMs())
				next = std::min(next, interval == 1 ? 0 : slot.last_ms + interval);
		// Without a world there is nothing to hurry for.
		if (!engine.Alive(world))
			next = std::max(next, now + 100);
		for (const uint64_t at : describe_at)
			next = std::min(next, at);
		if (!describe_at.empty() && now >= describe_at.front()) {
			describe_at.erase(describe_at.begin());
			Compose(true);
		}
	}
	return next;
}

void Layer::RunJobs(const Deadline &share)
{
	std::vector<std::shared_ptr<Job>> open;
	{
		std::lock_guard hold(lock);
		for (const auto &job : jobs)
			if (!job->done)
				open.push_back(job);
	}
	for (const auto &job : open) {
		if (share.Over())
			break;
		std::optional<Control::Reply> reply;
		const std::string &word = job->words.front();
		if (job->inspection) {
			reply = job->inspection->Step(bridge, share);
		} else if (word == "report") {
			Compose(true);
			reply = Control::reply_head(job->id, true).field("file", Narrow(ReportFile, std::size(ReportFile) - 1)).close('}').take();
		} else {
			const auto slot = std::find_if(slots.begin(), slots.end(), [&](const Slot &s) { return word == s.feature->Name(); });
			if (slot == slots.end() || slot->disabled || state != State::Ready) {
				reply = Control::error_reply(job->id, Control::Error::Unavailable);
			} else {
				if (!slot->started)
					ApplySettings();
				auto writer = Control::reply_head(job->id, true);
				std::optional<Control::Error> error = Control::Error::Failed;
				Guard(*slot, "a command", [&] { error = slot->feature->Control(engine, std::span(job->words).subspan(1), writer); });
				if (error)
					reply = *error == Control::Error::None ? writer.close('}').take() : Control::error_reply(job->id, *error);
			}
		}
		if (!reply)
			continue;
		std::lock_guard hold(lock);
		job->reply = std::move(reply);
		job->done = true;
	}
}

void Layer::Compose(bool describe)
{
	composed_at = GetTickCount64();
	JsonWriter w;
	w.open('[');
	std::vector<std::string> lines;
	for (Slot &slot : slots) {
		w.open('{').field("name", slot.feature->Name()).field("busy", slot.busy).field("failed", slot.disabled).key("problem");
		if (slot.problem.empty()) w.null();
		else w.text(slot.problem);
		w.key("cost").number(slot.cost, 1).key("most").number(slot.most, 1).close('}');
		if (!describe || slot.disabled || !slot.started)
			continue;
		std::string text;
		Guard(slot, "Describe", [&] { slot.feature->Describe(text); });
		lines.push_back("[" + std::string(slot.feature->Name()) + "]\n" + text);
	}
	w.close(']');
	std::lock_guard hold(lock);
	feature_status = w.take();
	object_count = bridge.ObjectCount();
	if (describe) {
		feature_lines = std::move(lines);
		report = true;
	}
}

// The last work on this thread. With `calls` false the game is going down.
void Layer::Finish(bool calls)
{
	const bool full = bridge.Allows() == Tier::Full;
	for (auto slot = slots.rbegin(); slot != slots.rend(); ++slot) {
		if (full)
			End(*slot, calls && !bridge.CallsEnded());
		slot->faults = 0;
		slot->disabled = false;
		slot->last_ms = 0;
		slot->new_map = true;
	}
	if (calls)
		for (const auto &[address, pin] : bridge.pinned)
			if (void *const object = bridge.ResolveWeak(pin.object); object && !pin.was_root)
				bridge.SetRoot(object, false);
	bridge.Unbind();
	engine.ForgetMap();
	world = {};
	describe_at.clear();
	prove_at = 0;
	{
		std::lock_guard hold(lock);
		for (const auto &job : jobs)
			if (!std::exchange(job->done, true))
				job->reply = Control::error_reply(job->id, Control::Error::Closing);
		feature_status.clear();
	}
	if (!calls)
		Disarm(); // the window was closed, so this is no crash
	Become(State::Closing);
	due = UINT64_MAX;
	DestroyWindow(window);
}

void Layer::Shutdown()
{
	on = false;
	Leave();
	if (searcher.joinable())
		searcher.join();
	if (hook)
		UnhookWindowsHookEx(std::exchange(hook, nullptr));
	if (Layer *self = this; entering.compare_exchange_strong(self, nullptr)) {}
	// The game's thread may be busy with a level, and its window must not outlive this code.
	// This may be that thread, which then takes no message while it is here.
	const bool own_thread = window && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId();
	for (int i = 0; i < 300 && window && IsWindow(window); ++i) {
		if (own_thread)
			SendMessageW(window, TickMessage, 0, 0);
		else if (!posted.exchange(true) && !PostMessageW(window, TickMessage, 0, 0))
			posted = false;
		if (!own_thread || i > 100)
			Sleep(10);
	}
	if (window && IsWindow(window))
		Say("Game layer: the game's thread did not answer in time");
	else
		UnregisterClassW(WindowClass, own_module());
	mark_wanted = false;
	while (files_running)
		Sleep(1);
	std::lock_guard hold(file_lock);
	SyncMark();
	state = State::Off;
	resting = true;
}

// ---- What others get to see

std::optional<Control::Reply> Layer::Command(const Control::Call &call)
{
	using Control::Error;
	const auto refuse = [&](Error error) { return Control::error_reply(call.id, error); };
	const std::string word = call.args.empty() ? "status" : call.args.front();
	if (word == "status")
		return call.args.size() > 1 ? refuse(Error::Malformed) : StatusReply(call.id);
	{
		std::lock_guard hold(lock);
		if (call.again) {
			const auto it = std::find_if(jobs.begin(), jobs.end(), [&](const auto &job) { return job->id == call.id; });
			if (it == jobs.end())
				return refuse(Error::Closing);
			if (!(*it)->done)
				return std::nullopt;
			auto reply = std::move((*it)->reply);
			jobs.erase(it);
			return reply;
		}
	}
	Error error = Error::None;
	auto inspection = MakeInspection(call.id, call.args, error);
	if (error != Error::None)
		return refuse(error);
	const bool own = word == "report", feature = std::any_of(slots.begin(), slots.end(), [&](const Slot &slot) { return word == slot.feature->Name(); });
	if (!inspection && !own && !feature)
		return refuse(Error::NotFound);
	if (own && call.args.size() > 1)
		return refuse(Error::Malformed);
	const State now = state;
	if (now == State::Off)
		return refuse(Error::Inactive);
	if (now != State::Ready && (feature || now != State::Limited))
		return refuse(Error::Unavailable);
	auto job = std::make_shared<Job>();
	job->id = call.id;
	job->words.assign(call.args.begin(), call.args.end());
	job->since = GetTickCount64();
	job->inspection = std::move(inspection);
	{
		std::lock_guard hold(lock);
		// Whoever asked for these has gone:
		std::erase_if(jobs, [&](const auto &old) { return old->id == job->id || job->since - old->since > JobMs; });
		jobs.push_back(std::move(job));
	}
	due = 0;
	return std::nullopt;
}

std::string Layer::StatusReply(std::string_view id)
{
	std::lock_guard hold(lock);
	const State now = state;
	const auto text = [](JsonWriter &w, std::string_view key, const std::string &value) {
		w.key(key);
		if (value.empty()) w.null();
		else w.text(value);
	};
	auto w = Control::reply_head(id, true);
	w.field("state", NameOf(now)).field("objects", on).field("crashed", crashed);
	text(w, "why", why);
	text(w, "missing", findings.missing);
	text(w, "engine", engine_version);
	w.field("calls", now == State::Ready).field("thread", discovery.thread).field("count", object_count.load());
	w.key("facts").open('{').field("agree", findings.agree).field("differ", findings.differ).field("absent", findings.absent).close('}');
	std::string out = w.take();
	out += ",\"features\":" + (feature_status.empty() ? std::string("[]") : feature_status) + "}";
	return out;
}

void Layer::WriteReport()
{
	std::string text = "What the game layer of the runtime found (qaqr/docs/objects.md). Names of the engine and of the game only.\r\n\r\n";
	const auto add = [&](const std::string &line) { text += line + "\r\n"; };
	{
		std::lock_guard hold(lock);
		SYSTEMTIME now{};
		GetLocalTime(&now);
		char time[32];
		snprintf(time, sizeof(time), "%04u-%02u-%02u %02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
		const std::wstring name = program().filename();
		add("time: " + std::string(time));
		add("runtime: " + env.version);
		add("program: " + Narrow(name.data(), name.size()) + ", size and time " + program_stamp());
		add("state: " + std::string(NameOf(state)) + (why.empty() ? "" : ": " + why));
		add("engine: " + (engine_version.empty() ? std::string("not asked yet") : engine_version));
		add("missing: " + (findings.missing.empty() ? std::string("nothing") : findings.missing));
		add("");
		add("[search]");
		for (const auto &line : findings.lines)
			add(line);
		for (const auto &lines : feature_lines) {
			add("");
			for (const char c : lines)
				text += c == '\n' ? std::string("\r\n") : std::string(1, c);
		}
	}
	{
		std::lock_guard hold(lock);
		report_text = std::move(text);
	}
	WantFiles();
}

}
