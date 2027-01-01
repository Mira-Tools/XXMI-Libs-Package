#include "Host.h"

#include "globals.h"

const Mira::Host &Mira::GetHost()
{
	static const Host host{
		[] { return G->gConfigInitialized; },
		[] { return double(G->gSystemTickCount - G->ticks_at_launch) / 1'000'000.0; },
		[] { return G->frame_no; },
	};
	return host;
}
