#pragma once

// The frame thread's side of the control channel, and the place where other
// modules add their own commands, features, menus and shortcuts to it. It
// knows neither the engine nor the graphics API: Scripts.cpp implements
// ScriptEngine for 3DMigoto.

#include "Animation.h"
#include "ControlPipe.h"

#include <span>

namespace Mira::Control {

// ---- For other modules ----
// Call these once, from any thread, before or after the pipe has started.

struct Call {
	std::string_view id;                 // goes into the reply
	std::span<const std::string> args;   // the words after the command
	uint32_t generation;                 // of the loaded scripts
	bool hidden;                         // all Mods are hidden
	bool again;                          // the handler was called before for this request
};
// What the answers to requests may take of one frame. An answer that is not
// done by then goes on in the next one.
class Share {
	LARGE_INTEGER until;
public:
	static constexpr int MICROSECONDS = 250;
	Share();
	bool used() const;
};

// Runs on the render thread before the scripts of a frame and returns the whole
// reply: reply_head(call.id, true) with fields and closed, done_reply or
// error_reply, or a function that makes it on another thread. Returning nothing
// asks to be called again next frame.
using Handler = std::function<std::optional<Reply>(const Call &)>;

// False for a word that is taken or not one printable word.
bool add_command(std::string word, Handler handler, uint32_t timeout_ms = 10000);
// Shown in the `features` of status, so that a client knows what it can use.
void add_feature(std::string name);

// The on-screen menus. Indices are this source's own, from zero.
class MenuSource {
public:
	virtual ~MenuSource() = default;
	virtual bool enabled() const = 0; // the setting that switches menus off as a whole
	virtual void list(std::vector<MenuItem> &out) = 0;
	virtual void bindings(std::vector<HotMenu> &out) = 0;
	// As a click would do, on the render thread where script keys are handled.
	// Nothing asks for a later frame, as a menu takes one action per frame.
	virtual std::optional<Error> press(uint32_t menu, uint32_t control, bool secondary) = 0;
	virtual std::optional<Error> slide(uint32_t menu, uint32_t control, float value) = 0;
};
void set_menus(MenuSource *source);
// Adds rows to the `shortcuts` of hotkeys.
void add_shortcuts(std::function<void(std::vector<Shortcut> &)> source);

// ---- For the engine's adapter ----

class ScriptEngine {
public:
	virtual ~ScriptEngine() = default;
	virtual Status status() = 0;
	// Both with the keys only, or null for as long as it takes more frames to
	// put them together. Nobody writes to one that somebody else still has.
	virtual std::shared_ptr<Snapshot> describe(const Share &share) = 0;
	virtual std::shared_ptr<Hotkeys> hotkeys(const Share &share) = 0;
	virtual const std::vector<std::string> &files() = 0;
	virtual Error press(uint32_t key, bool back) = 0;
	// All or none of them.
	virtual Error assign(std::span<const Assignment> values) = 0;
	virtual Animations &animations() = 0;
	virtual bool hide(bool hidden) = 0; // false if they already were
	virtual void reload() = 0;
	virtual void log(const std::string &line) = 0;
};

class Service {
public:
	// Zero or the Win32 error, also in the log.
	DWORD start(ScriptEngine &engine, std::string version, const std::wstring &name = Server::default_name(), Timeouts timeouts = {});
	void stop();
	bool running() const { return server.running(); }

	// Render thread, all with the same engine. begin() runs before the
	// scripts of a frame, act() where pressed script keys apply.
	void begin(ScriptEngine &engine);
	void act(ScriptEngine &engine);
	bool acting() const { return !actions.empty(); }
	// Every reload that settles, also one nobody asked for here.
	void settled(ScriptEngine &engine, Reload reload);

private:
	void accept(ScriptEngine &engine, const std::shared_ptr<Exchange> &exchange, const Status &status);
	void describe(ScriptEngine &engine);
	void run_custom(const Status &status);
	void publish(ScriptEngine &engine);
	void answer(ScriptEngine &engine, Exchange &exchange, Error error);

	Server server;
	Status published;
	uint32_t features_seen = 0;
	// Requests that wait for a reload to settle, for the place of keys in
	// their frame, for everything they ask for to be put together, or for
	// another module's handler, once it was called.
	std::vector<std::shared_ptr<Exchange>> reloads, actions, described;
	std::vector<std::pair<std::shared_ptr<Exchange>, bool>> custom;
};

// Plays, pauses, stops or changes the speed of a track.
Error animate(Animations &animations, const Request &request);

}
