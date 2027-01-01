#pragma once

// Connects the game layer (Layer.h) with the runtime. Only Wuthering Waves has it: in any other program nothing of it
// exists, neither the settings file nor the command.

#include <atomic>

namespace Mira::Unreal {

// Nothing to do in a frame, which is how it stays without mira-game.ini. The one test that a frame then costs.
inline std::atomic<bool> idle = false;
// The thread that presents, in every frame while it is not idle.
void Frame();
// After the scripts were loaded again: reads the settings again if they changed.
void Reload();
// Adds `game` to the control channel.
void RegisterCommand();
// For a host that unloads its code while the process goes on.
void Shutdown();
// From DllMain when the process ends as it should, so that the next start does not take it for a crash.
void Exit();

}
