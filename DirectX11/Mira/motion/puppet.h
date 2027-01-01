// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "contact.h"

// Parts of a dancer that the mouse pulls and that swing back when it lets go.
// Engine-free, in root space as retarget.h.
namespace mira::motion {
struct Ray {Vec3 origin{},direction{};};
class Puppet {
public:
    enum Part : uint8_t {LeftHand,RightHand,LeftFoot,RightFoot,Head,Chest,Hips,PartCount};
    struct Hit {
        Part part=PartCount;
        float distance=std::numeric_limits<float>::infinity(); // along the ray
        Vec3 at{};
        explicit operator bool() const {return part!=PartCount;}
    };
    explicit Puppet(std::span<const GameBone> bind);
    // The first part that a ray of unit length meets. Limbs count as a whole:
    // whoever takes an elbow leads the hand.
    Hit pick(const Figure &figure,const Ray &ray) const;
    // Holds a part this far from where the motion has it. The last value
    // counts until release.
    void pull(Part part,Vec3 offset);
    void release();
    // Something is held or still swings.
    bool moving() const;
    void step(float seconds);
    // Bends the body, in part while the performance fades. Call settle on the
    // figure before it is read again.
    void apply(Figure &figure,float share=1);
    Vec3 offset(Part part) const {return pulls[part].at;}
private:
    struct Pull {Vec3 at{},speed{},goal{};bool held{};};
    std::array<Pull,PartCount> pulls{};
    std::array<TwoBones,4> limbs; // hands, then feet
    int pelvis=-1,spine=-1,chest=-1,neck=-1,head=-1;
    struct Ball {int from=-1,to=-1;float radius{};Part part{};}; // a capsule along a bone
    std::vector<Ball> balls;
};
}
