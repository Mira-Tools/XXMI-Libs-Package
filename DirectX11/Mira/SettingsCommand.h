#pragma once

#include "Control.h"

namespace Mira::Control {

// The `settings` command: reads the files again that changed since they were
// last read, without the scripts. `log` gets one line when there were any.
std::string settings_reply(const Call &call, void (*log)(const std::string &line));

}
