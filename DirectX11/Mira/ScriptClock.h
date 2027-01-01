#pragma once

namespace Mira {

// What `time` and `frame_number` read in the expressions of one script file.
// Nothing here is used until someone changes the playback of that file, so the
// engine's own values go through untouched.
struct ScriptClock {
	bool own = false;
	float time = 0;
	float frame = 0;
};

inline float ScriptTime(const ScriptClock *clock, float engine)
{
	return clock && clock->own ? clock->time : engine;
}

inline float ScriptFrame(const ScriptClock *clock, float engine)
{
	return clock && clock->own ? clock->frame : engine;
}

}
