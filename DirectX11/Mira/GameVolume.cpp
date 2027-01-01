#include "GameVolume.h"
#include "MediaFoundation.h"
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <utility>

namespace Mira {
namespace {
constexpr float same = .003f; // of a volume that nobody changed
// Tells our own changes from others in what Windows reports to programs that listen.
constexpr GUID author{0x5b0ab9d4, 0x2c8e, 0x4b6f, {0x93, 0x1d, 0x6e, 0x0c, 0x58, 0xa7, 0x42, 0xe1}};

struct Note { float was{}, least{}; }; // of one device
using Notes = std::map<std::wstring, Note>;

Notes Read(const std::filesystem::path &file)
{
	Notes notes;
	std::ifstream in(file);
	Note note;
	for (std::string device; in >> note.was >> note.least && std::getline(in >> std::ws, device);)
		if (note.was > 0 && note.was <= 1 && note.least >= 0 && note.least <= note.was && device.size() < 512)
			notes[std::wstring(device.begin(), device.end())] = note;
	return notes;
}

bool Write(const std::filesystem::path &file, const Notes &notes)
{
	std::error_code error;
	if (notes.empty())
		return std::filesystem::remove(file, error), !error;
	std::ofstream out(file, std::ios::trunc);
	for (const auto &[device, note] : notes) {
		out << note.was << ' ' << note.least << ' ';
		for (const wchar_t c : device) // the names of devices are plain
			out << char(c);
		out << '\n';
	}
	return bool(out.flush());
}

// The sounds of this process that name no session of their own, as games have them.
struct Session {
	std::wstring device;
	ComPtr<ISimpleAudioVolume> volume;
	float was = 1, written = 1;
	bool theirs{}; // somebody else set it since

	static std::wstring Name(IMMDevice *device)
	{
		LPWSTR id = nullptr;
		if (!device || FAILED(device->GetId(&id)))
			return {};
		std::wstring name(id);
		CoTaskMemFree(id);
		return name;
	}
	static Session Open(IMMDevice *from)
	{
		Session session;
		ComPtr<IAudioSessionManager> sessions;
		if (SUCCEEDED(from->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr, &sessions)) &&
			SUCCEEDED(sessions->GetSimpleAudioVolume(nullptr, FALSE, &session.volume)) &&
			SUCCEEDED(session.volume->GetMasterVolume(&session.was))) {
			session.device = Name(from);
			session.written = session.was;
		} else {
			session.volume.Reset();
		}
		return session;
	}
	bool Set(float value)
	{
		if (value == written)
			return true;
		written = value;
		return SUCCEEDED(volume->SetMasterVolume(value, &author));
	}
};

// Games make others besides, but only for themselves.
HWND MainWindow()
{
	struct Search { HWND best{}; LONG most{}; } search;
	EnumWindows([](HWND window, LPARAM to) -> BOOL {
		auto &search = *reinterpret_cast<Search *>(to);
		DWORD process = 0;
		RECT r{};
		GetWindowThreadProcessId(window, &process);
		if (process == GetCurrentProcessId() && IsWindowVisible(window) && !GetWindow(window, GW_OWNER) && GetWindowRect(window, &r))
			if (const LONG size = (r.right - r.left) * (r.bottom - r.top); size > search.most)
				search = {window, size};
		return TRUE;
	}, reinterpret_cast<LPARAM>(&search));
	return search.best;
}
}

struct GameVolume::State {
	const std::filesystem::path file;
	const HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	std::atomic<float> share{1};
	std::atomic<bool> held{};
	std::atomic<ULONGLONG> beat{};
	std::mutex guard; // of the rest
	bool running{}, failed{};
	std::string problem;

	explicit State(std::filesystem::path file) : file(std::move(file)) {}
	~State() { CloseHandle(wake); }
	void Say(const char *what)
	{
		std::lock_guard lock(guard);
		problem = what;
		failed = true;
	}
	// False when a performance has begun in the meantime, and then the thread goes on.
	bool End()
	{
		std::lock_guard lock(guard);
		if (held && !failed)
			return false;
		running = false;
		return true;
	}
	void Run();
};

void GameVolume::State::Run()
{
	const MediaApartment apartment;
	ComPtr<IMMDeviceEnumerator> devices;
	if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)))) {
		Say("Windows lists no audio devices");
		End();
		return;
	}
	// What an earlier session left behind. A device that is not there keeps its line until it is.
	Notes notes = Read(file);
	const bool left = !notes.empty();
	std::erase_if(notes, [&](const auto &entry) {
		const auto &[name, note] = entry;
		ComPtr<IMMDevice> device;
		DWORD now = 0;
		if (FAILED(devices->GetDevice(name.c_str(), &device)))
			return true;
		if (FAILED(device->GetState(&now)) || now != DEVICE_STATE_ACTIVE)
			return false;
		Session session = Session::Open(device.Get());
		if (!session.volume)
			return false;
		// Anything else was chosen by somebody since.
		if (session.was < note.was - same && session.was >= note.least - same)
			session.Set(note.was);
		return true;
	});
	if (left || notes.empty())
		Write(file, notes);

	HWND window = MainWindow();
	const bool windowed = window;
	Session session;
	float level = 1, from = 1, goal = 1;
	ULONGLONG since = 0, looked = 0;
	const auto forget = [&] {
		if (notes.erase(session.device))
			Write(file, notes);
	};
	const auto give_back = [&] {
		if (session.volume && !session.theirs)
			session.Set(session.was);
		forget();
		session = {};
	};
	for (;;) {
		const ULONGLONG now = GetTickCount64();
		if (windowed && !IsWindow(window))
			window = MainWindow(); // a game can make itself another one
		const bool gone = windowed && !window, silent = now - beat > stall;
		const float wanted = held && !gone && !silent ? share.load() : 1;
		if (wanted != goal) {
			from = level;
			goal = wanted;
			since = now;
		}
		const float t = gone ? 1 : std::min(float(double(now - since) / (fade * 1000)), 1.f);
		level = from + (goal - from) * t * t * (3 - 2 * t);
		if (goal < 1 && now - looked >= 500) {
			// The game's sound moves along when Windows names another default device.
			looked = now;
			ComPtr<IMMDevice> device;
			if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)))
				device.Reset();
			if (!session.volume || Session::Name(device.Get()) != session.device) {
				give_back();
				if (device)
					session = Session::Open(device.Get());
				// It was unplugged while it was turned down, and is back.
				if (const auto it = notes.find(session.device); it != notes.end() && session.was < it->second.was - same && session.was >= it->second.least - same)
					session.was = it->second.was;
			}
		}
		if (session.volume && !session.theirs) {
			float shown = 0;
			if (FAILED(session.volume->GetMasterVolume(&shown))) {
				session = {};
			} else if (std::abs(shown - session.written) > same) {
				if (goal == 1 && level == 1) {
					session.was = session.written = shown; // the performance is paused
				} else {
					session.theirs = true;
					forget();
				}
			} else {
				if (goal < 1)
					if (const Note note{session.was, session.was * std::min(goal, level)}; !notes.contains(session.device) || notes[session.device].least > note.least) {
						notes[session.device] = note;
						if (!Write(file, notes)) {
							Say("the game's volume stays, because what it was cannot be written down");
							notes.erase(session.device);
							give_back();
							End();
							return;
						}
					}
				session.Set(session.was * level);
			}
		}
		if (goal == 1 && level == 1) {
			if (!session.theirs)
				forget();
			if (!held) {
				session = {};
				looked = 0;
				if (End())
					return;
			}
		}
		WaitForSingleObject(wake, level != goal ? 10 : 50);
	}
}

GameVolume::GameVolume(std::filesystem::path note) : state(std::make_shared<State>(std::move(note)))
{
	std::error_code error;
	if (std::filesystem::exists(state->file, error))
		Start();
}

GameVolume::~GameVolume() { Release(); }

bool GameVolume::Start()
{
	std::lock_guard lock(state->guard);
	if (!state->running && !state->failed)
		state->running = StartMediaThread([state = state] { state->Run(); });
	return state->running;
}

void GameVolume::Hold(float share)
{
	state->beat = GetTickCount64();
	const bool changed = state->share.exchange(share) != share;
	const bool begun = share < 1 && !state->held.exchange(true);
	if (begun)
		Start();
	if (changed || begun)
		SetEvent(state->wake);
}

void GameVolume::Release()
{
	if (state->held.exchange(false))
		SetEvent(state->wake);
}

bool GameVolume::Busy() const
{
	std::lock_guard lock(state->guard);
	return state->running;
}

std::string GameVolume::Problem()
{
	std::lock_guard lock(state->guard);
	return std::exchange(state->problem, {});
}
}
