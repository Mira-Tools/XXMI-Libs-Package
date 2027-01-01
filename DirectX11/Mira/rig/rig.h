#pragma once
#include "affine.h"
#include <array>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// The skeleton of a skinned character, worked out from what a draw shows: the vertices in the reference
// pose, their weights, and the bone matrices of some frames. No names, no hierarchy and no engine.
//
// Space: the component space of the mesh, Z up, one unit is a centimetre, left-handed.
// A matrix takes a vertex of the reference pose to its place in the current pose.
namespace mira::rig {
// Body bones a motion can drive, by the names mira::motion::Retarget knows. The rest follow one of them.
namespace role {
inline constexpr int none=0,pelvis=1,spine=2,spine1=3,spine2=4,neck=5,head=6,torso=7,first=8;
// Per side, the left one first.
enum Part {clavicle,upperarm,forearm,hand,finger,thigh=finger+15,calf,foot,toe,armtwist,foretwist=armtwist+3,perSide=foretwist+3};
inline constexpr int count=first+2*perSide;
inline constexpr int of(Part part,bool left,int offset=0) {return first+(left?0:perSide)+part+offset;}
inline constexpr bool left(int r) {return r>=first && r<first+perSide;}
inline constexpr int part(int r) {return r<first?-1:(r-first)%perSide;}
// For the retargeting, for example bip001lupperarm. Empty for none and torso.
std::string name(int r);
// For a log, for example "left upper arm".
std::string label(int r);
}

struct Mesh {
    std::vector<Vec3> positions;
    std::vector<std::array<uint16_t,8>> bones;    // slots of the section's table
    std::vector<std::array<uint8_t,8>> weights;
    std::vector<uint32_t> indices;
};
// The part of the index buffer one section draws.
struct Range {
    uint32_t first{},count{};
    int32_t base{};
    bool operator==(const Range &) const=default;
};
// How the vertices of a section hang on its bones.
struct Shape {
    struct Slot {
        uint16_t slot{};
        double mass{};
        Vec3 mean{},low{},high{};
        std::array<double,6> spread{}; // xx xy xz yy yz zz about the mean
    };
    // Vertices two bones share.
    struct Seam {uint16_t a{},b{};double mass{};Vec3 mean{};}; // indices into slots
    Range range;
    std::vector<Slot> slots;       // ascending
    std::vector<Seam> seams;
    uint32_t vertices{};
};
Shape measure(const Mesh &mesh,Range range);
// Tells meshes apart across sessions.
uint64_t fingerprint(const Mesh &mesh);

// Body bones take the pose of a motion. Cloth, Face and Rigid bones follow one of them and keep what the game does
// with them. A Twist bone turns with a share of the twist of `second`, or of its own limb. A Blend bone, a helper at
// a joint, stands a share of the way from its anchor to `second`.
enum class Kind : uint8_t {Body,Cloth,Face,Rigid,Twist,Blend};
struct Bone {
    int parent=-1;           // an earlier entry, for body bones the next body bone up
    int anchor=-1;           // the body bone this one follows, itself for a body bone
    int role{};
    Kind kind{};
    int second=-1;           // the other bone of a Twist or Blend
    float share{};
    Vec3 joint{};            // the point it turns about, in the reference pose
    float error{};           // the likely error of the joint, cm
};
struct Section {
    Range range;
    std::vector<uint16_t> slots; // the slots of the table its vertices use
    std::vector<int16_t> bones;  // the bone of each
};
struct Rig {
    static constexpr uint32_t version=1;
    uint64_t mesh{};
    float right[2]{1,0};     // the direction of the character's right hand side in the horizontal plane
    float height{};          // of the mesh, cm
    float confidence{};      // 0 to 1
    std::vector<Bone> bones; // parents first
    std::vector<Section> sections;
    int find(int r) const {
        for (size_t i=0;i<bones.size();++i) if (bones[i].role==r) return int(i);
        return -1;
    }
    Vec3 side() const {return {right[0],right[1],0};}
    Vec3 front() const {return {right[1],-right[0],0};}
};

// The frames do not say enough yet. Everything else that stops a rig is an answer about the thing itself.
struct Unclear : std::runtime_error {using std::runtime_error::runtime_error;};
// Whether two rigs belong to the same skeleton, as levels of detail of one character do.
bool alike(const Rig &a,const Rig &b);

// Collects frames of one character on screen and works out its rig.
class Observer {
public:
    explicit Observer(std::vector<Shape> sections);
    // One frame: a table per section, null for a section not drawn. Needs every section once. Returns whether
    // the frame shows something new.
    bool add(std::span<const float *const> tables);
    size_t frames() const {return samples.size();}
    // The largest turn seen between frames, in degrees.
    float motion() const {return moved;}
    // Throws std::runtime_error with the reason when the frames do not show a human body. `report` tells what was
    // seen, either way.
    Rig solve(std::string *report=nullptr) const;
    static constexpr size_t capacity=128;
private:
    friend struct Analysis;
    std::vector<Shape> shapes;
    std::vector<uint32_t> firstSlot;     // of each section in the flat list
    std::vector<uint32_t> group;         // per flat slot, the bone it shows
    uint32_t groups{};
    size_t slots{};
    std::vector<std::vector<Affine>> samples; // per frame, per flat slot
    uint64_t seen{};
    float moved{};
};

// One file per mesh below a folder. A file from another version, or a damaged one, reads as absent.
bool save(const std::filesystem::path &folder,const Rig &rig) noexcept;
bool load(const std::filesystem::path &folder,uint64_t mesh,Rig &rig) noexcept;
}
