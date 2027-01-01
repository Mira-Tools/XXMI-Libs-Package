// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "vmd.h"
#include <optional>

// The source side of a motion: the MikuMikuDance skeleton a VMD file was
// made for, evaluated with its inherited rotations and IK. Engine-free and
// in MMD's own space, see vmd.h. Every bone rests with no rotation.
namespace mira::motion {
inline constexpr float degree=math::pi/180;
struct Bone {
    std::string name;
    int parent=-1;
    Vec3 rest{};       // model space
    int inherit=-1;    // takes part of what another bone does itself
    float ratio{};
    int layer{};       // later layers see the results of earlier ones
    bool late{};       // after the physics, behind the layers of the others
    bool turns=true,moves{}; // what it inherits
};
struct Link {
    int bone{};
    bool hinge{};      // turns about X only
    bool box{};        // every angle has its range
    // In radians. The usual knee, of which a hinge uses X alone.
    Vec3 low{-180*degree,0,0},high{-.5f*degree,0,0};
};
struct Chain {
    int goal{},effector{};
    std::vector<Link> links; // from the effector towards the root
    int loops=20;
    float step=2;            // radians per link and loop
};

struct Skeleton {
    std::vector<Bone> bones;
    std::vector<Chain> chains;
    // Files mix full and half width letters and digits. Both match.
    int find(std::string_view name) const;
    // Distance from the hip joint to the ankle, the measure of a motion's
    // steps, or 0 without legs.
    float leg() const;
    // Bones as the editor takes them: by physics, layer and index, only
    // that no child comes before its parent. Throws std::runtime_error when
    // a reference is out of range or forms a loop.
    void settle();
    const std::vector<int> &order() const {return sequence;}
private:
    std::vector<int> sequence;
};
// The usual proportions of the standard model, for motions that come
// without the model they were made for.
Skeleton standard_skeleton();

struct Pose {
    std::vector<Quat> own;       // each bone's own rotation, IK included
    std::vector<Vec3> offset;    // each bone's own movement
    std::vector<Quat> rotation;  // model space
    std::vector<Vec3> position;  // model space
};

// Binds the tracks of one motion to one skeleton. Keep both alive.
class Solver {
    const Skeleton &rig;
    std::vector<const Track<BoneKey> *> tracks;
    std::vector<const Track<IkKey> *> switches; // per chain
    std::vector<std::vector<int>> children;
    std::vector<std::vector<int>> goals; // per bone, the chains it leads
    bool ahead{};                        // a chain bends bones that come after its goal
    void place(Pose &pose,int bone) const;
    void refresh(Pose &pose,int bone) const;
    void solve(Pose &pose,const Chain &chain) const;
public:
    Solver(const Skeleton &skeleton,const Vmd &motion);
    // Tracks of the motion that drive no bone of the skeleton.
    std::vector<std::string> unused;
    void evaluate(double frame,Pose &pose) const;
};

// The rotation that turns one direction onto another the shortest way.
Quat from_to(Vec3 from,Vec3 to);

// Where the joint and the end of a limb of two bones come to lie when its end
// goes to the goal. The joint stays on the side it is on, or on the given one
// when the limb points straight at the goal. Out of reach the limb is as
// straight or as folded as its bones allow. None without a direction.
struct Limb {Vec3 middle{},end{};};
std::optional<Limb> bend_limb(Vec3 root,Vec3 middle,Vec3 goal,Vec3 side,float upper,float lower);
}
