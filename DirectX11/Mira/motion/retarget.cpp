// From src/motion of Mira-Tools/EFMR 605ad8d (MIT, see LICENSE). README.md lists the changes.
#include "retarget.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mira::motion {
using namespace math;
namespace {
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Quat about(Vec3 axis,float radians) {return axis_angle(axis,radians*180/pi);}
}

float twist_angle(Quat q,Vec3 axis) {
    if (q.w<0) q={-q.x,-q.y,-q.z,-q.w};
    return 2*std::atan2(dot({q.x,q.y,q.z},axis),q.w);
}

std::string plain(std::string_view name) {
    std::string out;
    for (const char c:name) if (c!=' ' && c!='_') out+=c>='A' && c<='Z'?char(c+32):c;
    return out;
}

void local_bind(std::vector<GameBone> &bones,std::vector<Vec3> &position,std::vector<Quat> &rotation) {
    for (size_t i=0;i<bones.size();++i) {
        auto &b=bones[i];
        if (b.parent>=int(i)) throw std::runtime_error("character bones out of order");
        b.rotation=normalize(b.rotation);
        if (b.parent<0) {position[i]=b.position;rotation[i]=b.rotation;continue;}
        const auto &p=bones[size_t(b.parent)];
        position[i]=rotate(inverse(p.rotation),b.position-p.position);
        rotation[i]=normalize(inverse(p.rotation)*b.rotation);
    }
}

std::vector<TwistBone> twist_bones(std::span<const GameBone> bones) {
    std::vector<TwistBone> out;
    const auto find=[&](const std::string &name) {
        for (size_t i=0;i<bones.size();++i) if (plain(bones[i].name)==name) return int(i);
        return -1;
    };
    for (const std::string g:{"l","r"}) {
        const int upper=find("bip001"+g+"upperarm"),fore=find("bip001"+g+"forearm"),hand=find("bip001"+g+"hand");
        const struct {std::string stem;int limb,next;} parts[]={{"uparmtwist",upper,fore},{"foretwist",fore,hand}};
        for (const auto &[stem,limb,next]:parts) {
            if (limb<0 || next<0) continue;
            // The first bone sits near the start of the limb, the last near its end.
            std::vector<int> found;
            for (const char *index:{"","1","2","3"}) if (const int i=find("bip001"+g+stem+index);i>=0) found.push_back(i);
                else if (const int n=find(g+stem+index);n>=0) found.push_back(n);
            const auto line=bones[size_t(next)].position-bones[size_t(limb)].position;
            if (length(line)<1e-5f) continue;
            const auto axis=rotate(inverse(bones[size_t(limb)].rotation),line*(1/length(line)));
            for (size_t i=0;i<found.size();++i) out.push_back({found[i],limb,next,float(i+1)/float(found.size()+1),axis});
        }
    }
    return out;
}

Retarget::Retarget(const Skeleton &source,std::vector<GameBone> game):bones(std::move(game)),
    localPosition(bones.size()),localRotation(bones.size()),drive(bones.size(),-1),
    position(bones.size()),rotation(bones.size()) {
    local_bind(bones,localPosition,localRotation);
    std::vector<std::string> names;
    for (const auto &b:bones) names.push_back(plain(b.name));
    for (const auto &b:source.bones) sourceRest.push_back(b.rest);
    const auto find=[&](const std::string &name) {
        const auto it=std::find(names.begin(),names.end(),name);
        return it==names.end()?-1:int(it-names.begin());
    };
    const auto body=[&](const std::string &name) {
        const int i=find("bip001"+name);
        if (i<0) throw std::runtime_error("character has no bone "+name);
        return i;
    };
    const auto from=[&](std::initializer_list<std::string> options) {
        for (const auto &name:options) if (const int i=source.find(name);i>=0) return i;
        throw std::runtime_error("motion skeleton lacks "+*options.begin());
    };
    const auto add=[&](int bone,int main,int second=-1,Quat align={0,0,0,1}) {
        drive[size_t(bone)]=int(drives.size());
        drives.push_back({bone,main,second,align});
    };
    // Turns the bind direction of a limb onto the one it has in the source.
    const auto aligned=[&](int bone,int tip,int main,int end) {
        return from_to(bones[size_t(tip)].position-bones[size_t(bone)].position,
                       to_game(source.bones[size_t(end)].rest-source.bones[size_t(main)].rest));
    };
    pelvis=body("pelvis");
    add(pelvis,from({"下半身"}));
    const int lower=from({"上半身1","上半身"}),chest=from({"上半身3","上半身2","上半身"});
    const int spine=body("spine"),spine1=find("bip001spine1"),spine2=find("bip001spine2");
    add(spine,lower);
    if (spine1>=0) add(spine1,spine2>=0?lower:chest,spine2>=0?chest:-1);
    if (spine2>=0) add(spine2,chest);
    if (const int neck=find("bip001neck");neck>=0) add(neck,from({"首"}));
    add(body("head"),from({"頭"}));
    float gameLeg{},sourceLeg{};
    for (const bool left:{true,false}) {
        const std::string g=left?"l":"r",s=left?"左":"右";
        if (const int i=find("bip001"+g+"clavicle");i>=0) add(i,from({s+"肩"}));
        const int upper=body(g+"upperarm"),fore=body(g+"forearm"),hand=body(g+"hand");
        const int arm=from({s+"腕"}),elbow=from({s+"ひじ"}),wrist=from({s+"手首"});
        add(upper,arm,-1,aligned(upper,fore,arm,elbow));
        add(fore,elbow,-1,aligned(fore,hand,elbow,wrist));
        // The hand and its fingers keep their bind pose against each other.
        const auto palm=drives.back().align;
        add(hand,wrist,-1,palm);
        constexpr const char *fingers[]={"親指","人指","中指","薬指","小指"};
        constexpr const char *joints[]={"０","１","２","３"};
        for (int f=0;f<5;++f) for (int j=0;j<3;++j) {
            const auto name="bip001"+g+"finger"+std::to_string(f)+(j?std::to_string(j):"");
            const int bone=find(name),bend=source.find(s+fingers[f]+joints[f?j+1:j]);
            if (bone>=0 && bend>=0) add(bone,bend,-1,palm);
        }
        const int thigh=body(g+"thigh"),calf=body(g+"calf"),foot=body(g+"foot");
        const int hip=from({s+"足D",s+"足"}),knee=from({s+"ひざD",s+"ひざ"}),ankle=from({s+"足首D",s+"足首"});
        add(thigh,hip,-1,aligned(thigh,calf,hip,knee));
        add(calf,knee,-1,aligned(calf,foot,knee,ankle));
        add(foot,ankle);
        if (const int toe=find("bip001"+g+"toe0");toe>=0) add(toe,from({s+"足先EX",s+"足首D",s+"足首"}));
        Leg leg{thigh,calf,foot,ankle,bones[size_t(foot)].position};
        leg.upper=length(bones[size_t(calf)].position-bones[size_t(thigh)].position);
        leg.lower=length(bones[size_t(foot)].position-bones[size_t(calf)].position);
        gameLeg+=leg.upper+leg.lower;
        const auto rest=[&](int i) {return source.bones[size_t(i)].rest;};
        sourceLeg+=length(rest(knee)-rest(hip))+length(rest(ankle)-rest(knee));
        legs.push_back(leg);
        hips[left?0:1]=hip;
        gameHip=gameHip+bones[size_t(thigh)].position*.5f;
        sourceHip=sourceHip+rest(hip)*.5f;
    }
    if (!(gameLeg>1e-3f) || !(sourceLeg>1e-3f)) throw std::runtime_error("legs without length");
    // Everything here counts on a character that faces +Z.
    if (!(bones[size_t(legs[0].thigh)].position.x<bones[size_t(legs[1].thigh)].position.x) || !(gameHip.y>0))
        throw std::runtime_error("unexpected axes of the character");
    ratio=gameLeg/sourceLeg;
    for (const auto &t:twist_bones(bones)) {
        const auto settled=[&](int bone) {return drives[size_t(drive[size_t(bone)])].align*bones[size_t(bone)].rotation;};
        twists.push_back({t,normalize(inverse(settled(t.limb))*settled(t.next)),
            normalize(inverse(bones[size_t(t.limb)].rotation)*bones[size_t(t.bone)].rotation)});
    }
    for (const auto &t:twists) if (drive[size_t(t.bone)]>=0) throw std::runtime_error("twist bone driven twice");
    held.resize(bones.size());
    for (size_t i=0;i<bones.size();++i) if (drive[i]>=0)
        for (int p=bones[i].parent;p>0;p=bones[size_t(p)].parent) held[size_t(p)]=drive[size_t(p)]<0;
}

// Places every bone from an index on from its parent, keeping driven turns.
void Retarget::settle(size_t first) {
    for (size_t i=first;i<bones.size();++i) {
        const int p=bones[i].parent;
        if (p<0) {position[i]=localPosition[i];if (drive[i]<0) rotation[i]=localRotation[i];continue;}
        if (int(i)!=pelvis) position[i]=position[size_t(p)]+rotate(rotation[size_t(p)],localPosition[i]);
        if (drive[i]<0) rotation[i]=normalize(rotation[size_t(p)]*localRotation[i]);
    }
}

// Where the scaled motion puts a foot. Only the way it goes from its rest is longer with a longer stride, so the legs
// stand no wider than before and a foot that stays keeps its place.
Vec3 Retarget::ankle(const Leg &leg,const Pose &source,const Transform &stage,float stride) const {
    auto way=to_game(source.position[size_t(leg.source)]-sourceRest[size_t(leg.source)])*ratio;
    way.x*=stride;
    way.z*=stride;
    return stage.position+rotate(stage.rotation,leg.rest+way);
}

// The proportions of the thigh and calf differ between the two bodies. Bend
// the leg so the foot lands where the scaled motion puts it.
void Retarget::plant(const Leg &leg,Vec3 goal,const Transform &stage) {
    const auto hip=position[size_t(leg.thigh)],knee=position[size_t(leg.calf)],foot=position[size_t(leg.foot)];
    const auto line=goal-hip;
    const float reach=length(line);
    if (reach<1e-4f) return;
    const auto along=line*(1/reach);
    auto side=knee-hip-along*dot(knee-hip,along);
    // A nearly straight leg hardly says where its knee points, and noise would turn it about. The straighter it is,
    // the more the front of the thigh decides.
    const float clear=.15f*(leg.upper+leg.lower);
    if (const float off=length(side);off<clear) {
        const auto &align=drives[size_t(drive[size_t(leg.thigh)])].align;
        const auto front=rotate(rotation[size_t(leg.thigh)]*inverse(align*bones[size_t(leg.thigh)].rotation),{0,0,1});
        const auto across=front-along*dot(front,along);
        if (const float n=length(across);n>1e-4f) side=side+across*((clear-off)/n);
    }
    const auto limb=bend_limb(hip,hip+side,goal,side,leg.upper,leg.lower);
    if (!limb) return;
    auto &thigh=rotation[size_t(leg.thigh)],&calf=rotation[size_t(leg.calf)];
    thigh=normalize(from_to(knee-hip,limb->middle-hip)*thigh);
    calf=normalize(from_to(foot-knee,limb->end-limb->middle)*calf);
}

void Retarget::solve(const Pose &source,const Transform &stage,float stride) {
    for (const auto &d:drives) {
        auto turn=source.rotation[size_t(d.source)];
        if (d.second>=0) turn=slerp(turn,source.rotation[size_t(d.second)],.5f);
        rotation[size_t(d.bone)]=normalize(stage.rotation*to_game(turn)*d.align*bones[size_t(d.bone)].rotation);
    }
    // The pelvis hangs from the point between the hip joints, because the
    // two skeletons put the bone itself at different heights.
    const auto middle=(source.position[size_t(hips[0])]+source.position[size_t(hips[1])])*.5f;
    const auto &bind=bones[size_t(pelvis)];
    const auto root=size_t(pelvis);
    auto way=to_game(middle-sourceHip)*ratio;
    const auto usual=way;
    way.x*=stride;
    way.z*=stride;
    position[root]=stage.position+rotate(stage.rotation,gameHip+way)-
        rotate(rotation[root]*inverse(bind.rotation),gameHip-bind.position);
    settle(0);
    if (stride>1) {
        // Legs that no longer reach the ends of a longer step bring the hips down, as they do when one walks so.
        float drop=0;
        const auto less=rotate(stage.rotation,usual-way);
        for (const auto &leg:legs) {
            const float reach=.999f*(leg.upper+leg.lower);
            const auto missing=[&](Vec3 hip,Vec3 foot) {
                const auto line=hip-foot;
                const float across=line.x*line.x+line.z*line.z,high=reach*reach-across;
                return line.y-std::sqrt(std::max(high,0.f));
            };
            const auto hip=position[size_t(leg.thigh)];
            const float before=std::max(missing(hip+less,ankle(leg,source,stage,1)),0.f);
            drop=std::max(drop,missing(hip,ankle(leg,source,stage,stride))-before);
        }
        position[root].y-=std::min(drop,.15f*(legs[0].upper+legs[0].lower));
        settle(0);
    }
    for (const auto &leg:legs) plant(leg,ankle(leg,source,stage,stride),stage);
    settle(0);
    for (const auto &t:twists) {
        const auto &limb=rotation[size_t(t.limb)];
        // How far the next bone turned about the limb.
        const float angle=twist_angle(normalize(inverse(limb)*rotation[size_t(t.next)]*inverse(t.rest)),t.axis);
        rotation[size_t(t.bone)]=normalize(limb*about(t.axis,angle*t.share)*t.own);
    }
}

void Retarget::apply(const Pose &source,std::vector<Placement> &out,const Transform &stage) {
    solve(source,stage);
    out.clear();
    const auto write=[&](int bone) {
        const auto i=size_t(bone);
        const int p=bones[i].parent;
        Placement q{bone,localPosition[i],rotation[i],bone==pelvis || held[i]};
        if (p>=0) {
            const auto up=size_t(p);
            q.rotation=normalize(inverse(rotation[up])*rotation[i]);
            if (bone==pelvis) q.position=rotate(inverse(rotation[up]),position[i]-position[up]);
        } else if (bone==pelvis) q.position=position[i];
        out.push_back(q);
    };
    for (size_t i=0;i<bones.size();++i) if (drive[i]>=0 || held[i]) write(int(i));
    for (const auto &t:twists) write(t.bone);
}
}
