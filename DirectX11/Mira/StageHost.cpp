// Connects the stage to the runtime: its folder, its log and its keys.
#include "StageHost.h"
#include "StageD3D11.h"

#include "../HackerContext.h"
#include "../HackerDevice.h"
#include "../globals.h"
#include "log.h"
#include "vkeys.h"

static int StageKey(std::string_view name)
{
	const std::wstring wide(name.begin(), name.end());
	const int key = ParseVKey(wide.c_str());

	return key > 0 && key < 256 ? key : 0;
}

void Mira::StageTick(HackerDevice *device, HackerContext *context)
{
	// Not while the DLL loads: the first frame is early enough, and files may be read then.
	static bool started = false;
	if (!started) {
		started = true;
		wchar_t path[MAX_PATH];
		if (!GetModuleFileNameW(migoto_handle, path, MAX_PATH))
			return;
		StageStart(std::filesystem::path(path).parent_path(), StageKey,
			[](const std::string &line) { LogInfo("%s\n", line.c_str()); });
	}

	DWORD owner = 0;
	if (StageOn())
		GetWindowThreadProcessId(GetForegroundWindow(), &owner);
	StageFrame(device, context->GetPassThroughOrigContext1(), G->gFrameTime, owner == GetCurrentProcessId());
	StageLeads(StageOn());
}
