// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#include "contact.h"
#include <algorithm>
#include <cmath>

namespace mira::motion {
using namespace math;
namespace {
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
float smooth(float t) {return t*t*(3-2*t);}
// Of the arm's length. An elbow this close to the line does not say where it
// points.
constexpr float straight=.02f;
}

float Contact::strength(double time) const {
    if (!(time>=from && time<=until)) return 0;
    const double rise=in>0?(time-from)/in:1,fall=out>0?(until-time)/out:1;
    return weight*smooth(float(std::clamp(std::min(rise,fall),0.,1.)));
}

Figure::Figure(std::span<const GameBone> bind):position(bind.size()),rotation(bind.size()) {
    std::vector<GameBone> bones(bind.begin(),bind.end());
    local_bind(bones,position,rotation);
    for (size_t i=0;i<bones.size();++i) {
        parents.push_back(bones[i].parent);
        rest.push_back({position[i],rotation[i]});
    }
    local=rest;
    settle();
}
void Figure::settle(size_t from) {
    for (size_t i=from;i<local.size();++i) {
        const auto &l=local[i];
        if (parents[i]<0) {position[i]=l.position;rotation[i]=l.rotation;continue;}
        const auto p=size_t(parents[i]);
        position[i]=position[p]+rotate(rotation[p],l.position);
        rotation[i]=normalize(rotation[p]*l.rotation);
    }
}
void Figure::turn(int bone,Quat to) {
    const auto i=size_t(bone);
    rotation[i]=normalize(to);
    local[i].rotation=parents[i]<0?rotation[i]:normalize(inverse(rotation[size_t(parents[i])])*rotation[i]);
}

namespace {
float turned(const Figure &f,const TwistBone &t,Quat rest) {
    return twist_angle(normalize(inverse(f.rotation[size_t(t.limb)])*f.rotation[size_t(t.next)]*inverse(rest)),t.axis);
}
}
Twists::Twists(std::span<const GameBone> bind) {
    for (const auto &t:twist_bones(bind))
        parts.push_back({t,normalize(inverse(bind[size_t(t.limb)].rotation)*bind[size_t(t.next)].rotation)});
}
void Twists::note(const Figure &f) {for (auto &p:parts) p.before=turned(f,p,p.rest);}
void Twists::follow(Figure &f) const {
    for (const auto &p:parts) {
        const float more=std::remainder(turned(f,p,p.rest)-p.before,2*pi)*p.share;
        if (std::abs(more)<1e-5f) continue;
        const auto &limb=f.rotation[size_t(p.limb)];
        f.turn(p.bone,limb*axis_angle(p.axis,more*180/pi)*inverse(limb)*f.rotation[size_t(p.bone)]);
    }
}

void Figure::shift(int bone,Vec3 to) {
    const auto i=size_t(bone);
    position[i]=to;
    if (parents[i]<0) {local[i].position=to;return;}
    const auto p=size_t(parents[i]);
    local[i].position=rotate(inverse(rotation[p]),to-position[p]);
}

TwoBones::TwoBones(std::span<const GameBone> bind,const std::string &upperName,const std::string &foreName,const std::string &handName,Vec3 side) {
    const auto find=[&](const std::string &name) {
        for (size_t i=0;i<bind.size();++i) if (plain(bind[i].name)==name) return int(i);
        return -1;
    };
    const int a=find(upperName),b=find(foreName),c=find(handName);
    if (a<0 || b<0 || c<0 || bind[size_t(c)].parent!=b || bind[size_t(b)].parent!=a || bind[size_t(a)].parent<0) return;
    base=bind[size_t(a)].parent;
    upper=a;
    fore=b;
    hand=c;
    pole=rotate(inverse(bind[size_t(base)].rotation),side);
}
Arms::Arms(std::span<const GameBone> bind) {
    for (const bool left:{true,false}) {
        const std::string side=left?"bip001l":"bip001r";
        // Backwards and down, until a bent arm tells better.
        arms[left?0:1]=TwoBones(bind,side+"upperarm",side+"forearm",side+"hand",{0,-.5f,-.866f});
    }
}
float lead(Figure &f,TwoBones &arm,std::span<const Goal> goals) {
    if (arm.hand<0) return 0;
    const auto shoulder=f.position[size_t(arm.upper)],elbow=f.position[size_t(arm.fore)],wrist=f.position[size_t(arm.hand)];
    float total=0,turning=0;
    Vec3 shift{};
    Quat palm=f.rotation[size_t(arm.hand)];
    for (const auto &g:goals) {
        if (!(g.weight>0)) continue;
        total+=g.weight;
        shift=shift+(g.at-wrist)*g.weight;
        if (!g.turns) continue;
        turning+=g.weight;
        palm=turning==g.weight?g.hand:slerp(palm,g.hand,g.weight/turning);
    }
    if (!(total>0)) return 0;
    const auto goal=wrist+shift*(1/std::max(total,1.f));
    const float upper=length(elbow-shoulder),lower=length(wrist-elbow);
    if (upper<1e-4f || lower<1e-4f || length(goal-shoulder)<1e-4f) return 0;
    // The whole arm swings to the goal first, so the elbow stays on the side
    // where the motion has it.
    const auto swing=from_to(wrist-shoulder,goal-shoulder);
    const auto along=goal-shoulder,bent=rotate(swing,elbow-shoulder);
    const auto base=f.rotation[size_t(arm.base)];
    const auto out=bent-along*(dot(bent,along)/dot(along,along));
    if (const float l=length(out);l>straight*(upper+lower)) arm.pole=rotate(inverse(base),out*(1/l));
    const auto limb=bend_limb(shoulder,shoulder+rotate(base,arm.pole)*upper,goal,{0,0,-1},upper,lower);
    if (!limb) return 0;
    const auto top=from_to(bent,limb->middle-shoulder)*swing,end=from_to(rotate(swing,wrist-elbow),limb->end-limb->middle)*swing;
    const auto under=f.local[size_t(arm.hand)].rotation;
    f.turn(arm.upper,top*f.rotation[size_t(arm.upper)]);
    f.turn(arm.fore,end*f.rotation[size_t(arm.fore)]);
    // The hand keeps its bend against the forearm where the goal leaves it.
    const auto hand=normalize(f.rotation[size_t(arm.fore)]*under);
    f.turn(arm.hand,turning>0?slerp(hand,palm,std::min(turning,1.f)):hand);
    return length(goal-limb->end);
}
}
