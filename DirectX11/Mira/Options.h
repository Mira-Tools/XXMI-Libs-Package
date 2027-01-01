#pragma once

// The spelling of key bindings.

#include <string>
#include <string_view>
#include <vector>

namespace Mira {

// A key binding in the form of the control channel: lower case, single spaces
// and no vk_ prefix.
std::string plain_chord(std::string_view text);
// The keys that a chord needs, without those that it forbids.
std::vector<std::string> pressed_keys(std::string_view chord);

}
