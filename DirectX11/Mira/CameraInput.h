#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <Xinput.h>
#include "CameraMath.h"
#include <atomic>
#include <bitset>
#include <mutex>

// What the game gets to know of the keys, the mouse and the gamepad while the
// free camera flies. Nothing here hooks anything: whoever does asks it about
// each message and each answer that is meant for the game.
namespace Mira::Camera {
class Gate {
public:
	// The system, past every hook.
	struct System {
		bool (*down)(int key);
		bool (*raw)(LPARAM input,RAWINPUT &out);
		// What the mouse did while it was kept from the game, in counts and notches.
		void (*moved)(float right,float down,float wheel);
	};
	explicit Gate(const System &s) : system(s) {}

	// Once per Present, by the thread that presents.
	void take(Take what);
	// Nothing, as soon as no frame came for a second.
	Take taking() const;
	// Everything is the game's again, down to the last key that was held when the camera stopped.
	bool done();

	// A message on its way to the game. True when the game must not see it.
	bool keep(const MSG &m);
	// The keys that the game saw go down before the camera took them: it is told once that they are up. False when
	// there is none left. Without `remove` the same one comes again.
	bool owes() const {return pending.load(std::memory_order_relaxed);}
	bool release(MSG &m,HWND window,bool remove);

	// Whether a key has to look up to the game.
	bool hidden(int key);
	void keyboard(BYTE (&states)[256]);
	void pad(DWORD index,XINPUT_STATE &state);
	void buffer(RAWINPUT *first,UINT count);

	// How often the game was kept from something, for the log.
	struct Totals {unsigned messages{},moves{},questions{},pads{},released{};};
	Totals totals();
private:
	using Keys=std::bitset<256>;
	const System system;
	mutable std::mutex lock;
	std::atomic<Take> now{Take::Nothing};
	std::atomic<ULONGLONG> seen{};
	std::atomic<bool> pending{},settled{true};
	// Held keys whose press the game does not know of, as messages and as raw input tell them: neither their repeats
	// nor their release reach it.
	Keys unknown,rawUnknown;
	// Held since before. There is no way to make up a raw release, so the game gets the real one.
	Keys rawKnown;
	Keys due;
	DWORD began{},ended{};
	// A way of the cursor, for a game that reads no raw input.
	bool raw{},placed{};
	POINT at{};
	struct Pad {WORD buttons{};bool left{},right{},moves{},looks{},masked{};} pads[XUSER_MAX_COUNT];
	Totals count;

	bool taken(Take &what) const {return (what=taking())!=Take::Nothing;}
	void settle();
	bool keep_raw(const RAWINPUT &r,Take what);
};
}
