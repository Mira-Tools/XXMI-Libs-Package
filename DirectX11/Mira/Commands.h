#pragma once

namespace Mira::Control {

// Adds the commands of the other modules to the control channel, once. They
// are described in qaqr/docs/control.md, "Commands of other modules".
void RegisterCommands();

}
