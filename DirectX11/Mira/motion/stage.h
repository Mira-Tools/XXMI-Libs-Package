// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#pragma once
#include "retarget.h"

namespace mira::motion {
// Where a performance takes place: the character's root when it started.
struct Place {
    Vec3 position{};
    Quat rotation{0,0,0,1};
};
// The camera of a motion in the game's world. It looks along its own +Z at
// a target point from a distance, which files store as a negative number.
struct View {
    // Metres per MMD unit across the stage, upwards, and along the view.
    // The last two follow the height of the character.
    float across=.08f,up=.08f,along=.08f;
    float lift{},widen{}; // metres and degrees on top
};
inline math::Pose to_world(const CameraSample &s,const Place &place,const View &v) {
    constexpr float degrees=180/math::pi;
    const auto turn=math::euler(-s.angles.x*degrees,-s.angles.y*degrees,-s.angles.z*degrees);
    const Vec3 target{s.target.x*v.across,s.target.y*v.up+v.lift,s.target.z*v.across};
    // Half a turn about the vertical takes the view to the game's axes.
    constexpr Quat half{0,1,0,0};
    const auto local=to_game(target+math::rotate(turn,{0,0,s.distance*v.along}));
    return {place.position+math::rotate(place.rotation,local),math::normalize(place.rotation*half*turn),
            std::clamp(s.fov+v.widen,math::minFov,math::maxFov)};
}
}
