#pragma once
#include "../rig/dancer.h"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

// mira-stage.ini beside the runtime. See qaqr/docs/motion.md.
namespace mira::stage {
enum Key : unsigned {Toggle,Pause,Next,Previous,Lead,KeyCount};
inline constexpr std::string_view keyNames[KeyCount]={"play","pause","next","previous","lead"};
struct Settings {
    bool present{},enabled=true,valid=true;
    std::array<int,KeyCount> keys{};       // virtual keys, 0 when unbound
    std::array<std::string,KeyCount> names;
    std::string folder="MMD";              // beside the runtime
    bool loop{},camera=true,music=true,faces=true;
    bool squad{};                          // a solo is danced by everyone
    bool stopOnMove=true;
    bool legs=true;                        // legs lift the skirt
    rig::Cloth cloth=rig::Cloth::Live;
    float volume=.6f,fade=.4f;
    float cameraDistance=1,cameraHeight=0,cameraFov=0; // factor, metres, degrees
    bool operator==(const Settings &) const=default;
};
// `key` turns a key's name into its virtual key, 0 for an unknown one.
Settings parse_settings(std::string_view text,int (*key)(std::string_view));
// A malformed file keeps `previous` and marks it invalid. Without the file nothing is present.
Settings read_settings(const std::filesystem::path &folder,const Settings &previous,int (*key)(std::string_view)) noexcept;
// One option by its name in the file, for a tool that changes it while the game runs.
bool set_option(Settings &s,std::string_view name,std::string_view value);
}
