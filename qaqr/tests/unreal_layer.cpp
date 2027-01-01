// The game layer as a whole beside a made-up game: a thread with a window and a message loop as Unreal has them, and this
// one in the place of the thread that presents. Everything happens on a desktop of its own.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/unreal/DiscoverTables.cpp Mira/unreal/DiscoverOffsets.cpp Mira/unreal/DiscoverFacts.cpp Mira/unreal/DiscoverEvent.cpp Mira/unreal/Layer.cpp Mira/unreal/Inspect.cpp Mira/ControlProtocol.cpp
#include "fake_engine.h"
#include "../../DirectX11/Mira/unreal/Layer.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>
#pragma comment(lib, "user32.lib")

using namespace unreal_test;
using namespace Mira;
namespace fs = std::filesystem;

#define CHECK(...) Check(!!(__VA_ARGS__), #__VA_ARGS__, "line " + std::to_string(__LINE__))

static FakeRoots roots;
static volatile DWORD threads[4];
static fs::path folder;
static std::vector<std::string> log_lines;
static std::mutex log_lock;

static double ms_since(std::chrono::steady_clock::time_point from) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); }
static void write(const char *name, std::string_view text) { std::ofstream(folder / name, std::ios::binary) << text; }
static std::string read(const char *name)
{
	std::ifstream file(folder / name, std::ios::binary);
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
static bool logged(std::string_view part)
{
	std::lock_guard hold(log_lock);
	return std::any_of(log_lines.begin(), log_lines.end(), [&](const std::string &line) { return line.find(part) != line.npos; });
}

// The thread that Unreal calls the game's: it takes messages until there are none, and then does the work of a frame.
class Game {
	std::thread worker;
	std::atomic<bool> ends = false, closes = false, asks = false;
	HWND box = nullptr;
public:
	std::atomic<HWND> window = nullptr;
	std::atomic<int> frames = 0, most_messages = 0;
	std::atomic<double> longest = 0;
	Game(HDESK desktop, const wchar_t *type = L"UnrealWindow")
	{
		std::atomic<bool> ready = false;
		worker = std::thread([&, this, type] {
			SetThreadDesktop(desktop);
			WNDCLASSW c{};
			c.lpfnWndProc = DefWindowProcW;
			c.hInstance = GetModuleHandleW(nullptr);
			c.lpszClassName = type;
			RegisterClassW(&c);
			window = CreateWindowExW(0, type, L"Client", WS_POPUP | WS_VISIBLE, 0, 0, 640, 360, nullptr, nullptr, c.hInstance, nullptr);
			ready = true;
			while (!ends) {
				MSG m;
				int taken = 0;
				while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
					const auto from = std::chrono::steady_clock::now();
					TranslateMessage(&m);
					DispatchMessageW(&m);
					longest = std::max(longest.load(), ms_since(from));
					++taken;
				}
				most_messages = std::max(most_messages.load(), taken);
				++frames;
				if (closes.exchange(false)) {
					DestroyWindow(window);
					window = nullptr;
				}
				if (asks && !box)
					SetActiveWindow(box = CreateWindowExW(0, L"#32770", L"", WS_POPUP | WS_VISIBLE, 0, 0, 64, 64, nullptr, nullptr, c.hInstance, nullptr));
				else if (!asks && box) {
					DestroyWindow(std::exchange(box, nullptr));
					SetActiveWindow(window);
				}
				Sleep(1);
			}
			if (window)
				DestroyWindow(window);
			UnregisterClassW(type, GetModuleHandleW(nullptr));
		});
		while (!ready)
			Sleep(1);
		threads[1] = Id(), threads[2] = GetCurrentThreadId();
	}
	~Game() { ends = true; worker.join(); }
	DWORD Id() { return GetThreadId(worker.native_handle()); }
	// What a message box is made of.
	void Ask(bool yes)
	{
		asks = yes;
		for (const int from = frames; frames < from + 5;)
			Sleep(1);
	}
	void Close() { closes = true; while (window) Sleep(1); }
};

static Environment environment()
{
	Environment env;
	env.folder = folder;
	env.version = "1.0";
	env.log = [](const std::string &line) { std::lock_guard hold(log_lock); log_lines.push_back(line); };
	env.steady_ms = 250;
	env.attempts_ms = {0, 30, 30};
	env.look_ms = 10;
	return env;
}

// Frames until something holds, or a while has passed.
template <class Until> static bool present(Layer &layer, Until &&until, int ms = 15000)
{
	for (const auto from = std::chrono::steady_clock::now(); ms_since(from) < ms;) {
		if (!layer.Resting())
			layer.Frame();
		if (until())
			return true;
		Sleep(1);
	}
	return false;
}
static void frames(Layer &layer, int ms) { present(layer, [] { return false; }, ms); }
static bool reaches(Layer &layer, Layer::State state) { return present(layer, [&] { return layer.Now() == state; }); }

static std::string ask(Layer &layer, std::vector<std::string> words)
{
	static int id = 0;
	const std::string name = "r" + std::to_string(++id);
	Control::Call call{name, words, 1, false, false};
	for (int i = 0; i < 5000; ++i) {
		if (auto reply = layer.Command(call))
			return reply->take();
		call.again = true;
		if (!layer.Resting())
			layer.Frame();
		Sleep(1);
	}
	return "no answer";
}
static bool has(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }

// A feature that writes down what happens to it.
struct Watcher final : Feature {
	const char *name;
	DWORD expected = 0;
	std::atomic<uint32_t> interval = 0;
	std::atomic<int> ticks = 0, maps = 0, wrong_thread = 0, nested = 0, stops = 0, stops_without_calls = 0, applied = 0;
	std::atomic<bool> pumps = false, faults = false, throws = false;
	bool inside = false;
	std::vector<FeatureSetting> lines;
	void *pinned = nullptr;
	explicit Watcher(const char *name) : name(name) {}
	void Here() { wrong_thread += GetCurrentThreadId() != expected; }
	const char *Name() const override { return name; }
	uint32_t IntervalMs() const override { return interval; }
	std::string ApplySettings(std::span<const FeatureSetting> all) override
	{
		Here();
		++applied;
		lines.assign(all.begin(), all.end());
		for (const auto &line : all) {
			if (line.key != "interval")
				return "line " + std::to_string(line.line) + ": unknown";
			interval = uint32_t(std::stoi(line.value));
		}
		if (all.empty())
			interval = 0;
		return {};
	}
	void Tick(UeEngine &engine, const FeatureTick &tick) override
	{
		Here();
		nested += inside;
		inside = true;
		++ticks;
		maps += tick.map_changed;
		if (void *const mesh = engine.GetObject(engine.GetObject(engine.Character(), "Mesh"), "SkeletalMesh"); mesh && !pinned && engine.Pin(mesh))
			pinned = mesh;
		if (pumps) {
			// As an engine function that waits would:
			MSG m;
			for (int i = 0; i < 50 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); ++i)
				DispatchMessageW(&m);
		}
		inside = false;
		if (faults)
			*reinterpret_cast<volatile int *>(uintptr_t(16)) = 1;
		if (throws)
			throw std::runtime_error("no more");
	}
	std::optional<Control::Error> Control(UeEngine &engine, std::span<const std::string> words, JsonWriter &out) override
	{
		Here();
		if (words.size() != 1)
			return Control::Error::Malformed;
		out.field("said", std::string_view(words[0])).field("pawn", std::string_view(engine.NameOf(engine.Pawn())));
		return Control::Error::None;
	}
	void Stop(UeEngine &, bool calls) override
	{
		Here();
		++stops;
		stops_without_calls += !calls;
		pinned = nullptr;
	}
	void Describe(std::string &out) const override { out += "found: everything\n"; }
};

static void off(HDESK desktop)
{
	Game game(desktop);
	std::memset(&roots, 0, sizeof(roots));
	FakeEngine e({}, &roots);
	e.StartGame();
	Layer layer(environment());
	layer.Add(std::make_unique<Watcher>("watcher"));
	CHECK(layer.ReadSettings().empty() && layer.Resting() && layer.Now() == Layer::State::Off);
	write("mira-game.ini", "[game]\nobjects = off\n[watcher]\ninterval = 1\n");
	CHECK(layer.ReadSettings().empty() && layer.Resting());
	for (int i = 0; i < 50; ++i)
		layer.Frame(); // which a host does not even call
	const auto done = layer.Done();
	CHECK(done.threads == 0 && done.hooks == 0 && done.ticks == 0);
	CHECK(has(ask(layer, {}), "\"state\":\"off\"") && has(ask(layer, {"find", "Actor"}), "\"error\":\"inactive\"") && has(ask(layer, {"nobody"}), "not_found") && has(ask(layer, {"find"}), "malformed") && has(ask(layer, {"find", "x"}), "malformed"));
	CHECK(fs::directory_iterator(folder)->path().filename() == "mira-game.ini" && std::distance(fs::directory_iterator(folder), fs::directory_iterator()) == 1);

	// Mistakes leave it as it was:
	for (const char *text : {"[game]\nobjects = maybe\n", "[game]\nobject = on\n", "[game\nobjects = on\n", "[game]\nobjects\n", "= on\n"}) {
		write("mira-game.ini", text);
		CHECK(layer.ReadSettings().starts_with("line "));
		CHECK(layer.Resting());
	}
}

static void on(HDESK desktop)
{
	Game game(desktop);
	std::memset(&roots, 0, sizeof(roots));
	FakeEngine e({}, &roots);
	e.StartGame();
	e.Serial(e.pawn), e.Serial(e.world);
	std::atomic<int> foreign = 0;
	FakeEngine::before = [&](void *) { foreign += GetCurrentThreadId() != game.Id(); };
	Layer layer(environment());
	auto one = std::make_unique<Watcher>("one"), two = std::make_unique<Watcher>("two"), idle = std::make_unique<Watcher>("idle");
	Watcher &a = *one, &b = *two, &c = *idle;
	a.expected = b.expected = c.expected = game.Id();
	layer.Add(std::move(one)), layer.Add(std::move(two)), layer.Add(std::move(idle));
	write("mira-game.ini", "; of the player\r\n[Game]  ; the switch\r\nObjects = ON ; off without it\r\n\r\n[one]\ninterval = 1\t; every frame\n[two]\ninterval = 40\n");
	CHECK(layer.ReadSettings().empty() && !layer.Resting() && layer.Now() == Layer::State::Waiting);
	const auto began = std::chrono::steady_clock::now();
	CHECK(present(layer, [] { return fs::exists(folder / "mira-game.mark"); })); // before anything is read
	CHECK(reaches(layer, Layer::State::Ready));
	const double ready = ms_since(began);
	CHECK(present(layer, [&] { return a.ticks >= 20 && b.ticks >= 2; }));
	CHECK(a.ticks > b.ticks && c.ticks == 0 && a.maps == 1 && b.maps == 1 && c.applied == 1 && a.lines.size() == 1 && a.lines[0].line == 6);
	CHECK(layer.Done().threads == 1 && layer.Done().hooks == 1);
	CHECK(has(ask(layer, {"status"}), "\"state\":\"ready\"") && has(ask(layer, {}), "\"engine\":\"4.26.2-0+++UE4+Release-4.26\"") && has(ask(layer, {}), "\"agree\":34"));
	CHECK(present(layer, [] { return !fs::exists(folder / "mira-game.mark"); })); // it survived
	CHECK(has(read("mira-game-cache.txt"), "names="));
	CHECK(has(ask(layer, {"report"}), "mira-game-report.txt"));
	frames(layer, 20);
	const std::string report = read("mira-game-report.txt");
	CHECK(has(report, "state: ready") && has(report, "ProcessEvent: virtual function 68") && has(report, "[one]\r\nfound: everything") && has(report, "known classes: 34 facts agree"));

	// Messages are taken in the middle of a tick, and the loop still ends every frame.
	a.pumps = true;
	const int before = a.ticks;
	CHECK(present(layer, [&] { return a.ticks > before + 50; }));
	a.pumps = false;
	CHECK(a.nested == 0 && game.most_messages < 20);

	// A message box of the engine is no time to do anything.
	game.Ask(true);
	frames(layer, 30);
	const int asked = a.ticks;
	frames(layer, 50);
	CHECK(a.ticks == asked);
	game.Ask(false);
	CHECK(present(layer, [&] { return a.ticks > asked + 5; }));

	// Commands of a feature, and looking things up:
	CHECK(has(ask(layer, {"one", "hello"}), "\"said\":\"hello\",\"pawn\":\"BP_Hero_C_0\"}") && has(ask(layer, {"one"}), "\"error\":\"malformed\""));
	const std::string found = ask(layer, {"find", "hero"});
	CHECK(has(found, "{\"name\":\"BP_Hero_C\",\"kind\":\"Class\",\"path\":\"/Game/Role/BP_Hero.BP_Hero_C\",\"parent\":\"Character\",\"objects\":1}"));
	CHECK(has(found, "{\"name\":\"BP_Hero_C_0\",\"class\":\"BP_Hero_C\",\"path\":\"/Game/Maps/Town.Town:PersistentLevel.BP_Hero_C_0\"}") && has(found, "\"name\":\"SK_Hero\"") && has(found, "\"next\":null") && !has(found, "Default__"));
	CHECK(has(ask(layer, {"find", "NoSuchThing"}), "\"typeCount\":0,\"objectCount\":0"));
	const std::string cls = ask(layer, {"class", "actor"});
	CHECK(has(cls, "\"kind\":\"Class\",\"path\":\"/Script/Engine.Actor\"") && has(cls, "{\"name\":\"RootComponent\",\"type\":\"Object<SceneComponent>\",\"offset\":304,\"size\":8}") &&
		has(cls, "{\"name\":\"Children\",\"type\":\"Array<Object<Actor>>\"") && has(cls, "\"function\":\"(Bool bNewHidden) native callable\"") && has(cls, "\"function\":\"() -> Struct<Vector> native callable\""));
	CHECK(has(ask(layer, {"class", "BP_Hero_C", "all"}), "\"in\":\"Actor\"") && has(ask(layer, {"class", "vector"}), "\"kind\":\"ScriptStruct\"") && has(ask(layer, {"class", "Nobody"}), "not_found"));
	CHECK(has(ask(layer, {"class", "ENetDormancy"}), "{\"name\":\"ENetDormancy::DORM_Awake\",\"value\":1}") && has(ask(layer, {"class", "actor", "99999"}), "\"members\":[],\"next\":null"));

	// Another map: the old objects are gone, and the features are told once.
	uint8_t *mesh = FakeEngine::Get<uint8_t *>(e.pawn_mesh, 0x480), *old_world = e.world;
	CHECK(e.IsRoot(mesh));
	e.world = nullptr;
	const int ticks = a.ticks;
	FakeEngine::Put(e.viewport, 0x78, e.Object("Cave", e.world_class, e.Package("/Game/Maps/Cave")));
	e.Destroy(old_world);
	CHECK(present(layer, [&] { return a.maps == 2 && b.maps == 2 && a.ticks > ticks + 3; }));
	frames(layer, 50);
	CHECK(a.maps == 2 && b.maps == 2);

	// Settings are read again while it runs, for those whose lines changed.
	write("mira-game.ini", "[game]\nobjects=on\n[one]\ninterval = 1\nodd = 2\n[two]\ninterval = 0\n");
	CHECK(layer.ReadSettings().empty() && present(layer, [&] { return a.applied == 2 && b.applied == 2; }));
	frames(layer, 30);
	CHECK(c.applied == 1 && has(ask(layer, {}), "\"problem\":\"line 5: unknown\"") && logged("one: line 5: unknown"));

	// One that fails twice is given back and left out. The others go on.
	b.interval = 1;
	a.faults = true;
	write("mira-game.ini", "[game]\nobjects=on\n[one]\ninterval = 1\n[two]\ninterval = 1\n"); // wakes it
	CHECK(layer.ReadSettings().empty() && present(layer, [&] { return a.stops == 1; }));
	const int ended = a.ticks, other = b.ticks;
	CHECK(present(layer, [&] { return b.ticks > other + 10; }));
	frames(layer, 10);
	CHECK(a.ticks == ended && a.stops == 1 && a.stops_without_calls == 0 && logged("one failed in Tick: c0000005, it stays off") && has(ask(layer, {}), "\"failed\":true") && has(ask(layer, {"one", "x"}), "unavailable"));
	b.throws = true;
	CHECK(present(layer, [&] { return b.stops == 1; }) && logged("two failed in Tick: no more"));
	b.throws = a.faults = false;

	// Nothing to do means that nobody is woken.
	frames(layer, 100);
	const int woken = layer.Done().ticks;
	frames(layer, 200);
	CHECK(layer.Done().ticks - woken <= 1);

	// Off while it runs: everything is taken back, and nothing is left behind.
	write("mira-game.ini", "[game]\nobjects = off\n");
	CHECK(layer.ReadSettings().empty() && present(layer, [&] { return layer.Resting(); }) && layer.Now() == Layer::State::Off);
	CHECK(c.stops == 1 && c.stops_without_calls == 0 && !e.IsRoot(mesh) && !fs::exists(folder / "mira-game.mark"));
	const int last = layer.Done().ticks;
	for (int i = 0; i < 20; ++i) {
		layer.Frame();
		Sleep(1);
	}
	CHECK(layer.Done().ticks == last && has(ask(layer, {"find", "hero"}), "inactive"));

	// On again, from what is remembered. The features begin anew. The mark is there before any of them does anything.
	FakeEngine::Put(e.viewport, 0x78, e.Object("Town", e.world_class, e.Package("/Game/Maps/Town2")));
	write("mira-game.ini", "[game]\nobjects = on\n[one]\ninterval = 1\n");
	const int again = a.ticks;
	CHECK(layer.ReadSettings().empty() && reaches(layer, Layer::State::Ready) && present(layer, [&] { return a.ticks > again + 5; }));
	frames(layer, 20);
	CHECK(has(read("mira-game-report.txt"), "as everything was where it was the last time"));

	// The game closes its window: from then on nothing of the engine is called.
	const int stops = a.stops_without_calls;
	game.Close();
	std::atomic<int> calls = 0;
	FakeEngine::before = [&](void *) { ++calls; };
	CHECK(present(layer, [&] { return layer.Resting(); }) && a.stops_without_calls == stops + 1 && calls == 0);
	frames(layer, 30);
	CHECK(calls == 0 && !fs::exists(folder / "mira-game.mark"));
	CHECK(a.wrong_thread + b.wrong_thread + c.wrong_thread == 0 && foreign == 0 && a.nested == 0);
	FakeEngine::before = nullptr;
	printf("ready after %.0f ms, %d ticks, the longest message took %.2f ms\n", ready, layer.Done().ticks, game.longest.load());
}

// What the game is like decides how far it goes.
static void limits(HDESK desktop)
{
	write("mira-game.ini", "[game]\nobjects = on\n[one]\ninterval = 1\n");
	std::atomic<int> calls = 0;
	FakeEngine::before = [&](void *) { ++calls; };
	{
		// No tables: tried a few times, and then not touched any more.
		Game game(desktop);
		std::memset(&roots, 0, sizeof(roots));
		Layer layer(environment());
		CHECK(layer.ReadSettings().empty() && reaches(layer, Layer::State::Failed) && layer.Done().hooks == 0 && layer.Done().threads == 1);
		CHECK(present(layer, [&] { return layer.Resting(); }) && !fs::exists(folder / "mira-game.mark"));
		CHECK(has(ask(layer, {}), "\"missing\":\"the table of names\"") && has(read("mira-game-report.txt"), "state: failed: this game is not understood"));
	}
	const auto with = [&](const std::function<void(FakeEngine &)> &change, auto &&then) {
		Game game(desktop);
		std::memset(&roots, 0, sizeof(roots));
		FakeEngine e({}, &roots);
		e.StartGame();
		change(e);
		Layer layer(environment());
		auto one = std::make_unique<Watcher>("one");
		Watcher &a = *one;
		a.expected = game.Id();
		layer.Add(std::move(one));
		CHECK(layer.ReadSettings().empty());
		then(layer, a, e, game);
	};
	// The classes are other ones than they should be: they can be looked at, and nothing is called or written.
	calls = 0;
	with([](FakeEngine &e) { FakeEngine::Put(e.DefaultOf(e.actor_class), 0x64, 3.0f); }, [&](Layer &layer, Watcher &a, FakeEngine &, Game &) {
		CHECK(reaches(layer, Layer::State::Limited));
		CHECK(has(ask(layer, {"find", "hero"}), "BP_Hero_C_0") && has(ask(layer, {"class", "Actor"}), "RootComponent") && has(ask(layer, {"one", "x"}), "unavailable"));
		frames(layer, 50);
		CHECK(a.ticks == 0 && a.applied == 0 && calls == 0 && has(ask(layer, {}), "\"differ\":1"));
		CHECK(has(read("mira-game-report.txt"), "different: the default of Actor.CustomTimeDilation is 3.000000"));
	});
	// The program names another thread as its own:
	with([](FakeEngine &) { threads[1] = 0, threads[2] = 0; }, [&](Layer &layer, Watcher &a, FakeEngine &, Game &) {
		const bool limited = reaches(layer, Layer::State::Limited);
		const std::string status = ask(layer, {});
		Check(limited && calls == 0 && a.ticks == 0 && has(status, "\"missing\":\"the game's thread\""), "the thread is another one", std::to_string(calls) + " calls, " + status);
		if (!limited)
			printf("%s\n", read("mira-game-report.txt").c_str());
	});
	// It calculates, but not rightly, as it is another function:
	with([](FakeEngine &e) { e.version = L"5.4.4"; }, [&](Layer &layer, Watcher &a, FakeEngine &, Game &) {
		CHECK(reaches(layer, Layer::State::Limited) && a.ticks == 0 && has(ask(layer, {}), "GetEngineVersion"));
	});
	// Without a world it waits, for as long as the game takes.
	with([](FakeEngine &e) { FakeEngine::Put(e.viewport, 0x78, static_cast<void *>(nullptr)); FakeEngine::Put(e.instance, 0x40, 0); }, [&](Layer &layer, Watcher &a, FakeEngine &e, Game &) {
		CHECK(reaches(layer, Layer::State::Proving));
		frames(layer, 60);
		CHECK(layer.Now() == Layer::State::Proving && a.ticks == 0);
		FakeEngine::Put(e.viewport, 0x78, e.world);
		CHECK(reaches(layer, Layer::State::Ready) && present(layer, [&] { return a.ticks > 3; }));
		// And when the world goes away, features rest.
		FakeEngine::Put(e.viewport, 0x78, static_cast<void *>(nullptr));
		frames(layer, 50);
		const int ticks = a.ticks;
		frames(layer, 50);
		CHECK(a.ticks == ticks);
	});
	// A host that is unloaded in the middle of it, and in the middle of the search:
	with([](FakeEngine &) {}, [&](Layer &layer, Watcher &a, FakeEngine &, Game &) {
		CHECK(reaches(layer, Layer::State::Ready) && present(layer, [&] { return a.ticks > 3; }));
		layer.Shutdown();
		CHECK(a.stops == 1 && a.stops_without_calls == 0 && layer.Resting());
		const int ticks = a.ticks;
		Sleep(30);
		CHECK(a.ticks == ticks && !fs::exists(folder / "mira-game.mark"));
	});
	with([](FakeEngine &e) { for (int i = 0; i < 30000; ++i) e.Object("Filler", e.actor_class, e.level, 0, 0x60); }, [&](Layer &layer, Watcher &a, FakeEngine &, Game &) {
		CHECK(present(layer, [&] { return layer.Now() == Layer::State::Searching; }));
		layer.Shutdown();
		CHECK(a.ticks == 0 && layer.Now() == Layer::State::Off && layer.Done().hooks == 0);
	});
	// A large table is searched a little in each tick.
	with([](FakeEngine &e) { for (int i = 0; i < 60000; ++i) e.Object("Filler", e.actor_class, e.level, 0, 0x60); e.Class("LateClass"); }, [&](Layer &layer, Watcher &, FakeEngine &, Game &game) {
		CHECK(reaches(layer, Layer::State::Ready));
		game.longest = 0;
		const int ticks = layer.Done().ticks;
		const std::string filler = ask(layer, {"find", "filler"});
		CHECK(has(filler, "\"objectCount\":60000") && has(filler, "\"next\":256") && has(ask(layer, {"find", "filler", "256"}), "\"next\":512") && has(ask(layer, {"class", "LateClass"}), "\"kind\":\"Class\""));
		printf("60000 objects were looked through twice in %d ticks, the longest %.2f ms\n", layer.Done().ticks - ticks, game.longest.load());
	});
	FakeEngine::before = nullptr;
}

// A game that ended too early the last time.
static void crashes(HDESK desktop)
{
	Game game(desktop);
	std::memset(&roots, 0, sizeof(roots));
	FakeEngine e({}, &roots);
	e.StartGame();
	write("mira-game.ini", "[game]\nobjects = on\n");
	write("mira-game.mark", "running 4 1\n"); // no process that was there then
	{
		Layer layer(environment());
		CHECK(layer.ReadSettings().empty() && layer.Now() == Layer::State::Stopped);
		frames(layer, 50);
		CHECK(layer.Resting() && layer.Done().threads == 0 && layer.Done().hooks == 0 && has(ask(layer, {}), "\"state\":\"stopped\",\"objects\":true,\"crashed\":true") && logged("ended before it had run well"));
		CHECK(read("mira-game.mark").starts_with("stopped ") && has(read("mira-game-report.txt"), "state: stopped: the last time"));
	}
	{
		// The next start, and the one after that:
		Layer layer(environment());
		CHECK(layer.ReadSettings().empty() && layer.Now() == Layer::State::Stopped);
		// Until the player saves the file again:
		Sleep(20);
		write("mira-game.ini", "[game]\nobjects = on\n");
		CHECK(layer.ReadSettings().empty() && reaches(layer, Layer::State::Ready));
		CHECK(has(ask(layer, {}), "\"crashed\":false") && read("mira-game.mark").starts_with("running "));
		// The end of the process, as the runtime is told by Windows:
		layer.Exit();
		CHECK(!fs::exists(folder / "mira-game.mark"));
	}
	{
		// Another game that runs beside this one is no crash.
		FILETIME created{}, other{};
		GetProcessTimes(GetCurrentProcess(), &created, &other, &other, &other);
		write("mira-game.mark", "running " + std::to_string(GetCurrentProcessId()) + ' ' + std::to_string(uint64_t(created.dwHighDateTime) << 32 | created.dwLowDateTime));
		Layer layer(environment());
		CHECK(layer.ReadSettings().empty() && layer.Now() == Layer::State::Waiting);
	}
	fs::remove(folder / "mira-game.mark");
	{
		// Where no mark can be written, nothing is touched.
		fs::create_directory(folder / "mira-game.mark");
		Layer layer(environment());
		CHECK(layer.ReadSettings().empty() && reaches(layer, Layer::State::Failed) && layer.Done().hooks == 0);
		CHECK(present(layer, [&] { return layer.Resting(); }) && has(ask(layer, {}), "nothing can be written") && has(ask(layer, {}), "\"thread\":false"));
		fs::remove(folder / "mira-game.mark");
	}
	{
		// Off in time leaves no mark.
		Layer layer(environment());
		CHECK(layer.ReadSettings().empty() && reaches(layer, Layer::State::Ready));
		write("mira-game.ini", "[game]\nobjects = off\n");
		CHECK(layer.ReadSettings().empty() && present(layer, [&] { return layer.Resting(); }) && !fs::exists(folder / "mira-game.mark"));
	}
}

int main()
{
	const HDESK desktop = CreateDesktopW(L"MiraUnrealLayerTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	if (!desktop || !SetThreadDesktop(desktop)) {
		printf("no desktop: %lu\n", GetLastError());
		return 1;
	}
	setvbuf(stdout, nullptr, _IONBF, 0);
	folder = fs::absolute("layer-files");
	const auto fresh = [] { fs::remove_all(folder); fs::create_directories(folder); };
	fresh();
	off(desktop);
	fresh();
	on(desktop);
	fresh();
	limits(desktop);
	fresh();
	crashes(desktop);
	fs::remove_all(folder);
	return Finish("unreal_layer");
}
