#pragma once

#include <dxgi1_2.h>
#include <string>

#include "DisplaySettings.h"

class HackerDevice;
class HackerContext;

// The picture options of the DX11 runtime: mira-display.ini and the features it switches. See qaqr/docs/display.md.
namespace Mira::Display {
	// The folder the runtime DLL is in, with a trailing backslash:
	const std::wstring &RuntimeFolder();

	// After the [Present] command list of every frame:
	void OnPresent(HackerDevice *device, HackerContext *context, IDXGISwapChain1 *swap_chain);
}
