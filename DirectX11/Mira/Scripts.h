#pragma once

// Connects the control channel and script animation with 3DMigoto's scripts.
// The parse functions are called by the engine itself, the frame functions by
// whatever presents the frames. All of them run on the thread that owns the
// engine at that moment.

#include "ScriptClock.h"
#include "ScriptOwner.h"

#include <memory>
#include <string>

class HackerDevice;
class KeyOverrideBase;
enum class KeyOverrideType;

namespace Mira::Scripts {

// ---- For the host, on the render thread ----
// Before the [Present] list, once the engine's time is that of this frame.
void FrameBegin(HackerDevice *device);
// After pressed keys were dispatched and before their transitions are applied.
void FrameInput(HackerDevice *device);
// After the last script of the frame.
void FrameEnd();
// Only for a host that unloads its code while the process goes on.
void Shutdown();

// ---- For the engine ----
// Every Mod is hidden, so keys of scripts do nothing.
extern bool hidden;

void Loading();
// The first section of a file, by its path and the namespace it chose.
void File(const std::wstring &path, const std::wstring &name_space);
// A section header. For one like [Present] that several files add to, `lines`
// stands for its lines, of which there are already `count`, else it is null.
// Returns the script it is in.
uint32_t Section(const std::wstring &section, const void *lines, size_t count);
// Where the commands and expressions come from that are parsed next, also in
// `parsed_script`.
void Line(const wchar_t *section, const void *lines, size_t index);
// A line of a section is about to move up. Called for every line in order.
void Moved(const void *lines, size_t from, size_t to);
// A file that is no script. Marks folders whose keys are silenced.
void OtherFile(const std::wstring &folder, const wchar_t *name);
// False when a [Key...] section must not bind its keys.
bool KeysBound(const std::wstring &path);
void Key(const wchar_t *section, KeyOverrideType type, const std::shared_ptr<KeyOverrideBase> &key);
void Warned();
void Loaded();
// After the [Constants] list of a reload has run.
void Reloaded(float seconds);

// ---- For other modules' commands ----
// The path of a script as `files` has it: relative to the runtime's folder, and
// empty outside of it.
std::string ClientPath(const std::wstring &path);
// The name of a section in lower case and without the namespace, which follows
// after the `prefix` characters that say what kind it is.
std::string ClientSection(std::wstring section, size_t prefix, const std::wstring &name_space);
// The namespace the sections of a file are in.
std::wstring Namespace(const std::wstring &path);

// The clock that `time` and `frame_number` read in this place, or null.
const ScriptClock *Clock(const std::wstring *name_space);

}
