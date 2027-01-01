#pragma once
#include <span>
#include <string>
#include <string_view>

// What the rest of the runtime knows of the stage, whichever graphics API it runs on. See qaqr/docs/motion.md.
namespace mira::stage {class Director;struct Reply;}

namespace Mira {
// Null before the stage has started. What its header marks so is safe from any thread.
mira::stage::Director *Stage();
// A request of a tool, the words after `motion`. Any thread.
mira::stage::Reply StageCommand(std::span<const std::string> words);
// What is performed in the picture that comes next, for scripts. On the thread that presents, after its tick.
struct Performed;
Performed StageNow();
// Every frame, whether the stage is on: then the camera of a performance leads the picture, see Mira/Camera.h.
void StageLeads(bool on);
}
