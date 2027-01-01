#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

// Vector mathematics of the motion library.
// From src/game/camera_math.h of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE).
// Left-handed, +X right, +Y up, +Z forward, quaternions stored x,y,z,w, angles in degrees.
namespace mira::math {
struct Vec3 {float x,y,z;};
struct Quat {float x,y,z,w;};
static_assert(sizeof(Vec3)==12 && sizeof(Quat)==16);

inline constexpr float pi=3.14159265358979f;
inline constexpr float minFov=1,maxFov=150;

inline Vec3 operator+(Vec3 a,Vec3 b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec3 operator-(Vec3 a,Vec3 b) {return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline Vec3 operator*(Vec3 a,float s) {return {a.x*s,a.y*s,a.z*s};}
inline float dot(Vec3 a,Vec3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec3 cross(Vec3 a,Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline float distance(Vec3 a,Vec3 b) {const auto d=a-b;return std::sqrt(dot(d,d));}

// Hamilton product: a*b applies b first.
inline Quat operator*(Quat a,Quat b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
            a.w*b.y+a.y*b.w+a.z*b.x-a.x*b.z,
            a.w*b.z+a.z*b.w+a.x*b.y-a.y*b.x,
            a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
inline float dot(Quat a,Quat b) {return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;}
inline Quat normalize(Quat q) {
    const float n=std::sqrt(dot(q,q));
    return n>0?Quat{q.x/n,q.y/n,q.z/n,q.w/n}:Quat{0,0,0,1};
}
inline Vec3 rotate(Quat q,Vec3 v) {
    const Vec3 u{q.x,q.y,q.z};
    const auto t=cross(u,v)*2;
    return v+t*q.w+cross(u,t);
}
inline Quat axis_angle(Vec3 axis,float degrees) {
    const float h=degrees*pi/360;
    const float s=std::sin(h);
    return {axis.x*s,axis.y*s,axis.z*s,std::cos(h)};
}
// Roll about Z, then pitch about X, then yaw about Y.
inline Quat euler(float pitch,float yaw,float roll) {
    return axis_angle({0,1,0},yaw)*axis_angle({1,0,0},pitch)*axis_angle({0,0,1},roll);
}
// Shortest rotation from a to b at t in 0..1.
struct Angles {float pitch,yaw,roll;};
// The inverse of euler for pitch within (-90, 90).
inline Angles angles(Quat q) {
    const auto f=rotate(q,{0,0,1}),r=rotate(q,{1,0,0}),u=rotate(q,{0,1,0});
    constexpr float deg=180/pi;
    return {std::asin(std::clamp(-f.y,-1.f,1.f))*deg,std::atan2(f.x,f.z)*deg,std::atan2(r.y,u.y)*deg};
}
inline float wrap(float a) {return a-360*std::floor((a+180)/360);}
inline Quat slerp(Quat a,Quat b,float t) {
    float d=dot(a,b);
    if (d<0) {
        b={-b.x,-b.y,-b.z,-b.w};
        d=-d;
    }
    float wa=1-t,wb=t;
    // Nearly equal rotations blend linearly and normalise.
    if (d<0.9995f) {
        const float angle=std::acos(d),s=std::sin(angle);
        wa=std::sin(wa*angle)/s;
        wb=std::sin(wb*angle)/s;
    }
    return normalize({a.x*wa+b.x*wb,a.y*wa+b.y*wb,a.z*wa+b.z*wb,a.w*wa+b.w*wb});
}
struct Pose {
    Vec3 position{};
    Quat rotation{0,0,0,1};
    float fov=60;
};
}
