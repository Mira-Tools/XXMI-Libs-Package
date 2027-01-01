#pragma once
// Turns the game's own sound down while a performance brings its music, through the volume that Windows keeps for
// every program and session. Windows remembers that volume, so what it was is written down before anything changes:
// after a crash the next start puts it back. Whoever moves the slider in the mixer meanwhile has the last word.
#include <filesystem>
#include <memory>
#include <string>

namespace Mira {
class GameVolume {
	struct State;
	std::shared_ptr<State> state;
	bool Start();
public:
	// `note` says what has to be put back. Only when it is there, a thread does so and ends.
	explicit GameVolume(std::filesystem::path note);
	~GameVolume(); // puts it back, without waiting for it
	GameVolume(const GameVolume &) = delete;

	// Every frame of a performance: how much is left of what the game's volume was, 1 for all of it. Without a call
	// for a while, or once the game's window is gone, it comes back by itself.
	void Hold(float share);
	void Release(); // the performance is over, and with it what the user did to the volume during it
	bool Busy() const;      // its thread exists, which it does from the first Hold() below 1 until all is as before
	std::string Problem();  // once

	static constexpr double fade = .3;       // seconds
	static constexpr unsigned stall = 1500;  // milliseconds without a frame
};
}
