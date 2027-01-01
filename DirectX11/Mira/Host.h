#pragma once

namespace Mira {

// What the animation clocks need from the program that
// runs the script engine. DirectX 11 fills it in HostD3D11.cpp; another host
// links a GetHost() of its own instead.
struct Host {
	bool (*ready)();         // frames are running and the Mods are loaded
	double (*time)();        // seconds, the same clock as the engine's `time`
	unsigned (*frame)();     // the `frame_number` that the last draws have seen
};

const Host &GetHost();

}
