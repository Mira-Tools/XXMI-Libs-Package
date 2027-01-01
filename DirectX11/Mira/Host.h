#pragma once

#include <cstdint>
#include <string>

namespace Mira {

// What the control channel and the animation clocks need from the program that
// runs the script engine. DirectX 11 fills it in HostD3D11.cpp; another host
// links a GetHost() of its own instead.
struct Host {
	std::string version;     // for the client, as in the log's first line
	bool (*ready)();         // frames are running and the Mods are loaded
	double (*time)();        // seconds, the same clock as the engine's `time`
	unsigned (*frame)();     // the `frame_number` that the last draws have seen
	void (*reload)();        // reload the scripts at the next safe point, as F10 does
	void (*hide_mods)(bool); // show the game's original draws; called every frame while hidden
};

const Host &GetHost();

}
