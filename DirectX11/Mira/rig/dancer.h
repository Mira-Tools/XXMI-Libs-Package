#pragma once
#include "swing.h"
#include "../motion/contact.h"
#include <memory>

// Puts a motion on one character: takes the bone tables the game made for a frame and gives back the tables of the
// dance. The bones of the body take the pose of the motion. Everything else keeps its own movement against the bone
// it follows, so faces, hair and clothes stay alive.
namespace mira::rig {
enum class Cloth : uint8_t {
    Live,    // as the game simulates it
    Stable,  // a quarter of that, around its slow average
    Frozen,  // stiff, in the shape it had when the dance began
    Swing    // on springs of its own around that average, and off the legs
};

class Dancer {
public:
    // Throws std::runtime_error when the rig lacks bones the motion needs.
    Dancer(std::shared_ptr<const Rig> rig,const motion::Skeleton &source);
    const Rig &shape() const {return *rig;}
    // Centimetres per MMD unit, from the length of the legs.
    float unit() const {return map.scale()*100;}
    // The height of the head joint above the ground, cm.
    float head() const {return headHeight;}

    // Once a frame, before any table. `stage` moves the performance in the character's own space, in metres with
    // Y up and Z ahead. `weight` fades from the game's pose to the dance. `fresh` drops what is left of the last
    // frame, so a jump does not smear. `stride` is how far its steps go, 1 as its legs are long.
    void step(const motion::Pose &source,const motion::Transform &stage,float weight,Cloth cloth,bool legs,float seconds,bool fresh=false,float stride=1);
    // The body as it was shown last, each bone against the one it hangs from.
    const std::vector<motion::Transform> &pose() {return figure().local;}
    // Gets from a pose to those of the next steps within this time, instead of jumping there.
    void ease(std::vector<motion::Transform> from,float seconds);
    // The bones of the body as the motion library knows them, by its names, and how they stand since the last step: in
    // metres with Y up and Z ahead, from the character's own place. What is turned there before the first table of the
    // frame shows, and what hangs on the body comes along.
    const std::vector<motion::GameBone> &bones() const {return bind;}
    motion::Figure &figure();
    // Tells what the game made of a section this frame. All known sections first, then the tables.
    void see(size_t section,const float *rows);
    // False when a table shows a bone elsewhere than the ones already seen this frame: it is another character's.
    bool agrees(size_t section,const float *rows) const;
    // The new table of a section, as many bones as the section uses. `rows` is the game's table, of which the rest
    // is left alone.
    void table(size_t section,const float *rows,float *out);
    // The same for the table of the frame before.
    void before(size_t section,const float *rows,float *out) const;

    // Where a bone of the body is now, in component space. For tests and for the camera.
    Vec3 place(int bone) const {return targets[size_t(bone)].at;}
private:
    using Target=Swing::Place;
    struct Hang {
        int root=-1;            // the first bone of the skirt chain this one belongs to
        Vec3 out{};             // away from the body, level
        float left{},right{};   // how much each leg pushes it
        float carry{1};         // how much of the push turns it, less below the knee
    };
    std::shared_ptr<const Rig> rig;
    std::vector<motion::GameBone> bind;
    motion::Retarget map;
    motion::Figure own;         // empty until somebody asks for it
    bool posed{};               // in this frame
    std::vector<motion::Transform> eased; // the pose it comes from
    float easing{},easeTime{};  // seconds it is on the way, out of these
    std::vector<int> game;      // per rig bone, its index in the retargeting, -1 when that does not know it
    size_t body{};              // the bones up to here have targets of their own
    Quat basis{0,0,0,1};        // from component space to the axes of the motion library
    float headHeight{};
    std::vector<Hang> hang;
    bool skirts{};
    int thigh[2]{-1,-1},calf[2]{-1,-1},pelvis=-1;
    Swing swing;

    std::vector<Affine> live,back,made,madeBefore; // back: the inverse of a body bone's own matrix
    std::vector<Affine> carry,carryBefore;         // what a body bone's followers go through
    std::vector<uint32_t> seen,done;
    std::vector<Target> targets,rest;              // rest: the average of a follower against its anchor
    std::vector<char> settled;
    std::vector<Quat> swayed;
    std::vector<Vec3> swayedAt;
    std::vector<Swing::Goal> goals;
    std::vector<uint32_t> learnt;                  // the frame `rest` took something from
    bool swinging{};                               // in this frame
    int lateness{};                                // frames in which a part of a chain was missing
    uint32_t frame{};
    bool solved{},moving{};
    float mix{};
    Cloth cloth{};
    bool pushing{};
    float elapsed{};

    Vec3 to_game(Vec3 v) const;
    Quat to_game(Quat q) const;
    void solve();
    void learn(int bone,const Affine &own);
    void lift();
    void hang_on();
    void follow(int bone);
};
}
