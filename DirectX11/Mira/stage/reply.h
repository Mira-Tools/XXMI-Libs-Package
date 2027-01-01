#pragma once
#include <string>
#include <string_view>

namespace mira::stage {
// The answer to a request of a tool: the members of a JSON object without the braces, so that a control channel can
// put its own in front, or the name of an error in the words of Mira/Control.h.
struct Reply {
    std::string fields;
    const char *error{};
};
std::string json_string(std::string_view text); // as a JSON string
}
