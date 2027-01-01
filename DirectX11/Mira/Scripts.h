#pragma once

// Connects script animation with 3DMigoto's scripts.
// The parse functions are called by the engine itself, the frame functions by
// whatever presents the frames. All of them run on the thread that owns the
// engine at that moment.

#include "ScriptClock.h"

#include <string>

namespace Mira::Scripts {

// ---- For the host, on the render thread ----
// Before the [Present] list, once the engine's time is that of this frame.
void FrameBegin();
// After the last script of the frame.
void FrameEnd();

// ---- For the engine ----
void Loading();
// The first section of a file, by its path and the namespace it chose.
void File(const std::wstring &path, const std::wstring &name_space);
// A section header. For one like [Present] that several files add to, `lines`
// stands for its lines, of which there are already `count`, else it is null.
void Section(const std::wstring &section, const void *lines, size_t count);
// Where the expressions come from that are parsed next.
void Line(const wchar_t *section, const void *lines, size_t index);
// A line of a section is about to move up. Called for every line in order.
void Moved(const void *lines, size_t from, size_t to);
void Loaded();
// After the [Constants] list of a reload has run.
void Reloaded(float seconds);

// The clock that `time` and `frame_number` read in this place, or null.
const ScriptClock *Clock(const std::wstring *name_space);

}
