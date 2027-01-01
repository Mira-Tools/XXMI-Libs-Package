// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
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

// Both spaces are left-handed. MMD models face the other way.
inline Vec3 to_game(Vec3 v) {return {-v.x,v.y,-v.z};}
inline Quat to_game(Quat q) {return {-q.x,q.y,-q.z,q.w};}

class Retarget {
    struct Drive {
        int bone{};
        int source{},second=-1; // halfway between two source bones
        Quat align{0,0,0,1};
    };
    // The next bone against the limb, and the twist bone against the limb,
    // while the source rests.
    struct Twist {int bone{},limb{},next{};float share{};Vec3 axis{};Quat rest{},own{};};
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
    void plant(const Leg &leg,const Pose &source,const Transform &stage);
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
    // The bones to write, parents first. `stage` places the performance in
    // root space, so it can stand still while the character's root moves,
    // and so several characters can share one formation.
    void apply(const Pose &source,std::vector<Placement> &out,const Transform &stage={});
    // The same without the list: where each bone of the character is and how
    // it is turned, in root space, until the next call.
    void solve(const Pose &source,const Transform &stage={});
    const std::vector<Vec3> &joints() const {return position;}
    const std::vector<Quat> &turns() const {return rotation;}
};
}
