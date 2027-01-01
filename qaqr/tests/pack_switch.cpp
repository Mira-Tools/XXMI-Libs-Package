// Switches made-up Mods of a made-up game off and on through the built runtime while it renders, and looks at every
// frame: pack_switch.exe <d3d11.dll>. Runs on the software adapter, in a hidden window on a desktop of its own.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <nmmintrin.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static std::atomic<unsigned> failures;
#define CHECK(ok) do { if (!(ok)) { failures++; printf("  FAIL line %d: %s\n", __LINE__, #ok); } } while (0)
static void hr(HRESULT result, const char *what)
{
	if (SUCCEEDED(result))
		return;
	printf("  FAIL %s: %08lx\n", what, result);
	fflush(stdout);
	TerminateProcess(GetCurrentProcess(), 2);
}
#define HR(call) hr((call), #call)

// ---------------------------------------------------------------- what the runtime hashes

static uint32_t crc(uint32_t seed, const void *data, size_t size)
{
	seed = ~seed;
	for (size_t i = 0; i < size; i++)
		seed = _mm_crc32_u8(seed, static_cast<const uint8_t*>(data)[i]);
	return ~seed;
}
static uint32_t buffer_hash(const D3D11_BUFFER_DESC &desc, const void *data) { return crc(crc(0, data, desc.ByteWidth), &desc, sizeof(desc)); }
static uint64_t shader_hash(ID3DBlob *code)
{
	uint64_t h = 0;
	for (size_t i = 0; i < code->GetBufferSize(); i++)
		h = h * 0x100000001b3 ^ static_cast<const uint8_t*>(code->GetBufferPointer())[i];
	return h;
}

// ---------------------------------------------------------------- the game

constexpr float MESH[] = {-1, -1, 3, -1, -1, 3}, OTHER[] = {-1, 1, 1, 1, -1, -1};
constexpr D3D11_BUFFER_DESC MESH_DESC = {sizeof(MESH), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER};

// The body gets its bones, here one number that is another in every frame, and shows them in the alpha.
const char BODY[] = R"(
cbuffer Bones : register(b4) { float4 bones; }
void v(float2 at : POSITION, out float4 p : SV_Position, out float shown : TEXCOORD) { p = float4(at, 0, 1); shown = bones.x; }
float4 p(float4 p : SV_Position, float shown : TEXCOORD) : SV_Target { return float4(1, 0, 0, shown); }
)";
const char SIGN[] = R"(
float4 v(float2 at : POSITION) : SV_Position { return float4(at, 0, 1); }
float4 p() : SV_Target { return float4(1, 1, 0, 1); }
)";

static ComPtr<ID3DBlob> compile(const char *source, const char *entry, const char *target)
{
	ComPtr<ID3DBlob> code, errors;
	const HRESULT result = D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(result))
		printf("%s\n", errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
	HR(result);
	return code;
}

// What one frame showed and left behind.
struct Frame {
	uint8_t red, green, blue, alpha; // of the body: the game's, Mod A's and Mod B's, and the bones it has
	uint8_t bones; // that the game gave it in this frame
	uint32_t sign;
	bool left;     // something of a Mod is still bound that the game never binds
};
static std::mutex frames_lock;
static std::vector<Frame> frames;
static std::atomic<bool> stopping;
static std::atomic<int> down;

static size_t count()
{
	std::lock_guard hold(frames_lock);
	return frames.size();
}
static std::vector<Frame> since(size_t first)
{
	std::lock_guard hold(frames_lock);
	return {frames.begin() + first, frames.end()};
}
static void wait(size_t more)
{
	for (const size_t until = count() + more; count() < until && !stopping;)
		Sleep(1);
}

// ---------------------------------------------------------------- the Mods

static void write(const fs::path &path, std::string_view text)
{
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << text;
}

static std::string format(const char *pattern, auto... values)
{
	char text[256];
	snprintf(text, sizeof(text), pattern, values...);
	return text;
}

// As the exporters for WWMI make them: it finds out that its character is there, gathers the bones of a frame and draws
// with them in the next one. Until then the game's own draw goes on.
static std::string body_mod(const char *name, int channel)
{
	return "namespace = " + std::string(name) + R"(
[Constants]
global $detected = 0
global $registered = 0
global $ticks = 0
global $drawn = 0
global $out = 0
global $held = 0
global persist $coat = 0
[TextureOverrideBody]
hash = )" + format("%08x", buffer_hash(MESH_DESC, MESH)) + R"(
match_first_index = 0
match_index_count = 3
$detected = 1
if $registered
  ResourceBonesRW = copy vs-cb4
  if ResourceBones !== null
    handling = skip
    $drawn = $drawn + 1
    vs-cb4 = ResourceBones
    vs-cb9 = ResourceBones
    ps-t60 = ResourcePaint
    run = CustomShaderDraw
  endif
endif
[CustomShaderDraw]
vs = draw.hlsl
ps = draw.hlsl
blend = ADD ONE ONE
alpha = ADD ONE ONE
cull = none
depth_enable = false
topology = triangle_list
drawindexed = 3, 0, 0
[ResourceBones]
[ResourceBonesRW]
[ResourcePaint]
type = Buffer
format = R32_FLOAT
data = 1.0
[Present]
$ticks = $ticks + 1
if $detected
  if $registered
    post $detected = 0
    ResourceBones = copy ResourceBonesRW
  else
    $registered = 1
  endif
endif
[NativeAnimationMove]
base_frequency = 1
value = $out
[KeyCoat]
key = no_modifiers VK_F8
type = cycle
$coat = 0, 1, 2
[KeyHeld]
key = VK_F7
type = hold
$held = 1
)" + format("; %d\n", channel);
}

static std::string body_shader(int channel)
{
	return format("#define COLOUR float4(0, %d, %d, shown)\n", channel == 1, channel == 2) + R"(
cbuffer Bones : register(b4) { float4 bones; }
#ifdef VERTEX_SHADER
void main(uint i : SV_VertexID, out float4 p : SV_Position, out float shown : TEXCOORD) { p = float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); shown = bones.x; }
#endif
#ifdef PIXEL_SHADER
float4 main(float4 p : SV_Position, float shown : TEXCOORD) : SV_Target { return COLOUR; }
#endif
)";
}

static std::string watch(std::initializer_list<const char *> names)
{
	std::string out = "namespace = watch\n[KeyWatch]\nkey = VK_F24\n";
	for (const char *name : names)
		out += std::string(name) + " = 0\n";
	return out;
}

static void write_mods(const fs::path &root, uint64_t sign_shader)
{
	write(root / "d3dx.ini", R"([Loader]
target = pack_switch.exe
[Logging]
log_level = info
show_warnings = 0
[System]
check_foreground_window = 0
config_initialization_delay = 0
skip_early_includes_load = 1
[Hunting]
hunting = 0
[Rendering]
shader_hash = 3dmigoto
cache_shaders = 1
cache_directory = ShaderCache
assemble_signature_comments = 1
[Include]
include = Core\hook.ini
include = Core\watch.ini
include_recursive = Mods
[Present]
)");
	// The framework has every draw look at its vertex buffer, and shows what the Mods count also while they are off.
	write(root / "Core/hook.ini", "namespace = hook\n[ShaderRegexHook]\nshader_model = vs_5_0\nrun = CommandListHook\n[CommandListHook]\nCheckTextureOverride = vb0\n");
	write(root / "Core/watch.ini", watch({"$\\A\\ticks", "$\\A\\drawn", "$\\A\\coat", "$\\A\\out", "$\\A\\held", "$\\B\\ticks", "$\\B\\drawn", "$\\B\\coat",
		"$\\Sign\\runs", "$\\Sign\\after", "$\\Lib\\count", "$\\User\\seen"}));
	write(root / "Mods/Role/A/a.ini", body_mod("A", 1));
	write(root / "Mods/Role/A/draw.hlsl", body_shader(1));
	write(root / "Mods/Role/B/b.ini", body_mod("B", 2));
	write(root / "Mods/Role/B/draw.hlsl", body_shader(2));
	// Another shader of the game, changed by a pattern, and one with a section of its own.
	write(root / "Mods/Sign/sign.ini", R"(namespace = Sign
[Constants]
global $runs = 0
global $after = 0
[ShaderRegexSign]
shader_model = ps_5_0
ps-t61 = ResourceTint
[ShaderRegexSign.Pattern]
mov o0\.xyzw, l\(1\.000000,1\.000000,0,1\.000000\)
[ShaderRegexSign.Pattern.Replace]
mov o0.xyzw, l(0,1.000000,1.000000,1.000000)
[ResourceTint]
type = Buffer
format = R32_FLOAT
data = 1.0
[ShaderOverrideSign]
hash = )" + format("%016llx", sign_shader) + R"(
$runs = $runs + 1
post $after = $after + 1
)");
	write(root / "Mods/Lib/lib.ini", R"(namespace = Lib
[Constants]
global $count = 0
global $unused = 0
[Present]
$count = $count + 1
ResourceFilled = copy ResourceStatic
[CommandListHelp]
$count = $count + 0.5
[ResourceFilled]
[ResourceStatic]
filename = static.buf
type = Buffer
format = R32_FLOAT
)");
	write(root / "Mods/Lib/static.buf", std::string(16, 'x'));
	write(root / "Mods/User/user.ini", "namespace = User\n[Constants]\nglobal $seen = 0\n[Present]\nrun = CommandList\\Lib\\Help\n$seen = $\\Lib\\count\n[KeyUser]\nkey = VK_F6\n$seen = 0\n");
	write(root / "Mods/Filled/filled.ini", "[Present]\nps-t70 = Resource\\Lib\\Filled\n");
	write(root / "Mods/Free/free.ini", "[Constants]\nglobal $top = 0\n[Present]\nps-t71 = Resource\\Lib\\Static\n$\\Lib\\unused = 2\n[KeyTop]\nkey = VK_F9\n$top = 1\n");
	write(root / "Mods/Free/sub/sub.ini", "[Constants]\nglobal $sub = 0\n[KeySub]\nkey = VK_F9\n$sub = 1\n");
	write(root / "Mods/Free/sub/mira-menu-only.txt", "");
	write(root / "mira-options.ini", "[mira]\nmods_key = f11\n");
}

// ---------------------------------------------------------------- the tool

struct Tool {
	HANDLE pipe = INVALID_HANDLE_VALUE;
	std::string packs, list;
	int generation = 0;

	Tool()
	{
		const auto name = L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
		for (int tries = 0; tries < 2000 && pipe == INVALID_HANDLE_VALUE; ++tries, Sleep(5))
			pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		DWORD mode = PIPE_READMODE_MESSAGE;
		SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
	}
	~Tool() { CloseHandle(pipe); }
	std::string ask(const std::string &command)
	{
		const auto line = "xxmi/1 t " + command;
		DWORD bytes = 0;
		std::string out(1 << 20, '\0');
		if (!WriteFile(pipe, line.data(), DWORD(line.size()), &bytes, nullptr) || !ReadFile(pipe, out.data(), DWORD(out.size()), &bytes, nullptr))
			return "closed";
		out.resize(bytes);
		return out;
	}
	static bool has(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }
	static double number(std::string_view text, std::string_view mark)
	{
		const auto at = text.find(mark);
		return at == text.npos ? NAN : strtod(text.data() + at + mark.size(), nullptr);
	}
	void read()
	{
		packs = ask("pack");
		generation = int(number(packs, "\"generation\":"));
	}
	// A Mod's place by its folder.
	std::string place(const char *folder)
	{
		const auto at = packs.find("\"path\":\"Mods\\\\" + std::string(folder) + "\"");
		const auto open = at == packs.npos ? at : packs.rfind("{\"index\":", at);
		return open == packs.npos ? "99" : std::to_string(atoi(packs.data() + open + 9));
	}
	std::string row(const char *folder)
	{
		const auto at = packs.find("\"path\":\"Mods\\\\" + std::string(folder) + "\"");
		return at == packs.npos ? std::string() : packs.substr(at, packs.find('}', at) - at);
	}
	double value(const std::string &name)
	{
		list = ask("list");
		return number(list, name + "\",\"value\":");
	}
	// Does it, and tells whether it took effect.
	bool pack(const std::string &what)
	{
		const auto reply = ask("pack " + what);
		const bool ok = has(reply, "\"ok\":true");
		if (!ok)
			printf("  pack %s: %s\n", what.c_str(), reply.c_str());
		generation = ok ? int(number(reply, "\"generation\":")) : generation;
		return ok;
	}
	std::string with(const char *word, const std::string &rest) { return std::string(word) + " " + std::to_string(generation) + " " + rest; }
};

// Every frame shows exactly one body, which has the bones of the frame before, as with every Mod that gathers them.
static void check_bodies(size_t first, bool game_allowed, const char *when)
{
	const auto seen = since(first ? first - 1 : 0);
	size_t none = 0, both = 0, old = 0, game = 0, left = 0;
	for (size_t i = 1; i < seen.size(); ++i) {
		const auto &f = seen[i];
		const int bodies = (f.red > 127) + (f.green > 127) + (f.blue > 127);
		none += !bodies;
		both += bodies > 1;
		game += f.red > 127;
		old += f.red > 127 ? f.alpha != f.bones : f.alpha != seen[i - 1].bones;
		left += f.left;
	}
	if (none || both || old || (game && !game_allowed))
		printf("  %s: of %zu frames %zu without a body, %zu with several, %zu with old bones, %zu with the game's\n", when, seen.size() - 1, none, both, old, game);
	CHECK(!none && !both && !old && (!game || game_allowed));
}

static const Frame last()
{
	std::lock_guard hold(frames_lock);
	return frames.back();
}

static void operate(const fs::path &root)
{
	Tool t;
	for (int tries = 0; tries < 1000 && !Tool::has(t.ask("status"), "\"ready\":true"); ++tries)
		Sleep(5);
	wait(10);
	CHECK(Tool::has(t.ask("status"), "\"pack\""));

	// ---- What is there ----
	t.read();
	CHECK(Tool::has(t.packs, "\"ok\":true") && t.place("Role\\\\A") != "99" && !Tool::has(t.packs, "Core") && !Tool::has(t.packs, "\"path\":\"Mods\\\\Role\""));
	CHECK(Tool::has(t.row("Role\\\\A"), "\"enabled\":true,\"keys\":true,\"native\":false,\"scripts\":1,\"bindings\":2,\"requiredBy\":[]"));
	const std::string a = t.place("Role\\\\A"), b = t.place("Role\\\\B"), sign = t.place("Sign"), lib = t.place("Lib"), user = t.place("User"), filled = t.place("Filled"), free = t.place("Free");
	CHECK(Tool::has(t.row("Lib"), "\"requiredBy\":[" + filled + "," + user + "]") || Tool::has(t.row("Lib"), "\"requiredBy\":[" + user + "," + filled + "]"));
	CHECK(last().green > 127 && last().blue > 127); // both, as two Mods for one body do

	// ---- One off ----
	size_t from;
	CHECK(t.pack(t.with("disable", b)));
	from = count();
	wait(20);
	check_bodies(from + 1, false, "B off");
	CHECK(last().green > 127 && last().blue < 128);
	t.read();
	CHECK(Tool::has(t.row("Role\\\\B"), "\"enabled\":false"));
	const double b_ticks = t.value("$\\\\b\\\\ticks"), b_drawn = t.value("$\\\\b\\\\drawn"), b_coat = t.value("$\\\\b\\\\coat"), a_ticks = t.value("$\\\\a\\\\ticks");
	CHECK(!Tool::has(t.list, "\"scope\":\"b\"") && Tool::has(t.list, "\"scope\":\"a\"") && !Tool::has(t.list, "\"source\":\"Mods\\\\Role\\\\B") && Tool::has(t.list, "\"source\":\"Mods\\\\Role\\\\A"));
	CHECK(!Tool::has(t.ask("hotkeys"), "\"scope\":\"b\""));
	down = VK_F8;
	wait(5);
	down = 0;
	wait(5);
	CHECK(t.value("$\\\\b\\\\coat") == b_coat && t.value("$\\\\a\\\\coat") == 1);
	CHECK(t.value("$\\\\b\\\\ticks") == b_ticks && t.value("$\\\\b\\\\drawn") == b_drawn && t.value("$\\\\a\\\\ticks") > a_ticks);

	// ---- One for the other, many times ----
	from = count();
	for (int i = 0; i < 24; ++i) {
		const bool to_b = !(i & 1);
		CHECK(t.pack(t.with("enable", (to_b ? b : a) + " disable " + (to_b ? a : b))));
		wait(i % 7 + 1); // also again before much was drawn
	}
	check_bodies(from, false, "one for the other");
	const auto shown = since(from);
	CHECK(std::any_of(shown.begin(), shown.end(), [](const Frame &f) { return f.blue > 127; }) && last().green > 127);

	// ---- Both off, and on again after a while ----
	down = VK_F7;
	wait(5);
	CHECK(t.value("$\\\\a\\\\held") == 1);
	CHECK(t.pack(t.with("disable", a)));
	from = count();
	wait(20);
	check_bodies(from + 1, true, "both off");
	CHECK(last().red > 127 && last().green < 128 && !last().left);
	CHECK(t.value("$\\\\a\\\\held") == 0); // let go although the key is still down
	const double out = t.value("$\\\\a\\\\out");
	wait(5);
	CHECK(t.value("$\\\\a\\\\out") == out && Tool::has(t.ask("key " + std::to_string(t.generation) + " 0"), "\"ok\":false"));
	down = 0;
	wait(3);
	from = count();
	CHECK(t.pack(t.with("enable", a)));
	wait(20);
	check_bodies(from, true, "on again");
	CHECK(last().green > 127 && last().red < 128 && last().left);
	CHECK(t.value("$\\\\a\\\\out") != out);

	// ---- Shaders ----
	constexpr uint32_t GAME = 0xff00ffff, MODDED = 0xffffff00;
	CHECK(last().sign == MODDED);
	const double runs = t.value("$\\\\sign\\\\runs"), after = Tool::number(t.list, "$\\\\sign\\\\after\",\"value\":");
	CHECK(runs > 10 && after == runs);
	CHECK(t.pack(t.with("disable", sign)));
	wait(3);
	const double stopped = t.value("$\\\\sign\\\\runs");
	from = count();
	wait(10);
	for (const auto &f : since(from))
		CHECK(f.sign == GAME);
	CHECK(t.value("$\\\\sign\\\\runs") == stopped && t.value("$\\\\sign\\\\after") == stopped);
	CHECK(t.pack(t.with("enable", sign)));
	wait(3);
	CHECK(last().sign == MODDED && t.value("$\\\\sign\\\\runs") > stopped);

	// ---- What others need ----
	const auto refused = t.ask("pack " + t.with("disable", lib));
	CHECK(Tool::has(refused, "\"ok\":false,\"error\":\"required\",\"requiredBy\":[{\"index\":") && Tool::has(refused, "\"path\":\"Mods\\\\User\",\"needs\":[" + lib + "],\"name\":") && Tool::has(refused, "\"path\":\"Mods\\\\Filled\""));
	CHECK(!Tool::has(refused, "Mods\\\\Free"));
	CHECK(t.pack(t.with("disable", lib + "," + user + "," + filled)));
	t.read();
	CHECK(Tool::has(t.row("Lib"), "\"enabled\":false") && Tool::has(t.row("Free"), "\"enabled\":true"));
	CHECK(t.pack(t.with("enable", lib + "," + user + "," + filled)));
	CHECK(t.pack(t.with("disable", lib + " force")));
	wait(5);
	const double counted = t.value("$\\\\lib\\\\count");
	wait(10);
	// Its [Present] rests, while what the other Mod calls still does its part:
	CHECK(t.value("$\\\\lib\\\\count") > counted && std::fmod(t.value("$\\\\lib\\\\count") - counted, .5) == 0 && t.value("$\\\\user\\\\seen") > counted);
	CHECK(t.pack(t.with("enable", lib)));

	// ---- Keys alone ----
	const double coat = t.value("$\\\\a\\\\coat");
	const auto tap = [](int key) { down = key; wait(4); down = 0; wait(4); };
	CHECK(t.pack("keys off " + std::to_string(t.generation) + " " + a));
	tap(VK_F8);
	CHECK(t.value("$\\\\a\\\\coat") == coat && Tool::has(t.list, "\"section\":\"keycoat\",\"type\":\"cycle\",\"keys\":[]"));
	t.read();
	CHECK(Tool::has(t.row("Role\\\\A"), "\"enabled\":true,\"keys\":false"));
	CHECK(t.pack("keys on " + std::to_string(t.generation) + " " + a));
	tap(VK_F8);
	CHECK(t.value("$\\\\a\\\\coat") == std::fmod(coat + 1, 3));
	// One folder inside of the Mod is silenced by its file, until somebody says otherwise for all of it:
	const std::string top = "\"section\":\"keytop\",\"type\":\"activate\",\"keys\":", sub = "\"section\":\"keysub\",\"type\":\"activate\",\"keys\":";
	t.read();
	CHECK(Tool::has(t.row("Free"), "\"keys\":true") && Tool::has(t.list, top + "[\"f9\"]") && Tool::has(t.list, sub + "[]"));
	tap(VK_F9);
	CHECK(t.value("free.ini\\\\top") == 1 && t.value("sub.ini\\\\sub") == 0);
	CHECK(t.pack("keys on " + std::to_string(t.generation) + " " + free));
	tap(VK_F9);
	CHECK(t.value("sub.ini\\\\sub") == 1 && Tool::has(t.list, sub + "[\"f9\"]"));

	// ---- Mistakes ----
	CHECK(Tool::has(t.ask("pack enable"), "malformed") && Tool::has(t.ask("pack " + t.with("enable", "1 disable 1")), "malformed") && Tool::has(t.ask("pack disable 0 1"), "stale") &&
		Tool::has(t.ask("pack " + t.with("disable", "77")), "not_found") && Tool::has(t.ask("pack " + t.with("disable", "1,x")), "malformed"));

	// ---- From the start, and without a tool ----
	CHECK(t.pack(t.with("disable", a + " enable " + b)));
	wait(3);
	CHECK(last().blue > 127 && last().green < 128);
	from = count();
	CHECK(Tool::has(t.ask("reload"), "\"ok\":true"));
	wait(20);
	t.read();
	CHECK(Tool::has(t.row("Role\\\\A"), "\"enabled\":false") && Tool::has(t.row("Role\\\\B"), "\"enabled\":true"));
	auto reloaded = since(from);
	CHECK(std::none_of(reloaded.begin(), reloaded.end(), [](const Frame &f) { return f.green > 127; }) && last().blue > 127 && last().sign == MODDED);
	write(root / "mira-packs.ini", "; by hand\n[packs]\noff = Mods\\Role\non = Mods\\Role\\A\noff = Mods\\Sign\n[keys]\noff = mods\\role\\a\\\n");
	from = count();
	CHECK(Tool::has(t.ask("settings packs"), "\"read\":[\"packs\"]"));
	wait(20);
	check_bodies(from, false, "by the file");
	t.read();
	CHECK(Tool::has(t.row("Role\\\\A"), "\"enabled\":true,\"keys\":false") && Tool::has(t.row("Role\\\\B"), "\"enabled\":false") && Tool::has(t.row("Sign"), "\"enabled\":false"));
	CHECK(last().green > 127 && last().blue < 128 && last().sign == GAME);
	from = count();
	CHECK(Tool::has(t.ask("reload"), "\"ok\":true"));
	wait(20);
	reloaded = since(from);
	CHECK(std::none_of(reloaded.begin(), reloaded.end(), [](const Frame &f) { return f.blue > 127; }) && last().green > 127 && last().sign == GAME);
	write(root / "mira-packs.ini", "[packs]\noff Mods\\Role\n");
	CHECK(Tool::has(t.ask("settings packs"), "\"failed\":[{\"file\":\"mira-packs.ini\",\"line\":2,\"problem\":\"expected on or off and a folder\"}]"));
	wait(5);
	CHECK(last().green > 127 && last().blue < 128);
	fs::remove(root / "mira-packs.ini");
	t.ask("settings packs");
	wait(10);
	CHECK(last().green > 127 && last().blue > 127 && last().sign == MODDED);

	// ---- Hidden meanwhile ----
	t.read();
	CHECK(t.pack(t.with("disable", b)));
	t.ask("mods hide");
	wait(3);
	CHECK(t.pack(t.with("enable", b + " disable " + a)) && Tool::has(t.ask("status"), "\"hidden\":true"));
	wait(3);
	CHECK(last().red > 127);
	t.ask("mods show");
	wait(10);
	CHECK(last().blue > 127 && last().green < 128);
}

// ---------------------------------------------------------------- the adapter

using GetDesc = HRESULT(STDMETHODCALLTYPE *)(IDXGIAdapter *, DXGI_ADAPTER_DESC *);
static GetDesc real_desc;
// The runtime leaves software devices alone, so this gives the adapter another vendor.
static HRESULT STDMETHODCALLTYPE some_vendor(IDXGIAdapter *adapter, DXGI_ADAPTER_DESC *desc)
{
	const HRESULT result = real_desc(adapter, desc);
	if (SUCCEEDED(result) && desc->VendorId == 0x1414)
		desc->VendorId = 0x10de;
	return result;
}
static SHORT WINAPI pressed(int key) { return key && key == down ? SHORT(0x8000) : SHORT(0); }

static void *replace(void **slot, void *with)
{
	DWORD old = 0;
	VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old);
	void *before = *slot;
	*slot = with;
	VirtualProtect(slot, sizeof(*slot), old, &old);
	return before;
}
static bool replace_import(HMODULE module, const char *name, void *with)
{
	auto *base = reinterpret_cast<BYTE *>(module);
	const auto &nt = *reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
	auto *entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; entry->Name; ++entry) {
		auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->OriginalFirstThunk);
		auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->FirstThunk);
		for (; names->u1.AddressOfData; ++names, ++slots)
			if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name, name)) {
				replace(reinterpret_cast<void **>(&slots->u1.Function), with);
				return true;
			}
	}
	return false;
}

static void render(const fs::path &root)
{
	constexpr UINT SIZE = 64;
	ComPtr<IDXGIFactory4> factory;
	ComPtr<IDXGIAdapter> adapter;
	HR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
	HR(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
	real_desc = reinterpret_cast<GetDesc>(replace(*reinterpret_cast<void ***>(adapter.Get()) + 8, some_vendor));
	const auto body_vs = compile(BODY, "v", "vs_5_0"), body_ps = compile(BODY, "p", "ps_5_0"), sign_vs = compile(SIGN, "v", "vs_5_0"), sign_ps = compile(SIGN, "p", "ps_5_0");
	write_mods(root, shader_hash(sign_vs.Get()));
	const HMODULE runtime = LoadLibraryW((root / "d3d11.dll").c_str());
	CHECK(runtime && replace_import(runtime, "GetAsyncKeyState", pressed));

	WNDCLASSW type{};
	type.lpfnWndProc = DefWindowProcW;
	type.hInstance = GetModuleHandleW(nullptr);
	type.lpszClassName = L"MiraPackSwitch";
	RegisterClassW(&type);
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc = {SIZE, SIZE, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM};
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 1;
	desc.OutputWindow = CreateWindowW(type.lpszClassName, L"", WS_POPUP, 0, 0, SIZE, SIZE, nullptr, nullptr, type.hInstance, nullptr);
	desc.Windowed = TRUE;
	ComPtr<IDXGISwapChain> swap;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	wchar_t system[MAX_PATH];
	GetSystemDirectoryW(system, MAX_PATH);
	const auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(LoadLibraryW((fs::path(system) / L"d3d11.dll").c_str()), "D3D11CreateDeviceAndSwapChain"));
	HR(create(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device, nullptr, &context));

	const auto buffer = [&](const D3D11_BUFFER_DESC &desc, const void *data) {
		const D3D11_SUBRESOURCE_DATA initial = {data};
		ComPtr<ID3D11Buffer> out;
		HR(device->CreateBuffer(&desc, data ? &initial : nullptr, &out));
		return out;
	};
	const uint16_t order[] = {0, 1, 2};
	const auto mesh = buffer(MESH_DESC, MESH), other = buffer(MESH_DESC, OTHER);
	const auto indices = buffer({sizeof(order), D3D11_USAGE_DEFAULT, D3D11_BIND_INDEX_BUFFER}, order);
	const auto bones = buffer({16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE}, nullptr);
	ComPtr<ID3D11VertexShader> vs[2];
	ComPtr<ID3D11PixelShader> ps[2];
	HR(device->CreateVertexShader(body_vs->GetBufferPointer(), body_vs->GetBufferSize(), nullptr, &vs[0]));
	HR(device->CreateVertexShader(sign_vs->GetBufferPointer(), sign_vs->GetBufferSize(), nullptr, &vs[1]));
	HR(device->CreatePixelShader(body_ps->GetBufferPointer(), body_ps->GetBufferSize(), nullptr, &ps[0]));
	HR(device->CreatePixelShader(sign_ps->GetBufferPointer(), sign_ps->GetBufferSize(), nullptr, &ps[1]));
	const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0};
	ComPtr<ID3D11InputLayout> layout;
	HR(device->CreateInputLayout(&element, 1, body_vs->GetBufferPointer(), body_vs->GetBufferSize(), &layout));
	ComPtr<ID3D11Texture2D> back, copy;
	ComPtr<ID3D11RenderTargetView> target;
	HR(swap->GetBuffer(0, IID_PPV_ARGS(&back)));
	HR(device->CreateRenderTargetView(back.Get(), nullptr, &target));
	const D3D11_TEXTURE2D_DESC staging{SIZE, SIZE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
	HR(device->CreateTexture2D(&staging, nullptr, &copy));
	const D3D11_RASTERIZER_DESC both_sides{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE};
	ComPtr<ID3D11RasterizerState> raster;
	HR(device->CreateRasterizerState(&both_sides, &raster));

	std::thread tool([&] { operate(root); stopping = true; });
	const auto until = GetTickCount64() + 150000;
	for (unsigned n = 0; !stopping; ++n) {
		const uint8_t shown = uint8_t(30 + n * 7 % 200);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		HR(context->Map(bones.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
		*static_cast<float *>(mapped.pData) = shown / 255.f;
		context->Unmap(bones.Get(), 0);

		const float clear[4] = {};
		context->ClearRenderTargetView(target.Get(), clear);
		context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
		context->RSSetState(raster.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->IASetInputLayout(layout.Get());
		context->IASetIndexBuffer(indices.Get(), DXGI_FORMAT_R16_UINT, 0);
		const UINT stride = 8, offset = 0;
		const D3D11_VIEWPORT whole{0, 0, float(SIZE), float(SIZE), 0, 1}, corner{float(SIZE) - 8, 0, 8, 8, 0, 1};
		context->RSSetViewports(1, &whole);
		context->IASetVertexBuffers(0, 1, mesh.GetAddressOf(), &stride, &offset);
		context->VSSetConstantBuffers(4, 1, bones.GetAddressOf());
		context->VSSetShader(vs[0].Get(), nullptr, 0);
		context->PSSetShader(ps[0].Get(), nullptr, 0);
		context->DrawIndexed(3, 0, 0);

		context->RSSetViewports(1, &corner);
		context->IASetVertexBuffers(0, 1, other.GetAddressOf(), &stride, &offset);
		context->VSSetShader(vs[1].Get(), nullptr, 0);
		context->PSSetShader(ps[1].Get(), nullptr, 0);
		context->DrawIndexed(3, 0, 0);

		Frame frame{};
		frame.bones = shown;
		context->CopyResource(copy.Get(), back.Get());
		HR(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped));
		const auto pixel = [&](UINT x, UINT y) { return reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch)[x]; };
		const uint32_t body = pixel(SIZE / 4, SIZE / 2);
		frame.red = uint8_t(body), frame.green = uint8_t(body >> 8), frame.blue = uint8_t(body >> 16), frame.alpha = uint8_t(body >> 24);
		frame.sign = pixel(SIZE - 7, 1);
		context->Unmap(copy.Get(), 0);
		ComPtr<ID3D11ShaderResourceView> paint;
		ComPtr<ID3D11Buffer> constants;
		context->PSGetShaderResources(60, 1, &paint);
		context->VSGetConstantBuffers(9, 1, &constants);
		frame.left = paint || constants;
		swap->Present(0, 0);
		{
			std::lock_guard hold(frames_lock);
			frames.push_back(frame);
		}
		for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
			DispatchMessageW(&message);
		if (GetTickCount64() > until) {
			printf("  FAIL the scenario did not end\n");
			++failures;
			stopping = true;
		}
		Sleep(1);
	}
	tool.join();
}

int wmain(int argc, wchar_t **argv)
{
	if (argc < 2)
		return 1;
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	const auto root = fs::path(exe).parent_path() / "pack-case";
	std::error_code error;
	fs::remove_all(root, error);
	fs::create_directories(root);
	fs::copy_file(argv[1], root / "d3d11.dll");
	const HDESK desktop = CreateDesktopW(L"MiraPackSwitch", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	if (!desktop || !SetThreadDesktop(desktop))
		return 1;
	render(root);
	printf(failures ? "pack_switch: %u checks failed\n" : "PASS pack switch, every one of %u frames looked at\n", failures ? failures.load() : unsigned(frames.size()));
	fflush(stdout);
	TerminateProcess(GetCurrentProcess(), failures ? 1 : 0);
	return 0;
}
