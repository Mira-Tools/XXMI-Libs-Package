#pragma once

// mira-options.ini and mira-binds.ini beside the runtime (qaqr/docs/options.md).
// Parsing only.

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Mira {

// Whether the engine knows a key by that name.
using KeyCheck = std::function<bool(std::string_view)>;

struct Options {
	bool control_pipe = true;
	bool menu_only = false; // [Key...] sections ignore the keyboard and controllers
	std::string mods_key;   // hides and shows every Mod, empty when off
	std::string reload_key; // reloads as well as the key in d3dx.ini, empty when off
};

// Reads the whole text of the file into `out`, or leaves that alone and returns
// what is wrong. Settings of a newer runtime are passed over and named in `unknown`.
std::string read_options(std::string_view text, const KeyCheck &known, Options &out, std::vector<std::string> &unknown);

// A key of the user's own for something that a script offers.
struct Bind {
	enum Action { Toggle, Play, Pause, Stop, Speed, Press, Back };
	std::string name;    // of the section, without `bind`
	std::string key;
	std::string file;    // of the script, relative to the runtime, in lower case with backslashes
	std::string track;   // an animation track, empty for the first of that file
	std::string section; // a [Key...] section in lower case, empty for a track
	Action action = Toggle;
	float speed = 1;
};

// Leaves out a bind that is not complete and says why in `errors`.
std::vector<Bind> read_binds(std::string_view text, const KeyCheck &known, std::vector<std::string> &errors);

// A key binding in the form of the control channel: lower case, single spaces
// and no vk_ prefix.
std::string plain_chord(std::string_view text);
// The keys that a chord needs, without those that it forbids.
std::vector<std::string> pressed_keys(std::string_view chord);

}
