// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "vector_math.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Vocaloid Motion Data, the public MikuMikuDance motion format. Engine-free.
// Values stay in MMD's own space here: left-handed, +Y up, the model faces
// -Z, one unit is about 8 cm, 30 frames per second.
namespace mira::motion {
using math::Quat;
using math::Vec3;
inline constexpr double frameRate=30;

// One cubic Bezier from (0,0) to (127,127) with two inner points.
struct Curve {
    uint8_t x1=20,y1=20,x2=107,y2=107;
    bool linear() const {return x1==y1 && x2==y2;}
    // Progress for a time ratio within [0,1].
    float at(float ratio) const;
};

struct BoneKey {
    uint32_t frame{};
    Vec3 position{};
    Quat rotation{0,0,0,1};
    std::array<Curve,4> curves; // x, y, z, rotation
};
struct Transform {Vec3 position{};Quat rotation{0,0,0,1};};

struct MorphKey {uint32_t frame{};float weight{};};

struct CameraKey {
    uint32_t frame{};
    float distance{};
    Vec3 target{},angles{}; // angles in radians, as stored
    float fov{};
    bool orthographic{};
    bool cut{}; // the view jumps here from the key before
    std::array<Curve,6> curves; // x, y, z, rotation, distance, field of view
};
struct CameraSample {float distance{};Vec3 target{},angles{};float fov{};bool orthographic{};};

struct IkKey {uint32_t frame{};bool enabled=true;};

// Keys sorted by frame. A later record of the same frame replaces the
// earlier one, as when the file is loaded into the editor.
template<class T> struct Track {
    std::vector<T> keys;
    bool empty() const {return keys.empty();}
    // The last key at or before the frame, or the first key.
    size_t find(double frame) const;
};

Transform sample(const Track<BoneKey> &track,double frame);
float sample(const Track<MorphKey> &track,double frame);
CameraSample sample(const Track<CameraKey> &track,double frame);
bool sample(const Track<IkKey> &track,double frame);

struct Vmd {
    std::string model; // UTF-8
    std::unordered_map<std::string,Track<BoneKey>> bones;
    std::unordered_map<std::string,Track<MorphKey>> morphs;
    Track<CameraKey> camera;
    std::unordered_map<std::string,Track<IkKey>> ik;
    uint32_t last{};      // the last key of any track
    uint32_t discarded{}; // records with values that are not finite
    bool cut{};           // the file ends inside an optional section
    double seconds() const {return last/frameRate;}
};
inline constexpr size_t maxVmdBytes=size_t(256)<<20;

// Throws std::runtime_error when the header or the motion records are
// malformed. The sections after them are optional in older files.
Vmd parse_vmd(std::span<const std::byte> bytes);
Vmd read_vmd(const std::filesystem::path &path);
}
