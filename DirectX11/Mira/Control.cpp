// The frame thread's side follows EFMR, src/vulkan/frame/control.cpp (MIT
// License, Copyright (c) 2026 QAQ-Revival).

#include "Control.h"

#include <algorithm>

namespace Mira::Control {
namespace {

struct Registry {
	struct Entry { std::string word; Handler handler; uint32_t timeout; };
	std::mutex lock;
	std::vector<std::shared_ptr<const Entry>> commands;
	std::vector<std::string> features;
	std::vector<std::function<void(std::vector<Shortcut> &)>> shortcuts;
	std::atomic<uint32_t> feature_count{};
	std::atomic<MenuSource *> menus{};

	std::shared_ptr<const Entry> find(std::string_view word)
	{
		std::lock_guard hold(lock);
		for (const auto &entry : commands)
			if (entry->word == word)
				return entry;
		return {};
	}
};

Registry &registry()
{
	// Never destroyed: a session can outlast the static objects at exit.
	static Registry &instance = *new Registry;
	return instance;
}

}

Share::Share()
{
	static const LONGLONG share = [] {
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		return frequency.QuadPart * MICROSECONDS / 1000000;
	}();
	QueryPerformanceCounter(&until);
	until.QuadPart += share;
}

bool Share::used() const
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return now.QuadPart >= until.QuadPart;
}

bool add_command(std::string word, Handler handler, uint32_t timeout_ms)
{
	const bool printable = !word.empty() && word.size() <= MaxId &&
		std::all_of(word.begin(), word.end(), [](char c) { return c > ' ' && c < 0x7f; });
	if (!printable || !handler || !timeout_ms)
		return false;
	// The parser takes its own commands first, so ask it.
	if (parse("xxmi/1 a " + word).error != Error::UnknownCommand)
		return false;
	auto &r = registry();
	if (r.find(word))
		return false;
	std::lock_guard hold(r.lock);
	r.commands.push_back(std::make_shared<Registry::Entry>(Registry::Entry{std::move(word), std::move(handler), timeout_ms}));
	return true;
}

void add_feature(std::string name)
{
	auto &r = registry();
	std::lock_guard hold(r.lock);
	if (std::find(r.features.begin(), r.features.end(), name) != r.features.end())
		return;
	r.features.push_back(std::move(name));
	r.feature_count = uint32_t(r.features.size());
}

void set_menus(MenuSource *source) { registry().menus = source; }

void add_shortcuts(std::function<void(std::vector<Shortcut> &)> source)
{
	auto &r = registry();
	std::lock_guard hold(r.lock);
	r.shortcuts.push_back(std::move(source));
}

Error animate(Animations &animations, const Request &request)
{
	const auto index = request.target;
	if (index >= animations.tracks().size())
		return Error::NotFound;
	switch (request.command) {
	case Command::Play: return animations.play(index) ? Error::None : Error::Unavailable;
	case Command::Pause: return animations.pause(index) ? Error::None : Error::Inactive;
	case Command::Stop: return animations.stop(index) ? Error::None : Error::Unsupported;
	case Command::Speed: return animations.speed(index, request.value) ? Error::None : Error::Range;
	default: return Error::Unsupported;
	}
}

DWORD Service::start(ScriptEngine &engine, std::string version, const std::wstring &name, Timeouts timeouts)
{
	const DWORD error = server.start(name, std::move(version), [](std::string_view word) {
		const auto entry = registry().find(word);
		return entry ? DWORD(entry->timeout) : DWORD(0);
	}, timeouts);
	const auto label = "XXMI.Control." + std::to_string(GetCurrentProcessId());
	engine.log(error ? "Control pipe unavailable error=" + std::to_string(error) : "Control pipe " + label);
	published = {};
	features_seen = 0;
	return error;
}

void Service::stop()
{
	if (!running())
		return;
	server.stop(); // which answers whoever still waits
	reloads.clear();
	actions.clear();
	described.clear();
	custom.clear();
}

void Service::answer(ScriptEngine &engine, Exchange &exchange, Error error)
{
	const auto &request = exchange.request;
	engine.log("Control " + std::string(command_name(request)) + " request=" + request.id + " result=" +
		std::string(error == Error::None ? std::string_view("ok") : error_name(error)));
	server.complete(exchange, error == Error::None ? done_reply(request.id) : error_reply(request.id, error));
}

void Service::begin(ScriptEngine &engine)
{
	if (!running())
		return;
	auto &r = registry();
	if (const uint32_t count = r.feature_count.load(std::memory_order_relaxed); count != features_seen) {
		std::lock_guard hold(r.lock);
		server.set_features(r.features);
		features_seen = uint32_t(r.features.size());
	}
	if (server.waiting())
		for (const auto &exchange : server.take())
			if (server.begin(*exchange))
				accept(engine, exchange, engine.status());
	if (!described.empty())
		describe(engine);
	if (!custom.empty())
		run_custom(engine.status());
	publish(engine);
}

// Also before a reply that a client may follow with status at once.
void Service::publish(ScriptEngine &engine)
{
	auto status = engine.status();
	status.reloading |= !reloads.empty();
	if (status == published)
		return;
	published = status;
	server.publish(status);
}

void Service::accept(ScriptEngine &engine, const std::shared_ptr<Exchange> &exchange, const Status &status)
{
	const auto &request = exchange->request;
	auto reply = [&](Reply made) { server.complete(*exchange, std::move(made)); };
	if (const auto error = admit(request, status); error != Error::None)
		return answer(engine, *exchange, error);
	try {
		switch (request.command) {
		case Command::Status: // answered by the pipe
			break;
		case Command::Reload:
			engine.log("Control reload request=" + request.id);
			reloads.push_back(exchange);
			engine.reload();
			break;
		case Command::Mods: {
			const bool changed = engine.hide(request.alternate);
			publish(engine);
			engine.log("Control mods request=" + request.id + " result=ok");
			reply(mods_reply(request.id, request.alternate, changed));
			break;
		}
		case Command::Files:
			reply(files_reply(request.id, status.generation, request.target, engine.files()));
			break;
		case Command::Hotkeys:
		case Command::List:
			described.push_back(exchange);
			break;
		case Command::Play:
		case Command::Pause:
		case Command::Stop:
		case Command::Speed:
			answer(engine, *exchange, animate(engine.animations(), request));
			break;
		case Command::Custom:
			custom.emplace_back(exchange, false);
			break;
		default:
			actions.push_back(exchange);
			break;
		}
	} catch (...) {
		answer(engine, *exchange, Error::Failed);
	}
}

// Answers the requests for all keys, once the engine has them together. There
// may be thousands, and a client asks again every few seconds.
void Service::describe(ScriptEngine &engine)
{
	const auto status = engine.status();
	const Share share;
	std::erase_if(described, [&](const auto &exchange) {
		const auto &request = exchange->request;
		if (server.abandoned(*exchange))
			return true;
		if (const auto error = admit(request, status); error != Error::None) {
			answer(engine, *exchange, error);
			return true;
		}
		try {
			auto &r = registry();
			if (request.command == Command::List) {
				const auto snapshot = engine.describe(share);
				if (!snapshot)
					return false;
				snapshot->animations.clear();
				for (const auto &t : engine.animations().tracks())
					snapshot->animations.push_back({t.source, t.name, t.group, t.active, t.paused, t.speed, t.driven, t.stopped, t.finished, t.suspended});
				snapshot->menus.clear();
				if (auto *menus = r.menus.load())
					menus->list(snapshot->menus);
				server.complete(*exchange, std::function([id = request.id, generation = status.generation, snapshot] {
					return list_reply(id, generation, *snapshot);
				}));
				return true;
			}
			const auto snapshot = engine.hotkeys(share);
			if (!snapshot)
				return false;
			snapshot->menus.clear();
			auto *menus = r.menus.load();
			snapshot->menu = menus && menus->enabled();
			if (menus)
				menus->bindings(snapshot->menus);
			{
				std::lock_guard hold(r.lock);
				for (const auto &source : r.shortcuts)
					source(snapshot->shortcuts);
			}
			server.complete(*exchange, std::function([id = request.id, generation = status.generation, hidden = status.hidden, snapshot] {
				return hotkeys_reply(id, generation, hidden, *snapshot);
			}));
		} catch (...) {
			answer(engine, *exchange, Error::Failed);
		}
		return true;
	});
}

// Calls the handlers of all requests they have not answered yet.
void Service::run_custom(const Status &status)
{
	std::erase_if(custom, [&](auto &waiting) {
		auto &[exchange, again] = waiting;
		const auto &request = exchange->request;
		if (server.abandoned(*exchange))
			return true;
		const auto entry = registry().find(request.words.front());
		std::optional<Reply> reply;
		try {
			reply = entry->handler({request.id, std::span(request.words).subspan(1), status.generation, status.hidden, std::exchange(again, true)});
		} catch (...) {
			reply = error_reply(request.id, Error::Failed);
		}
		if (!reply)
			return false;
		server.complete(*exchange, std::move(*reply));
		return true;
	});
}

void Service::act(ScriptEngine &engine)
{
	const auto status = engine.status();
	std::erase_if(actions, [&](const auto &exchange) {
		const auto &request = exchange->request;
		// A reload or a hidden Mod since admission also rejects them.
		std::optional<Error> error = admit(request, status);
		if (*error == Error::None) try {
			auto *menus = registry().menus.load();
			switch (request.command) {
			case Command::Key:
				error = engine.press(request.target, request.alternate);
				break;
			case Command::Set:
				error = engine.assign(request.assignments);
				break;
			// Without menus no index is within range.
			case Command::Button:
				error = menus ? menus->press(request.target, request.control, request.alternate) : Error::Range;
				break;
			case Command::Slider:
				error = menus ? menus->slide(request.target, request.control, request.value) : Error::Range;
				break;
			default:
				error = Error::Unsupported;
			}
		} catch (...) {
			error = Error::Failed;
		}
		if (!error)
			return false;
		answer(engine, *exchange, *error);
		return true;
	});
}

void Service::settled(ScriptEngine &engine, Reload reload)
{
	std::string requests;
	for (const auto &exchange : reloads) {
		if (!requests.empty())
			requests += ',';
		requests += exchange->request.id;
	}
	engine.log(settled_line(requests, reload));
	const auto answered = std::exchange(reloads, {});
	publish(engine);
	for (const auto &exchange : answered)
		server.complete(*exchange, reload_reply(exchange->request.id, reload));
}

}
