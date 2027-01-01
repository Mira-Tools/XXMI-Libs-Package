#include "dancer.h"
#include <algorithm>
#include <cstring>

namespace mira::rig {
namespace {
constexpr float degrees=180/math::pi;
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Vec3 direction(Vec3 v) {const float l=length(v);return l>1e-6f?v*(1/l):Vec3{};}
float smooth(float t) {t=std::clamp(t,0.f,1.f);return t*t*(3-2*t);}
Quat about(Vec3 axis,float radians) {return math::axis_angle(axis,radians*degrees);}
float twist(Quat q,Vec3 axis) {
    if (q.w<0) q={-q.x,-q.y,-q.z,-q.w};
    return 2*std::atan2(dot({q.x,q.y,q.z},axis),q.w);
}
Quat basis_of(const Rig &rig) {
    // Component space to X right, Y up, Z ahead. Both are left-handed.
    const auto r=rig.side(),f=rig.front();
    Affine a;
    a.m[0]=r.x;a.m[1]=r.y;a.m[2]=0;
    a.m[4]=0;a.m[5]=0;a.m[6]=1;
    a.m[8]=f.x;a.m[9]=f.y;a.m[10]=0;
    return rotation(a);
}
std::vector<motion::GameBone> body_of(const Rig &rig,std::vector<int> &index) {
    const auto q=basis_of(rig);
    // The retargeting moves the pelvis against the bone above it.
    std::vector<motion::GameBone> out{{"root"}};
    index.assign(rig.bones.size(),-1);
    for (size_t i=0;i<rig.bones.size();++i) {
        const auto &b=rig.bones[i];
        if (b.kind!=Kind::Body || b.anchor!=int(i)) continue;
        motion::GameBone g;
        g.name=b.role==role::torso?"torso"+std::to_string(i):role::name(b.role);
        g.parent=b.parent<0?0:index[size_t(b.parent)];
        g.position=rotate(q,b.joint)*.01f;
        index[i]=int(out.size());
        out.push_back(std::move(g));
    }
    return out;
}
struct Prepared {std::vector<motion::GameBone> bones;std::vector<int> index;};
Prepared prepare(const Rig &rig) {
    Prepared p;
    p.bones=body_of(rig,p.index);
    return p;
}
}

Dancer::Dancer(std::shared_ptr<const Rig> r,const motion::Skeleton &source):rig(std::move(r)),bind(prepare(*rig).bones),map(source,bind),game(prepare(*rig).index),
    basis(basis_of(*rig)),swing(*rig) {
    const size_t n=rig->bones.size();
    live.resize(n);back.resize(n);made.resize(n);madeBefore.resize(n);carry.resize(n);carryBefore.resize(n);
    seen.assign(n,0);done.assign(n,0);
    targets.resize(n);rest.resize(n);settled.assign(n,0);swayed.assign(n,{0,0,0,1});swayedAt.resize(n);hang.resize(n);goals.resize(n);learnt.assign(n,0);
    pelvis=rig->find(role::pelvis);
    if (const int h=rig->find(role::head);h>=0) headHeight=rig->bones[size_t(h)].joint.z;
    for (const bool left:{true,false}) {
        thigh[left?0:1]=rig->find(role::of(role::thigh,left));
        calf[left?0:1]=rig->find(role::of(role::calf,left));
    }
    // Skirts: chains that start around the waist and hang past the hips.
    const auto &bones=rig->bones;
    const auto hips=(bones[size_t(thigh[0])].joint+bones[size_t(thigh[1])].joint)*.5f;
    const auto side=rig->side();
    const float leg=length(bones[size_t(calf[0])].joint-bones[size_t(thigh[0])].joint);
    std::vector<float> lowest(n,1e9f);
    for (size_t i=n;i--;) {
        lowest[i]=std::min(lowest[i],bones[i].joint.z);
        if (bones[i].parent>=0) lowest[size_t(bones[i].parent)]=std::min(lowest[size_t(bones[i].parent)],lowest[i]);
    }
    for (size_t i=0;i<n;++i) {
        const auto &b=bones[i];
        if (b.kind!=Kind::Cloth || b.parent<0) continue;
        auto &h=hang[i];
        const auto &up=bones[size_t(b.parent)];
        // A neighbour around the waist is not the bone above.
        const auto step=b.joint-up.joint;
        if (up.kind==Kind::Cloth && step.z<-.3f*length({step.x,step.y,0})) {
            h=hang[size_t(b.parent)];
            if (h.root<0) continue;
        } else {
            const auto level=b.joint-hips;
            const int body=bones[size_t(b.anchor)].role;
            if ((body!=role::pelvis && body!=role::spine) || b.joint.z<hips.z-.25f*leg || b.joint.z>hips.z+.6f*leg || lowest[i]>hips.z-.1f*leg) continue;
            const auto out=direction({level.x,level.y,0});
            if (length(out)<.5f) continue;
            h.root=int(i);
            h.out=out;
            const float s=dot(level,side)/std::max(.5f*std::abs(dot(bones[size_t(thigh[0])].joint-hips,side)),1.f);
            h.right=smooth(.5f+.5f*s);
            h.left=smooth(.5f-.5f*s);
        }
        // Past the knee cloth hangs down again.
        const float drop=(bones[size_t(h.root)].joint.z-b.joint.z)/leg;
        h.carry=1-.7f*smooth((drop-.75f)/.4f);
        skirts=true;
    }
}
Vec3 Dancer::to_game(Vec3 v) const {return rotate(inverse(basis),v)*100;}
Quat Dancer::to_game(Quat q) const {return math::normalize(inverse(basis)*q*basis);}

void Dancer::ease(std::vector<motion::Transform> from,float seconds) {
    if (from.size()!=bind.size() || !(seconds>0)) return;
    eased=std::move(from);
    easeTime=seconds;
    easing=0;
}
void Dancer::step(const motion::Pose &source,const motion::Transform &stage,float weight,Cloth mode,bool push,float seconds,bool fresh,float stride) {
    std::swap(made,madeBefore);
    std::swap(carry,carryBefore);
    moving=solved && !fresh;
    solved=posed=false;
    ++frame;
    map.solve(source,stage,stride);
    if (easeTime>0) {
        easing+=seconds;
        const float t=smooth(easing/easeTime);
        if (t>=1) {
            easeTime=0;
            eased.clear();
        } else {
            auto &body=figure();
            for (size_t i=0;i<eased.size();++i) {
                auto &to=body.local[i];
                to={eased[i].position+(to.position-eased[i].position)*t,math::slerp(eased[i].rotation,to.rotation,t)};
            }
            body.settle();
        }
    }
    mix=std::clamp(weight,0.f,1.f);
    cloth=mode;
    pushing=push && skirts;
    elapsed=seconds;
}
motion::Figure &Dancer::figure() {
    if (posed) return own;
    if (own.empty()) own=motion::Figure(bind);
    posed=true;
    const auto &at=map.positions();
    const auto &turn=map.rotations();
    for (size_t i=0;i<bind.size();++i) {
        const int p=bind[i].parent;
        if (p<0) {own.local[i]={at[i],turn[i]};continue;}
        const auto back=inverse(turn[size_t(p)]);
        own.local[i]={rotate(back,at[i]-at[size_t(p)]),math::normalize(back*turn[i])};
    }
    own.settle();
    return own;
}
void Dancer::see(size_t section,const float *rows) {
    const auto &s=rig->sections[section];
    for (size_t i=0;i<s.slots.size();++i) {
        const auto b=size_t(s.bones[i]);
        if (seen[b]==frame) continue;
        live[b]=load(rows+size_t(s.slots[i])*12);
        seen[b]=frame;
        // Late for the pose, not for what follows this bone.
        if (solved && game[b]>=0) carry[b]=invert(live[b],back[b])?mul(made[b],back[b]):made[b];
    }
}

bool Dancer::agrees(size_t section,const float *rows) const {
    const auto &s=rig->sections[section];
    for (size_t i=0;i<s.slots.size();++i) {
        const auto b=size_t(s.bones[i]);
        if (seen[b]==frame && std::memcmp(live[b].m,rows+size_t(s.slots[i])*12,sizeof(Affine))) return false;
    }
    return true;
}

// The body: the pose of the motion, or somewhere between it and the game's during a fade.
void Dancer::solve() {
    solved=true;
    const auto &bones=rig->bones;
    const std::span<const Vec3> at=posed?std::span<const Vec3>(own.position):map.positions();
    const std::span<const Quat> turn=posed?std::span<const Quat>(own.rotation):map.rotations();
    for (size_t i=0;i<bones.size();++i) {
        const int g=game[i];
        if (g<0) continue;
        auto &t=targets[i];
        t.turn=to_game(turn[size_t(g)]);
        t.at=to_game(at[size_t(g)]);
        if (mix<1) {
            const auto own=rotation(live[i]);
            t.turn=math::slerp(own,t.turn,mix);
            const int p=bones[i].parent;
            if (p<0) {const auto was=transform(live[i],bones[i].joint);t.at=was+(t.at-was)*mix;}
            else t.at=targets[size_t(p)].at+rotate(targets[size_t(p)].turn,bones[i].joint-bones[size_t(p)].joint);
        }
        made[i]=placed(t.turn,bones[i].joint,t.at);
        // A bone the game resizes keeps its size.
        if (const auto size=stretch(live[i]);std::abs(size.x-1)+std::abs(size.y-1)+std::abs(size.z-1)>.01f && size.x*size.y*size.z>.03f) {
            Affine scale;
            const float k=std::cbrt(size.x*size.y*size.z);
            const auto j=bones[i].joint*(1-k);
            scale.m[0]=scale.m[5]=scale.m[10]=k;
            scale.m[3]=j.x;scale.m[7]=j.y;scale.m[11]=j.z;
            made[i]=mul(made[i],scale);
        }
        done[i]=frame;
        carry[i]=invert(live[i],back[i])?mul(made[i],back[i]):made[i];
        if (!moving) {madeBefore[i]=made[i];carryBefore[i]=carry[i];}
    }
    swinging=false;
    if (pushing) lift();
    if (cloth!=Cloth::Swing) swing.reset();
    else if (swing.joints()) hang_on();
}

// Legs lift the skirt in front of them.
void Dancer::lift() {
    const auto &bones=rig->bones;
    const auto &hips=targets[size_t(pelvis)];
    struct Lift {Vec3 way{};float angle{};} lift[2];
    for (int k=0;k<2;++k) {
        const auto line=direction(bones[size_t(calf[k])].joint-bones[size_t(thigh[k])].joint);
        const auto now=rotate(math::normalize(inverse(hips.turn)*targets[size_t(thigh[k])].turn),line);
        const Vec3 level{now.x-line.x,now.y-line.y,0};
        lift[k]={direction(level),std::atan2(length(level),std::max(-now.z,-.4f))*mix};
    }
    for (size_t i=0;i<bones.size();++i) if (const auto &h=hang[i];h.root>=0) {
        const float angle=(h.left*lift[0].angle*std::max(dot(lift[0].way,h.out),0.f)+h.right*lift[1].angle*std::max(dot(lift[1].way,h.out),0.f))*h.carry;
        swayed[i]=about(cross({0,0,-1},h.out),angle);
        const int p=bones[i].parent;
        swayedAt[i]=int(i)==h.root?bones[i].joint:swayedAt[size_t(p)]+rotate(swayed[size_t(p)],bones[i].joint-bones[size_t(p)].joint);
    }
}

// What the game makes of a follower on average, against its anchor: a turn and the place of its joint.
void Dancer::learn(int bone,const Affine &own) {
    const auto i=size_t(bone);
    if (learnt[i]==frame) return;
    learnt[i]=frame;
    const Target now{rotation(own),transform(own,rig->bones[i].joint)};
    auto &r=rest[i];
    if (!settled[i]) {
        r=now;
        settled[i]=1;
        return;
    }
    const float k=1-std::exp(-elapsed/1.5f);
    r.turn=math::slerp(r.turn,now.turn,k);
    r.at=r.at+(now.at-r.at)*k;
}
// The chains, once the body stands. Until the game has shown all of them they stay as it has them.
void Dancer::hang_on() {
    const auto &bones=rig->bones;
    bool whole=true;
    for (size_t i=0;i<bones.size();++i) if (swing.moves(int(i))) {
        const auto a=size_t(bones[i].anchor);
        if (seen[i]==frame && seen[a]==frame) learn(int(i),mul(back[a],live[i]));
        // A section that stays hidden must not keep the others waiting.
        if (!settled[i] && lateness>20) rest[i]={{0,0,0,1},bones[i].joint};
        else whole=whole && settled[i];
        goals[i]={rest[i]};
        if (pushing && hang[i].root>=0)
            goals[i]={{math::normalize(swayed[i]*rest[i].turn),swayedAt[i]+rotate(swayed[i],rest[i].at-bones[i].joint)},hang[i].out,2*std::acos(std::min(swayed[i].w,1.f))};
    }
    if (!whole) {
        ++lateness;
        return;
    }
    if (!moving) swing.reset();
    swing.step(elapsed,targets,goals,pushing);
    swinging=true;
}

void Dancer::follow(int bone) {
    const auto i=size_t(bone);
    const auto &b=rig->bones[i];
    const auto a=size_t(b.anchor);
    done[i]=frame;
    if (b.kind==Kind::Twist || b.kind==Kind::Blend) {
        const auto o=size_t(b.second);
        const auto &hold=targets[a];
        Quat turn;
        if (b.kind==Kind::Blend) {
            turn=math::slerp({0,0,0,1},math::normalize(inverse(hold.turn)*targets[o].turn),b.share);
        } else {
            // Along the limb: from its own joint to the next one of the body.
            const bool own=o==a;
            const int up=rig->bones[a].parent;
            Vec3 line{};
            if (!own) line=rig->bones[o].joint-rig->bones[a].joint;
            else for (size_t c=a+1;c<rig->bones.size();++c) if (rig->bones[c].parent==int(a) && rig->bones[c].kind==Kind::Body && rig->bones[c].anchor==int(c)) {line=rig->bones[c].joint-rig->bones[a].joint;break;}
            const auto axis=direction(line);
            const auto seenBy=own?(up<0?Quat{0,0,0,1}:targets[size_t(up)].turn):hold.turn;
            turn=about(axis,twist(math::normalize(inverse(seenBy)*targets[o].turn),axis)*b.share);
        }
        made[i]=mul(made[a],placed(turn,b.joint,b.joint));
        if (!moving) madeBefore[i]=made[i];
        return;
    }
    const bool shown=seen[i]==frame && seen[a]==frame;
    const bool chain=b.kind==Kind::Cloth;
    if (chain && swinging && swing.moves(bone)) {
        // Against its anchor, which may have another size than in the reference pose.
        const auto &hold=targets[a];
        const auto over=inverse(hold.turn);
        const auto &at=swing.at(bone);
        Target to{math::normalize(over*at.turn),rig->bones[a].joint+rotate(over,at.at-hold.at)};
        if (shown) {
            const auto own=mul(back[a],live[i]);
            learn(bone,own);
            // The fade starts from what the game shows.
            const auto was=transform(own,b.joint);
            if (mix<1) to={math::slerp(rotation(own),to.turn,mix),was+(to.at-was)*mix};
        }
        made[i]=mul(made[a],placed(to.turn,b.joint,to.at));
        if (!moving) madeBefore[i]=made[i];
        return;
    }
    const bool game_moves=cloth==Cloth::Live || cloth==Cloth::Swing;
    if (!chain || (game_moves && hang[i].root<0) || (game_moves && !pushing)) {
        made[i]=mul(carry[a],live[i]);
        if (!moving) madeBefore[i]=made[i];
        return;
    }
    // Against its anchor: a turn and the place of its joint.
    Affine own=mul(back[a],live[i]);
    if (!game_moves) {
        const Target now{rotation(own),transform(own,b.joint)};
        auto &r=rest[i];
        if (!settled[i] || !shown) {
            if (!settled[i]) r=now;
            settled[i]=1;
        } else if (cloth==Cloth::Stable) {
            const float k=1-std::exp(-elapsed/1.5f);
            r.turn=math::slerp(r.turn,now.turn,k);
            r.at=r.at+(now.at-r.at)*k;
        }
        const float keep=cloth==Cloth::Stable?.25f:0;
        const auto turn=keep>0?math::slerp(r.turn,now.turn,keep):r.turn;
        // The fade starts from what the game shows.
        own=placed(math::slerp(now.turn,turn,mix),b.joint,now.at+(r.at+(now.at-r.at)*keep-now.at)*mix);
    }
    if (pushing && hang[i].root>=0) own=mul(placed(swayed[i],b.joint,swayedAt[i]),own);
    made[i]=mul(made[a],own);
    if (!moving) madeBefore[i]=made[i];
}

void Dancer::table(size_t section,const float *rows,float *out) {
    see(section,rows);
    if (!solved) solve();
    const auto &s=rig->sections[section];
    for (size_t i=0;i<s.slots.size();++i) {
        const int b=s.bones[i];
        if (done[size_t(b)]!=frame) follow(b);
        std::memcpy(out+size_t(s.slots[i])*12,made[size_t(b)].m,sizeof(Affine));
    }
}
void Dancer::before(size_t section,const float *rows,float *out) const {
    const auto &s=rig->sections[section];
    for (size_t i=0;i<s.slots.size();++i) {
        const auto b=size_t(s.bones[i]);
        const auto &bone=rig->bones[b];
        const bool own=game[b]>=0 || bone.kind==Kind::Twist || bone.kind==Kind::Blend || (bone.kind==Kind::Cloth && (cloth!=Cloth::Live || hang[b].root>=0));
        const auto to=own?madeBefore[b]:mul(carryBefore[size_t(bone.anchor)],load(rows+size_t(s.slots[i])*12));
        std::memcpy(out+size_t(s.slots[i])*12,to.m,sizeof to);
    }
}
}
