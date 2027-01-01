#pragma once
#include "../motion/library.h"
#include "../motion/stage.h"
#include "../rig/dancer.h"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

// mira-stage.ini beside the runtime. See qaqr/docs/motion.md.
namespace mira::stage {
enum Key : unsigned {
    Toggle,Pause,Next,Previous,Lead,
    // Whom the others move: the whole stage or one dancer.
    PlaceNext,PlaceLeft,PlaceRight,PlaceForward,PlaceBack,PlaceUp,PlaceDown,PlaceTurnLeft,PlaceTurnRight,PlaceReset,
    Drag,       // takes the part of a dancer under the cursor and pulls it along
    KeyCount
};
inline constexpr std::string_view keyNames[KeyCount]={"play","pause","next","previous","lead",
    "place_next","place_left","place_right","place_forward","place_back","place_up","place_down",
    "place_turn_left","place_turn_right","place_reset","drag"};
// The stage, then the dancers by number.
using Places=std::array<motion::Spot,1+motion::maxCast>;
struct Settings {
    bool present{},enabled=true,valid=true;
    unsigned line{};                       // of what is wrong, when it is known
    std::array<int,KeyCount> keys{};       // virtual keys, 0 when unbound
    std::array<std::string,KeyCount> names;
    std::string folder="MMD";              // beside the runtime
    bool loop{},camera=true,music=true,faces=true;
    bool guessFaces=true;                  // of faces that no file describes
    bool squad{};                          // a solo is danced by everyone
    bool stopOnMove=true;
    bool legs=true;                        // legs lift the skirt
    rig::Cloth cloth=rig::Cloth::Swing;
    float volume=.6f,fade=.4f;
    float gameVolume=.25f;                 // what is left of the game's sound while the music plays
    float speed=1;                         // of the motion and its music
    float audioOffset=0;                   // milliseconds, as Set::audioOffset and on top of it
    float stride=1,spacing=1;              // how far the steps go, and how far the dancers of one work are apart
    float blend=.25f;                      // seconds from one pose to another where a performance jumps
    float cameraDistance=1,cameraHeight=0,cameraFov=0; // factor, metres, degrees
    Places places{};
    bool operator==(const Settings &) const=default;
};
// `key` turns a key's name into its virtual key, 0 for an unknown one.
Settings parse_settings(std::string_view text,int (*key)(std::string_view));
// A malformed file keeps `previous` and marks it invalid. Without the file nothing is present.
Settings read_settings(const std::filesystem::path &folder,const Settings &previous,int (*key)(std::string_view)) noexcept;
// One option by its name in the file, for a tool that changes it while the game runs.
bool set_option(Settings &s,std::string_view name,std::string_view value);
// The options as they are, by the names that set_option knows, as the fields of a JSON object.
std::string describe(const Settings &s);
// The text of the file with other places. Everything else stays as it is.
std::string with_places(std::string_view text,const Places &places);
// Writes them into the file, which is made if needed. False when it cannot be, or does not read as settings.
bool save_places(const std::filesystem::path &folder,const Places &places,int (*key)(std::string_view)) noexcept;
}
