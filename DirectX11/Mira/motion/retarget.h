// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "skeleton.h"
#include <span>

// Carries a MikuMikuDance pose over to a character of the game. Engine-free.
// The game side is in the space of the character's root in Unity axes: the
// character faces +Z and one unit is a metre.
namespace mira::motion {
struct GameBone {
    std::string name;
    int parent=-1;             // an earlier entry
    Vec3 position{};           // the bind pose, in root space
    Quat rotation{0,0,0,1};
};
// What to write into one bone of the game, relative to its parent.
struct Placement {int bone{};Vec3 position{};Quat rotation{0,0,0,1};bool move{};};

// A bone name without blanks, underscores and case. Exporters differ in them.
std::string plain(std::string_view name);
// The part of a rotation that turns about a unit axis, in radians.
float twist_angle(Quat q,Vec3 axis);
// The bones along an arm that share the turn of its next bone about it, from
// the bind pose. `axis` leads along the limb in its own axes.
struct TwistBone {int bone{},limb{},next{};float share{};Vec3 axis{};};
std::vector<TwistBone> twist_bones(std::span<const GameBone> bones);

// Both spaces are left-handed. MMD models face the other way.
inline Vec3 to_game(Vec3 v) {return {-v.x,v.y,-v.z};}
inline Quat to_game(Quat q) {return {-q.x,q.y,-q.z,q.w};}

// The bind pose of every bone against its parent. Also gives the rotations
// unit length. Throws std::runtime_error when a parent comes too late.
void local_bind(std::vector<GameBone> &bones,std::vector<Vec3> &position,std::vector<Quat> &rotation);

class Retarget {
    struct Drive {
        int bone{};
        int source{},second=-1; // halfway between two source bones
        Quat align{0,0,0,1};
    };
    // The next bone against the limb, and the twist bone against the limb,
    // while the source rests.
    struct Twist : TwistBone {Quat rest{},own{};};
    struct Leg {int thigh{},calf{},foot{},source{};Vec3 rest{};float upper{},lower{};};
    std::vector<GameBone> bones;
    std::vector<Vec3> localPosition;
    std::vector<Quat> localRotation;
    std::vector<int> drive;     // per bone, -1 when the bone keeps its bind pose
    // Undriven bones that driven ones hang from. The game animates them, so
    // they are written back to the bind pose this class counts on.
    std::vector<char> held;
    std::vector<Drive> drives;
    std::vector<Twist> twists;
    std::vector<Leg> legs;
    std::vector<Vec3> sourceRest;
    int pelvis=-1,hips[2]{-1,-1};
    Vec3 gameHip{},sourceHip{};
    float ratio{};
    Vec3 ankle(const Leg &leg,const Pose &source,const Transform &stage,float stride) const;
    void plant(const Leg &leg,Vec3 goal,const Transform &stage);
    // Scratch of the last frame, in root space.
    std::vector<Vec3> position;
    std::vector<Quat> rotation;
    void settle(size_t from);
public:
    // Throws std::runtime_error when the character lacks the body bones a
    // motion needs. Fingers, toes and twist bones are optional.
    Retarget(const Skeleton &source,std::vector<GameBone> game);
    // Metres of the game per MMD unit, from the length of the legs.
    float scale() const {return ratio;}
    // Every bone as the last apply left it, in root space. Bones without a
    // drive rest on their parents.
    std::span<const Vec3> positions() const {return position;}
    std::span<const Quat> rotations() const {return rotation;}
    // The bones to write, parents first. `stage` places the performance in
    // root space, so it can stand still while the character's root moves,
    // and so several characters can share one formation.
    void apply(const Pose &source,std::vector<Placement> &out,const Transform &stage={});
    // The same without the list: only where each bone is and how it is turned.
    // `stride` is how far the steps go, 1 as the legs are long. Feet that stand in the motion stand with any.
    void solve(const Pose &source,const Transform &stage={},float stride=1);
};
}
