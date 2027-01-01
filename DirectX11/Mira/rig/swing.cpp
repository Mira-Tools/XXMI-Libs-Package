#include "swing.h"
#include <algorithm>
#include <numeric>

namespace mira::rig {
namespace {
constexpr float stepTime=1/60.f; // the longest step
constexpr int mostSteps=4;
constexpr float stick=.04f;      // cm a step has to move cloth that touches something
constexpr float follow=.8f;      // share of the body's own movement that the air does not hold back
constexpr float fastest=1500;    // of a tip, cm/s
constexpr float jump=60;         // a body bone that moves farther in one frame did not go there
constexpr float margin=.95f;     // share of the way to a capsule at rest that stays free
constexpr float calm=.8f;        // damping deep in a chain
constexpr float yield=.15f;      // share of what a bone turned too far that a step takes back
constexpr float rub=.95f;        // share of its speed a tip keeps in a step that touches
constexpr float hang=.6f;        // how much a bone looks to what it hangs from, against the bone before it
constexpr float shove=1.5f;      // most a leg moves a tip in one step, cm
constexpr float gravity=980;
constexpr float stretches=1.2f;  // how far the cloth between two chains gives, and some centimetres more
constexpr float give=1;
constexpr float openGap=100;     // degrees between two chains of a skirt with nothing in between
constexpr float fall=.1f;        // radians a skirt may fall inside of where a leg begins to lift it
constexpr float legLength=75.2f; // of the character the sizes are made for
constexpr float mostBend=1.05f,mostBends=2.6f; // radians of a bone and along a chain in the shape
constexpr float unclear=3;       // cm a joint may be off for its chain to swing
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Vec3 mix(Vec3 a,Vec3 b,float t) {return a+(b-a)*t;}
Vec3 flat(Vec3 v) {return {v.x,v.y,0};}
// The shortest way from one direction to another.
Quat between(Vec3 from,Vec3 to) {
    const float size=length(from)*length(to);
    if (size<1e-12f) return {0,0,0,1};
    const float c=dot(from,to)/size;
    if (c<-.999999f) {
        auto axis=cross(from,std::abs(from.x)<std::abs(from.y)?Vec3{1,0,0}:Vec3{0,1,0});
        axis=axis*(1/length(axis));
        return {axis.x,axis.y,axis.z,0};
    }
    const auto axis=cross(from,to)*(1/size);
    return math::normalize({axis.x,axis.y,axis.z,1+c});
}
Vec3 nearest(Vec3 a,Vec3 b,Vec3 p) {
    const auto line=b-a;
    const float l=dot(line,line);
    return l<1e-8f?a:a+line*std::clamp(dot(p-a,line)/l,0.f,1.f);
}
struct Manner {float speed,damp,limit;}; // radians a second, of critical damping, degrees
constexpr Manner fringe{26,.6f,25},locks{20,.5f,50},longHair{13,.4f,70},sleeve{24,.6f,30},skirt{14,.55f,80},loose{13,.4f,70};
}

Swing::Swing(const Rig &rig):own(rig.bones.size(),-1) {
    const auto &bones=rig.bones;
    const size_t n=bones.size();
    for (const auto &b:bones) joint.push_back(b.joint);
    const auto find=[&](int r) {return rig.find(r);};
    using namespace role;
    const int thighs[2]={find(of(thigh,true)),find(of(thigh,false))},calves[2]={find(of(calf,true)),find(of(calf,false))},feet[2]={find(of(foot,true)),find(of(foot,false))};
    const int hips=find(pelvis),top=find(head);
    if (hips<0 || top<0 || thighs[0]<0 || thighs[1]<0 || calves[0]<0 || calves[1]<0 || feet[0]<0 || feet[1]<0) return;
    scale=(math::distance(joint[size_t(thighs[0])],joint[size_t(calves[0])])+math::distance(joint[size_t(calves[0])],joint[size_t(feet[0])]))/legLength;
    const float height=joint[size_t(top)].z;
    const auto middle=(joint[size_t(thighs[0])]+joint[size_t(thighs[1])])*.5f;

    // What a bone of a chain hangs from: another one, or the body.
    std::vector<int> up(n,-1),next(n,-1);
    std::vector<char> cloth(n);
    std::vector<float> below(n); // the way down to the farthest end
    for (size_t i=0;i<n;++i) {
        const auto &b=bones[i];
        cloth[i]=b.kind==Kind::Cloth && b.anchor>=0 && size_t(b.anchor)<i;
        const int p=b.parent;
        if (!cloth[i] || p<0 || !cloth[size_t(p)] || bones[size_t(p)].anchor!=b.anchor) continue;
        // A neighbour around the waist is not the bone above.
        const auto step=b.joint-joint[size_t(p)];
        const int held=bones[size_t(b.anchor)].role;
        if ((held==pelvis || held==spine) && step.z>-.3f*length(flat(step)) && length(flat(joint[size_t(p)]-middle))<.3f*legLength*scale) continue;
        up[i]=p;
    }
    for (size_t i=n;i--;) if (up[i]>=0) {
        const auto p=size_t(up[i]);
        const float way=below[i]+math::distance(joint[i],joint[p]);
        if (way>below[p]) {below[p]=way;next[p]=int(i);}
    }
    // Whole chains, with what branches off, swing or do not.
    std::vector<int> root(n,-1);
    std::vector<char> bad(n);
    std::vector<int> size(n);
    for (size_t i=0;i<n;++i) if (cloth[i]) {
        root[i]=up[i]<0?int(i):root[size_t(up[i])];
        const auto r=size_t(root[i]);
        ++size[r];
        if (bones[i].error>unclear*scale) bad[r]=1;
        if (up[i]>=0) {
            const float l=math::distance(joint[i],joint[size_t(up[i])]);
            if (l<.4f*scale || l>.35f*height) bad[r]=1;
        }
    }
    const auto body=[&](int from,int to,float most,uint8_t serves,bool leg=false,Vec3 shift={}) {
        if (from<0 || to<0) return;
        Capsule c;
        c.from=from;c.to=to;c.most=most*scale;c.serves=serves;c.leg=leg;c.shift=shift*scale;
        c.restA=joint[size_t(from)]+c.shift;
        c.restB=joint[size_t(to)]+c.shift;
        capsules.push_back(c);
    };
    const int chest=find(spine2)>=0?find(spine2):find(spine1)>=0?find(spine1):find(spine);
    for (const int k:{0,1}) {
        body(thighs[k],calves[k],8.5f,Skirt,true);
        body(calves[k],feet[k],6,Skirt,true);
    }
    body(hips,chest,9,Both);
    body(chest,find(neck)>=0?find(neck):top,7,Hair);
    for (const bool l:{true,false}) body(find(of(upperarm,l)),find(of(forearm,l)),3.5f,Hair);
    body(top,top,10.5f,Hair,false,{0,0,9});

    std::vector<int> depth(n);
    for (size_t i=0;i<n;++i) {
        if (!cloth[i]) continue;
        const auto r=size_t(root[i]);
        // One bone alone has nothing to show where it ends. The game keeps it.
        if (bad[r] || size[r]<2) {
            if (int(i)==root[i] && size[r]>1) ++left;
            continue;
        }
        roots+=int(i)==root[i];
        Joint j;
        j.bone=int(i);
        j.tip=next[i];
        if (j.tip<0) {
            // The mesh goes on for about one more bone.
            j.beyond=joint[i]-joint[size_t(up[i])];
            if (const float l=length(j.beyond),most=12*scale;l>most) j.beyond=j.beyond*(most/l);
        }
        j.reach=j.tip>=0?joint[size_t(j.tip)]-joint[i]:j.beyond;
        j.length=length(j.reach);
        j.parent=up[i]<0?-1:own[size_t(up[i])];
        depth[i]=up[i]<0?0:depth[size_t(up[i])]+1;
        const int held=bones[i].anchor;
        const auto known=std::find_if(anchors.begin(),anchors.end(),[&](const Anchor &a) {return a.bone==held;});
        j.anchor=int(known-anchors.begin());
        if (known==anchors.end()) {
            Anchor a;
            a.bone=held;
            a.joint=joint[size_t(held)];
            anchors.push_back(a);
        }
        const int what=bones[size_t(held)].role;
        const float reach=below[r];
        Manner m=loose;
        if (what==head || what==neck) m=reach>.25f*height?longHair:dot(joint[r]-joint[size_t(held)],rig.front())>.02f*height?fringe:locks;
        else if (part(what)==forearm || part(what)==hand || part(what)==upperarm) m=sleeve;
        else if ((what==pelvis || what==spine) && joint[r].z>middle.z-.2f*legLength*scale) m=skirt;
        // Each bone passes the swing of the one before it on, and a long chain would build it up.
        m.damp+=(std::max(m.damp,calm)-m.damp)*std::min(float(depth[i])/5,1.f);
        j.speed=m.speed;
        j.damp=m.damp;
        j.limit=m.limit*math::pi/180;
        j.limitCos=std::cos(j.limit);
        const bool ofHead=what==head || what==neck,ofArm=part(what)>=clavicle && part(what)<thigh;
        j.serves=ofArm?0:ofHead?Hair:part(what)>=thigh?0:Skirt;
        j.wide=j.serves==Skirt && (what==pelvis || what==spine);
        own[i]=int(list.size());
        list.push_back(j);
    }
    span(middle);
}

// Cloth spans from one chain of a skirt to the next. Who is next to whom shows around the waist.
void Swing::span(Vec3 middle) {
    struct Chain {float angle{},length{};std::vector<int> joints;};
    std::vector<Chain> ring;
    for (size_t i=0;i<list.size();++i) {
        if (!list[i].wide || list[i].parent>=0) continue;
        Chain c;
        const auto out=joint[size_t(list[i].bone)]-middle;
        c.angle=std::atan2(out.y,out.x)*180/math::pi;
        for (int k=int(i);k>=0;) {
            c.joints.push_back(k);
            c.length+=list[size_t(k)].length;
            const int tip=list[size_t(k)].tip;
            k=tip<0?-1:own[size_t(tip)];
        }
        ring.push_back(std::move(c));
    }
    if (ring.size()<3) return;
    // A tail or a sash between them is no part of the skirt.
    std::vector<float> lengths;
    for (const auto &c:ring) lengths.push_back(c.length);
    std::nth_element(lengths.begin(),lengths.begin()+ptrdiff_t(lengths.size()/2),lengths.end());
    const float usual=lengths[lengths.size()/2];
    std::erase_if(ring,[&](const Chain &c) {return c.length>1.6f*usual || c.length<usual/1.6f;});
    std::sort(ring.begin(),ring.end(),[](const Chain &a,const Chain &b) {return a.angle<b.angle;});
    for (size_t i=0;i<ring.size() && ring.size()>1;++i) {
        const size_t next=(i+1)%ring.size();
        // An open front has no cloth.
        if (const float gap=ring[next].angle-ring[i].angle+(next?0:360);gap>openGap || next==i) continue;
        for (size_t k=0;k<std::min(ring[i].joints.size(),ring[next].joints.size());++k) {
            list[size_t(ring[i].joints[k])].beside[1]=ring[next].joints[k];
            list[size_t(ring[next].joints[k])].beside[0]=ring[i].joints[k];
        }
    }
}

// Where the shape has each joint against the one before it, and its tip against it.
void Swing::settle(std::span<const Goal> shape) {
    for (auto &j:list) {
        const auto &me=shape[size_t(j.bone)];
        // Bones only turn, so a chain is as long as it is in the reference pose.
        if (j.parent>=0) {
            const auto up=size_t(list[size_t(j.parent)].bone);
            j.place=joint[size_t(j.bone)]-joint[up];
            j.turn=math::normalize(inverse(shape[up].turn)*me.turn);
        } else {
            j.place=me.at-anchors[size_t(j.anchor)].joint;
            j.turn=me.turn;
        }
        j.shape=me.turn;
        j.out=me.out;
        j.slack=me.lift>0?std::sin(std::max(fall-me.lift,0.f)):-1;
    }
}
// Where the body has gone since the last look.
void Swing::look(std::span<const Place> body) {
    for (auto &a:anchors) {
        a.before=a.now;
        a.now=body[size_t(a.bone)];
    }
    for (auto &c:capsules) {
        c.a0=c.a1;c.b0=c.b1;c.turn0=c.turn1;
        const auto &from=body[size_t(c.from)],&to=body[size_t(c.to)];
        c.turn1=from.turn;
        c.a1=from.at+rotate(from.turn,c.shift);
        c.b1=to.at+rotate(to.turn,c.shift);
    }
}
// How near each joint may come to what. Nothing comes closer than a part of the way it has in the shape.
void Swing::touch() {
    touches.clear();
    groups.clear();
    std::vector<Vec3> start(list.size()),tip(list.size());
    for (size_t i=0;i<list.size();++i) {
        const auto &j=list[i];
        // In the reference pose of the body.
        start[i]=j.parent<0?anchors[size_t(j.anchor)].joint+j.place:start[size_t(j.parent)]+rotate(list[size_t(j.parent)].shape,j.place);
        tip[i]=start[i]+rotate(j.shape,j.reach);
    }
    for (size_t i=0;i<list.size();++i) {
        auto &j=list[i];
        for (const int n:{0,1}) if (j.beside[n]>=0) j.span[n]=math::distance(tip[i],tip[size_t(j.beside[n])])*stretches+give*scale;
        j.groups=uint32_t(groups.size());
        for (size_t k=0;k<capsules.size();++k) {
            const auto &c=capsules[k];
            if (!(c.serves&j.serves) || (c.leg && !legged)) continue;
            Group group{uint32_t(k),uint32_t(touches.size())};
            const auto middle=mix(start[i],tip[i],.5f);
            const int across[3]={-1,j.beside[0],j.beside[1]};
            for (int n=0;n<3;++n) {
                const int other=across[n];
                if (n && other<0) continue;
                for (const float share:{1.f,.5f}) {
                    auto at=mix(start[i],tip[i],share);
                    if (other>=0) at=mix(at,mix(start[size_t(other)],tip[size_t(other)],share),.5f);
                    const auto away=at-nearest(c.restA,c.restB,at);
                    const float way=length(away),radius=std::min(way*margin,c.most);
                    if (radius<=scale) continue;
                    touches.push_back({other,share,radius,away*(1/way)});
                    // Chains can come twice as far apart as they hang.
                    group.reach=std::max(group.reach,radius+(n?2:1)*math::distance(at,middle));
                }
            }
            group.count=uint32_t(touches.size())-group.first;
            group.reach+=.5f*math::distance(c.restA,c.restB)*1.3f;
            if (group.count) groups.push_back(group);
        }
        j.groupCount=uint32_t(groups.size())-j.groups;
    }
}
// A chain that the game shows far from the reference pose, such as a hose or a strap that is bent to where it ends, has
// its shape from the game and would lose it.
void Swing::meet(std::span<const Goal> goals) {
    met=true;
    std::vector<float> bent(list.size());
    std::vector<char> leave(list.size());
    for (size_t i=0;i<list.size();++i) {
        const auto &j=list[i];
        const float own_bend=std::max(0.f,2*std::acos(std::clamp(std::abs(j.turn.w),0.f,1.f))-(j.parent<0?goals[size_t(j.bone)].lift:0));
        bent[i]=own_bend+(j.parent<0?0:bent[size_t(j.parent)]);
        if (own_bend<=mostBend && bent[i]<=mostBends) continue;
        for (int k=int(i);k>=0;k=list[size_t(k)].parent) leave[size_t(k)]=1;
    }
    for (size_t i=0;i<list.size();++i) if (list[i].parent>=0 && leave[size_t(list[i].parent)]) leave[i]=1;
    for (size_t i=0;i<list.size();++i) if (leave[i]) {
        list[i].still=true;
        left+=list[i].parent<0;
        for (const int n:{0,1}) if (const int o=list[i].beside[n];o>=0) list[size_t(o)].beside[1-n]=list[i].beside[n]=-1;
    }
}
void Swing::begin() {
    touch();
    for (auto &a:anchors) a.before=a.at=a.was=a.now;
    for (auto &c:capsules) {c.a0=c.a1;c.b0=c.b1;c.turn0=c.turn1;}
    for (auto &j:list) {
        const auto &up=j.parent<0?anchors[size_t(j.anchor)].now:list[size_t(j.parent)].now;
        j.now={math::normalize(up.turn*j.turn),up.at+rotate(up.turn,j.place)};
        j.end=j.goal=j.now.at+rotate(j.now.turn,j.reach);
        j.velocity={};
    }
    ready=true;
}

void Swing::advance(float h,float progress) {
    for (auto &c:capsules) {
        c.a=mix(c.a0,c.a1,progress);
        c.b=mix(c.b0,c.b1,progress);
        c.turn=math::slerp(c.turn0,c.turn1,progress);
        c.line=c.b-c.a;
        const float l=dot(c.line,c.line);
        c.size=l>1e-6f?1/l:0;
    }
    // What a step does at once is made for the usual one.
    const float part=h/stepTime,pushes=shove*scale*part,keeps=std::pow(rub,part),gives=1-std::pow(1-yield,part),joins=1-std::pow(.5f,part);
    for (auto &a:anchors) {
        a.was=a.at;
        a.at={math::slerp(a.before.turn,a.now.turn,progress),mix(a.before.at,a.now.at,progress)};
        // The shape already hangs as it should while the character stands. Only the part of the weight that a turn of
        // the body changes is left.
        const Vec3 weight{0,0,-gravity};
        a.pull=weight-rotate(a.at.turn,weight);
    }
    for (auto &j:list) {
        const auto &a=anchors[size_t(j.anchor)];
        const auto &up=j.parent<0?a.at:list[size_t(j.parent)].now;
        j.now.at=up.at+rotate(up.turn,j.place);
        const auto shape=up.turn*j.turn;
        const auto straight=rotate(shape,j.reach);
        // A chain that is bent goes on hanging, not on along the bend.
        auto reach=mix(straight,rotate(a.at.turn*j.shape,j.reach),hang);
        const float size=length(reach);
        reach=size>.1f*j.length?reach*(j.length/size):straight;
        const auto wanted=j.now.at+reach,before=j.end;
        // As far as the body takes it along, were it a part of what it hangs from.
        const auto carried=(a.at.at+rotate(a.at.turn,rotate(inverse(a.was.turn),before-a.was.at))-before)*(follow/h);
        // The spring as it is, not step by step, or it would be another one at another frame rate. Its end moves evenly
        // within a step, and so does the air.
        const auto pulled=(wanted-j.goal)*(1/h);
        const float stiff=j.speed*j.speed,thick=2*j.damp*j.speed;
        const auto off=((carried-pulled)*thick+a.pull)*(1/stiff),from=before-j.goal-off,speed=j.velocity-pulled;
        auto at=wanted+off+from*(j.swung+j.damp*j.speed*j.swing)+speed*j.swing;
        auto v=pulled+speed*(j.swung-j.damp*j.speed*j.swing)-from*(stiff*j.swing);
        j.goal=wanted;
        if (const float way=math::distance(at,before);way>fastest*h) at=before+(at-before)*(fastest*h/way);
        if (const float pace=length(v);pace>fastest) v=v*(fastest/pace);
        const auto free=at;
        const auto hold=[&] {
            const auto line=at-j.now.at;
            const float l=length(line);
            at=l>1e-4f?j.now.at+line*(j.length/l):wanted;
        };
        hold();
        if (dot(reach,at-j.now.at)<j.limitCos*j.length*j.length) {
            const auto bend=between(reach,at-j.now.at);
            const float angle=2*std::acos(std::clamp(std::abs(bend.w),0.f,1.f));
            if (angle>j.limit) at=j.now.at+rotate(math::slerp({0,0,0,1},bend,1-(1-j.limit/angle)*gives),reach);
        }
        // The cloth between two chains of a skirt takes them along.
        for (const int n:{0,1}) if (j.beside[n]>=0) {
            const auto way=at-list[size_t(j.beside[n])].end;
            if (const float l=length(way);l>j.span[n]) {
                at=at-way*((l-j.span[n])/l*joins);
                hold();
            }
        }
        // What pushes it off gives it no speed, and takes away the speed towards it.
        auto pace=v+(at-free)*(1/h);
        const auto untouched=at;
        bool pushed=false;
        if (j.slack>=0) {
            // A thigh that lifts the skirt lifts all of it that lies on it, also between two chains.
            const auto lie=rotate(a.at.turn*j.shape,j.reach);
            auto out=rotate(a.at.turn,j.out);
            out=out-lie*(dot(out,lie)/(j.length*j.length));
            if (const float l=length(out);l>.2f) {
                out=out*(1/l);
                const float missing=-j.slack*j.length-dot(at-j.now.at,out);
                if (missing>0) {
                    at=at+out*missing;
                    pushed=true;
                    hold();
                }
            }
        }
        for (int pass=0;pass<2;++pass) {
            bool touched=false;
            for (uint32_t g=j.groups;g<j.groups+j.groupCount;++g) {
                const auto &c=capsules[groups[g].capsule];
                if (const auto apart=(j.now.at+at-c.a-c.b)*.5f;dot(apart,apart)>groups[g].reach*groups[g].reach) continue;
                for (uint32_t t=groups[g].first;t<groups[g].first+groups[g].count;++t) {
                    const auto &q=touches[t];
                    auto point=mix(j.now.at,at,q.share);
                    if (q.other>=0) {
                        const auto &o=list[size_t(q.other)];
                        point=mix(point,mix(o.now.at,o.end,q.share),.5f);
                    }
                    Vec3 push{};
                    if (c.leg) {
                        const auto from=point-c.a;
                        const float along=dot(from,c.line)*c.size;
                        // A leg takes hold little by little towards its ends and its edges, or a tip there would jump.
                        const float ends=std::min((along+.1f)/.2f,(1.15f-along)/.15f);
                        if (ends<=0) continue;
                        auto side=rotate(c.turn,q.side);
                        side=side-c.line*(dot(side,c.line)*c.size);
                        const float width=length(side);
                        if (width<.2f) continue;
                        side=side*(1/width);
                        const auto out=from-c.line*along;
                        const float deep=dot(out,side);
                        const float off=length(out-side*deep),edge=3-2*off/q.radius,room=std::sqrt(std::max(0.f,q.radius*q.radius-off*off));
                        if (edge<=0 || deep>=room) continue;
                        push=side*std::min((room-deep)*std::min(ends,1.f)*std::min(edge,1.f),pushes);
                    } else {
                        const auto out=point-nearest(c.a,c.b,point);
                        const float way=dot(out,out);
                        if (way>=q.radius*q.radius || way<1e-8f) continue;
                        push=out*(q.radius/std::sqrt(way)-1);
                    }
                    at=at+push*(1/q.share);
                    touched=true;
                }
            }
            if (!touched) break;
            pushed=true;
            hold();
        }
        if (pushed) {
            const auto push=at-untouched;
            const float way=dot(push,push),towards=dot(pace,push);
            if (way>1e-10f && towards<0) pace=pace-push*(towards/way);
            pace=pace*keeps;
            // What lies on a leg that stands still does not creep down its side.
            if (math::distance(at,before)<stick*part) {
                at=before;
                hold();
                pace={};
            }
        }
        j.velocity=pace;
        j.end=at;
        j.now.turn=math::normalize(between(straight,at-j.now.at)*shape);
    }
}

void Swing::step(float seconds,std::span<const Place> body,std::span<const Goal> goals,bool legs) {
    if (list.empty()) return;
    settle(goals);
    if (!met) meet(goals);
    look(body);
    if (legs!=legged) {
        legged=legs;
        if (ready) touch();
    }
    if (!ready || std::any_of(anchors.begin(),anchors.end(),[](const Anchor &a) {return math::distance(a.now.at,a.before.at)>jump;})) begin();
    if (!(seconds>0)) return;
    seconds=std::min(seconds,stepTime*mostSteps);
    const int steps=std::max(1,int(std::ceil(seconds/stepTime-1e-3f)));
    for (auto &j:list) {
        const float h=seconds/float(steps),slow=j.speed*std::sqrt(1-std::min(j.damp*j.damp,.98f)),fades=std::exp(-j.damp*j.speed*h);
        j.swung=fades*std::cos(slow*h);
        j.swing=fades*std::sin(slow*h)/slow;
    }
    for (int s=1;s<=steps;++s) advance(seconds/float(steps),float(s)/float(steps));
}
}
