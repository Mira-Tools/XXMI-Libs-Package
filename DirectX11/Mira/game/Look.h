#pragma once

// What the appearance features have in common (qaqr/docs/game.md): a list of
// items, each either the game's own or set by the player in a section of
// mira-game.ini and over the control pipe, and an Act that makes the game look
// that way through UeEngine.

#include "../unreal/Feature.h"

#include <array>
#include <atomic>
#include <cmath>
#include <map>

namespace Mira::Game {

using Unreal::UeCall;
using Unreal::UeColor;
using Unreal::UeEngine;
using Unreal::UeFName;
using Unreal::UeVector;
using Unreal::UeWeakObjectHandle;

// What came of an item. The words are part of the replies.
namespace State {
inline constexpr const char
	*Game = "game",               // not set, so nothing is touched
	*Held = "held",               // as it was set
	*Waiting = "waiting",         // there is nothing now that it could be done to
	*Contested = "contested",     // the game keeps writing its own value, so it has it
	*Unsupported = "unsupported"; // this game has nothing of the kind
}

// "bloom = off". Unset it is the game's.
struct Item {
	const char *id;
	const char *words = "";          // what it takes besides "game", separated by blanks
	double lowest = 0, highest = 0;  // and the numbers, if they differ
	bool colour = false;             // and #rrggbb

	bool set = false;
	std::string word;                // empty for a number or colour
	double number = 0;
	UeColor tint;
	const char *state = State::Game;

	// False leaves it as it was.
	bool Read(std::string_view value);
	void Unset() { set = false; word.clear(); state = State::Game; }
	std::string Value() const;       // as Read takes it
	bool Is(std::string_view which) const { return set && word == which; }
	// The number, or what stands for `off`.
	double Or(double otherwise, double off = 0) const { return !set ? otherwise : word == "off" ? off : word.empty() ? number : otherwise; }
};

// How long a tick may still take. Work that is not done goes on in the next.
class Slice {
	int64_t until;
public:
	static inline bool endless = false; // for tests, whose results are not to depend on the clock
	explicit Slice(unsigned microseconds);
	bool Used() const;
};

struct Scene {
	uint64_t now = 0;           // milliseconds
	double elapsed = 0;         // seconds since this feature's last tick, at most 0.25
	bool pointer = false;       // the game shows the mouse pointer, as in its menus
	Slice slice{150};
	mutable bool more = false;  // the slice ended before the work, which goes on in the next frame
};

// Whether the player looks from somewhere else than the game's camera. Filled
// in where the camera module is there too.
inline bool (*camera_is_free)() = nullptr;
// The virtual key with this name, as all settings files call them, or zero.
inline int (*key_named)(std::string_view name) = nullptr;

class Look : public Unreal::Feature {
public:
	Look(const char *name, std::vector<Item> items) : items(std::move(items)), name(name) {}
	const char *Name() const final { return name; }

	std::string ApplySettings(std::span<const Unreal::FeatureSetting> lines) final;
	uint32_t IntervalMs() const final { return interval.load(std::memory_order_relaxed); }
	void Tick(UeEngine &engine, const Unreal::FeatureTick &tick) final;
	std::optional<Control::Error> Control(UeEngine &engine, std::span<const std::string> words, JsonWriter &out) final;
	void Stop(UeEngine &engine, bool calls) final;
	void Describe(std::string &out) const final;

	std::vector<Item> items;
	Item *Find(std::string_view id);
	Item &At(std::string_view id) { return *Find(id); }

protected:
	// --- What a feature is made of

	virtual void Act(UeEngine &engine, const Scene &scene) = 0;
	// Everything as the game has it. Without `calls` only memory may be written.
	virtual void Restore(UeEngine &engine, bool calls) = 0;
	// Another map. Most objects are gone, but some can outlive it, and what was
	// done to those has still to be given back.
	virtual void Forget(UeEngine &engine) = 0;
	// Milliseconds between two ticks while it is busy.
	virtual uint32_t Pace() const { return 500; }
	// Something still has to be undone though nothing is set.
	virtual bool Lingers() const { return false; }

	// Lines and values beside the items. Reset comes before the lines of a file.
	virtual bool ReadMore(std::string_view /*id*/, std::string_view /*value*/) { return false; }
	virtual void Reset() {}
	virtual bool SetMore() const { return false; }
	// Those lines, to have them back when a file has a mistake.
	virtual std::shared_ptr<void> Keepsake() { return {}; }
	virtual void Recall(const std::shared_ptr<void> &) {}
	// Another set of settings is in effect.
	virtual void Changed() {}

	// Only looks, once the game runs, so that the report says what this game has
	// before anything is switched on. False to go on in the next tick.
	virtual bool Survey(UeEngine &, const Scene &) { return true; }
	virtual void DescribeMore(std::string &) const {}
	// Whether an item that is not set would do anything: nothing while that is not known.
	virtual std::optional<bool> Usable(UeEngine &, const Item &) { return {}; }
	// Fields for the status, after the items.
	virtual void More(UeEngine &, JsonWriter &) {}
	// Words of its own.
	virtual std::optional<Control::Error> Command(UeEngine &, std::span<const std::string>, JsonWriter &) { return Control::Error::NotFound; }

	// For the report: what of the engine and the game it looked for, and whether
	// it was there. A class is found little by little, so a function is asked for
	// again until the survey ends.
	void Note(const std::string &what, bool found) { notes[what] = found; }
	void NoteFunction(std::string_view cls, std::string_view function);
	// One line for the log that names the feature, each only once in a map.
	void Tell(UeEngine &engine, const std::string &text);
	void Plan(); // after anything that changes whether it is busy

private:
	const char *const name;
	std::atomic<uint32_t> interval = 500;
	std::map<std::string, bool> notes;
	std::vector<std::pair<std::string, std::string>> asked; // functions that were not found yet
	std::vector<std::string> told;
	uint64_t last = 0;
	bool acting = false, hurried = false;
	bool surveyed = false;
	int survey = 120; // ticks it may still take
};

// 0 to 1 without a jump in speed at either end.
inline double Ease(double t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }

}
