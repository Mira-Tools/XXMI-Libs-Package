// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#include "skeleton.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace mira::motion {
using namespace math;
namespace {
// Deeper nesting than any model has, and safe to walk by recursion.
constexpr int maxDepth=512;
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
float bend(Vec3 near,Vec3 far,float distance,float low,float high) {
    // Models keep half a degree in the knee so the editor's iterations can
    // start. The exact solution may straighten the leg.
    if (high<0 && high>-degree) high=0;
    if (low>0 && low<degree) low=0;
    const float straight=std::clamp(0.f,low,high);
    const float c=near.y*far.y+near.z*far.z,s=near.z*far.y-near.y*far.z;
    const float reach=std::hypot(c,s);
    if (reach<1e-9f) return straight;
    const float wanted=(distance*distance-dot(near,near)-dot(far,far))*.5f-near.x*far.x;
    const float middle=std::atan2(s,c),spread=std::acos(std::clamp(wanted/reach,-1.f,1.f));
    // Two bends reach the distance. The knee only allows one of them.
    float best=straight,error=INFINITY;
    for (const float candidate:{wrap(middle-spread),wrap(middle+spread)}) {
        const float allowed=std::clamp(candidate,low,high);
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

std::optional<Limb> bend_limb(Vec3 root,Vec3 middle,Vec3 goal,Vec3 side,float upper,float lower) {
    const auto line=goal-root;
    const float reach=length(line);
    if (reach<1e-4f) return {};
    const auto along=line*(1/reach);
    const auto across=[&](Vec3 v) {return v-along*dot(v,along);};
    const float d=std::clamp(reach,std::abs(upper-lower)+1e-4f,(upper+lower)*.9999f);
    auto out=across(middle-root);
    if (length(out)<1e-4f) out=across(side);
    if (length(out)<1e-5f) return {};
    out=out*(1/length(out));
    const float x=(upper*upper+d*d-lower*lower)/(2*d),y=std::sqrt(std::max(0.f,upper*upper-x*x));
    return Limb{root+along*x+out*y,root+along*d};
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
    // Two spellings of the index finger.
    constexpr std::string_view index="人差指";
    if (const auto at=out.find(index);at!=out.npos) out.replace(at,index.size(),"人指");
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
    std::vector<int> depth(bones.size()),seen(bones.size()),line;
    std::vector<std::pair<bool,int>> turn(bones.size());
    for (int i=0;i<count;++i) {
        line.clear();
        for (int b=i;b>=0 && !depth[size_t(b)];b=bones[size_t(b)].parent) {
            if (seen[size_t(b)]==i+1) throw std::runtime_error("bones form a loop");
            seen[size_t(b)]=i+1;
            line.push_back(b);
        }
        for (size_t k=line.size();k--;) {
            const auto b=size_t(line[k]);
            depth[b]=1;
            turn[b]={bones[b].late,bones[b].layer};
            if (const int p=bones[b].parent;p>=0) {
                depth[b]+=depth[size_t(p)];
                turn[b]=std::max(turn[b],turn[size_t(p)]);
            }
            if (depth[b]>maxDepth) throw std::runtime_error("bones nested too deep");
        }
    }
    std::vector<int> sorted(bones.size());
    std::iota(sorted.begin(),sorted.end(),0);
    std::stable_sort(sorted.begin(),sorted.end(),[&](int a,int b) {return turn[size_t(a)]<turn[size_t(b)];});
    sequence.clear();
    std::vector<char> taken(bones.size());
    for (const int i:sorted) {
        line.clear();
        for (int b=i;b>=0 && !taken[size_t(b)];b=bones[size_t(b)].parent) {
            taken[size_t(b)]=1;
            line.push_back(b);
        }
        sequence.insert(sequence.end(),line.rbegin(),line.rend());
    }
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
    switches(skeleton.chains.size()),children(skeleton.bones.size()),goals(skeleton.bones.size()) {
    for (size_t i=0;i<rig.bones.size();++i)
        if (const int p=rig.bones[i].parent;p>=0) children[size_t(p)].push_back(int(i));
    for (const auto &[name,track]:motion.bones) {
        const int bone=rig.find(name);
        if (bone<0) unused.push_back(name);
        else tracks[size_t(bone)]=&track;
    }
    std::sort(unused.begin(),unused.end());
    std::vector<size_t> rank(rig.bones.size());
    for (size_t i=0;i<rig.order().size();++i) rank[size_t(rig.order()[i])]=i;
    for (size_t i=0;i<rig.chains.size();++i) {
        const auto &c=rig.chains[i];
        const auto last=rank[size_t(c.goal)];
        goals[size_t(c.goal)].push_back(int(i));
        ahead|=rank[size_t(c.effector)]>last;
        for (const auto &l:c.links) ahead|=rank[size_t(l.bone)]>last;
    }
    for (const auto &[name,track]:motion.ik)
        if (const int goal=rig.find(name);goal>=0) for (const int c:goals[size_t(goal)]) switches[size_t(c)]=&track;
    // Motions captured joint by joint turn the legs and never mention IK.
    // A goal left at rest would nail their feet to the floor.
    static const Track<IkKey> off{{{0,false}}};
    for (size_t i=0;i<rig.chains.size();++i) {
        const auto &c=rig.chains[i];
        const int up=rig.bones[size_t(c.goal)].parent;
        const bool aimed=tracks[size_t(c.goal)] ||
            (up>=0 && tracks[size_t(up)] && canonical(rig.bones[size_t(up)].name).find("IK")!=std::string::npos);
        if (!switches[i] && !aimed && std::any_of(c.links.begin(),c.links.end(),[&](const Link &l) {return tracks[size_t(l.bone)]!=nullptr;}))
            switches[i]=&off;
    }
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
        p.own[knee]=about({1,0,0},bend(near,far,length(goal-p.position[hip]),links[0].low.x,links[0].high.x));
        refresh(p,links[0].bone);
        aim(links[1].bone,pi);
        return;
    }
    for (int loop=0;loop<c.loops;++loop) {
        for (const auto &link:links) {
            aim(link.bone,c.step);
            auto &own=p.own[size_t(link.bone)];
            if (link.hinge) own=about({1,0,0},std::clamp(wrap(about_x(own)),link.low.x,link.high.x));
            else if (link.box) {
                const auto a=angles(own);
                const auto within=[](float v,float low,float high) {return std::clamp(v,low/degree,high/degree);};
                own=euler(within(a.pitch,link.low.x,link.high.x),within(a.yaw,link.low.y,link.high.y),within(a.roll,link.low.z,link.high.z));
            } else continue;
            refresh(p,link.bone);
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
    if (ahead) for (const int i:rig.order()) place(p,i);
    for (const int bone:rig.order()) {
        const auto i=size_t(bone);
        const auto &b=rig.bones[i];
        if (b.inherit>=0) {
            const auto from=size_t(b.inherit);
            if (b.turns) {
                const auto part=b.ratio<0?inverse(p.own[from]):p.own[from];
                // The inherited turn comes first, the bone's own on top.
                p.own[i]=normalize(p.own[i]*slerp({0,0,0,1},part,std::abs(b.ratio)));
            }
            if (b.moves) p.offset[i]=p.offset[i]+p.offset[from]*b.ratio;
        }
        place(p,bone);
        for (const int c:goals[i]) if (!switches[size_t(c)] || sample(*switches[size_t(c)],frame)) solve(p,rig.chains[size_t(c)]);
    }
}
}
