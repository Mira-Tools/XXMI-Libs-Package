// Drives the built runtime as a tool would: loads the d3d11.dll given as the
// argument with a folder of made-up scripts, renders on the software adapter in
// a hidden window on a desktop of its own, and operates it through the control
// pipe and through key presses that only this process sees.
//
// The runtime leaves software devices alone. So this program, not the runtime,
// gives the adapter another vendor, and it answers GetAsyncKeyState itself.
// alone

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <xinput.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")

namespace fs = std::filesystem;

namespace {

int failures = 0;

#define CHECK(x) do { if (!(x)) { printf("runtime line %d: %s\n", __LINE__, #x); ++failures; } } while (0)
#define REQUIRE(x) do { if (!(x)) { printf("runtime line %d: %s (error %lu)\n", __LINE__, #x, GetLastError()); return ++failures; } } while (0)

std::atomic<unsigned> frames, pixel;
std::atomic<bool> stopping;
std::atomic<int> down[2]; // the keys that are held

SHORT WINAPI pressed(int key) { return key && (key == down[0] || key == down[1]) ? SHORT(0x8000) : SHORT(0); }

std::atomic<unsigned> buttons; // of a controller, with its right trigger above them
DWORD WINAPI controller(DWORD index, XINPUT_STATE *state)
{
	if (index)
		return ERROR_DEVICE_NOT_CONNECTED;
	*state = {};
	state->Gamepad.wButtons = WORD(buttons);
	state->Gamepad.bRightTrigger = BYTE(buttons >> 16);
	return ERROR_SUCCESS;
}

using GetDesc = HRESULT(STDMETHODCALLTYPE *)(IDXGIAdapter *, DXGI_ADAPTER_DESC *);
GetDesc real_desc;
HRESULT STDMETHODCALLTYPE some_vendor(IDXGIAdapter *adapter, DXGI_ADAPTER_DESC *desc)
{
	const HRESULT hr = real_desc(adapter, desc);
	if (SUCCEEDED(hr) && desc->VendorId == 0x1414)
		desc->VendorId = 0x10de;
	return hr;
}

void *replace(void **slot, void *with)
{
	DWORD old = 0;
	VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old);
	void *before = *slot;
	*slot = with;
	VirtualProtect(slot, sizeof(*slot), old, &old);
	return before;
}

bool replace_import(HMODULE module, const char *name, void *with)
{
	auto *base = reinterpret_cast<BYTE *>(module);
	const auto &nt = *reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
	auto *entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; entry->Name; ++entry) {
		auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->OriginalFirstThunk);
		auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->FirstThunk);
		for (; names->u1.AddressOfData; ++names, ++slots) {
			if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
				continue;
			if (!strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name, name)) {
				replace(reinterpret_cast<void **>(&slots->u1.Function), with);
				return true;
			}
		}
	}
	return false;
}

void write(const fs::path &path, std::string_view text)
{
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << text;
}

void write_scripts(const fs::path &root, const std::string &exe)
{
	write(root / "d3dx.ini", "[Loader]\ntarget = " + exe + R"(
[Logging]
log_level = info
show_warnings = 0
[System]
check_foreground_window = 0
config_initialization_delay = 0
skip_early_includes_load = 1
[Hunting]
hunting = 2
reload_config = no_modifiers VK_F10
[Include]
include = Core\check.ini
include_recursive = Mods
exclude_recursive = DISABLED*
[Present]
)");
	// Not a Mod: it always reads the engine's own time, first of all scripts.
	write(root / "Core/check.ini", R"(namespace = check
[Constants]
global $raw = 0
global $number = 0
[Present]
$raw = time
$number = frame_number
[KeyCheck]
key = VK_F24
$raw = 0
$number = 0
)");
	const auto reader = [](const char *head) {
		return std::string(head) + R"([Constants]
global $seen = 0
global $count = 0
global $changed = 0
[Present]
$seen = time
$count = frame_number
if $seen != $\check\raw || $count != $\check\number
  $changed = $changed + 1
endif
[KeyWatch]
key = VK_F23
$seen = 0
$count = 0
$changed = 0
)";
	};
	write(root / "Mods/Role/Clock/clock.ini", reader(""));
	write(root / "Mods/Role/Live/live.ini", reader(""));
	// Two files in one namespace, each with its own line in [Present].
	write(root / "Mods/Role/Shared/a.ini", "namespace = SharedPack\n[Constants]\nglobal $a = 0\nglobal $b = 0\n[Present]\n$a = time\n[KeyShared]\nkey = VK_F22\n$a = 0\n$b = 0\n");
	write(root / "Mods/Role/Shared/b.ini", "namespace = SharedPack\n[Present]\n$b = time\n[TextureOverrideHair]\nhash = 1a2b3c4d\nmatch_first_index = 0\nmatch_index_count = 3000\n"
		"[TextureOverrideFace]\nhash = 5e6f7a8b\n");
	write(root / "Mods/Role/Drive/drive.ini", R"([Constants]
global persist $amount = 20
global $out = 0
global $phase = 0
global $done = 0
global $glow = 0
global $own = 0
[NativeAnimationMove]
name = Move
playback = once
default_playing = false
duration = 0.2
phase = $phase
finished = $done
range = 10, 30
value = $out
baseline = $amount
[NativeCurveGlow]
source = $phase
target = $glow
samples = 0, 1, 0.5
[Present]
$own = time
[KeyDrive]
key = VK_F21
$amount = 25
$out = 0
$phase = 0
$done = 0
$glow = 0
)");
	write(root / "Mods/Role/Film/film.ini", R"([Constants]
global $shown = 0
global $second = 0
global $part = 0
global $other = 0
global $late = 0
[NativeMotionClock]
set = a film
active = $shown
time = $second
phase = $part
[NativeMotionClockOther]
set = Another
active = $other
[Present]
if $shown && $second == 0
  $late = $late + 1
endif
[KeyFilm]
key = VK_F13
$shown = 0
$second = 0
$part = 0
$other = 0
$late = 0
)");
	// A camera alone: two keys, ten seconds apart.
	{
		std::string film = "Vocaloid Motion Data 0002";
		film.resize(50);
		const auto put = [&](auto value) { film.append(reinterpret_cast<const char *>(&value), sizeof value); };
		put(0u), put(0u), put(2u);
		for (const unsigned frame : {0u, 300u}) {
			put(frame), put(-45.f);
			for (int i = 0; i < 6; ++i)
				put(i == 1 ? 10.f : 0.f);
			film.append(24, 20);
			put(30u), put('\0');
		}
		write(root / "MMD/A film/camera.vmd", film);
	}
	write(root / "Mods/Role/Keys/keys.ini", R"([Constants]
global persist $coat = 0
global $gate = 0
global $gated = 0
global $lamp = 0
global $held = 0
global $late = 0
global $ran = 0
global $cross = 0
global $trigger = 0
[KeyCoat]
key = no_modifiers VK_F8
type = cycle
$coat = 0, 1, 2
[KeyGated]
key = VK_F20
condition = $gate == 1
$gated = 1
run = CommandListRan
[KeyLamp]
key = VK_F19
type = toggle
$lamp = 1
[KeyHold]
key = VK_F18
type = hold
$held = 1
[KeyLate]
key = VK_F14
type = hold
delay = 150
release_delay = 150
$late = 1
[KeyValues]
key = VK_F17
$gate = 1
$ran = 0
[KeyCross]
key = PS_CROSS
type = hold
$cross = 1
[KeyTrigger]
key = NS1_ZR > 100
type = hold
$trigger = 1
[KeyOther]
key = ctrl PS2_CIRCLE
$trigger = 2
[CommandListRan]
$ran = $ran + 1
[TextureOverrideCoat]
hash = 1a2b3c4e
match_first_index = 0
match_index_count = 3000
)");
	write(root / "Mods/Role/Quiet/quiet.ini", "[Constants]\nglobal $quiet = 0\n[KeyQuiet]\nkey = VK_F16\ntype = toggle\n$quiet = 1\n");
	write(root / "Mods/Role/Quiet/mira-menu-only.txt", "");
	// Turns the red of the game green, and counts its draws.
	write(root / "Mods/Role/Paint/paint.ini", R"([Constants]
global $drawn = 0
[ShaderRegexPaint]
shader_model = ps_5_0
$drawn = $drawn + 1
[ShaderRegexPaint.Pattern]
mov o0\.xyzw, l\(1\.000000,0,0,1\.000000\)
[ShaderRegexPaint.Pattern.Replace]
mov o0.xyzw, l(0,1.000000,0,1.000000)
[KeyPaint]
key = VK_F15
$drawn = 0
)");
	write(root / "Mods/DISABLED_Old/old.ini", "[Constants]\nglobal $old = time\n");
	write(root / "mira-options.ini", "[mira]\nmods_key = f11\nreload_key = f4\n");
	write(root / "mira-binds.ini", R"([BindAway]
key = f9
file = Mods\Away\away.ini
[BindClock]
key = f6
file = Mods\Role\Clock\clock.ini
[BindCoatBack]
key = ctrl f6
file = Mods\Role\Keys\keys.ini
section = KeyCoat
action = back
)");
}

// ---- The tool's side ----

struct Pipe {
	HANDLE handle = INVALID_HANDLE_VALUE;
	Pipe()
	{
		const auto name = L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
		for (int tries = 0; tries < 200; ++tries, Sleep(5)) {
			handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
			if (handle != INVALID_HANDLE_VALUE)
				break;
		}
		DWORD mode = PIPE_READMODE_MESSAGE;
		SetNamedPipeHandleState(handle, &mode, nullptr, nullptr);
	}
	~Pipe() { CloseHandle(handle); }
	std::string ask(std::string_view command) const
	{
		const auto line = "xxmi/1 t " + std::string(command);
		DWORD bytes = 0;
		if (!WriteFile(handle, line.data(), DWORD(line.size()), &bytes, nullptr))
			return "closed";
		std::string out(1 << 20, '\0');
		if (!ReadFile(handle, out.data(), DWORD(out.size()), &bytes, nullptr))
			return "closed";
		out.resize(bytes);
		return out;
	}
};

bool has(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }
bool ok(std::string_view reply) { return has(reply, "\"ok\":true"); }
bool refused(std::string_view reply, std::string_view error) { return has(reply, "\"error\":\"" + std::string(error) + "\""); }

double number_after(std::string_view text, std::string_view mark)
{
	const auto at = text.find(mark);
	return at == text.npos ? NAN : strtod(text.data() + at + mark.size(), nullptr);
}

// The index of the entry that holds the mark.
int entry(std::string_view text, std::string_view mark)
{
	const auto at = text.find(mark), open = at == text.npos ? at : text.rfind("{\"index\":", at);
	return open == text.npos ? -1 : atoi(text.data() + open + 9);
}

class Tool {
	Pipe pipe;
public:
	std::string list;
	int generation = 0;

	std::string ask(const std::string &command) { return pipe.ask(command); }
	bool read()
	{
		list = pipe.ask("list");
		generation = int(number_after(list, "\"generation\":"));
		return ok(list);
	}
	// A value by the end of its name, as escaped in JSON.
	double value(const std::string &name)
	{
		read();
		return number_after(list, name + "\",\"value\":");
	}
	int variable(const std::string &name) { return entry(list, name + "\",\"value\":"); }
	int key(const std::string &section) { return entry(list, "\"section\":\"" + section + "\""); }
	int track(const std::string &name) { return entry(list, "\"name\":\"" + name + "\",\"group\""); }
	std::string use(const std::string &command, int target, const std::string &rest = {})
	{
		return pipe.ask(command + " " + std::to_string(generation) + " " + std::to_string(target) + (rest.empty() ? "" : " " + rest));
	}
};

void wait_frames(unsigned count)
{
	for (const auto until = frames + count; frames < until && !stopping;)
		Sleep(1);
}

void tap(int key, int with = 0)
{
	down[1] = with;
	down[0] = key;
	wait_frames(3);
	down[0] = down[1] = 0;
	wait_frames(3);
}

int operate(const fs::path &root)
{
	Tool t;
	std::string status;
	for (int tries = 0; tries < 1000 && !has(status, "\"ready\":true"); ++tries, Sleep(5))
		status = t.ask("status");
	REQUIRE(has(status, "\"ready\":true") && has(status, "\"hidden\":false,\"menuOnly\":false,\"reloading\":false,\"scripts\":10,"));
	CHECK(has(status, "\"failures\":0,\"features\":[\"matches\",\"matches_forget\",\"outline_width\",\"animation\",\"binds\",\"menu_only\",\"mods_key\",\"set\",\"camera\",\"camera_input\",\"no_fade\",\"freeze_pose\",\"camera_around\",\"motion\",\"settings\",\"diagnostics\",\"perf\",\"pack\",\"values\"]"));

	// ---- What is there ----
	REQUIRE(t.read());
	const auto files = t.ask("files " + std::to_string(t.generation) + " 0");
	CHECK(has(files, R"("files":["Core\\check.ini","Mods\\Role\\Clock\\clock.ini",)") && has(files, "\"next\":null") && !has(files, "old.ini") && !has(files, "d3dx"));
	// The same paths as in `files`, also where a script has chosen another namespace:
	const auto matches = t.ask("matches");
	const std::string shared = R"("Mods\\Role\\Shared\\b.ini")", keyed = R"("Mods\\Role\\Keys\\keys.ini")";
	CHECK(has(files, shared) && has(files, keyed) && has(matches, "\"path\":" + shared) && has(matches, "\"path\":" + keyed) && has(matches, "\"next\":null"));
	CHECK(has(matches, R"("remap":true,"disabled":null,"meshes":2,"meshHits":0,"remapped":0,"suspected":0,"textures":1,"textureHits":0,"bones":{"agree":0,"compared":0,"usable":true})"));
	const int hair = entry(matches, "\"path\":" + shared);
	const auto sections = t.use("matches", hair, "0");
	CHECK(has(sections, "\"script\":" + std::to_string(hair) + ",\"path\":" + shared + R"(,"sections":[{"section":"textureoverrideface","type":"texture","hash":"5e6f7a8b",)"));
	CHECK(has(sections, R"({"section":"textureoverridehair","type":"mesh","hash":"1a2b3c4d","current":"1a2b3c4d","doubt":null,"first":null,"last":null}],"next":null})"));
	CHECK(refused(t.use("matches", 2), "range") && refused(t.use("matches", 2, "0"), "not_found") && refused(t.ask("matches 99 0"), "stale") && refused(t.ask("matches x"), "malformed"));
	CHECK(has(t.list, R"("source":"Mods\\Role\\Clock\\clock.ini","name":"clock.ini","group":"","active":true,"paused":false,"speed":1})"));
	CHECK(t.track("a.ini") >= 0 && t.track("b.ini") >= 0 && t.track("live.ini") >= 0);
	CHECK(has(t.list, R"("name":"Move","group":"","active":true,"paused":true,"speed":1,"driven":true,"stopped":true,"finished":false})"));
	CHECK(t.track("check.ini") < 0 && t.track("drive.ini") < 0); // no Mod, and one with a track of its own
	CHECK(has(t.list, R"("scope":"mods\\role\\keys\\keys.ini","section":"keycoat","type":"cycle","keys":["no_modifiers f8"],"back":[],"steps":3,"current":0,)"));
	CHECK(has(t.list, R"("section":"keyquiet","type":"toggle","keys":[],"back":[],)"));
	CHECK(has(t.list, R"("name":"$\\mods\\role\\keys\\keys.ini\\coat","value":0})") && has(t.list, "\"menus\":[]"));
	const auto hotkeys = t.ask("hotkeys");
	CHECK(has(hotkeys, R"({"id":"framework:mods_key","key":"f11","disabledBy":null},{"id":"framework:reload","key":"f4","disabledBy":null})"));
	CHECK(has(hotkeys, R"({"id":"bind:clock","key":"f6","disabledBy":null})") && has(hotkeys, "\"menu\":false"));

	// ---- Time ----
	const std::string clock = "clock.ini\\\\", live = "live.ini\\\\";
	wait_frames(30);
	CHECK(t.value(clock + "changed") == 0 && t.value(live + "changed") == 0 && t.value(clock + "seen") > 0);
	CHECK(ok(t.use("pause", t.track("clock.ini"))) && ok(t.use("pause", t.track("a.ini"))));
	wait_frames(5);
	const double held = t.value(clock + "seen"), held_a = t.value("sharedpack\\\\a"), was_b = t.value("sharedpack\\\\b");
	wait_frames(20);
	CHECK(t.value(clock + "seen") == held && t.value(clock + "changed") > 5 && has(t.list, "\"name\":\"clock.ini\",\"group\":\"\",\"active\":true,\"paused\":true"));
	CHECK(t.value("sharedpack\\\\a") == held_a && t.value("sharedpack\\\\b") > was_b);
	CHECK(t.value(live + "changed") == 0 && t.value(live + "seen") > held);
	CHECK(ok(t.use("speed", t.track("clock.ini"), "4")) && ok(t.use("play", t.track("clock.ini"))) && refused(t.use("speed", t.track("clock.ini"), "5"), "range"));
	wait_frames(3);
	const double from = t.value(clock + "seen"), raw = number_after(t.list, "check\\\\raw\",\"value\":");
	wait_frames(60);
	const double played = t.value(clock + "seen") - from, passed = number_after(t.list, "check\\\\raw\",\"value\":") - raw;
	CHECK(played > 3.9 * passed && played < 4.1 * passed);
	CHECK(refused(t.use("stop", t.track("clock.ini")), "unsupported") && refused(t.use("play", 99), "not_found"));

	// ---- Keys and values ----
	const std::string keys = "keys.ini\\\\";
	const int coat = t.key("keycoat");
	CHECK(ok(t.use("key", coat)) && t.value(keys + "coat") == 1 && ok(t.use("key", coat)) && ok(t.use("key", coat)) && t.value(keys + "coat") == 0);
	CHECK(ok(t.use("key", coat, "back")) && t.value(keys + "coat") == 2 && has(t.list, "\"steps\":3,\"current\":2,"));
	CHECK(refused(t.use("key", t.key("keygated")), "unavailable") && t.value(keys + "gated") == 0 && t.value(keys + "ran") == 0);
	const auto pair = [&](const char *a, const char *b) { return std::to_string(t.variable(keys + "gate")) + a + " " + std::to_string(t.variable(keys + "coat")) + b; };
	const auto set = [&](const std::string &values) { return t.ask("set " + std::to_string(t.generation) + " " + values); };
	CHECK(ok(set(pair("=1", "=1"))) && t.value(keys + "gate") == 1 && t.value(keys + "coat") == 1 && has(t.list, "\"steps\":3,\"current\":1,"));
	CHECK(refused(set(pair("=0", "=0") + " 999=1"), "not_found") && t.value(keys + "gate") == 1 && t.value(keys + "coat") == 1);
	CHECK(ok(t.use("key", t.key("keygated"))) && t.value(keys + "gated") == 1 && t.value(keys + "ran") == 1);
	CHECK(ok(t.use("key", t.key("keylamp"))) && t.value(keys + "lamp") == 1 && has(t.list, "\"steps\":1,\"current\":0,\"on\":true"));
	CHECK(ok(t.use("key", t.key("keylamp"))) && t.value(keys + "lamp") == 0);
	CHECK(refused(t.use("key", t.key("keyhold")), "unsupported") && refused(t.use("key", t.key("keylamp"), "back"), "unsupported") && refused(t.use("key", 99), "not_found"));
	CHECK(refused(t.use("button", 0, "1"), "range") && refused(t.use("slider", 0, "1 0.5"), "range"));
	tap(VK_F8);
	CHECK(t.value(keys + "coat") == 2);
	tap(VK_F6, VK_CONTROL); // the user's own binding steps it back
	CHECK(t.value(keys + "coat") == 1);
	tap(VK_F16); // silenced by the file in its folder, but not for a tool
	CHECK(t.value("quiet") == 0 && ok(t.use("key", t.key("keyquiet"))) && t.value("quiet") == 1);

	// ---- Values alone, and the log ----
	const int coats = t.variable(keys + "coat"), gates = t.variable(keys + "gate");
	CHECK(ok(set(pair("=0.5", "=2"))));
	CHECK(has(t.ask("values " + std::to_string(t.generation) + " " + std::to_string(coats) + "," + std::to_string(gates)),
		"\"values\":[{\"index\":" + std::to_string(coats) + ",\"value\":2},{\"index\":" + std::to_string(gates) + ",\"value\":0.5}]}"));
	CHECK(refused(t.use("values", 999), "not_found") && refused(t.ask("values 99 0"), "stale") && refused(t.ask("values"), "malformed") && refused(t.use("values", 0, "0"), "malformed"));
	const auto packs = t.ask("pack");
	const auto of_keys = t.ask("values " + std::to_string(t.generation) + " pack " + std::to_string(entry(packs, R"("path":"Mods\\Role\\Keys")")));
	CHECK(has(of_keys, "{\"index\":" + std::to_string(coats) + ",\"value\":2}") && !has(of_keys, "\"index\":" + std::to_string(t.variable("quiet")) + ","));
	CHECK(has(packs, R"("path":"Mods\\Role\\Quiet","enabled":true,"keys":false)") && has(packs, R"("path":"Mods\\Role\\Shared","enabled":true,"keys":true,"native":false,"scripts":2,"bindings":1)"));
	CHECK(has(t.ask("diagnostics"), R"("level":"info","configured":"info","bytes":)") && has(t.ask("diagnostics debug"), R"("level":"debug","configured":"info")"));
	const double bytes = number_after(t.ask("diagnostics flush"), "\"bytes\":");
	wait_frames(5);
	CHECK(number_after(t.ask("diagnostics off"), "\"bytes\":") > bytes + 1000);
	wait_frames(3);
	const double quiet = number_after(t.ask("diagnostics"), "\"bytes\":");
	wait_frames(5);
	CHECK(number_after(t.ask("diagnostics"), "\"bytes\":") == quiet && has(t.ask("diagnostics default"), R"("level":"info")") && refused(t.ask("diagnostics loud"), "malformed"));

	// ---- A driven track with a curve ----
	const std::string drive = "drive.ini\\\\";
	CHECK(t.value(drive + "out") == 20 && t.value(drive + "glow") == 0);
	CHECK(ok(set(std::to_string(t.variable(drive + "amount")) + "=22")) && (wait_frames(2), t.value(drive + "out") == 22));
	CHECK(ok(t.use("play", t.track("Move"))) && t.value(drive + "out") >= 10 && t.value(drive + "out") != 22);
	for (const auto until = GetTickCount64() + 5000; t.value(drive + "done") != 1 && GetTickCount64() < until;)
		Sleep(5);
	CHECK(t.value(drive + "out") == 30 && t.value(drive + "phase") == 1 && t.value(drive + "glow") == .5 && has(t.list, "\"stopped\":false,\"finished\":true"));
	CHECK(ok(t.use("stop", t.track("Move"))) && t.value(drive + "out") == 22 && t.value(drive + "done") == 0);

	// Nothing changes at the keyboard when this one is due:
	down[0] = VK_F14;
	wait_frames(4);
	CHECK(t.value(keys + "late") == 0);
	Sleep(200);
	wait_frames(4);
	CHECK(t.value(keys + "late") == 1);
	down[0] = 0;
	wait_frames(4);
	CHECK(t.value(keys + "late") == 1);
	Sleep(200);
	wait_frames(4);
	CHECK(t.value(keys + "late") == 0);

	// ---- What it costs ----
	CHECK(has(t.ask("perf"), "\"frames\":0,") && refused(t.ask("perf show"), "malformed"));
	wait_frames(20);
	Sleep(300);
	wait_frames(2);
	auto perf = t.ask("perf");
	CHECK(number_after(perf, "\"frames\":") >= 20 && number_after(perf, "\"median\":") > 0 && has(perf, "\"compare\":{\"state\":\"idle\""));
	CHECK(number_after(perf, "\"draws\":{\"ms\":") > 0 && std::abs(number_after(perf.substr(perf.find("\"stages\"")), "\"calls\":") - 1) < .2 && number_after(perf, "\"present\":{\"ms\":") > 0);
	CHECK(has(perf, R"("path":"Mods\\Role\\Paint","ms":)") && has(perf, R"({"path":"Mods\\Role\\Paint\\paint.ini","ms":)") && has(perf, R"({"path":"Core\\check.ini","ms":)"));
	CHECK(!has(perf.substr(perf.find("\"packs\""), perf.find("\"scripts\"") - perf.find("\"packs\"")), "Core"));
	CHECK(has(t.ask("perf compare"), "\"state\":\"running\",\"part\":\"shown\""));
	for (const auto until = GetTickCount64() + 10000; !has(perf = t.ask("perf"), "\"part\":\"hidden\"") && GetTickCount64() < until;)
		Sleep(20);
	CHECK(has(perf, "\"hidden\":true,") && has(t.ask("status"), "\"hidden\":true"));
	perf = t.ask("perf cancel");
	CHECK(has(perf, "\"hidden\":false,") && has(perf, R"("state":"stopped","part":null,"remaining":0.0,"reason":"cancelled","shown":{"frames":)") && has(t.ask("status"), "\"hidden\":false"));
	Sleep(5300); // nobody asks
	wait_frames(2);
	CHECK(has(t.ask("perf"), "\"frames\":0,"));

	// Controllers of others by the same places, which only one that looks like an Xbox one presses:
	CHECK(has(t.list, R"("section":"keycross","type":"hold","keys":["ps_cross"])") && t.value(keys + "cross") == 0);
	Sleep(4000); // controllers that were not there are looked for once in a while
	buttons = XINPUT_GAMEPAD_A | 90 << 16;
	wait_frames(4);
	CHECK(t.value(keys + "cross") == 1 && t.value(keys + "trigger") == 0);
	buttons = 101 << 16;
	wait_frames(4);
	CHECK(t.value(keys + "cross") == 0 && t.value(keys + "trigger") == 1);
	buttons = 0;

	// ---- Hidden ----
	const std::string paint = "paint.ini\\\\";
	wait_frames(3);
	if (pixel != 0xff00ff00)
		printf("runtime: the picture is %08x\n", pixel.load());
	CHECK(pixel == 0xff00ff00 && t.value(paint + "drawn") > 0);
	down[0] = VK_F18;
	wait_frames(3);
	CHECK(t.value(keys + "held") == 1);
	// Another module's command, without its settings file:
	CHECK(has(t.ask("camera"), "\"enabled\":false,\"ready\":false") && refused(t.ask("camera on"), "unsupported") && refused(t.ask("camera path"), "malformed") && refused(t.ask("camera fov x"), "malformed"));
	CHECK(has(t.ask("motion"), "\"enabled\":false") && has(t.ask("motion status"), "\"phase\":\"idle\"") && refused(t.ask("motion play 0 x"), "malformed"));
	CHECK(has(t.ask("mods hide"), "\"hidden\":true,\"changed\":true"));
	wait_frames(3);
	CHECK(t.value(keys + "held") == 0); // let go although the key is still down
	down[0] = 0;
	const double drawn = t.value(paint + "drawn"), coat_was = t.value(keys + "coat");
	wait_frames(10);
	CHECK(pixel == 0xff0000ff && t.value(paint + "drawn") == drawn && has(t.ask("status"), "\"hidden\":true"));
	tap(VK_F8);
	CHECK(t.value(keys + "coat") == coat_was && refused(t.use("key", coat), "mods_hidden") && refused(set(pair("=0", "=0")), "mods_hidden"));
	CHECK(has(t.ask("mods show"), "\"hidden\":false,\"changed\":true"));
	wait_frames(3);
	CHECK(pixel == 0xff00ff00 && t.value(paint + "drawn") > drawn);
	tap(VK_F11);
	CHECK(has(t.ask("status"), "\"hidden\":true") && pixel == 0xff0000ff);

	// ---- Reload ----
	const int before = t.generation;
	CHECK(ok(t.use("files", 0)));
	const auto reloaded = t.ask("reload");
	CHECK(has(reloaded, "\"ok\":true,\"generation\":" + std::to_string(before + 1) + ",\"scripts\":10,") && number_after(reloaded, "\"ms\":") > 0);
	CHECK(refused(t.use("key", coat), "stale") && has(t.ask("status"), "\"hidden\":false"));
	CHECK(refused(t.use("matches", 0), "stale") && has(t.ask("matches"), "\"generation\":" + std::to_string(before + 1)));
	CHECK(t.value(keys + "coat") == coat_was && t.value(drive + "out") == 22);
	CHECK(has(t.list, "\"name\":\"clock.ini\",\"group\":\"\",\"active\":true,\"paused\":false,\"speed\":4"));
	CHECK(t.value("sharedpack\\\\a") == held_a && t.value(live + "changed") == 0 && t.value(clock + "changed") > 0);
	tap(VK_F6); // the user's own binding pauses the file's clock
	const double paused = t.value(clock + "seen");
	wait_frames(5);
	CHECK(t.value(clock + "seen") == paused && has(t.list, "\"name\":\"clock.ini\",\"group\":\"\",\"active\":true,\"paused\":true,\"speed\":4"));
	tap(VK_F4);
	CHECK(t.read() && t.generation == before + 2);

	// ---- Settings that need no reload ----
	const auto settings = [&](const char *name, const char *text) {
		write(root / name, text);
		return t.ask("settings");
	};
	const int generation = t.generation;
	t.ask("settings"); // also what nothing needed to read so far
	CHECK(has(t.ask("settings"), R"("read":[],"unchanged":["camera","display","match","media","packs","stage","video"],"failed":[],"reload":false})"));
	CHECK(has(settings("mira-camera.ini", "[camera]\ntoggle=f9\nfov=60\n"), R"("read":["camera"],"unchanged":["display","match","media","packs","stage","video"],)") && has(t.ask("camera"), "\"enabled\":true"));
	CHECK(has(settings("mira-camera.ini", "[camera]\n; a typo\nfov=abc\n"), R"("read":[],)") &&
		has(t.ask("settings"), R"("failed":[{"file":"mira-camera.ini","line":3,"problem":"fov does not take abc"}])") && has(t.ask("camera"), "\"enabled\":true"));
	CHECK(has(settings("mira-camera.ini", "[camera]\nenabled=off\n"), R"("read":["camera"])") && has(t.ask("camera"), "\"enabled\":false"));
	CHECK(has(settings("mira-display.ini", "[skeleton]\ncopies = off\n[light]\nbrightness = 2\n"), R"("read":["display"])") && has(t.ask("settings"), R"("failed":[],"reload":true})"));
	CHECK(has(settings("mira-display.ini", "[skeleton]\ncopies = on\n[light]\nbrightness = 2.5\n"), R"("failed":[],"reload":false})"));
	CHECK(has(settings("mira-display.ini", "[light]\nbrightness = bright\n"), R"("failed":[{"file":"mira-display.ini","line":2,"problem":"unknown option or value: brightness = bright"}])"));
	CHECK(has(settings("mira-stage.ini", "[stage]\nloop=on\n"), R"("read":["stage"])") && has(t.ask("motion"), "\"enabled\":true"));
	// A script follows the performance.
	const std::string film = "film.ini\\\\";
	std::string stage;
	for (int tries = 0; tries < 400 && !has(stage, "\"id\":\"A film\""); ++tries, Sleep(5))
		stage = t.ask("motion");
	CHECK(t.value(film + "shown") == 0 && ok(t.ask("motion play " + std::to_string(int(number_after(stage, "\"library\":"))) + " 0")));
	for (int tries = 0; tries < 400 && t.value(film + "second") < .1; ++tries)
		Sleep(5);
	CHECK(t.value(film + "shown") == 1 && t.value(film + "other") == 0 && ok(t.ask("motion seek 4")) && ok(t.ask("motion pause")));
	wait_frames(3);
	CHECK(std::abs(t.value(film + "second") - number_after(t.ask("motion status"), "\"time\":")) < .006 && t.value(film + "second") >= 4);
	CHECK(std::abs(t.value(film + "second") / 10 - t.value(film + "part")) < 1e-4 && t.value(film + "late") <= 1);
	CHECK(ok(t.ask("motion stop")));
	for (int tries = 0; tries < 400 && t.value(film + "shown") != 0; ++tries)
		Sleep(5);
	CHECK(t.value(film + "shown") == 0 && t.value(film + "second") == 0 && t.value(film + "part") == 0);
	CHECK(has(settings("mira-stage.ini", "[stage]\nloop=on\nfade=long\n"), R"("failed":[{"file":"mira-display.ini",)") &&
		has(t.ask("settings"), R"({"file":"mira-stage.ini","line":3,"problem":"it is not understood"}])") && has(t.ask("motion"), "\"enabled\":true"));
	CHECK(has(settings("mira-stage.ini", "[stage]\nenabled=off\n"), R"("read":["stage"])") && has(t.ask("motion"), "\"enabled\":false"));
	CHECK(has(settings("mira-match.ini", "remap = 0\n"), R"("read":["match"])") && has(t.ask("matches"), "\"remap\":false"));
	CHECK(has(settings("mira-video.ini", "[VideoMemory]\nbudget = off\n"), R"("read":["video"])") && has(settings("mira-media.ini", "[Audio]\nvolume = 0.5\n"), R"("read":["media"])"));
	for (const char *name : {"mira-camera.ini", "mira-display.ini", "mira-stage.ini", "mira-match.ini", "mira-video.ini", "mira-media.ini"})
		fs::remove(root / name);
	CHECK(has(t.ask("settings"), R"("read":["camera","display","match","media","stage","video"],"unchanged":["packs"],"failed":[],"reload":false})"));
	CHECK(has(t.ask("settings camera video"), R"("read":[],"unchanged":["camera","video"],"failed":[],"reload":false})") && refused(t.ask("settings camera nobody"), "not_found"));
	write(root / "mira-remap.txt", "whatever");
	CHECK(has(t.ask("matches forget"), "\"undone\":0}") && !fs::exists(root / "mira-remap.txt") && refused(t.ask("matches forget 1"), "malformed"));
	CHECK(t.read() && t.generation == generation);

	// ---- Settings ----
	write(root / "mira-options.ini", "[mira]\nmenu_only = on\nmods_key = f8\n");
	CHECK(ok(t.ask("reload")) && has(t.ask("status"), "\"menuOnly\":true"));
	const double worn = t.value(keys + "coat");
	CHECK(has(t.list, R"("section":"keycoat","type":"cycle","keys":[])"));
	tap(VK_F8); // free now that scripts take no keys
	CHECK(t.value(keys + "coat") == worn);
	CHECK(has(t.ask("mods show"), "\"changed\":true"));
	CHECK(ok(t.use("key", t.key("keycoat"))));
	CHECK(t.value(keys + "coat") != worn);
	write(root / "mira-options.ini", "[mira]\nmods_key = f8\n");
	CHECK(ok(t.ask("reload")) && t.read());
	CHECK(has(t.ask("hotkeys"), "{\"id\":\"framework:mods_key\",\"key\":\"f8\",\"disabledBy\":{\"key\":" + std::to_string(t.key("keycoat")) + "}}"));
	CHECK(has(t.ask("status"), "\"failures\":1,")); // it says so once
	write(root / "mira-options.ini", "[mira]\ncontrol_pipe = off\n");
	CHECK(ok(t.ask("reload")));
	wait_frames(3);
	CHECK(t.ask("status") == "closed");
	return failures;
}

// ---- The game's side ----

int render(const wchar_t *dll, const fs::path &root)
{
	IDXGIFactory4 *factory{};
	IDXGIAdapter *adapter{};
	REQUIRE(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
	real_desc = reinterpret_cast<GetDesc>(replace(*reinterpret_cast<void ***>(adapter) + 8, some_vendor));
	const HMODULE runtime = LoadLibraryW(dll);
	REQUIRE(runtime && replace_import(runtime, "GetAsyncKeyState", pressed) && replace_import(runtime, "XInputGetState", controller));

	WNDCLASSW type{};
	type.lpfnWndProc = DefWindowProcW;
	type.hInstance = GetModuleHandleW(nullptr);
	type.lpszClassName = L"MiraRuntimeTest";
	RegisterClassW(&type);
	const HWND window = CreateWindowW(type.lpszClassName, L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, type.hInstance, nullptr);
	REQUIRE(window);
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc = {64, 64, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM};
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 1;
	desc.OutputWindow = window;
	desc.Windowed = TRUE;
	IDXGISwapChain *swap{};
	ID3D11Device *device{};
	ID3D11DeviceContext *context{};
	// The system's function, as a game would call it. The build leaves the runtime
	// beside this program, where an import or a search by name would find it first.
	wchar_t system[MAX_PATH];
	GetSystemDirectoryW(system, MAX_PATH);
	const auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(
		GetProcAddress(LoadLibraryW((fs::path(system) / L"d3d11.dll").c_str()), "D3D11CreateDeviceAndSwapChain"));
	REQUIRE(create && SUCCEEDED(create(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device, nullptr, &context)));

	constexpr char shaders[] = "float4 v(uint i:SV_VertexID):SV_Position{return float4(i==2?3:-1,i==1?3:-1,0,1);} float4 p():SV_Target{return float4(1,0,0,1);}";
	ID3DBlob *vs_code{}, *ps_code{};
	REQUIRE(SUCCEEDED(D3DCompile(shaders, sizeof(shaders) - 1, nullptr, nullptr, nullptr, "v", "vs_5_0", 0, 0, &vs_code, nullptr)) &&
		SUCCEEDED(D3DCompile(shaders, sizeof(shaders) - 1, nullptr, nullptr, nullptr, "p", "ps_5_0", 0, 0, &ps_code, nullptr)));
	ID3D11VertexShader *vs{};
	ID3D11PixelShader *ps{};
	ID3D11Texture2D *back{}, *copy{};
	ID3D11RenderTargetView *target{};
	device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), nullptr, &vs);
	device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), nullptr, &ps);
	swap->GetBuffer(0, IID_PPV_ARGS(&back));
	device->CreateRenderTargetView(back, nullptr, &target);
	const D3D11_TEXTURE2D_DESC staging{64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
	device->CreateTexture2D(&staging, nullptr, &copy);
	REQUIRE(vs && ps && target && copy);

	std::thread tool([&] { operate(root); stopping = true; });
	for (const auto until = GetTickCount64() + 180000; !stopping; ++frames) {
		for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
			DispatchMessageW(&message);
		const D3D11_VIEWPORT view{0, 0, 64, 64, 0, 1};
		context->RSSetViewports(1, &view);
		context->OMSetRenderTargets(1, &target, nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vs, nullptr, 0);
		context->PSSetShader(ps, nullptr, 0);
		context->Draw(3, 0);
		context->CopyResource(copy, back);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (SUCCEEDED(context->Map(copy, 0, D3D11_MAP_READ, 0, &mapped))) {
			pixel = static_cast<const unsigned *>(mapped.pData)[32];
			context->Unmap(copy, 0);
		}
		swap->Present(0, 0);
		if (GetTickCount64() > until) {
			printf("runtime: the scenario did not end\n");
			++failures;
			stopping = true;
		}
		Sleep(2);
	}
	tool.join();
	return failures;
}

// Where the runtime or this program faults, as module and offset.
LONG WINAPI faulted(EXCEPTION_POINTERS *info)
{
	const auto place = [](const void *address) {
		HMODULE module{};
		wchar_t name[MAX_PATH]{};
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const wchar_t *>(address), &module);
		if (!module)
			return false;
		GetModuleFileNameW(module, name, MAX_PATH);
		printf("  %ls+%llx\n", wcsrchr(name, L'\\') + 1, static_cast<unsigned long long>(static_cast<const char *>(address) - reinterpret_cast<const char *>(module)));
		return true;
	};
	printf("runtime: exception %lx after %u frames, on the stack:\n", info->ExceptionRecord->ExceptionCode, frames.load());
	place(info->ExceptionRecord->ExceptionAddress);
	MEMORY_BASIC_INFORMATION memory{};
	for (auto *slot = reinterpret_cast<void **>(info->ContextRecord->Rsp); VirtualQuery(slot, &memory, sizeof(memory)) && memory.State == MEM_COMMIT; ++slot) {
		static int shown = 0;
		MEMORY_BASIC_INFORMATION code{};
		if (VirtualQuery(*slot, &code, sizeof(code)) && (code.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) && place(*slot) && ++shown == 24)
			break;
	}
	fflush(stdout);
	return EXCEPTION_EXECUTE_HANDLER;
}

std::string text_of(const fs::path &path)
{
	std::ifstream in(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(in), {}};
}

}

int wmain(int count, wchar_t **args)
{
	if (count < 2) {
		printf("runtime: needs the path of d3d11.dll\n");
		return 1;
	}
	SetUnhandledExceptionFilter(faulted);
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	const auto root = fs::path(exe).parent_path() / "runtime-case";
	std::error_code error;
	fs::remove_all(root, error);
	write_scripts(root, fs::path(exe).filename().string());
	fs::copy_file(args[1], root / "d3d11.dll");

	const HDESK desktop = CreateDesktopW(L"MiraRuntimeTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	if (!desktop || !SetThreadDesktop(desktop)) {
		printf("runtime: no desktop, error %lu\n", GetLastError());
		return 1;
	}
	render((root / "d3d11.dll").c_str(), root);
	const auto log = text_of(root / "d3d11_log.txt");
	CHECK(has(log, "Control pipe XXMI.Control.") && has(log, "Control key request=t result=ok") && has(log, "Reload settled request=t ok=1 generation="));
	CHECK(has(log, "Control settings request=t read=camera failed= reload=0") && has(log, "Control settings request=t read= failed=mira-camera.ini reload=0"));
	CHECK(has(log, "Mods hidden") && has(log, "Mods shown after reload") && has(log, "Control pipe closed by mira-options.ini"));
	if (failures)
		printf("runtime: %d checks failed, see %s\n", failures, (root / "d3d11_log.txt").string().c_str());
	// The runtime does not unload its hooks for this.
	fflush(stdout);
	TerminateProcess(GetCurrentProcess(), failures ? 1 : 0);
	return 0;
}
