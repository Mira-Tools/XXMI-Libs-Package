#pragma once

#include <string>
#include <vector>

#include "Dxbc.h"

// The game draws a character's outline as a second, inflated shell of its mesh. Hiding it is laying that shell on the
// mesh rather than leaving it out, because its back faces are what fills clothing seen from the inside. The approach,
// and what tells the pass apart, are hud/outline_hide.cpp of lekarsenten/wwmi-dx12 (GPL-3.0), here for DXBC.

namespace Mira {

// The outline's pixel shader, told by the constants it leaves in the G-buffer's seven targets and by nothing else in
// them being constant. The compiler may arrange its code as it likes.
bool IsOutlinePixelShader(const Dxbc &shader);

// Bone indices and weights among its inputs. Outlines of anything else are left alone.
bool IsSkinnedVertexShader(const Dxbc &shader);

// The vertex shader without its push along the normal, in SV_Position and in the previous position: every addition of a
// value that depends on the normal to one that depends on the position and not on the normal is left out. Empty if that
// does not account for the position's three coordinates, for the reason in why.
std::vector<uint8_t> FlattenOutline(const Dxbc &shader, std::string *why);

} // namespace Mira
