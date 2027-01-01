#pragma once

// What `game find` and `game class` look up (qaqr/docs/control.md): in slices on the game's thread, with the text of the
// reply made elsewhere.

#include "Bridge.h"
#include "../ControlPipe.h"

#include <memory>
#include <span>

namespace Mira::Unreal {

class Inspection {
public:
	virtual ~Inspection() = default;
	// Goes on until `share` is used up. Nothing while there is more to do.
	virtual std::optional<Control::Reply> Step(Bridge &bridge, const Deadline &share) = 0;
};

// For the words after `game`. Null for words that it does not know, with `error` for ones that are wrong.
std::unique_ptr<Inspection> MakeInspection(std::string_view id, std::span<const std::string> words, Control::Error &error);

}
