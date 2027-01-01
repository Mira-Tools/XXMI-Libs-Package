#pragma once

namespace Mira::Control {

// Adds the commands of the other modules to the control channel, once. They
// are described in qaqr/docs/control.md, "Commands of other modules".
void RegisterCommands();

// What [Logging] in d3dx.ini says, as it was read last. `diagnostics` goes back to it.
extern int configured_log_level;

}
