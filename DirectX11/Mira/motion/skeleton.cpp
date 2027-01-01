// From src/motion of Mira-Tools/EFMR b2e838d (MIT, see LICENSE). README.md lists the changes.
#include "skeleton.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mira::motion {
using namespace math;
namespace {
// Bone names are looked up in UTF-8, whatever the code page of the build machine.
static_assert(sizeof("左")==4,"compile with /utf-8");
constexpr float degree=pi/180;
// The editor keeps half a degree in the knee so its iterations can start.
// The exact solution may straighten the leg, and rests where the model does.
constexpr float hingeLow=-180*degree,hingeHigh=-.5f*degree,straight=0;
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
Quat about(Vec3 axis,float radians) {
    const float s=std::sin(radians*.5f);
    return {axis.x*s,axis.y*s,axis.z*s,std::cos(radians*.5f)};
}
float about_x(Quat q) {return 2*std::atan2(q.x,q.w);}
float wrap(float radians) {return std::remainder(radians,2*pi);}

// The bend of a hinge about X that puts the far end at a distance from the
// joint before it. `near` leads from that joint to the hinge and `far` from
// the hinge to the far end.
float bend(Vec3 near,Vec3 far,float distance) {
    const float c=near.y*far.y+near.z*far.z,s=near.z*far.y-near.y*far.z;
    const float reach=std::hypot(c,s);
    if (reach<1e-9f) return straight;
    const float wanted=(distance*distance-dot(near,near)-dot(far,far))*.5f-near.x*far.x;
    const float middle=std::atan2(s,c),spread=std::acos(std::clamp(wanted/reach,-1.f,1.f));
    // Two bends reach the distance. The knee only allows one of them.
    float best=straight,error=INFINITY;
    for (const float candidate:{wrap(middle-spread),wrap(middle+spread)}) {
        const float allowed=std::clamp(candidate,hingeLow,straight);
        const float off=std::abs(candidate-allowed);
        if (off<error) {error=off;best=allowed;}
    }
    return best;
}
}

Quat from_to(Vec3 from,Vec3 to) {
    const float scale=length(from)*length(to);
    if (scale<1e-12f) return {0,0,0,1};
    const float c=dot(from,to)/scale;
    if (c<-.999999f) {
        // Opposite directions: half a turn about any perpendicular axis.
        auto axis=cross(from,std::abs(from.x)<std::abs(from.y)?Vec3{1,0,0}:Vec3{0,1,0});
        axis=axis*(1/length(axis));
        return {axis.x,axis.y,axis.z,0};
    }
    const auto axis=cross(from,to)*(1/scale);
    return normalize({axis.x,axis.y,axis.z,1+c});
}

// Full width ASCII is U+FF01 to U+FF5E, three bytes each in UTF-8. Some
// models spell the twist bones with a trailing kana.
static std::string canonical(std::string_view name) {
    std::string out;
    for (size_t i=0;i<name.size();++i) {
        const auto byte=[&](size_t at) {return at<name.size()?static_cast<unsigned char>(name[at]):0u;};
        const unsigned code=byte(i)==0xef?(byte(i)&15)<<12|(byte(i+1)&63)<<6|(byte(i+2)&63):0;
        if (code>=0xff01 && code<=0xff5e) {out+=char(code-0xfee0);i+=2;}
        else out+=name[i];
    }
    constexpr std::string_view kana="れ";
    if (out.ends_with("捩れ")) out.resize(out.size()-kana.size());
    return out;
}
int Skeleton::find(std::string_view name) const {
    const auto wanted=canonical(name);
    for (size_t i=0;i<bones.size();++i) if (canonical(bones[i].name)==wanted) return int(i);
    return -1;
}
float Skeleton::leg() const {
    const int hip=find("左足"),knee=find("左ひざ"),ankle=find("左足首");
    if (hip<0 || knee<0 || ankle<0) return 0;
    return length(bones[size_t(knee)].rest-bones[size_t(hip)].rest)+length(bones[size_t(ankle)].rest-bones[size_t(knee)].rest);
}
void Skeleton::settle() {
    const int count=int(bones.size());
    const auto valid=[&](int bone) {return bone>=0 && bone<count;};
    for (const auto &b:bones)
        if (b.parent>=count || b.inherit>=count || b.parent< -1 || b.inherit< -1) throw std::runtime_error("bone reference out of range");
    for (const auto &c:chains) {
        if (!valid(c.goal) || !valid(c.effector) || c.links.empty()) throw std::runtime_error("IK reference out of range");
        for (const auto &l:c.links) if (!valid(l.bone)) throw std::runtime_error("IK reference out of range");
    }
    // A child never comes before its parent, whatever its layer says.
    std::vector<int> layer(bones.size()),state(bones.size());
    const auto visit=[&](auto &&self,int i) -> int {
        auto &s=state[size_t(i)];
        if (s==2) return layer[size_t(i)];
        if (s==1) throw std::runtime_error("bones form a loop");
        s=1;
        const auto &b=bones[size_t(i)];
        int at=b.layer;
        if (b.parent>=0) at=std::max(at,self(self,b.parent));
        s=2;
        return layer[size_t(i)]=at;
    };
    for (int i=0;i<count;++i) visit(visit,i);
    std::vector<int> depth(bones.size());
    for (int i=0;i<count;++i) for (int p=bones[size_t(i)].parent;p>=0;p=bones[size_t(p)].parent) ++depth[size_t(i)];
    sequence.resize(bones.size());
    for (int i=0;i<count;++i) sequence[size_t(i)]=i;
    std::stable_sort(sequence.begin(),sequence.end(),[&](int a,int b) {
        const auto x=size_t(a),y=size_t(b);
        return layer[x]!=layer[y]?layer[x]<layer[y]:depth[x]<depth[y];
    });
}

Skeleton standard_skeleton() {
    Skeleton s;
    const auto add=[&](const char *name,const char *parent,Vec3 rest) {
        const int p=parent?s.find(parent):-1;
        if (parent && p<0) throw std::runtime_error("standard skeleton order");
        s.bones.push_back({name,p,rest});
        return int(s.bones.size())-1;
    };
    add("全ての親",nullptr,{0,0,0});
    add("センター","全ての親",{0,8,0});
    add("グルーブ","センター",{0,8.2f,0});
    add("腰","グルーブ",{0,11.6f,.2f});
    add("下半身","腰",{0,12.2f,-.1f});
    add("上半身","腰",{0,12.2f,-.1f});
    add("上半身1","上半身",{0,12.9f,0});
    add("上半身2","上半身1",{0,13.5f,.1f});
    add("上半身3","上半身2",{0,14.6f,.2f});
    add("首","上半身3",{0,16.4f,.4f});
    add("頭","首",{0,17.2f,.2f});
    add("両目","頭",{0,20.5f,0});
    for (const bool left:{true,false}) {
        // The model faces -Z, so its left side is +X.
        const float side=left?1.f:-1.f;
        const std::string prefix=left?"左":"右";
        const auto joint=[&](const char *name,const char *parent,bool sided,Vec3 rest) {
            rest.x*=side;
            const auto own=prefix+name,up=sided?prefix+parent:std::string(parent);
            return add(own.c_str(),up.c_str(),rest);
        };
        const auto inherit=[&](int bone,std::string_view source,float ratio,int layer) {
            auto &b=s.bones[size_t(bone)];
            b.inherit=s.find(source);
            b.ratio=ratio;
            b.layer=layer;
        };
        const int eye=joint("目","頭",false,{.36f,18.4f,-.5f});
        inherit(eye,"両目",1,0);
        joint("肩P","上半身3",false,{.35f,16,.35f});
        joint("肩","肩P",true,{.35f,16,.35f});
        const int cancel=joint("肩C","肩",true,{1.45f,15.7f,.4f});
        inherit(cancel,prefix+"肩P",-1,0);
        joint("腕","肩C",true,{1.45f,15.7f,.4f});
        joint("腕捩","腕",true,{2.6f,14.75f,.4f});
        joint("ひじ","腕捩",true,{3.75f,13.8f,.4f});
        joint("手捩","ひじ",true,{4.75f,12.95f,.3f});
        joint("手首","手捩",true,{5.75f,12.1f,.2f});
        constexpr const char *fingers[]={"人指","中指","薬指","小指"};
        joint("親指０","手首",true,{5.95f,11.85f,-.15f});
        joint("親指１","親指０",true,{6.15f,11.55f,-.4f});
        joint("親指２","親指１",true,{6.35f,11.25f,-.6f});
        for (int i=0;i<4;++i) {
            const std::string base=fingers[i];
            const float z=-.1f+.2f*float(i);
            joint((base+"１").c_str(),"手首",true,{6.6f,11.4f,z});
            joint((base+"２").c_str(),(base+"１").c_str(),true,{6.9f,11.1f,z});
            joint((base+"３").c_str(),(base+"２").c_str(),true,{7.1f,10.9f,z});
        }
        // The waist turns the trunk and leaves the legs alone.
        inherit(joint("腰キャンセル","下半身",false,{.85f,11.1f,0}),"腰",-1,0);
        joint("足","腰キャンセル",true,{.85f,11.1f,0});
        joint("ひざ","足",true,{.9f,6.1f,-.1f});
        joint("足首","ひざ",true,{.95f,1.2f,.35f});
        const int toe=joint("つま先","足首",true,{.95f,.2f,-1.1f});
        joint("足IK親","全ての親",false,{.95f,0,.35f});
        const int foot=joint("足ＩＫ","足IK親",true,{.95f,1.2f,.35f});
        const int tip=joint("つま先ＩＫ","足ＩＫ",true,{.95f,.2f,-1.1f});
        const auto of=[&](const char *name) {return s.find(prefix+name);};
        s.chains.push_back({foot,of("足首"),{{of("ひざ"),true},{of("足")}},40});
        s.chains.push_back({tip,toe,{{of("足首")}},3});
        // Bones that carry the mesh copy the solved leg. Motions made for
        // them turn the copies, on top of the leg.
        inherit(joint("足D","腰キャンセル",true,{.85f,11.1f,0}),prefix+"足",1,1);
        inherit(joint("ひざD","足D",true,{.9f,6.1f,-.1f}),prefix+"ひざ",1,1);
        inherit(joint("足首D","ひざD",true,{.95f,1.2f,.35f}),prefix+"足首",1,1);
        joint("足先EX","足首D",true,{.95f,.4f,-.7f});
    }
    s.settle();
    return s;
}

Solver::Solver(const Skeleton &skeleton,const Vmd &motion):rig(skeleton),tracks(skeleton.bones.size()),
    switches(skeleton.chains.size()),children(skeleton.bones.size()) {
    for (size_t i=0;i<rig.bones.size();++i)
        if (const int p=rig.bones[i].parent;p>=0) children[size_t(p)].push_back(int(i));
    for (const auto &[name,track]:motion.bones) {
        const int bone=rig.find(name);
        if (bone<0) unused.push_back(name);
        else tracks[size_t(bone)]=&track;
    }
    std::sort(unused.begin(),unused.end());
    for (size_t i=0;i<rig.chains.size();++i)
        if (const auto it=motion.ik.find(rig.bones[size_t(rig.chains[i].goal)].name);it!=motion.ik.end())
            switches[i]=&it->second;
}
void Solver::place(Pose &p,int bone) const {
    const auto i=size_t(bone);
    const auto &b=rig.bones[i];
    if (b.parent<0) {
        p.rotation[i]=p.own[i];
        p.position[i]=b.rest+p.offset[i];
        return;
    }
    const auto up=size_t(b.parent);
    p.rotation[i]=normalize(p.rotation[up]*p.own[i]);
    p.position[i]=p.position[up]+rotate(p.rotation[up],b.rest-rig.bones[up].rest+p.offset[i]);
}
void Solver::refresh(Pose &p,int bone) const {
    place(p,bone);
    for (const int child:children[size_t(bone)]) refresh(p,child);
}
void Solver::solve(Pose &p,const Chain &c) const {
    const auto goal=p.position[size_t(c.goal)];
    const auto effector=size_t(c.effector);
    const auto turn=[&](int bone,Quat world) {
        const int parent=rig.bones[size_t(bone)].parent;
        const auto base=parent<0?Quat{0,0,0,1}:p.rotation[size_t(parent)];
        p.own[size_t(bone)]=normalize(inverse(base)*world);
        refresh(p,bone);
    };
    // Turns a link so the effector points at the goal.
    const auto aim=[&](int bone,float most) {
        const auto at=p.position[size_t(bone)];
        auto delta=from_to(p.position[effector]-at,goal-at);
        const float angle=2*std::acos(std::clamp(std::abs(delta.w),0.f,1.f));
        if (angle>most) delta=slerp({0,0,0,1},delta,most/angle);
        turn(bone,delta*p.rotation[size_t(bone)]);
    };
    // A leg has an exact answer: bend the knee to the distance, then swing
    // the thigh. It neither jitters nor depends on the previous frame.
    const auto &links=c.links;
    if (links.size()==2 && links[0].hinge && !links[1].hinge &&
        rig.bones[size_t(links[0].bone)].parent==links[1].bone && rig.bones[effector].parent==links[0].bone) {
        const auto knee=size_t(links[0].bone),hip=size_t(links[1].bone);
        const auto near=rig.bones[knee].rest-rig.bones[hip].rest+p.offset[knee];
        const auto far=rig.bones[effector].rest-rig.bones[knee].rest+p.offset[effector];
        p.own[knee]=about({1,0,0},bend(near,far,length(goal-p.position[hip])));
        refresh(p,links[0].bone);
        aim(links[1].bone,pi);
        return;
    }
    for (int loop=0;loop<c.loops;++loop) {
        for (const auto &link:links) {
            aim(link.bone,c.step);
            if (link.hinge) {
                p.own[size_t(link.bone)]=about({1,0,0},std::clamp(wrap(about_x(p.own[size_t(link.bone)])),hingeLow,hingeHigh));
                refresh(p,link.bone);
            }
        }
        if (length(p.position[effector]-goal)<1e-4f) break;
    }
}
void Solver::evaluate(double frame,Pose &p) const {
    const auto count=rig.bones.size();
    p.own.resize(count);p.offset.resize(count);p.rotation.resize(count);p.position.resize(count);
    for (size_t i=0;i<count;++i) {
        const auto t=tracks[i]?sample(*tracks[i],frame):Transform{};
        p.own[i]=t.rotation;
        p.offset[i]=t.position;
    }
    const auto &order=rig.order();
    for (size_t first=0;first<order.size();) {
        const auto layer=rig.bones[size_t(order[first])].layer;
        size_t end=first;
        for (;end<order.size() && rig.bones[size_t(order[end])].layer==layer;++end) {
            const int i=order[end];
            const auto &b=rig.bones[size_t(i)];
            if (b.inherit>=0) {
                const auto source=p.own[size_t(b.inherit)];
                const auto part=b.ratio<0?inverse(source):source;
                p.own[size_t(i)]=normalize(slerp({0,0,0,1},part,std::min(std::abs(b.ratio),1.f))*p.own[size_t(i)]);
            }
            place(p,i);
        }
        // The chains follow the first layer, which holds their bones.
        if (!first)
            for (size_t i=0;i<rig.chains.size();++i)
                if (!switches[i] || sample(*switches[i],frame)) solve(p,rig.chains[i]);
        first=end;
    }
}
}
