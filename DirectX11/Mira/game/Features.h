#pragma once

#include "Look.h"

namespace Mira::Game {

// The appearance features of the game layer (qaqr/docs/game.md).
std::unique_ptr<Look> MakePicture(); // motion blur, bloom and the like
std::unique_ptr<Look> MakeWeather(); // light, fog, rain
std::unique_ptr<Look> MakeEffects(); // how many of them are shown
std::unique_ptr<Look> MakeHud();     // the interface in pieces
std::unique_ptr<Look> MakeVoice();   // the language of the voices
std::unique_ptr<Look> MakeCloseUp(); // characters do not fade before the camera
std::unique_ptr<Look> MakeGuests();  // others beside the player's character
std::unique_ptr<Unreal::Feature> MakeGround(); // Ground.h

// They were handed to the layer. Where the engine is linked as a library, something has to ask for this, or the linker
// leaves them out.
extern const bool added;

}
