// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#include "puppet.h"
#include <algorithm>
#include <cmath>

namespace mira::motion {
using namespace math;
namespace {
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
// A spring that swings over two or three times, in radians per second and as
// a share of the critical damping.
constexpr float swing=14,damping=.3f;
// How fast a held part follows the mouse.
constexpr float follow=25;
// Metres that a part gives way, by part.
constexpr float reach[Puppet::PartCount]={.8f,.8f,.6f,.6f,.3f,.3f,.35f};
constexpr float stillPlace=1e-3f,stillSpeed=1e-2f;
Vec3 limited(Vec3 v,float most) {
    const float l=length(v);
    return l>most?v*(most/l):v;
}
}

Puppet::Puppet(std::span<const GameBone> bind) {
    const auto find=[&](const std::string &name) {
        for (size_t i=0;i<bind.size();++i) if (plain(bind[i].name)=="bip001"+name) return int(i);
        return -1;
    };
    const auto ball=[&](int from,int to,float radius,Part part) {
        if (from>=0) balls.push_back({from,to<0?from:to,radius,part});
    };
    pelvis=find("pelvis");
    spine=find("spine");
    chest=find("spine2");
    if (chest<0) chest=find("spine1");
    neck=find("neck");
    head=find("head");
    for (const bool left:{true,false}) {
        const std::string side=left?"l":"r";
        const size_t i=left?0:1;
        const auto hand=left?LeftHand:RightHand,foot=left?LeftFoot:RightFoot;
        limbs[i]=TwoBones(bind,"bip001"+side+"upperarm","bip001"+side+"forearm","bip001"+side+"hand",{0,-.5f,-.866f});
        limbs[i+2]=TwoBones(bind,"bip001"+side+"thigh","bip001"+side+"calf","bip001"+side+"foot",{0,0,1});
        if (const auto &a=limbs[i];a.hand>=0) {
            ball(a.upper,a.fore,.06f,hand);
            ball(a.fore,a.hand,.06f,hand);
            ball(a.hand,-1,.1f,hand);
        }
        if (const auto &a=limbs[i+2];a.hand>=0) {
            ball(a.upper,a.fore,.09f,foot);
            ball(a.fore,a.hand,.07f,foot);
            ball(a.hand,-1,.1f,foot);
        }
    }
    if (head>=0 && neck>=0 && chest>=0) ball(head,-1,.16f,Head);
    if (chest>=0 && spine>=0 && chest!=spine) ball(spine,chest,.14f,Chest);
    if (pelvis>=0) ball(pelvis,-1,.16f,Hips);
}
Puppet::Hit Puppet::pick(const Figure &f,const Ray &ray) const {
    Hit best;
    for (const auto &b:balls) {
        // Balls along the bone, closer together than they are thick.
        const auto from=f.position[size_t(b.from)],line=f.position[size_t(b.to)]-from;
        const int count=1+int(length(line)/b.radius);
        for (int i=0;i<=count;++i) {
            const auto to=from+line*(float(i)/float(count))-ray.origin;
            const float along=dot(to,ray.direction),off=dot(to,to)-along*along,inside=b.radius*b.radius-off;
            if (along<=0 || inside<0) continue;
            const float distance=along-std::sqrt(inside);
            if (distance<best.distance) best={b.part,distance,ray.origin+ray.direction*std::max(distance,0.f)};
        }
    }
    return best;
}
void Puppet::pull(Part part,Vec3 offset) {
    auto &p=pulls[part];
    p.goal=limited(offset,reach[part]);
    p.held=true;
}
void Puppet::release() {for (auto &p:pulls) {p.held=false;p.goal={};}}
bool Puppet::moving() const {
    return std::any_of(pulls.begin(),pulls.end(),[](const Pull &p) {return p.held || dot(p.at,p.at)>0 || dot(p.speed,p.speed)>0;});
}
void Puppet::step(float seconds) {
    seconds=std::clamp(seconds,0.f,.1f);
    for (auto &p:pulls) for (float left=seconds;left>0;) {
        const float dt=std::min(left,1/240.f);
        left-=dt;
        if (p.held) {
            const auto next=p.at+(p.goal-p.at)*(1-std::exp(-follow*dt));
            p.speed=(next-p.at)*(1/dt);
            p.at=next;
            continue;
        }
        p.speed=p.speed-(p.at*(swing*swing)+p.speed*(2*damping*swing))*dt;
        p.at=p.at+p.speed*dt;
        if (length(p.at)<stillPlace && length(p.speed)<stillSpeed) p.at=p.speed={};
    }
}
void Puppet::apply(Figure &f,float share) {
    const auto at=[&](int bone) {return f.position[size_t(bone)];};
    const auto way=[&](size_t part) {return pulls[part].at*share;};
    const auto pulled=[&](size_t part) {return dot(way(part),way(part))>0;};
    std::array<Vec3,2> feet{};
    std::array<Quat,2> soles{};
    for (size_t i=0;i<2;++i) if (const int foot=limbs[i+2].hand;foot>=0) {feet[i]=at(foot);soles[i]=f.rotation[size_t(foot)];}
    const bool hips=pelvis>=0 && pulled(Hips);
    if (hips) {
        const auto i=size_t(pelvis);
        f.shift(pelvis,f.position[i]+way(Hips));
        f.settle(i);
    }
    // A bend from the lower bone on, in shares.
    const auto bend=[&](int lower,int upper,Vec3 offset,float part) {
        const auto from=at(upper)-at(lower);
        const auto q=slerp({0,0,0,1},from_to(from,from+offset),part);
        f.turn(lower,q*f.rotation[size_t(lower)]);
        f.settle(size_t(lower));
    };
    if (chest>=0 && spine>=0 && pulled(Chest)) bend(spine,chest,way(Chest),1);
    if (head>=0 && neck>=0 && chest>=0 && pulled(Head)) {
        bend(chest,head,way(Head),.5f);
        bend(neck,head,way(Head),.5f);
    }
    for (size_t i=0;i<4;++i) {
        auto &limb=limbs[i];
        if (limb.hand<0) continue;
        const bool foot=i>1,own=pulled(i);
        // The feet stay on the floor while the hips give way.
        if (!own && !(foot && hips)) continue;
        Goal goal{(foot?feet[i-2]:at(limb.hand))+way(i),foot?soles[i-2]:Quat{0,0,0,1},1,foot};
        lead(f,limb,{&goal,1});
        f.settle(size_t(limb.upper));
    }
}
}
