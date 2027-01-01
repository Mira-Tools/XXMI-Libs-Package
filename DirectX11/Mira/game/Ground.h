#pragma once

// How high the ground is below points of the world, for whoever places feet on
// it. Questions come from any thread; the game's own thread asks the engine, a
// few at a time, and the answers are there some frames later.

#include <cstdint>
#include <span>

namespace Mira::Unreal { class UeEngine; }

namespace Mira::Game {

// Centimetres, in the axes of Unreal: z is up.
struct GroundPoint { double x = 0, y = 0, z = 0; };
struct GroundAnswer {
	GroundPoint asked;     // where the question was
	double height = 0;     // z of the ground
	GroundPoint normal{0, 0, 1};
	bool hit = false;      // false: there is none within reach
	uint64_t time = 0;     // GetTickCount64, zero before the first answer
};
inline constexpr size_t MostGroundPoints = 16;

// Whether the engine can be asked at all. False until the game runs.
bool GroundWorks();
// The points to look below from now on, each with a number of the caller's, up
// to MostGroundPoints. Looks from `above` over a point to `below` under it and
// leaves out the player's own character. Nothing is asked once this has not been
// called for a second.
void AskGround(std::span<const GroundPoint> points, double above = 60, double below = 120);
// The last answer for the point with this number.
GroundAnswer ReadGround(size_t index);

// For who is on the game's thread already: one line straight down, at once. An
// actor can be left out. False when the engine does not answer.
bool GroundBelow(Unreal::UeEngine &engine, void *ignored, const GroundPoint &at, double above, double below, GroundAnswer &out);

}
