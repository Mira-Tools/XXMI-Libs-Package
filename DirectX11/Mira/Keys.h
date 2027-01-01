#pragma once

#include <windows.h>

namespace Mira {

// Who answers whether a key is held, for the key bindings of the scripts and of the modules. Null is the system. A host
// under whose hooks the system tells nobody the truth, as ReShade's while it keeps the input from the game, fills this in.
inline bool (*key_state)(int vkey) = nullptr;

inline bool KeyDown(int vkey)
{
	return key_state ? key_state(vkey) : GetAsyncKeyState(vkey) < 0;
}

}
