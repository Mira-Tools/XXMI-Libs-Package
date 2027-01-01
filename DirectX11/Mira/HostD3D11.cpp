#include "Host.h"

#include "globals.h"
#include "IniHandler.h"
#include "version.h"

const Mira::Host &Mira::GetHost()
{
	static const Host host{
		VER_FILE_VERSION_STR,
		[] { return G->gConfigInitialized; },
		[] { return double(G->gSystemTickCount - G->ticks_at_launch) / 1'000'000.0; },
		[] { return G->frame_no; },
		[] { FlagConfigReload(NULL, NULL); },
		// The same switch as the show_original key of [Hunting].
		[](bool hidden) { G->fix_enabled = !hidden; },
	};
	return host;
}
