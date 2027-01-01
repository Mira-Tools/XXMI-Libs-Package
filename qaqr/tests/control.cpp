// The control channel without a game: requests and replies, the pipe with its
// access rights, and the frame thread's side with a stand-in for the scripts.
// The cases of the protocol follow EFMR, tests/control.cpp (MIT License,
// Copyright (c) 2026 QAQ-Revival).
// alone

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../DirectX11/Mira/Animation.cpp"
#include "../../DirectX11/Mira/ControlProtocol.cpp"
#include "../../DirectX11/Mira/ControlPipe.cpp"
#include "../../DirectX11/Mira/Control.cpp"
#include "../../DirectX11/Mira/MatchRules.cpp"
#include "../../DirectX11/Mira/MatchCommand.cpp"
#include "../../DirectX11/Mira/SettingsCommand.cpp"

#include <aclapi.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

using namespace Mira;
using namespace Mira::Control;

#define CHECK(x) do { if (!(x)) { printf("control line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {

bool has(std::string_view text, std::string_view part) { return text.find(part) != text.npos; }

int requests()
{
	const auto custom = [](std::string_view word) { return word == "motion"; };
	const auto error = [&](std::string_view text) { return parse(text, custom).error; };
	{
		const auto p = parse("xxmi/1 a-1.B_2 status");
		CHECK(p.error == Error::None && p.request.id == "a-1.B_2" && p.request.command == Command::Status);
	}
	CHECK(parse("xxmi/1 r reload\n").request.command == Command::Reload && error("xxmi/1 r reload\r\n") == Error::None);
	CHECK(parse("xxmi/1 l list").request.command == Command::List && parse("xxmi/1 h hotkeys").request.command == Command::Hotkeys);
	CHECK(parse("xxmi/1 m mods hide").request.alternate && !parse("xxmi/1 m mods show").request.alternate);
	{
		const auto k = parse("xxmi/1 k key 7 3"), b = parse("xxmi/1 k key 4294967295 0 back");
		CHECK(k.error == Error::None && k.request.command == Command::Key && k.request.generation == 7 && k.request.target == 3 && !k.request.alternate);
		CHECK(b.error == Error::None && b.request.generation == 4294967295u && b.request.alternate);
	}
	{
		const auto b = parse("xxmi/1 b button 2 1 5 secondary"), s = parse("xxmi/1 s slider 2 0 3 -0.25e1");
		CHECK(b.error == Error::None && b.request.target == 1 && b.request.control == 5 && b.request.alternate);
		CHECK(s.error == Error::None && s.request.command == Command::Slider && s.request.value == -2.5f && s.request.control == 3);
	}
	{
		const auto s = parse("xxmi/1 s set 4 0=1 7=-0.5 12=1e2"), f = parse("xxmi/1 f files 7 512"), p = parse("xxmi/1 p speed 3 2 1.5");
		CHECK(s.error == Error::None && s.request.generation == 4 && s.request.assignments.size() == 3);
		CHECK(s.request.assignments[1].variable == 7 && s.request.assignments[1].value == -.5f && s.request.assignments[2].value == 100);
		CHECK(f.request.generation == 7 && f.request.target == 512 && p.request.target == 2 && p.request.value == 1.5f);
		// As many as a request holds.
		std::string many = "xxmi/1 s set 4";
		for (int i = 0; i < 150; ++i)
			many += " " + std::to_string(i) + "=1";
		CHECK(parse(many).request.assignments.size() == 150);
	}
	{
		const auto c = parse("xxmi/1 c motion play 3 a b c d e f g", custom);
		CHECK(c.error == Error::None && c.request.command == Command::Custom && c.request.words.size() == 10 && command_name(c.request) == "motion");
		CHECK(parse("xxmi/1 c motion").error == Error::UnknownCommand);
	}
	for (const char *bad : {"", "xxmi/1", "xxmi/1 a", "xxmi/1  a status", "xxmi/1 a status ", "xxmi/1 a\tstatus", "xxmi/1 a sta\x80tus",
	     "xxmi/1 a status\n\n", "XXMI/1 a status", "efmr/1 a status", "xxmi/x a status", "xxmi/01 a status", "xxmi/ a status",
	     "xxmi/1 a mods", "xxmi/1 a mods toggle", "xxmi/1 a list 1", "xxmi/1 a key 1", "xxmi/1 a key 1 2 forward", "xxmi/1 a key 1 2 back back",
	     "xxmi/1 a key 01 2", "xxmi/1 a key -1 2", "xxmi/1 a key 4294967296 2", "xxmi/1 a key 1 2 3 4 5 6", "xxmi/1 a button 1 2",
	     "xxmi/1 a slider 1 2 3", "xxmi/1 a slider 1 2 3 nan", "xxmi/1 a slider 1 2 3 inf", "xxmi/1 a slider 1 2 3 1e40", "xxmi/1 a slider 1 2 3 0x10",
	     "xxmi/1 a slider 1 2 3 1 2", "xxmi/1 a b c d e f g h i", "xxmi/1 a set 1", "xxmi/1 a set 1 2", "xxmi/1 a set 1 2=", "xxmi/1 a set 1 =2",
	     "xxmi/1 a set 1 2=1 2=1", "xxmi/1 a set 1 2=nan", "xxmi/1 a set 1 02=1", "xxmi/1 a set 1 -2=1", "xxmi/1 a set 1 $x=1",
	     "xxmi/1 a files 7", "xxmi/1 a files 7 00", "xxmi/1 a files 7 0 1", "xxmi/1 a play 1", "xxmi/1 a speed 1 2", "xxmi/1 a speed 1 2 x"})
		if (error(bad) != Error::Malformed) {
			printf("control accepts: %s\n", bad);
			return 1;
		}
	CHECK(error(std::string_view("xxmi/1 a status\0", 16)) == Error::Malformed);
	// The identifier is kept whenever it is valid.
	CHECK(parse("xxmi/2 keep status").error == Error::Version && parse("xxmi/2 keep status").request.id == "keep");
	CHECK(parse("xxmi/1 keep jump").error == Error::UnknownCommand && parse("xxmi/1 keep jump").request.id == "keep");
	CHECK(parse("xxmi/1 keep key x 1").request.id == "keep");
	const std::string longest(MaxId, 'i');
	CHECK(error("xxmi/1 " + longest + " status") == Error::None && error("xxmi/1 " + longest + "i status") == Error::Malformed);
	CHECK(error("xxmi/1 a* status") == Error::Malformed && parse("xxmi/1 a* status").request.id.empty());
	CHECK(error("xxmi/1 a list" + std::string(MaxRequest, ' ')) == Error::TooLong);
	CHECK(error("xxmi/1 a slider 1 2 3 1" + std::string(32, '0')) == Error::Malformed);

	Status status{true};
	status.generation = 4;
	const auto gate = [&](std::string_view text) { return admit(parse(text).request, status); };
	CHECK(gate("xxmi/1 a key 4 0") == Error::None && gate("xxmi/1 a set 3 0=1") == Error::Stale && gate("xxmi/1 a files 3 0") == Error::Stale);
	status.hidden = true;
	for (const char *text : {"key 4 0", "set 4 0=1", "play 4 0", "stop 4 0", "button 4 0 0", "slider 4 0 0 1"})
		CHECK(gate("xxmi/1 a " + std::string(text)) == Error::ModsHidden);
	for (const char *text : {"hotkeys", "list", "reload", "mods show", "files 4 0"})
		CHECK(gate("xxmi/1 a " + std::string(text)) == Error::None);
	status.ready = false;
	CHECK(gate("xxmi/1 a list") == Error::NotReady);
	return 0;
}

int replies()
{
	CHECK(error_reply("a", Error::Stale) == R"({"protocol":1,"id":"a","ok":false,"error":"stale"})");
	CHECK(error_reply({}, Error::TooLong) == R"({"protocol":1,"id":"","ok":false,"error":"too_long"})");
	CHECK(done_reply("x") == R"({"protocol":1,"id":"x","ok":true})");
	CHECK(mods_reply("m", true, false) == R"({"protocol":1,"id":"m","ok":true,"hidden":true,"changed":false})");
	const std::string features[]{"set", "animation"};
	CHECK(status_reply("s", "1.4.6.1", {true, false, true, false, 9, 12, 2}, features) ==
		R"({"protocol":1,"id":"s","ok":true,"version":"1.4.6.1","ready":true,"generation":9,"hidden":false,"menuOnly":true,"reloading":false,)"
		R"("scripts":12,"nativeEntries":0,"fallbackPacks":0,"failures":2,"features":["set","animation"]})");
	const Reload done{true, {}, 3, 10, 4, 12.34};
	CHECK(reload_reply("r", done) == R"({"protocol":1,"id":"r","ok":true,"generation":3,"scripts":10,"nativeEntries":0,)"
		R"("fallbackPacks":0,"shaderConflicts":0,"failures":4,"unprovided":0,"ms":12.3})");
	CHECK(settled_line("r1,r2", done) == "Reload settled request=r1,r2 ok=1 generation=3 scripts=10 failures=4 ms=12.3");
	const Reload failed{false, "loading", 5};
	CHECK(reload_reply("r", failed) == R"({"protocol":1,"id":"r","ok":false,"error":"reload_failed","reason":"loading","generation":5})");
	CHECK(settled_line("", failed) == "Reload settled request= ok=0 reason=loading generation=5");

	Snapshot snapshot;
	auto &key = snapshot.keys.emplace_back();
	key.scope = "a\"b\\c\x01\xff\xe4\xb8\xad";
	key.type = "cycle";
	key.keys = {"f8"};
	key.steps = 3;
	key.variables = {{4, "$x", 1.5f}, {5, "$y", NAN}};
	auto list = list_reply("l", 6, snapshot);
	const std::string scope = R"("scope":"a\"b\\c\u0001\ufffd)" "\xe4\xb8\xad" R"(")";
	CHECK(has(list, scope) && list.starts_with(R"({"protocol":1,"id":"l","ok":true,"generation":6,"keys":[{"index":0,)") && list.ends_with(R"("menus":[]})"));
	CHECK(has(list, R"("keys":["f8"],"back":[],"steps":3,"current":null,"on":false,)"
		R"("variables":[{"index":4,"name":"$x","value":1.5},{"index":5,"name":"$y","value":null}])") && !has(list, "truncated") && !has(list, "animations"));
	snapshot.animations = {{"Mods\\a.ini", "a.ini", "", true, true, 1.5f}, {"Mods\\b.ini", "Pulse", "g", true, false, 1, true, false, true}};
	auto &menu = snapshot.menus.emplace_back();
	menu.section = "menumain";
	auto &slider = menu.controls.emplace_back();
	slider.id = 2; slider.slider = true; slider.variable = "$t"; slider.value = .5f; slider.min = .25f; slider.max = .75f;
	auto &button = menu.controls.emplace_back();
	button.id = 1; button.page = 1; button.image = "resourceicon"; button.enabled = true;
	button.primary = Action{{{Write::Cycle, "$o", 3, 1}}, std::nullopt, false, true};
	list = list_reply("l", 6, snapshot);
	CHECK(has(list, R"("animations":[{"index":0,"source":"Mods\\a.ini","name":"a.ini","group":"","active":true,"paused":true,"speed":1.5},)"
		R"({"index":1,"source":"Mods\\b.ini","name":"Pulse","group":"g","active":true,"paused":false,"speed":1,"driven":true,"stopped":false,"finished":true}])"));
	CHECK(has(list, R"({"id":2,"kind":"slider","page":null,"image":null,"enabled":false,"variable":"$t","value":0.5,"min":0.25,"max":0.75})"));
	CHECK(has(list, R"({"id":1,"kind":"button","page":1,"image":"resourceicon","enabled":true,)"
		R"("primary":{"writes":[{"variable":"$o","kind":"cycle","operand":3,"value":1}],"page":null,"close":false,"run":true},"secondary":null})"));

	// A reply exactly at the limit stays unchanged. Past it whole entries go,
	// and a large one does not keep a later usable control out.
	snapshot.keys[0].section.assign(MaxReply - list.size(), 'x');
	CHECK(list_reply("l", 6, snapshot).size() == MaxReply);
	snapshot.menus[0].active = true;
	snapshot.keys[0].section.clear();
	snapshot.keys[0].keys.assign(70000, std::string(20, 'k'));
	snapshot.keys.push_back(key);
	snapshot.keys[1].keys = {"f9"};
	const auto partial = list_reply("l", 6, snapshot);
	CHECK(partial.size() <= MaxReply && partial.ends_with("]}]}") && has(partial, R"("truncated":true,"totalKeys":2,"totalMenus":1,"totalControls":2)"));
	CHECK(has(partial, R"("keys":[{"index":1,)") && has(partial, R"("controls":[{"id":1,"kind":"button")") && !has(partial, R"("index":0,"scope":"a)"));

	Hotkeys keys;
	keys.menuOnly = true;
	keys.files = {"Mods\\a.ini"};
	auto &hot = keys.keys.emplace_back();
	hot.scope = "mods\\a.ini"; hot.section = "keya"; hot.type = "toggle"; hot.keys = {"ctrl f7"}; hot.steps = 1; hot.file = 0;
	keys.keys.emplace_back().type = "hold";
	auto &panel = keys.menus.emplace_back();
	panel.bindings = {{"toggle", {"f1"}, {}, {}, true}, {"shortcut", {"f2"}, 0u, {}, true}, {"move", {"a"}, {}, std::pair(-1.f, 2.f), false}};
	keys.shortcuts = {{"framework:mods_key", "f7", 0u}, {"framework:reload", "f10"}, {"x:y", "", {}, {}, "framework:reload"}, {"x:z", "f1", 0u, 2u}};
	const auto hotkeys = hotkeys_reply("h", 7, false, keys);
	CHECK(has(hotkeys, R"("generation":7,"hidden":false,"menuOnly":true,"menu":false,"hunting":false,"files":["Mods\\a.ini"],"keys":[{"index":0,"scope":"mods\\a.ini",)"));
	CHECK(has(hotkeys, R"("on":false,"file":0},{"index":1,)") && has(hotkeys, R"("on":false,"file":null}],"menus":[)"));
	CHECK(has(hotkeys, R"({"event":"shortcut","chords":["f2"],"page":0,"enabled":true},{"event":"move","chords":["a"],"dx":-1,"dy":2,"enabled":false})"));
	CHECK(has(hotkeys, R"({"id":"framework:mods_key","key":"f7","disabledBy":{"key":0}},{"id":"framework:reload","key":"f10","disabledBy":null},)"
		R"({"id":"x:y","key":"off","disabledBy":{"row":"framework:reload"}},{"id":"x:z","key":"f1","disabledBy":{"menu":0,"binding":2}}])"));
	CHECK(has(hotkeys_reply("h", 7, true, keys), R"("chords":["f1"],"enabled":false)"));
	keys.keys[0].keys = snapshot.keys[0].keys;
	CHECK(hotkeys_reply("h", 7, false, keys) == error_reply("h", Error::TooLarge));
	return 0;
}

int pages()
{
	CHECK(files_reply("f", 7, 0, {}) == R"({"protocol":1,"id":"f","ok":true,"generation":7,"files":[],"next":null})");
	std::vector<std::string> paths(512, "Mods\\sample.ini");
	paths.push_back("Mods\\tail.ini");
	auto first = files_reply("f", 7, 0, paths);
	CHECK(first.ends_with(R"(],"next":512})") && !has(first, "tail"));
	CHECK(files_reply("f", 7, 512, paths) == R"({"protocol":1,"id":"f","ok":true,"generation":7,"files":["Mods\\tail.ini"],"next":null})");
	CHECK(files_reply("f", 7, 513, paths) == error_reply("f", Error::Range) && files_reply("f", 7, UINT32_MAX, paths) == error_reply("f", Error::Range));
	// Bytes count after JSON escaping. The second path is sent whole later.
	paths.assign(2, std::string(300000, '\\'));
	first = files_reply("f", 7, 0, paths);
	CHECK(first.size() <= MaxReply && first.ends_with(R"("],"next":1})") && files_reply("f", 7, 1, paths).ends_with(R"("],"next":null})"));
	paths[0].append(300000, '\\');
	CHECK(files_reply("f", 7, 0, paths) == error_reply("f", Error::TooLarge));
	return 0;
}

// ---- The pipe ----

std::wstring name(const wchar_t *what) { return L"\\\\.\\pipe\\XXMI.Test." + std::to_wstring(GetCurrentProcessId()) + L"." + what; }

struct Client {
	HANDLE pipe = INVALID_HANDLE_VALUE;
	explicit Client(const std::wstring &path, DWORD patience = 2000)
	{
		for (const auto until = GetTickCount64() + patience;;) {
			pipe = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
			if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() > until)
				break;
			Sleep(1);
		}
		DWORD mode = PIPE_READMODE_MESSAGE;
		if (pipe != INVALID_HANDLE_VALUE)
			SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
	}
	Client(const Client &) = delete;
	~Client() { if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe); }
	bool send(std::string_view text) const
	{
		DWORD bytes = 0;
		return WriteFile(pipe, text.data(), DWORD(text.size()), &bytes, nullptr) && bytes == text.size();
	}
	std::string receive() const
	{
		std::string out;
		char buffer[4096];
		DWORD bytes = 0;
		for (;;) {
			const BOOL done = ReadFile(pipe, buffer, sizeof(buffer), &bytes, nullptr);
			if (!done && GetLastError() != ERROR_MORE_DATA)
				return "closed";
			out.append(buffer, bytes);
			if (done)
				return out;
		}
	}
	std::string ask(std::string_view text) const { return send(text) ? receive() : "closed"; }
};

int access()
{
	const auto text = Server::access();
	CHECK(text.starts_with(L"D:P(A;;GA;;;SY)(A;;GA;;;S-1-5-") && text.find(L"S:(ML;;NWNR;;;") != text.npos);
	CHECK(Server::default_name() == L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId()));
	Server server, second;
	CHECK(!server.start(name(L"access"), "1"));
	// The name is taken, and the pipe itself refuses a lower level and others.
	const DWORD taken = second.start(name(L"access"), "1");
	CHECK((taken == ERROR_ACCESS_DENIED || taken == ERROR_PIPE_BUSY) && !second.running() && server.start(name(L"other"), "1") == ERROR_ALREADY_INITIALIZED);
	Client client(name(L"access"));
	CHECK(client.pipe != INVALID_HANDLE_VALUE);
	PSECURITY_DESCRIPTOR descriptor{};
	CHECK(!GetSecurityInfo(client.pipe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &descriptor));
	wchar_t *read{};
	ConvertSecurityDescriptorToStringSecurityDescriptorW(descriptor, SDDL_REVISION_1, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, &read, nullptr);
	const std::wstring live = read ? read : L"";
	LocalFree(read);
	LocalFree(descriptor);
	const auto entries = [](std::wstring_view s) { return std::count(s.begin(), s.end(), L'('); };
	CHECK(live.starts_with(L"D:P(A;;") && live.find(L"NWNR") != live.npos && entries(live) == entries(text));
	ULONG pid = 0;
	CHECK(GetNamedPipeServerProcessId(client.pipe, &pid) && pid == GetCurrentProcessId());
	return 0;
}

int pipe()
{
	Server server;
	Timeouts fast{300, 200, 400, 300};
	CHECK(!server.start(name(L"pipe"), "7.8", [](std::string_view word) { return word == "slow" ? DWORD(100) : DWORD(0); }, fast));
	CHECK(!server.waiting());
	{
		// status answers without a frame, everything else is refused.
		Client c(name(L"pipe"));
		CHECK(has(c.ask("xxmi/1 a status"), R"("version":"7.8","ready":false)") && has(c.ask("xxmi/1 b list"), R"("id":"b","ok":false,"error":"not_ready")"));
		CHECK(has(c.ask(std::string(3000, 'x')), R"("id":"","ok":false,"error":"too_long")") && has(c.ask("xxmi/1 c jump"), "unknown_command"));
		CHECK(has(c.ask("xxmi/1 d status\n"), R"("id":"d","ok":true)")); // still in step after an oversized message
		Client busy(name(L"pipe"), 0);
		CHECK(busy.pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY);
	}
	Status status{true, false, false, false, 3, 5, 1};
	server.publish(status);
	server.set_features({"set"});
	std::atomic<bool> stop = false, answers = true;
	int served = 0;
	std::thread frames([&] {
		for (; !stop; Sleep(1)) {
			if (!server.waiting() || !answers)
				continue;
			for (const auto &exchange : server.take())
				if (server.begin(*exchange)) {
					++served;
					server.complete(*exchange, exchange->request.command == Command::List ? std::string(MaxReply, 'x') : done_reply(exchange->request.id));
				}
		}
	});
	int bad = 0;
	const auto expect = [&](bool good) { bad += !good; };
	{
		Client c(name(L"pipe"));
		expect(has(c.ask("xxmi/1 a status"), R"("ready":true,"generation":3)") && has(c.ask("xxmi/1 a status"), R"("features":["set"])"));
		for (int i = 0; i < 50; ++i)
			expect(c.ask("xxmi/1 k key 3 0") == done_reply("k"));
		expect(c.ask("xxmi/1 l list").size() == MaxReply);
		// Nobody answers: the request is withdrawn and never runs.
		answers = false;
		const auto start = GetTickCount64();
		expect(c.ask("xxmi/1 t key 3 0") == error_reply("t", Error::Timeout) && GetTickCount64() - start >= 180);
		expect(c.ask("xxmi/1 s slow 1") == error_reply("s", Error::Timeout) && !server.waiting());
		answers = true;
		Sleep(500); // idle for longer than allowed
		expect(c.ask("xxmi/1 a status") == "closed");
	}
	for (int i = 0; i < 100; ++i) { // clients that come and go, some at once
		Client c(name(L"pipe"));
		if (i % 3 == 0)
			continue;
		expect(has(c.ask("xxmi/1 a status"), R"("ok":true)"));
	}
	expect(served == 51);
	{
		// Stopping ends a request under way.
		Client c(name(L"pipe"));
		expect(has(c.ask("xxmi/1 a status"), R"("ok":true)"));
		answers = false;
		std::thread stopper([&] { Sleep(50); server.stop(); });
		const auto reply = c.ask("xxmi/1 z key 3 0");
		expect(reply == error_reply("z", Error::Closing) || reply == "closed");
		stopper.join();
	}
	stop = true;
	frames.join();
	CHECK(!bad && !server.running());
	// The name is free again.
	CHECK(!server.start(name(L"pipe"), "7.9") && has(Client(name(L"pipe")).ask("xxmi/1 a status"), "7.9"));
	return 0;
}

// ---- The frame thread's side ----

struct Scripts final : ScriptEngine {
	Status now{true, false, false, false, 1, 2, 0};
	Animations tracks;
	std::vector<std::string> paths{"Mods\\a.ini"}, lines;
	float values[3]{};
	int pressed = 0, reloads = 0, slow = 0; // frames until the keys are together
	bool throws = false;

	Status status() override { return now; }
	std::shared_ptr<Snapshot> describe(const Share &) override
	{
		if (throws)
			throw 1;
		if (slow && slow--)
			return nullptr;
		auto made = std::make_shared<Snapshot>();
		auto &key = made->keys.emplace_back();
		key.type = "toggle";
		for (uint32_t i = 0; i < 3; ++i)
			key.variables.push_back({i, "$v" + std::to_string(i), values[i]});
		return made;
	}
	std::shared_ptr<Hotkeys> hotkeys(const Share &) override
	{
		if (slow && slow--)
			return nullptr;
		auto made = std::make_shared<Hotkeys>();
		made->shortcuts.push_back({"framework:reload", "f10"});
		return made;
	}
	const std::vector<std::string> &files() override { return paths; }
	Error press(uint32_t key, bool back) override
	{
		if (key)
			return Error::NotFound;
		if (back)
			return Error::Unsupported;
		++pressed;
		return Error::None;
	}
	Error assign(std::span<const Assignment> list) override
	{
		for (const auto &next : list)
			if (next.variable >= 3)
				return Error::NotFound;
		for (const auto &next : list)
			values[next.variable] = next.value;
		return Error::None;
	}
	Animations &animations() override { return tracks; }
	bool hide(bool hidden) override { return std::exchange(now.hidden, hidden) != hidden; }
	void reload() override { ++reloads; now.reloading = true; }
	void log(const std::string &line) override { lines.push_back(line); }
};

struct Menus final : MenuSource {
	bool busy = true;
	bool enabled() const override { return true; }
	void list(std::vector<MenuItem> &out) override { out.emplace_back().section = "menutest"; }
	void bindings(std::vector<HotMenu> &out) override { out.emplace_back().section = "menutest"; }
	std::optional<Error> press(uint32_t menu, uint32_t control, bool) override
	{
		if (std::exchange(busy, false))
			return std::nullopt; // one action per frame
		return menu || control != 1 ? Error::NotFound : Error::None;
	}
	std::optional<Error> slide(uint32_t, uint32_t, float value) override { return value > 1 ? Error::Range : Error::None; }
};

int service()
{
	int frames_until_done = 3;
	CHECK(add_command("motion", [&](const Call &call) -> std::optional<std::string> {
		if (!call.args.empty() && call.args[0] == "throw")
			throw 1;
		if (!call.args.empty() && call.args[0] == "never")
			return std::nullopt;
		if (call.again != (frames_until_done < 3))
			return error_reply(call.id, Error::Failed);
		if (--frames_until_done)
			return std::nullopt;
		return reply_head(call.id, true).field("words", call.args.size()).field("generation", call.generation).close('}').take();
	}, 150));
	const auto nothing = [](const Call &) { return std::optional<std::string>(); };
	CHECK(!add_command("motion", nothing) && !add_command("status", nothing) && !add_command("two words", nothing) && !add_command("", nothing) &&
		!add_command("empty", {}) && !add_command("set", nothing));
	add_feature("motion");
	add_feature("motion");

	Scripts scripts;
	scripts.tracks.script_clock("Mods\\a.ini", "a.ini");
	scripts.tracks.finish(nullptr);
	Service channel;
	CHECK(!channel.start(scripts, "1.0", name(L"service")) && scripts.lines.back().starts_with("Control pipe XXMI.Control."));
	std::string reply;
	// Runs frames until the reply arrives.
	const auto ask = [&](const std::string &text, int settle = 0) {
		std::atomic<bool> done = false;
		std::thread client([&] {
			Client c(name(L"service"));
			reply = c.ask("xxmi/1 q " + text);
			done = true;
		});
		for (int frame = 1; !done; ++frame) {
			channel.begin(scripts);
			if (channel.acting())
				channel.act(scripts);
			if (settle && scripts.now.reloading && frame > settle) {
				scripts.now.reloading = false;
				++scripts.now.generation;
				channel.settled(scripts, {true, {}, scripts.now.generation, 2, 0, 5});
			}
			Sleep(1);
		}
		client.join();
		return reply;
	};
	const auto fails = [&](const std::string &text, Error error) { return ask(text) == error_reply("q", error); };
	channel.begin(scripts);
	CHECK(has(ask("status"), R"("ready":true,"generation":1)") && has(reply, R"("features":["motion"])"));
	CHECK(has(ask("list"), R"("animations":[{"index":0,"source":"Mods\\a.ini","name":"a.ini")") && has(reply, R"("menus":[])"));
	CHECK(ask("key 1 0") == done_reply("q") && scripts.pressed == 1 && fails("key 1 5", Error::NotFound) && fails("key 1 0 back", Error::Unsupported));
	CHECK(scripts.lines.back() == "Control key request=q result=unsupported");
	// All of the values or none.
	CHECK(ask("set 1 0=2 2=-1.5") == done_reply("q") && scripts.values[0] == 2 && scripts.values[2] == -1.5f);
	CHECK(fails("set 1 0=9 7=1", Error::NotFound) && scripts.values[0] == 2 && fails("set 2 0=9", Error::Stale));
	CHECK(ask("pause 1 0") == done_reply("q") && scripts.tracks.tracks()[0].paused && fails("speed 1 0 5", Error::Range) && fails("play 1 9", Error::NotFound));
	CHECK(fails("stop 1 0", Error::Unsupported) && has(ask("files 1 0"), R"("files":["Mods\\a.ini"],"next":null)") && has(ask("hotkeys"), R"("menu":false)"));
	// Without menus nothing is within range.
	CHECK(fails("button 1 0 1", Error::Range) && fails("slider 1 0 1 0.5", Error::Range));
	Menus menus;
	set_menus(&menus);
	CHECK(ask("button 1 0 1") == done_reply("q") && !menus.busy && fails("button 1 0 2", Error::NotFound) && fails("slider 1 0 1 2", Error::Range));
	add_shortcuts([](std::vector<Shortcut> &out) { out.push_back({"camera:toggle", "f9"}); });
	CHECK(has(ask("list"), R"("section":"menutest")") && has(ask("hotkeys"), R"("menu":true)") && has(reply, R"({"id":"camera:toggle","key":"f9","disabledBy":null}])"));
	set_menus(nullptr);
	CHECK(ask("mods hide") == mods_reply("q", true, true) && ask("mods hide") == mods_reply("q", true, false) && fails("key 1 0", Error::ModsHidden));
	CHECK(ask("mods show") == mods_reply("q", false, true));
	CHECK(has(ask("reload", 5), R"("ok":true,"generation":2)") && scripts.reloads == 1 && fails("key 1 0", Error::Stale));
	CHECK(has(scripts.lines[scripts.lines.size() - 2], "Reload settled request=q ok=1 generation=2"));
	// Other modules' commands, over several frames or not at all.
	CHECK(has(ask("motion a b"), R"("ok":true,"words":2,"generation":2)") && !frames_until_done);
	CHECK(fails("motion throw", Error::Failed) && fails("motion never", Error::Timeout));
	scripts.slow = 3;
	CHECK(has(ask("list"), "$v2") && !scripts.slow);
	scripts.slow = 3;
	CHECK(has(ask("hotkeys"), "framework:reload") && !scripts.slow);
	scripts.throws = true;
	CHECK(fails("list", Error::Failed));
	channel.stop();
	CHECK(!channel.running() && Client(name(L"service"), 0).pipe == INVALID_HANDLE_VALUE);
	return 0;
}

// The `matches` command, with made-up counts.
struct Counted : Match::Source {
	std::vector<Match::ScriptMatches> rows;
	std::vector<Match::SectionMatches> lines;
	Match::Overview all{5000, true, nullptr, {2, 3}};
	Match::Overview overview() override { return all; }
	int frames = 0, begun = 0; // until everything is counted, and how often that began
	std::optional<std::string> path(uint32_t script) override { return script < rows.size() ? std::optional(rows[script].path) : std::nullopt; }
	void begin() override { ++begun; }
	Scripts scripts() override { return frames && frames-- ? nullptr : std::make_shared<std::vector<Match::ScriptMatches>>(rows); }
	uint32_t forget() override { return uint32_t(rows.size() + forgotten++); }
	uint32_t forgotten = 0;
	Sections sections(uint32_t script) override
	{
		return frames && frames-- ? nullptr : std::make_shared<std::vector<Match::SectionMatches>>(script ? std::vector<Match::SectionMatches>() : lines);
	}
};

int matches()
{
	Counted source;
	const auto ask = [&](std::vector<std::string> args) { return Match::matches_reply({"m", args, 7, false, false}, source).value().take(); };
	const auto fails = [&](std::vector<std::string> args, Error error) { return ask(std::move(args)) == error_reply("m", error); };
	const std::string none = R"({"protocol":1,"id":"m","ok":true,"generation":7,"frame":5000,"remap":true,"disabled":null,"meshes":0,"meshHits":0,"remapped":0,"suspected":0,)"
		R"("textures":0,"textureHits":0,"bones":{"agree":2,"compared":3,"usable":true},"scripts":[],"next":null})";
	CHECK(ask({}) == none && ask({"7", "0"}) == none && fails({"7", "1"}, Error::Range) && fails({"7", "0", "0"}, Error::NotFound));
	for (const auto &args : std::vector<std::vector<std::string>>{{"7"}, {"7", "-1"}, {"7", "x", "0"}, {"07", "0"}, {"7", "0", "0", "0"}})
		CHECK(fails(args, Error::Malformed));
	CHECK(ask({"forget"}) == R"({"protocol":1,"id":"m","ok":true,"generation":7,"undone":0})" && source.forgotten == 1);
	CHECK(fails({"forget", "0"}, Error::Malformed) && fails({"forgets"}, Error::Malformed) && source.forgotten == 1);
	CHECK(fails({"6", "0"}, Error::Stale) && fails({"8", "9", "9"}, Error::Stale));

	source.rows = {{"Mods\\a.ini", 8, 3, 0, 5, 2, 1, Match::Doubt::BonesUnusable}, {"", 1, 1, 1, 0, 0, 0}};
	source.lines = {{"textureoverridecomponent0", 0x1a2b3c4d, 0x5e6f7a8b, true, Match::Doubt::None, 12, 4000}, {"textureoverrideface", 0xab, 0, false, Match::Doubt::None, 0, 0},
		{"textureoverridecomponent1", 0x1a2b3c4d, 0, true, Match::Doubt::Ambiguous, 0, 0}};
	source.all = {5000, false, "watch", {0, 3}};
	CHECK(ask({}) == R"({"protocol":1,"id":"m","ok":true,"generation":7,"frame":5000,"remap":false,"disabled":"watch","meshes":9,"meshHits":4,"remapped":1,"suspected":5,)"
		R"("textures":2,"textureHits":1,"bones":{"agree":0,"compared":3,"usable":false},"scripts":[)"
		R"({"index":0,"path":"Mods\\a.ini","meshes":8,"meshHits":3,"remapped":0,"suspected":5,"textures":2,"textureHits":1,"doubt":"bones_unusable"},)"
		R"({"index":1,"path":null,"meshes":1,"meshHits":1,"remapped":1,"suspected":0,"textures":0,"textureHits":0,"doubt":null}],"next":null})");
	CHECK(has(ask({"7", "1"}), R"("meshes":9,)") && has(ask({"7", "1"}), R"("scripts":[{"index":1,)"));
	CHECK(ask({"7", "0", "0"}) == R"({"protocol":1,"id":"m","ok":true,"generation":7,"frame":5000,"script":0,"path":"Mods\\a.ini","sections":[)"
		R"({"section":"textureoverridecomponent0","type":"mesh","hash":"1a2b3c4d","current":"5e6f7a8b","doubt":null,"first":12,"last":4000},)"
		R"({"section":"textureoverrideface","type":"texture","hash":"000000ab","current":"000000ab","doubt":null,"first":null,"last":null},)"
		R"({"section":"textureoverridecomponent1","type":"mesh","hash":"1a2b3c4d","current":"1a2b3c4d","doubt":"ambiguous","first":null,"last":null}],"next":null})");
	CHECK(has(ask({"7", "1", "0"}), R"("script":1,"path":null,"sections":[],"next":null})") && fails({"7", "0", "3"}, Error::Range) && fails({"7", "2", "0"}, Error::NotFound));

	// One that takes several frames starts once, and is not answered before it is done.
	for (const auto &args : std::vector<std::vector<std::string>>{{}, {"7", "0", "0"}}) {
		const auto at_once = ask(args);
		source.frames = 2;
		source.begun = 0;
		CHECK(!Match::matches_reply({"m", args, 7, false, false}, source) && !Match::matches_reply({"m", args, 7, false, true}, source));
		CHECK(Match::matches_reply({"m", args, 7, false, true}, source).value().take() == at_once && source.begun == 1);
	}

	// Every page fits, and together they have everything once.
	source.rows.assign(1300, {std::string(900, 'p'), 1, 0, 0, 0, 0, 0});
	source.lines.assign(1300, {std::string(5000, 's'), 1, 0, true});
	for (const bool one : {false, true}) {
		size_t rows = 0, pages = 0;
		for (std::string at = "0"; !at.empty(); ++pages) {
			const auto text = one ? ask({"7", "0", at}) : ask({"7", at});
			CHECK(text.size() <= MaxReply && has(text, "\"ok\":true") && pages < 20);
			for (size_t i = text.find(one ? "{\"section\"" : "{\"index\""); i != text.npos; i = text.find(one ? "{\"section\"" : "{\"index\"", i + 1))
				++rows;
			const auto next = text.substr(text.rfind("\"next\":") + 7);
			at = next == "null}" ? "" : next.substr(0, next.size() - 1);
		}
		CHECK(rows == 1300 && pages == (one ? 7 : 3));
	}
	source.lines.assign(1, {std::string(MaxReply, 's'), 1, 0, true});
	CHECK(fails({"7", "0", "0"}, Error::TooLarge));
	return 0;
}

// The `settings` command, with modules that only count.
fs::path settings_folder;
int reads[3];
std::string settings_error;
bool settings_idle = false;
void save(const char *name, std::string_view text) { std::ofstream(settings_folder / name, std::ios::binary) << text; }

int settings()
{
	settings_folder = fs::temp_directory_path() / (L"mira-settings-" + std::to_wstring(GetCurrentProcessId()));
	fs::create_directories(settings_folder / "set");
	CHECK(SettingsFiles::Add("video", [] { return settings_idle ? std::vector<fs::path>() : std::vector{settings_folder / "mira-video.ini"}; },
		[] { ++reads[0]; SettingsFiles::Begin("video"); }));
	CHECK(SettingsFiles::Add("camera", [] { return std::vector{settings_folder / "mira-camera.ini", settings_folder / "set"}; }, [] {
		++reads[1];
		auto &outcome = SettingsFiles::Begin("camera");
		if (!settings_error.empty())
			outcome.refuse("mira-camera.ini", settings_error);
	}));
	CHECK(SettingsFiles::Add("display", [] { return std::vector{settings_folder / "mira-display.ini"}; }, [] { ++reads[2]; SettingsFiles::Begin("display").reload = true; }));
	CHECK(!SettingsFiles::Add("camera", nullptr, nullptr));

	static std::vector<std::string> lines;
	lines.clear();
	const auto ask = [&](std::vector<std::string> args = {}) { return settings_reply({"s", args, 1, false, false}, [](const std::string &line) { lines.push_back(line); }); };
	const auto says = [](const char *rest) { return std::string(R"({"protocol":1,"id":"s","ok":true,)") + rest + "}"; };
	CHECK(ask({"camera", "now"}) == error_reply("s", Error::NotFound) && !reads[1]);
	// Nobody has read anything yet, files or not:
	CHECK(ask() == says(R"("read":["camera","display","video"],"unchanged":[],"failed":[],"reload":true)"));
	CHECK(lines.size() == 1 && lines[0] == "Control settings request=s read=camera,display,video failed= reload=1");
	CHECK(ask() == says(R"("read":[],"unchanged":["camera","display","video"],"failed":[],"reload":true)") && lines.size() == 1);
	CHECK(reads[0] == 1 && reads[1] == 1 && reads[2] == 1);

	// A mistake is told again until the file changes, but not read again:
	settings_error = "line 3: fov does not take x";
	save("mira-camera.ini", "1");
	const auto wrong = says(R"("read":[],"unchanged":["display","video"],"failed":[{"file":"mira-camera.ini","line":3,"problem":"fov does not take x"}],"reload":true)");
	CHECK(ask() == wrong && ask() == wrong && reads[1] == 2 && lines.size() == 2 && lines[1] == "Control settings request=s read= failed=mira-camera.ini reload=1");
	settings_error = "no [camera] section";
	save("mira-camera.ini", "12");
	CHECK(has(ask(), R"("failed":[{"file":"mira-camera.ini","line":null,"problem":"no [camera] section"}])"));
	settings_error.clear();
	save("mira-camera.ini", "123");
	CHECK(has(ask(), R"("read":["camera"],"unchanged":["display","video"],"failed":[])"));
	// The time alone tells as well, and so does what else belongs to a module:
	fs::last_write_time(settings_folder / "mira-camera.ini", fs::last_write_time(settings_folder / "mira-camera.ini") + std::chrono::seconds(2));
	CHECK(has(ask(), R"("read":["camera"])") && has(ask(), R"("read":[])"));
	save("set/new.txt", "");
	CHECK(has(ask(), R"("read":["camera"])"));

	// Somebody writes it at this moment. The settings stay, and the next time it is tried again:
	const auto path = settings_folder / "mira-video.ini";
	save("mira-video.ini", "1");
	const HANDLE held = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
	CHECK(has(ask(), R"("failed":[{"file":"mira-video.ini","line":null,"problem":"it cannot be read"}])") && reads[0] == 1);
	CloseHandle(held);
	CHECK(has(ask(), R"("read":["video"],"unchanged":["camera","display"],"failed":[])") && reads[0] == 2);
	// A module that reads for a reason of its own has no news then, and an idle one is not named:
	save("mira-video.ini", "12");
	SettingsFiles::Begin("video");
	CHECK(has(ask(), R"("read":[])") && reads[0] == 2);
	settings_idle = true;
	CHECK(has(ask(), R"("unchanged":["camera","display"])"));
	fs::remove(settings_folder / "mira-camera.ini");
	CHECK(has(ask(), R"("read":["camera"])"));

	// Only the ones a tool names:
	save("mira-camera.ini", "1234");
	save("mira-display.ini", "1");
	CHECK(has(ask({"display"}), R"("read":["display"],"unchanged":[],"failed":[])") && has(ask(), R"("read":["camera"],"unchanged":["display"])"));

	// As often as a slider asks, with many files to look at:
	static std::vector<fs::path> many;
	for (int i = 0; i < 200; ++i)
		many.push_back(settings_folder / ("file" + std::to_string(i)));
	SettingsFiles::Add("stage", [] { return many; }, [] { SettingsFiles::Begin("stage"); });
	ask();
	const auto before = std::chrono::steady_clock::now();
	for (int i = 0; i < 50; ++i)
		ask();
	const double each = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count() / 50;
	printf("settings: %.2f ms for 203 files that did not change\n", each);
	CHECK(each < 50);
	std::error_code ignored;
	fs::remove_all(settings_folder, ignored);
	return 0;
}

}

int main()
{
	return settings() || matches() || requests() || replies() || pages() || access() || pipe() || service();
}
